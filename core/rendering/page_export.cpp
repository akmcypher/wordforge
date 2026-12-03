#include "core/rendering/page_export.hpp"
#include "core/rendering/page_renderer.hpp"
#include <algorithm>
#include <cmath>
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

struct PdfLink {
    SkRect rectangle;
    PdfTarget target;
};

struct PdfBookmark {
    SkPoint point;
    sk_sp<SkData> name;
};

struct PdfBookmarks {
    std::unordered_map<std::string_view, sk_sp<SkData>> byName;
    std::vector<std::vector<PdfBookmark>> pages;
};

PdfBookmarks pdfBookmarks(const Layout &layout, const Document &document) {
    PdfBookmarks result;
    if (document.bookmarks.empty())
        return result;
    struct AnchoredBookmark {
        Position position;
        const Bookmark *bookmark;
        std::size_t page = noBox;
        SkPoint point{};
    };
    const auto positions = document.bookmarkPositions();
    std::vector<AnchoredBookmark> ordered;
    std::size_t index = 0;
    for (const auto &bookmark : document.bookmarks) {
        ordered.push_back({positions[index], &bookmark});
        index += bookmark.end ? 2 : 1;
    }
    std::ranges::sort(ordered, {}, &AnchoredBookmark::position);
    for (const auto &line : layout.lines) {
        if (line.box != noBox && layout.cells[line.box].repeatedHeader)
            continue;
        const Position start{line.paragraph, line.start}, end{line.paragraph, line.end};
        auto bookmark = std::ranges::lower_bound(ordered, start, {}, &AnchoredBookmark::position);
        for (; bookmark != ordered.end() && bookmark->position <= end; ++bookmark) {
            // At a wrap boundary, use the start of the next line, as the editor's caret does.
            if (bookmark->page != noBox && bookmark->position != start)
                continue;
            const auto stop = std::ranges::find(line.caretStops, bookmark->position.offset,
                                                &std::pair<std::size_t, double>::first);
            const auto x = line.x + (stop == line.caretStops.end() ? 0 : stop->second);
            auto y = line.baseline - line.shaped.ascent;
            if (line.box != noBox && layout.cells[line.box].clipContent) {
                const auto &cell = layout.cells[line.box];
                y = std::clamp(y, cell.y, cell.y + cell.height);
            }
            bookmark->point = SkPoint::Make(x, y);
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
        result.pages[bookmark.page].push_back({bookmark.point, std::move(name)});
    }
    return result;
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

std::vector<std::vector<PdfLink>> pdfLinks(const Layout &layout, const Document &document,
                                           const PdfBookmarks &bookmarks) {
    std::unordered_map<std::size_t, std::vector<PdfLinkRange>> ranges;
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

    std::vector<std::vector<PdfLink>> pages(layout.pageCount);
    if (ranges.empty())
        return pages;
    for (const auto &line : layout.lines) {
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
        auto &page = pages[line.page];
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
    return pages;
}

std::string renderPdf(const Layout &layout, const Document *document, const std::string &creator) {
    PageRenderer renderer;
    renderer.synchronize(layout);
    const auto bookmarks = document ? pdfBookmarks(layout, *document) : PdfBookmarks{};
    const auto links = document ? pdfLinks(layout, *document, bookmarks)
                                : std::vector<std::vector<PdfLink>>{};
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
        renderer.drawPage(*canvas, page);
        if (!bookmarks.pages.empty())
            for (const auto &bookmark : bookmarks.pages[page])
                SkAnnotateNamedDestination(canvas, bookmark.point, bookmark.name.get());
        if (!links.empty()) {
            for (const auto &link : links[page]) {
                if (link.target.named)
                    SkAnnotateLinkToDestination(canvas, link.rectangle, link.target.data.get());
                else
                    SkAnnotateRectWithURL(canvas, link.rectangle, link.target.data.get());
            }
        }
        pdf->endPage();
    }
    pdf->close();
    const auto bytes = stream.detachAsData();
    return {static_cast<const char *>(bytes->data()), bytes->size()};
}
} // namespace

std::string renderPdf(const Layout &layout, const std::string &creator) {
    return renderPdf(layout, nullptr, creator);
}

std::string renderPdf(const Layout &layout, const Document &document, const std::string &creator) {
    return renderPdf(layout, &document, creator);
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
    renderer.drawPage(*canvas, page);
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
