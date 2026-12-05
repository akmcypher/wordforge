#include "core/rendering/page_export.hpp"
#include "core/rendering/page_renderer.hpp"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <functional>
#include <include/codec/SkJpegDecoder.h>
#include <include/core/SkAnnotation.h>
#include <include/core/SkData.h>
#include <include/core/SkImage.h>
#include <include/core/SkStream.h>
#include <include/core/SkSurface.h>
#include <include/docs/SkPDFDocument.h>
#include <include/encode/SkJpegEncoder.h>
#include <include/encode/SkPngEncoder.h>
#include <stdexcept>
#include <unordered_map>
namespace wf {
namespace {
struct PdfTarget {
    sk_sp<SkData> data;
    bool named = false;
};

struct PdfLinkRange {
    std::size_t start, end;
    PdfTarget target;
};
// Each linked paragraph's link ranges, in order.
using PdfLinkRanges = std::unordered_map<std::size_t, std::vector<PdfLinkRange>>;

struct PdfLink {
    SkRect rectangle;
    PdfTarget target;
};

// A destination at `offset` on body line `line`. Its point is found when the page is drawn,
// since only then are a released line's caret stops restored.
struct PdfBookmark {
    std::size_t line, offset;
    sk_sp<SkData> name;
};

struct PdfBookmarks {
    struct OutlineEntry {
        std::string title;
        std::string destination;
    };
    std::unordered_map<std::string_view, sk_sp<SkData>> byName;
    std::vector<std::vector<PdfBookmark>> pages;
    std::vector<OutlineEntry> outline;
};

PdfBookmarks pdfBookmarks(const Layout &layout, const Document &document) {
    PdfBookmarks result;
    if (document.bookmarks.empty())
        return result;
    struct AnchoredBookmark {
        Position position;
        const Bookmark *bookmark;
        std::size_t page = noBox, line = noBox;
    };
    const auto positions = document.bookmarkPositions();
    std::vector<AnchoredBookmark> ordered;
    std::size_t index = 0;
    for (const auto &bookmark : document.bookmarks) {
        ordered.push_back({positions[index], &bookmark});
        index += bookmark.end ? 2 : 1;
    }
    std::ranges::stable_sort(ordered, {}, &AnchoredBookmark::position);
    // Placement needs only each line's range and page, which released lines keep.
    for (std::size_t lineIndex = 0; lineIndex < layout.lines.size(); ++lineIndex) {
        const auto &line = layout.lines[lineIndex];
        if (line.box != noBox && layout.cells[line.box].repeatedHeader)
            continue;
        const Position start{line.paragraph, line.start}, end{line.paragraph, line.end};
        auto bookmark = std::ranges::lower_bound(ordered, start, {}, &AnchoredBookmark::position);
        for (; bookmark != ordered.end() && bookmark->position <= end; ++bookmark) {
            // At a wrap boundary, use the start of the next line, as the editor's caret does.
            if (bookmark->page != noBox && bookmark->position != start)
                continue;
            bookmark->line = lineIndex;
            bookmark->page = line.page;
        }
    }
    result.pages.resize(layout.pageCount);
    for (const auto &bookmark : ordered) {
        if (bookmark.page == noBox)
            continue;
        // Stable ASCII names keep punctuation and non-ASCII bookmark labels out of PDF names.
        const auto key = "WordforgeBookmark" + std::to_string(bookmark.bookmark->id);
        auto name = SkData::MakeWithCString(key.c_str());
        result.byName.emplace(bookmark.bookmark->name, name);
        result.pages[bookmark.page].push_back(
            {bookmark.line, bookmark.position.offset, std::move(name)});
        if (!bookmark.bookmark->name.starts_with('_'))
            result.outline.push_back({bookmark.bookmark->name, key});
    }
    return result;
}

// A bookmark's destination point; its line must have its caret stops (not released).
SkPoint bookmarkPoint(const Layout &layout, const PdfBookmark &bookmark) {
    const auto &line = layout.lines[bookmark.line];
    const auto stop = std::ranges::find(line.caretStops, bookmark.offset, &CaretStop::offset);
    const auto x = line.x + (stop == line.caretStops.end() ? 0 : stop->x);
    auto y = line.baseline - line.shaped.ascent;
    if (line.box != noBox && layout.cells[line.box].clipContent) {
        const auto &cell = layout.cells[line.box];
        y = std::clamp(y, cell.y, cell.y + cell.height);
    }
    return SkPoint::Make(x, y);
}

std::size_t readPdfNumber(std::string_view &input, std::string_view prefix = {}) {
    if (!input.starts_with(prefix))
        throw std::runtime_error("Unexpected Skia PDF cross-reference format");
    input.remove_prefix(prefix.size());
    std::size_t number;
    const auto end = input.data() + input.size();
    const auto parsed = std::from_chars(input.data(), end, number);
    if (parsed.ec != std::errc{})
        throw std::runtime_error("Invalid Skia PDF cross-reference number");
    input.remove_prefix(parsed.ptr - input.data());
    return number;
}

std::string pdfOutlineTitle(const std::string &title) {
    constexpr char hex[] = "0123456789ABCDEF";
    std::string text = "<FEFF";
    for (const auto unit : utf16(title))
        for (int shift : {12, 8, 4, 0})
            text += hex[(unit >> shift) & 15];
    return text + ">";
}

// Skia creates outlines from tagged reading-order structures. An incremental PDF update
// lets these independent bookmark anchors share the existing named destinations without
// creating a misleading structure tree or rewriting any page or font objects.
void addPdfOutline(std::string &pdf, const std::vector<PdfBookmarks::OutlineEntry> &outline) {
    if (outline.empty())
        return;
    const std::string_view source(pdf);
    const auto footer = source.rfind("\nstartxref\n");
    auto footerOffset = source.substr(footer);
    const auto previousXref = readPdfNumber(footerOffset, "\nstartxref\n");
    auto xref = source.substr(previousXref, footer - previousXref);
    const auto objectCount = readPdfNumber(xref, "xref\n0 ");
    // Skia emits one full xref subsection with fixed-width 20-byte records.
    constexpr std::size_t recordSize = 20;
    if (!xref.starts_with('\n') || objectCount > (xref.size() - 1) / recordSize)
        throw std::runtime_error("Invalid Skia PDF cross-reference table");
    xref.remove_prefix(1);
    auto trailer = xref.substr(objectCount * recordSize);
    const auto trailerSize = readPdfNumber(trailer, "trailer\n<</Size ");
    const auto catalogId = readPdfNumber(trailer, "\n/Root ");
    if (trailerSize != objectCount || catalogId == 0 || catalogId >= objectCount ||
        !trailer.starts_with(" 0 R\n") || !trailer.ends_with(">>"))
        throw std::runtime_error("Invalid Skia PDF trailer");

    auto catalogRecord = xref.substr(catalogId * recordSize, recordSize);
    const auto catalogOffset = readPdfNumber(catalogRecord);
    const auto catalog = source.substr(catalogOffset, previousXref - catalogOffset);
    const auto catalogHeader = std::to_string(catalogId) + " 0 obj\n";
    const auto catalogEnd = catalog.find(">>\nendobj\n");
    if (!catalog.starts_with(catalogHeader + "<</Type /Catalog\n") ||
        catalogEnd == std::string_view::npos)
        throw std::runtime_error("Invalid Skia PDF catalog");

    const auto newCatalog = objectCount, root = newCatalog + 1, first = root + 1;
    auto ref = [](std::size_t id) { return std::to_string(id) + " 0 R"; };
    std::string revision;
    std::vector<std::size_t> offsets;
    offsets.reserve(outline.size() + 2);
    auto beginObject = [&] {
        const auto id = newCatalog + offsets.size();
        offsets.push_back(pdf.size() + revision.size());
        revision += std::to_string(id) + " 0 obj\n";
    };
    beginObject();
    revision += catalog.substr(catalogHeader.size(), catalogEnd - catalogHeader.size());
    revision += "\n/Outlines " + ref(root) + ">>\nendobj\n";
    beginObject();
    revision += "<</Type /Outlines\n/First " + ref(first) +
                "\n/Last " + ref(first + outline.size() - 1) +
                "\n/Count " + std::to_string(outline.size()) + ">>\nendobj\n";
    for (std::size_t i = 0; i < outline.size(); ++i) {
        beginObject();
        revision += "<</Title " + pdfOutlineTitle(outline[i].title) +
                    "\n/Parent " + ref(root) + "\n/Dest /" + outline[i].destination;
        if (i != 0)
            revision += "\n/Prev " + ref(first + i - 1);
        if (i + 1 < outline.size())
            revision += "\n/Next " + ref(first + i + 1);
        revision += ">>\nendobj\n";
    }
    const auto newXref = pdf.size() + revision.size();
    revision += "xref\n" + std::to_string(newCatalog) + " " +
                std::to_string(offsets.size()) + "\n";
    for (const auto offset : offsets) {
        const auto digits = std::to_string(offset);
        if (digits.size() > 10)
            throw std::runtime_error("PDF cross-reference offset is too large");
        revision.append(10 - digits.size(), '0');
        revision += digits + " 00000 n \n";
    }
    revision += "trailer\n<</Size " + std::to_string(newCatalog + offsets.size()) +
                "\n/Root " + std::to_string(newCatalog);
    revision += trailer.substr(0, trailer.size() - 2);
    revision += "\n/Prev " + std::to_string(previousXref) + ">>\nstartxref\n" +
                std::to_string(newXref) + "\n%%EOF\n";
    pdf += revision;
}

std::string escapedPdfUrl(std::string_view url) {
    constexpr std::string_view punctuation = "-._~:/?#[]@!$&'()*+,;=%";
    constexpr char hex[] = "0123456789ABCDEF";
    std::string escaped;
    for (unsigned char ch : url) {
        if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
            (ch >= '0' && ch <= '9') || punctuation.find(ch) != std::string_view::npos) {
            escaped += static_cast<char>(ch);
        } else {
            escaped += '%';
            escaped += hex[ch >> 4];
            escaped += hex[ch & 15];
        }
    }
    return escaped;
}

PdfLinkRanges pdfLinkRanges(const Document &document, const PdfBookmarks &bookmarks) {
    PdfLinkRanges ranges;
    for (std::size_t i = 0; i < document.paragraphs.size(); ++i) {
        std::size_t start = 0;
        for (const auto &run : document.paragraphs[i].runs) {
            const auto end = start + run.text().size();
            PdfTarget target;
            if (end > start && !run.atom() && !run.deleted && !run.link.empty()) {
                if (run.link.front() == '#') {
                    if (const auto named = bookmarks.byName.find(std::string_view(run.link).substr(1));
                        named != bookmarks.byName.end())
                        target = {named->second, true};
                } else if (externalLink(run.link)) {
                    const auto url = escapedPdfUrl(run.link);
                    target = {SkData::MakeWithCString(url.c_str()), false};
                }
            }
            if (target.data) {
                auto &links = ranges[i];
                if (!links.empty() && links.back().end == start &&
                    links.back().target.named == target.named &&
                    *links.back().target.data == *target.data)
                    links.back().end = end;
                else
                    links.push_back({start, end, std::move(target)});
            }
            start = end;
        }
    }
    return ranges;
}
// The link rectangles on one page; its lines must have their caret stops (not released).
std::vector<PdfLink> pdfLinks(const Layout &layout, std::size_t pageIndex,
                              const PdfLinkRanges &ranges) {
    std::vector<PdfLink> page;
    if (ranges.empty())
        return page;
    for (const auto &line : layout.linesOnPages(pageIndex, pageIndex)) {
        const auto found = ranges.find(line.paragraph);
        if (found == ranges.end())
            continue;
        const auto &rangesInParagraph = found->second;
        const auto &sheet = layout.pageStyle(line.page);
        auto bounds = SkRect::MakeWH(sheet.width, sheet.height);
        if (line.box != noBox && layout.cells[line.box].clipContent) {
            const auto &cell = layout.cells[line.box];
            if (!bounds.intersect(SkRect::MakeXYWH(cell.x, cell.y, cell.width, cell.height)))
                continue;
        }
        for (std::size_t i = 1; i < line.caretStops.size(); ++i) {
            const auto [a, x1] = line.caretStops[i - 1];
            const auto [b, x2] = line.caretStops[i];
            if (b <= a)
                continue;
            const auto target = std::ranges::upper_bound(rangesInParagraph, a, {}, &PdfLinkRange::end);
            if (target == rangesInParagraph.end() || a < target->start || b > target->end)
                continue;
            auto box = SkRect::MakeXYWH(line.x + std::min(x1, x2),
                                        line.baseline - line.shaped.ascent,
                                        std::abs(x2 - x1), line.height);
            if (!box.intersect(bounds))
                continue;
            if (!page.empty() && page.back().target.data.get() == target->target.data.get()) {
                auto &previous = page.back().rectangle;
                if (previous.top() == box.top() && previous.bottom() == box.bottom() &&
                    previous.left() <= box.right() && box.left() <= previous.right()) {
                    previous.join(box);
                    continue;
                }
            }
            page.push_back({box, target->target});
        }
    }
    return page;
}

// `restore`, when given, prepares a page with released lines before it is drawn, and
// `release` releases it again afterwards.
std::string renderPdf(const Layout &layout, const Document *document, const std::string &creator,
                      const std::function<void(std::size_t)> &restore = {},
                      const std::function<void(std::size_t)> &release = {}) {
    // Each page is drawn once, so its picture need not be kept after the next is drawn.
    PageRenderer renderer(restore ? 0 : defaultPictureBudget);
    renderer.synchronize(layout, !restore);
    const auto bookmarks = document ? pdfBookmarks(layout, *document) : PdfBookmarks{};
    const auto links = document ? pdfLinkRanges(*document, bookmarks) : PdfLinkRanges{};
    SkDynamicMemoryWStream stream;
    SkPDF::Metadata metadata;
    metadata.fCreator = SkString(creator.c_str());
    metadata.jpegDecoder = [](sk_sp<SkData> data) {
        return SkJpegDecoder::Decode(std::move(data), nullptr);
    };
    metadata.jpegEncoder = [](SkWStream *destination, const SkPixmap &pixels, int quality) {
        SkJpegEncoder::Options options;
        options.fQuality = quality;
        return SkJpegEncoder::Encode(destination, pixels, options);
    };
    auto pdf = SkPDF::MakeDocument(&stream, metadata);
    if (!pdf)
        throw std::runtime_error("Skia PDF backend is unavailable");
    for (std::size_t page = 0; page < layout.pageCount; ++page) {
        auto *canvas = pdf->beginPage(static_cast<float>(layout.pageStyle(page).width),
                                      static_cast<float>(layout.pageStyle(page).height));
        const bool released = restore && layout.released(page, page);
        if (released)
            restore(page);
        renderer.drawPage(*canvas, layout, page);
        if (!bookmarks.pages.empty())
            for (const auto &bookmark : bookmarks.pages[page])
                SkAnnotateNamedDestination(canvas, bookmarkPoint(layout, bookmark),
                                           bookmark.name.get());
        if (!links.empty()) {
            for (const auto &link : pdfLinks(layout, page, links)) {
                if (link.target.named)
                    SkAnnotateLinkToDestination(canvas, link.rectangle, link.target.data.get());
                else
                    SkAnnotateRectWithURL(canvas, link.rectangle, link.target.data.get());
            }
        }
        pdf->endPage();
        if (released)
            release(page);
    }
    pdf->close();
    const auto bytes = stream.detachAsData();
    std::string output(static_cast<const char *>(bytes->data()), bytes->size());
    addPdfOutline(output, bookmarks.outline);
    return output;
}
} // namespace

std::string renderPdf(const Layout &layout, const std::string &creator) {
    return renderPdf(layout, nullptr, creator);
}

std::string renderPdf(const Layout &layout, const Document &document, const std::string &creator) {
    return renderPdf(layout, &document, creator);
}

std::string renderPdf(LayoutEngine &engine, const Document &document, Layout &layout,
                      const std::string &creator) {
    return renderPdf(
        layout, &document, creator,
        [&](std::size_t page) {
            if (!engine.restore(document, layout, page, page))
                throw std::runtime_error("The layout is not the document's: compose it again");
        },
        [&](std::size_t page) { LayoutEngine::release(layout, page, page); });
}

std::string renderPagePng(const Layout &layout, std::size_t page, double dpi) {
    if (page >= layout.pageCount)
        throw std::out_of_range("Page outside the layout");
    if (!(dpi >= 10 && dpi <= 1200))
        throw std::invalid_argument("Resolution must be 10-1200 dpi");
    PageRenderer renderer;
    renderer.synchronize(layout);
    const auto &sheet = layout.pageStyle(page);
    const int width = static_cast<int>(std::ceil(sheet.width * dpi / 72)),
              height = static_cast<int>(std::ceil(sheet.height * dpi / 72));
    auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(width, height));
    if (!surface)
        throw std::runtime_error("Could not allocate the page image");
    auto *canvas = surface->getCanvas();
    canvas->clear(SK_ColorWHITE);
    canvas->scale(static_cast<float>(dpi / 72), static_cast<float>(dpi / 72));
    renderer.drawPage(*canvas, layout, page);
    SkPixmap pixels;
    if (!surface->peekPixels(&pixels))
        throw std::runtime_error("Could not read the page image");
    SkDynamicMemoryWStream stream;
    if (!SkPngEncoder::Encode(&stream, pixels, {}))
        throw std::runtime_error("Could not encode the page image");
    const auto bytes = stream.detachAsData();
    return {static_cast<const char *>(bytes->data()), bytes->size()};
}
} // namespace wf
