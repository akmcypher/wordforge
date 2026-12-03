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
namespace wf {
namespace {
struct PdfLinkRange {
    std::size_t start, end;
    sk_sp<SkData> url;
};

struct PdfLink {
    SkRect rectangle;
    sk_sp<SkData> url;
};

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

std::vector<std::vector<PdfLink>> pdfLinks(const Layout &layout, const Document &document) {
    std::unordered_map<std::size_t, std::vector<PdfLinkRange>> ranges;
    for (std::size_t i = 0; i < document.paragraphs.size(); ++i) {
        std::size_t start = 0;
        for (const auto &run : document.paragraphs[i].runs) {
            const auto end = start + run.text().size();
            if (end > start && !run.atom() && !run.deleted && externalLink(run.link)) {
                auto &links = ranges[i];
                auto url = escapedPdfUrl(run.link);
                if (!links.empty() && links.back().end == start &&
                    url == static_cast<const char *>(links.back().url->data()))
                    links.back().end = end;
                else
                    links.push_back({start, end, SkData::MakeWithCString(url.c_str())});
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
            if (!page.empty() && page.back().url.get() == target->url.get()) {
                auto &previous = page.back().rectangle;
                if (previous.top() == box.top() && previous.bottom() == box.bottom() &&
                    previous.left() <= box.right() && box.left() <= previous.right()) {
                    previous.join(box);
                    continue;
                }
            }
            page.push_back({box, target->url});
        }
    }
    return pages;
}

std::string renderPdf(const Layout &layout, const Document *document, const std::string &creator) {
    PageRenderer renderer;
    renderer.synchronize(layout);
    const auto links = document ? pdfLinks(layout, *document) : std::vector<std::vector<PdfLink>>{};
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
        if (!links.empty())
            for (const auto &link : links[page])
                SkAnnotateRectWithURL(canvas, link.rectangle, link.url.get());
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
