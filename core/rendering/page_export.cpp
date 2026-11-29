#include "core/rendering/page_export.hpp"
#include "core/rendering/page_renderer.hpp"
#include <cmath>
#include <include/codec/SkJpegDecoder.h>
#include <include/core/SkData.h>
#include <include/core/SkImage.h>
#include <include/core/SkStream.h>
#include <include/core/SkSurface.h>
#include <include/docs/SkPDFDocument.h>
#include <include/encode/SkJpegEncoder.h>
#include <include/encode/SkPngEncoder.h>
#include <stdexcept>
namespace wf {
std::string renderPdf(const Layout &layout, const std::string &creator) {
    PageRenderer renderer;
    renderer.synchronize(layout);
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
        pdf->endPage();
    }
    pdf->close();
    const auto bytes = stream.detachAsData();
    return {static_cast<const char *>(bytes->data()), bytes->size()};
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
