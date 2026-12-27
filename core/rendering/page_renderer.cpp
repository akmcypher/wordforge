#include "core/rendering/page_renderer.hpp"
#include <include/core/SkMilestone.h>
// The headers must be the tested Skia's (CMake checks the library's version).
static_assert(SK_MILESTONE == 143, "Wordforge is tested with Skia m143 (docs/compat/skia-matrix.md)");
#include <unordered_map>
#include <algorithm>
#include <include/codec/SkPngDecoder.h>
#include <include/core/SkBitmap.h>
#include <include/core/SkData.h>
#include <include/core/SkFont.h>
#include <include/core/SkFontMgr.h>
#include <include/core/SkImage.h>
#include <include/core/SkPaint.h>
#include <include/core/SkPathBuilder.h>
#include <include/core/SkPictureRecorder.h>
#include <include/core/SkTextBlob.h>
#include <include/core/SkTypeface.h>
#include <include/effects/SkDashPathEffect.h>
#include <map>
#include <span>
#include <stdexcept>
#ifdef _WIN32
#include <include/ports/SkTypeface_win.h>
#else
#include <include/ports/SkFontMgr_fontconfig.h>
#include <include/ports/SkFontScanner_FreeType.h>
#endif
namespace wf {
const char *skiaVersion() {
    return WORDFORGE_SKIA_VERSION;
}
namespace {
// Identifies a page's drawn content; equal digests are taken to mean equal pages.
struct PageDigest {
    std::uint64_t low = 0, high = 0;
    bool set = false; // false: no content known (or already taken by another page)
    bool operator==(const PageDigest &) const = default;
};
ChunkedVector<Line>::Range pageLines(const ChunkedVector<Line> &lines, std::size_t page) {
    auto first =
        std::lower_bound(lines.begin(), lines.end(), page,
                         [](const Line &line, std::size_t index) { return line.page < index; });
    auto last =
        std::upper_bound(first, lines.end(), page,
                         [](std::size_t index, const Line &line) { return index < line.page; });
    return {first, last};
}
template <class T> void keyValue(std::string &key, const T &value) {
    key.append(reinterpret_cast<const char *>(&value), sizeof(value));
}
// A 128-bit hash of a page's content key: MurmurHash3 x64-128 (public domain, Austin
// Appleby) with fixed, distinct seeds for its two halves. Keeping
// this digest instead of the key itself, which holds every glyph of the page, saves a copy
// of the whole layout (about 800 MiB at 10,000 pages of text).
PageDigest digest(const std::string &key) {
    const auto rotl = [](std::uint64_t x, int r) { return (x << r) | (x >> (64 - r)); };
    const auto mix = [](std::uint64_t k) {
        k ^= k >> 33;
        k *= 0xff51afd7ed558ccdULL;
        k ^= k >> 33;
        k *= 0xc4ceb9fe1a85ec53ULL;
        return k ^ (k >> 33);
    };
    const auto *data = reinterpret_cast<const unsigned char *>(key.data());
    const auto length = key.size();
    const auto blocks = length / 16;
    constexpr std::uint64_t c1 = 0x87c37b91114253d5ULL, c2 = 0x4cf5ad432745937fULL;
    std::uint64_t h1 = 0x9e3779b97f4a7c15ULL, h2 = 0x6a09e667f3bcc909ULL; // fixed seeds
    const auto load = [&](std::size_t at, std::size_t count) {
        std::uint64_t value = 0;
        for (std::size_t i = count; i-- > 0;)
            value = (value << 8) | data[at + i];
        return value;
    };
    for (std::size_t i = 0; i < blocks; ++i) {
        auto k1 = load(i * 16, 8), k2 = load(i * 16 + 8, 8);
        k1 *= c1, k1 = rotl(k1, 31), k1 *= c2, h1 ^= k1;
        h1 = rotl(h1, 27), h1 += h2, h1 = h1 * 5 + 0x52dce729;
        k2 *= c2, k2 = rotl(k2, 33), k2 *= c1, h2 ^= k2;
        h2 = rotl(h2, 31), h2 += h1, h2 = h2 * 5 + 0x38495ab5;
    }
    const auto tail = blocks * 16, rest = length - tail;
    if (rest > 8) {
        auto k2 = load(tail + 8, rest - 8);
        k2 *= c2, k2 = rotl(k2, 33), k2 *= c1, h2 ^= k2;
    }
    if (rest) {
        auto k1 = load(tail, std::min<std::size_t>(rest, 8));
        k1 *= c1, k1 = rotl(k1, 31), k1 *= c2, h1 ^= k1;
    }
    h1 ^= length, h2 ^= length;
    h1 += h2, h2 += h1;
    h1 = mix(h1), h2 = mix(h2);
    h1 += h2, h2 += h1;
    return {h1, h2, true};
}
std::size_t textCluster(const GlyphRun &run, const Glyph &glyph) {
    return glyph.cluster >= run.start && glyph.cluster - run.start < run.text.size()
               ? glyph.cluster - run.start
               : 0;
}
// An underline from `left` to `right` at `y`, in the run's underline style. `paint` carries
// the text colour; the dash effect and stroke settings are reset afterwards.
void drawUnderline(SkCanvas &canvas, SkPaint &paint, const CharacterStyle &style, float left,
                   float right, float y) {
    const float width = std::max(0.6f, static_cast<float>(style.size / 16));
    paint.setStrokeWidth(width);
    switch (style.underlineStyle) {
    case UnderlineStyle::Single:
        canvas.drawLine(left, y, right, y, paint);
        break;
    case UnderlineStyle::Thick:
        paint.setStrokeWidth(width * 2);
        canvas.drawLine(left, y + width / 2, right, y + width / 2, paint);
        break;
    case UnderlineStyle::Double:
        paint.setStrokeWidth(width * 0.75f);
        canvas.drawLine(left, y - width * 0.25f, right, y - width * 0.25f, paint);
        canvas.drawLine(left, y + width * 1.5f, right, y + width * 1.5f, paint);
        break;
    case UnderlineStyle::Dotted:
    case UnderlineStyle::Dashed: {
        const bool dots = style.underlineStyle == UnderlineStyle::Dotted;
        const SkScalar intervals[] = {dots ? width : std::max(3.0f, width * 4),
                                      dots ? width : std::max(2.0f, width * 2)};
        paint.setPathEffect(SkDashPathEffect::Make(intervals, 0));
        canvas.drawLine(left, y, right, y, paint);
        paint.setPathEffect(nullptr);
        break;
    }
    case UnderlineStyle::Wavy: {
        // Half-waves of four widths, one width and a half above and below the line.
        const float half = std::max(2.0f, width * 2), height = std::max(1.0f, width * 1.5f);
        SkPathBuilder wave;
        wave.moveTo(left, y);
        int n = 0;
        for (float x = left; x < right; x += half, ++n) {
            const float end = std::min(right, x + half);
            wave.quadTo((x + end) / 2, n % 2 ? y + height * 2 : y - height * 2, end, y);
        }
        paint.setStyle(SkPaint::kStroke_Style);
        canvas.drawPath(wave.detach(), paint);
        paint.setStyle(SkPaint::kFill_Style);
        break;
    }
    }
}
// The run's glyphs with the text they show and each glyph's cluster in it (UTF-8 byte
// offsets), so that PDF output carries the real text (ActualText for ligatures) and not
// what Skia would guess from the glyphs. Nothing when the run has no text to attach.
sk_sp<SkTextBlob> textBlob(const GlyphRun &run, const std::vector<SkGlyphID> &glyphs,
                           const std::vector<SkPoint> &positions, const SkFont &font) {
    if (run.text.empty() || glyphs.empty())
        return nullptr;
    std::string utf8;
    std::vector<std::uint32_t> offset(run.text.size() + 1, 0);
    for (std::size_t i = 0; i < run.text.size(); ++i) {
        offset[i] = static_cast<std::uint32_t>(utf8.size());
        char32_t c = run.text[i];
        if (c >= 0xd800 && c < 0xdc00 && i + 1 < run.text.size() && run.text[i + 1] >= 0xdc00 &&
            run.text[i + 1] < 0xe000) {
            c = 0x10000 + ((c - 0xd800) << 10) + (run.text[i + 1] - 0xdc00);
            offset[i + 1] = static_cast<std::uint32_t>(utf8.size());
            ++i;
        } else if (c >= 0xd800 && c < 0xe000)
            c = 0xfffd;
        if (c < 0x80)
            utf8 += static_cast<char>(c);
        else if (c < 0x800)
            utf8 += {static_cast<char>(0xc0 | c >> 6), static_cast<char>(0x80 | (c & 0x3f))};
        else if (c < 0x10000)
            utf8 += {static_cast<char>(0xe0 | c >> 12), static_cast<char>(0x80 | (c >> 6 & 0x3f)),
                     static_cast<char>(0x80 | (c & 0x3f))};
        else
            utf8 += {static_cast<char>(0xf0 | c >> 18), static_cast<char>(0x80 | (c >> 12 & 0x3f)),
                     static_cast<char>(0x80 | (c >> 6 & 0x3f)), static_cast<char>(0x80 | (c & 0x3f))};
    }
    offset[run.text.size()] = static_cast<std::uint32_t>(utf8.size());
    SkTextBlobBuilder builder;
    const auto &buffer = builder.allocRunTextPos(font, static_cast<int>(glyphs.size()),
                                                 static_cast<int>(utf8.size()));
    std::copy(glyphs.begin(), glyphs.end(), buffer.glyphs);
    std::copy(positions.begin(), positions.end(), buffer.points());
    std::copy(utf8.begin(), utf8.end(), buffer.utf8text);
    for (std::size_t i = 0; i < run.glyphs.size(); ++i)
        buffer.clusters[i] = offset[textCluster(run, run.glyphs[i])];
    return builder.make();
}
template <class Callback> void paintRuns(const Line &line, Callback callback) {
    for (const auto &run : line.marker().runs)
        callback(run, line.markerX + run.x);
    for (const auto &run : line.shaped.runs)
        callback(run, line.x + run.x);
}
// Whether a picture is taller than its line, which only an exact line height allows.
bool cutOff(const GlyphRun &run, const Line &line) {
    return run.image && run.image->height > line.shaped.ascent + 0.01;
}
std::string pageKey(const Layout &layout, std::size_t page) {
    std::string key;
    keyValue(key, layout.pageStyle(page).width);
    keyValue(key, layout.pageStyle(page).height);
    keyValue(key, layout.pageStyle(page).marginTop);
    keyValue(key, layout.pageStyle(page).marginBottom);
    keyValue(key, layout.pageStyle(page).marginLeft);
    keyValue(key, layout.pageStyle(page).marginRight);
    for (const auto &box : layout.floatingImages) {
        if (box.page != page) continue;
        keyValue(key, box.x); keyValue(key, box.y);
        keyValue(key, box.image.width); keyValue(key, box.image.height);
        keyValue(key, box.image.resourceId);
        keyValue(key, box.image.floating->behindText);
        keyValue(key, box.image.floating->relativeHeight);
        const auto resource = layout.images.find(box.image.resourceId);
        if (resource != layout.images.end())
            keyValue(key, reinterpret_cast<std::uintptr_t>(resource->second.get()));
    }
    for (const auto &[notePage, noteY] : layout.noteSeparators)
        if (notePage == page)
            keyValue(key, noteY);
    for (const auto &cells : {layout.bandCellsOnPage(page), layout.cellsOnPage(page)})
    for (const auto &cell : cells) {
        keyValue(key, cell.x);
        keyValue(key, cell.y);
        keyValue(key, cell.width);
        keyValue(key, cell.height);
        keyValue(key, cell.clipContent);
        keyValue(key, cell.fill);
        for (const auto &border : cell.borders) {
            keyValue(key, border.width);
            keyValue(key, border.color);
            keyValue(key, static_cast<std::uint8_t>(border.style));
        }
    }
    for (const auto *source : {&layout.lines, &layout.notes, &layout.bands})
    for (const auto &line : pageLines(*source, page)) {
        keyValue(key, line.x);
        keyValue(key, line.baseline);
        if (line.changed) {
            keyValue(key, line.shaped.ascent);
            keyValue(key, line.height);
        }
        paintRuns(line, [&](const GlyphRun &run, double x) {
            key += run.fontPath;
            key += '\0';
            keyValue(key, run.faceIndex);
            keyValue(key, run.x);
            keyValue(key, x);
            keyValue(key, run.width);
            keyValue(key, run.style.size);
            keyValue(key, run.baselineOffset);
            keyValue(key, run.style.color);
            keyValue(key, run.style.underline);
            keyValue(key, static_cast<int>(run.style.underlineStyle));
            keyValue(key, run.style.strike);
            keyValue(key, run.style.caps);
            keyValue(key, run.style.smallCaps);
            keyValue(key, run.style.highlight);
            if (run.image) {
                keyValue(key, run.image->resourceId);
                keyValue(key, run.image->width);
                keyValue(key, run.image->height);
                keyValue(key, cutOff(run, line) ? line.shaped.ascent : 0.0);
                const auto found = layout.images.find(run.image->resourceId);
                if (found == layout.images.end() || !found->second)
                    throw std::runtime_error("Missing picture resource");
                keyValue(key, found->second.get());
            }
            // A retained text blob also carries Unicode text and character mappings for PDF.
            keyValue(key, run.text.size());
            key.append(reinterpret_cast<const char *>(run.text.data()),
                       run.text.size() * sizeof(char16_t));
            keyValue(key, run.glyphs.size());
            for (const auto &glyph : run.glyphs) {
                keyValue(key, glyph.id);
                keyValue(key, glyph.x);
                keyValue(key, glyph.y);
                keyValue(key, textCluster(run, glyph));
            }
            for (const auto &rule : run.rules) {
                keyValue(key, rule.x0), keyValue(key, rule.y0);
                keyValue(key, rule.x1), keyValue(key, rule.y1);
                keyValue(key, rule.width);
            }
        });
    }
    return key;
}
} // namespace
struct PageRenderer::Impl {
    struct Page {
        PageDigest key;
        sk_sp<SkPicture> picture; // null until recorded, or after eviction
        std::uint64_t stamp = 0;
        std::size_t bytes = 0;    // the picture's approximate size
        std::uint64_t used = 0;   // when last recorded or drawn, for eviction
    };
    std::vector<Page> pages;
    std::size_t budget = defaultPictureBudget, bytes = 0;
    std::uint64_t uses = 0;
    // A recorded page and its approximate size. SkPicture::approximateBytesUsed leaves out
    // the text blobs it refers to, most of a text page's memory, so those are estimated
    // from their glyphs and text and added.
    struct Recording {
        sk_sp<SkPicture> picture;
        std::size_t bytes = 0;
    };
    Recording record(const Layout &, std::size_t page);
    void keep(Page &page, Recording recording) {
        page.picture = std::move(recording.picture);
        page.bytes = recording.bytes;
        page.used = ++uses;
        bytes += page.bytes;
    }
    // Drops the least recently drawn pictures, except page `except`'s, beyond the budget.
    void trim(std::size_t except) {
        if (bytes <= budget)
            return;
        std::vector<std::pair<std::uint64_t, std::size_t>> byUse; // (used, page)
        for (std::size_t i = 0; i < pages.size(); ++i)
            if (pages[i].picture && i != except)
                byUse.emplace_back(pages[i].used, i);
        std::sort(byUse.begin(), byUse.end());
        for (const auto &[used, i] : byUse) {
            if (bytes <= budget)
                break;
            bytes -= pages[i].bytes;
            pages[i].picture.reset();
            pages[i].bytes = 0;
        }
    }
    sk_sp<SkFontMgr> fonts;
    std::map<std::pair<std::string, int>, sk_sp<SkTypeface>> typefaces;
    struct ImageEntry {
        std::shared_ptr<const ImageResource> resource;
        sk_sp<SkImage> image;
    };
    std::map<std::uint64_t, ImageEntry> images;
    Impl() {
#ifdef _WIN32
        fonts = SkFontMgr_New_DirectWrite();
#else
        fonts = SkFontMgr_New_FontConfig(nullptr, SkFontScanner_Make_FreeType());
#endif
        if (!fonts)
            throw std::runtime_error("Cannot initialize Skia font manager");
    }
    sk_sp<SkTypeface> typeface(const GlyphRun &run) {
        const auto key = std::make_pair(run.fontPath, run.faceIndex);
        auto found = typefaces.find(key);
        if (found != typefaces.end())
            return found->second;
        auto face = fonts->makeFromFile(run.fontPath.c_str(), run.faceIndex);
        if (!face)
            throw std::runtime_error("Skia cannot load font: " + run.fontPath);
        typefaces.emplace(key, face);
        return face;
    }
    sk_sp<SkImage> image(std::uint64_t id, const ImageResources &resources) {
        const auto resource = resources.at(id);
        if (const auto found = images.find(id);
            found != images.end() && found->second.resource == resource)
            return found->second.image;
        validateImageResource(*resource);
        // The codec reads the document's own PNG bytes, kept alive with the image, rather
        // than a copy of them. Decoded pixels live in Skia's resource cache, which is
        // bounded (resourceCacheBytes).
        auto data = SkData::MakeWithProc(
            resource->png.data(), resource->png.size(),
            [](const void *, void *context) {
                delete static_cast<std::shared_ptr<const ImageResource> *>(context);
            },
            new std::shared_ptr<const ImageResource>(resource));
        auto codec = SkPngDecoder::Decode(std::move(data), nullptr);
        if (!codec || codec->dimensions().width() != static_cast<int>(resource->pixelWidth) ||
            codec->dimensions().height() != static_cast<int>(resource->pixelHeight))
            throw std::runtime_error("Could not decode the picture");
        SkBitmap validation;
        const auto info =
            codec->getInfo().makeColorType(kN32_SkColorType).makeAlphaType(kPremul_SkAlphaType);
        if (!validation.tryAllocPixels(info) ||
            codec->getPixels(validation.info(), validation.getPixels(), validation.rowBytes()) !=
                SkCodec::kSuccess)
            throw std::runtime_error("Picture pixel data is corrupt or exceeds memory limits");
        auto image = SkCodecs::DeferredImage(std::move(codec));
        if (!image)
            throw std::runtime_error("Could not retain picture pixels");
        images.insert_or_assign(id, ImageEntry{resource, image});
        return image;
    }
};
PageRenderer::PageRenderer(std::size_t pictureBudget) : impl_(std::make_unique<Impl>()) {
    impl_->budget = pictureBudget;
}
PageRenderer::~PageRenderer() = default;
PageRenderer::Impl::Recording PageRenderer::Impl::record(const Layout &layout,
                                                         std::size_t page) {
    std::size_t textBytes = 0;
    SkPictureRecorder recorder;
    auto *canvas = recorder.beginRecording(static_cast<float>(layout.pageStyle(page).width),
                                           static_cast<float>(layout.pageStyle(page).height));
    canvas->clear(SK_ColorWHITE);
    auto paintFloating = [&](bool behind) {
        std::vector<const FloatingBox *> boxes;
        for (const auto &box : layout.floatingImages)
            if (box.page == page && box.image.floating->behindText == behind) boxes.push_back(&box);
        std::stable_sort(boxes.begin(), boxes.end(), [](const auto *a, const auto *b) {
            return a->image.floating->relativeHeight < b->image.floating->relativeHeight;
        });
        for (const auto *box : boxes) {
            auto bitmap = image(box->image.resourceId, layout.images);
            canvas->drawImageRect(bitmap.get(), SkRect::MakeXYWH(box->x, box->y, box->image.width, box->image.height),
                SkSamplingOptions(SkFilterMode::kLinear), nullptr);
        }
    };
    const auto bandCells = layout.bandCellsOnPage(page);
    // A placed picture of a header or footer: a band line of its own.
    const auto placed = [](const Line &line) {
        return !line.shaped.runs.empty() && line.shaped.runs.front().image &&
               line.shaped.runs.front().image->floating;
    };
    const auto paintLines = [&](const auto &source, auto &&shows) {
    const bool band = &source == &layout.bands;
    for (const auto &line : pageLines(source, page)) {
        if (!shows(line))
            continue;
        const auto *box = line.box == noBox ? nullptr
                          : band            ? &*(bandCells.begin() + static_cast<std::ptrdiff_t>(line.box))
                                            : &layout.cells[line.box];
        const bool clip = box && box->clipContent;
        SkAutoCanvasRestore restore(canvas, clip);
        if (clip) {
            const auto &cell = *box;
            canvas->clipRect(SkRect::MakeXYWH(cell.x, cell.y, cell.width, cell.height));
        }
        paintRuns(line, [&](const GlyphRun &run, double x) {
            if (run.style.highlight) {
                SkPaint background;
                background.setColor(run.style.highlight);
                canvas->drawRect(SkRect::MakeXYWH(x, line.baseline - line.shaped.ascent,
                                                  run.width,
                                                  line.shaped.ascent + line.shaped.descent),
                                 background);
            }
        });
        paintRuns(line, [&](const GlyphRun &run, double x) {
            if (run.image) {
                auto bitmap = image(run.image->resourceId, layout.images);
                const auto place = SkRect::MakeXYWH(x, line.baseline - run.image->height,
                                                    run.image->width, run.image->height);
                // Taller than an exact line height: cut off at the top of the line, as in Word.
                SkAutoCanvasRestore restore(canvas, true);
                if (cutOff(run, line))
                    canvas->clipRect(SkRect::MakeLTRB(place.left(), line.baseline - line.shaped.ascent,
                                                      place.right(), place.bottom()));
                canvas->drawImageRect(bitmap.get(), place, SkSamplingOptions(SkFilterMode::kLinear),
                                      nullptr);
                return;
            }
            if (!run.rules.empty()) {
                SkPaint stroke;
                stroke.setAntiAlias(true);
                stroke.setColor(run.style.color);
                stroke.setStyle(SkPaint::kStroke_Style);
                stroke.setStrokeCap(SkPaint::kSquare_Cap);
                for (const auto &rule : run.rules) {
                    stroke.setStrokeWidth(static_cast<float>(rule.width));
                    canvas->drawLine(static_cast<float>(x + rule.x0), static_cast<float>(line.baseline + rule.y0),
                                     static_cast<float>(x + rule.x1), static_cast<float>(line.baseline + rule.y1),
                                     stroke);
                }
            }
            if (run.glyphs.empty())
                return;
            SkFont font(typeface(run), static_cast<float>(run.style.size));
            font.setEdging(SkFont::Edging::kAntiAlias);
            font.setSubpixel(true);
            SkPaint paint;
            paint.setAntiAlias(true);
            paint.setColor(run.style.color);
            std::vector<SkGlyphID> glyphs;
            std::vector<SkPoint> positions;
            glyphs.reserve(run.glyphs.size());
            positions.reserve(run.glyphs.size());
            for (const auto &glyph : run.glyphs) {
                glyphs.push_back(glyph.id);
                positions.push_back(
                    SkPoint::Make(static_cast<float>(glyph.x), static_cast<float>(glyph.y)));
            }
            const SkPoint origin =
                SkPoint::Make(static_cast<float>(x), static_cast<float>(line.baseline));
            // Glyph ids, positions and clusters, the UTF-8 text and the blob's own records.
            textBytes += glyphs.size() * (sizeof(SkGlyphID) + sizeof(SkPoint) + sizeof(std::uint32_t)) +
                         run.text.size() * 3 + 128;
            if (auto blob = textBlob(run, glyphs, positions, font))
                canvas->drawTextBlob(blob, origin.x(), origin.y(), paint);
            else
                canvas->drawGlyphs({glyphs.data(), glyphs.size()},
                                   {positions.data(), positions.size()}, origin, font, paint);
            if (run.style.underline)
                drawUnderline(*canvas, paint, run.style, static_cast<float>(x),
                              static_cast<float>(x + run.width),
                              static_cast<float>(line.baseline + run.baselineOffset + 2));
            if (run.style.strike) {
                paint.setStrokeWidth(std::max(0.6f, static_cast<float>(run.style.size / 16)));
                const auto y = static_cast<float>(line.baseline + run.baselineOffset - run.style.size * 0.32);
                canvas->drawLine(x, y, x + run.width, y, paint);
            }
        });
    }
    };
    const auto paintCells = [&](const auto &cells) {
    // Cell fills first, then every border over them.
    for (const auto &cell : cells)
        if (cell.fill) {
            SkPaint fill;
            fill.setColor(cell.fill);
            canvas->drawRect(SkRect::MakeXYWH(cell.x, cell.y, cell.width, cell.height), fill);
        }
    // Each side on its own; a shared side is drawn alike by both cells. Lines reach past
    // the corners by half their width so that sides meet like a rectangle's.
    for (const auto &cell : cells)
        if (cell.page == page)
            for (int side = 0; side < 6; ++side) {
                const auto &line = cell.borders[side];
                if (line.width <= 0)
                    continue;
                const auto width = static_cast<float>(line.width);
                SkPaint border;
                border.setAntiAlias(true);
                border.setColor(line.color);
                border.setStyle(SkPaint::kStroke_Style);
                border.setStrokeWidth(width);
                // Diagonals end at the corners; sides reach past them to meet.
                border.setStrokeCap(side < 4 ? SkPaint::kSquare_Cap : SkPaint::kButt_Cap);
                // Dashes and dots as Word draws them: dashes three widths long (at
                // least 3 points), dots one width apart. Their ends are cut square.
                if (line.style == BorderStyle::Dashed ||
                    line.style == BorderStyle::Dotted) {
                    const bool dashed = line.style == BorderStyle::Dashed;
                    const float intervals[] = {
                        dashed ? std::max(3.0f, 3 * width) : width,
                        dashed ? std::max(2.0f, 2 * width) : width};
                    border.setStrokeCap(SkPaint::kButt_Cap);
                    border.setPathEffect(SkDashPathEffect::Make(intervals, 0));
                }
                // A double line: two lines a third of the width each, a third apart.
                const bool twin = line.style == BorderStyle::Double;
                if (twin)
                    border.setStrokeWidth(width / 3);
                for (const float offset :
                     {twin ? -width / 3 : 0.0f, twin ? width / 3 : 0.0f}) {
                    const auto left = static_cast<float>(cell.x),
                               top = static_cast<float>(cell.y),
                               right = static_cast<float>(cell.x + cell.width),
                               bottom = static_cast<float>(cell.y + cell.height);
                    switch (side) {
                    case 0: canvas->drawLine(left, top + offset, right, top + offset, border); break;
                    case 1: canvas->drawLine(right + offset, top, right + offset, bottom, border); break;
                    case 2: canvas->drawLine(left, bottom + offset, right, bottom + offset, border); break;
                    case 4: canvas->drawLine(left, top + offset, right, bottom + offset, border); break;
                    case 5: canvas->drawLine(left, bottom + offset, right, top + offset, border); break;
                    default: canvas->drawLine(left + offset, top, left + offset, bottom, border); break;
                    }
                    if (!twin)
                        break;
                }
            }
    };
    // Headers and footers are behind everything else on the page, as in Word: their placed
    // pictures, then their tables and text.
    paintLines(layout.bands, placed);
    paintCells(bandCells);
    paintLines(layout.bands, [&](const Line &line) { return !placed(line); });
    paintFloating(true);
    paintCells(layout.cellsOnPage(page));
    for (const auto &[notePage, noteY] : layout.noteSeparators)
        if (notePage == page) {
            SkPaint rule;
            rule.setAntiAlias(true);
            rule.setColor(0xff8a8f99);
            rule.setStrokeWidth(0.6f);
            const auto left = static_cast<float>(layout.pageStyle(page).marginLeft);
            canvas->drawLine(left, static_cast<float>(noteY), left + 120,
                             static_cast<float>(noteY), rule);
        }
    // Lines with tracked changes have a bar halfway across the left margin, as in Word.
    for (const auto &line : pageLines(layout.lines, page))
        if (line.changed) {
            SkPaint bar;
            bar.setColor(0xff8a8f99);
            const auto left =
                static_cast<float>(layout.pageStyle(page).marginLeft / 2);
            const auto top = static_cast<float>(line.baseline - line.shaped.ascent);
            canvas->drawRect(SkRect::MakeXYWH(left, top, 0.75f, static_cast<float>(line.height)),
                             bar);
        }
    const auto every = [](const Line &) { return true; };
    paintLines(layout.lines, every);
    paintLines(layout.notes, every);
    paintFloating(false);
    auto picture = recorder.finishRecordingAsPicture();
    const auto bytes = picture->approximateBytesUsed() + textBytes;
    return {std::move(picture), bytes};
}
std::size_t PageRenderer::synchronize(const Layout &layout, bool record) {
    std::erase_if(impl_->images, [&](const auto &entry) {
        const auto found = layout.images.find(entry.first);
        return found == layout.images.end() || found->second != entry.second.resource;
    });
    std::size_t rebuilt = 0;
    auto &pages = impl_->pages;
    // Leading pages with unchanged stamps stay where they are (a long document paginated
    // in slices only adds pages after them).
    std::size_t same = 0;
    while (same < layout.pageCount && same < pages.size()) {
        const auto stamp = same < layout.pageStamps.size() ? layout.pageStamps[same] : 0;
        if (!stamp || pages[same].stamp != stamp)
            break;
        ++same;
    }
    impl_->bytes = 0;
    for (std::size_t page = 0; page < same; ++page)
        impl_->bytes += pages[page].bytes;
    // The others whose layout stamp is unchanged are reused without comparing their
    // content, even where an edit moved them to another index; the rest compare content
    // keys. previous[i] was page same + i.
    std::vector<Impl::Page> previous(std::make_move_iterator(pages.begin() + static_cast<std::ptrdiff_t>(same)),
                                     std::make_move_iterator(pages.end()));
    // Pages whose picture was dropped (or not yet recorded) keep their stamp, and are
    // recorded when drawn.
    std::unordered_map<std::uint64_t, std::size_t> stamped;
    for (std::size_t i = 0; i < previous.size(); ++i)
        if (previous[i].stamp)
            stamped.emplace(previous[i].stamp, i);
    std::vector<char> taken(previous.size());
    pages.resize(same);
    pages.resize(layout.pageCount);
    for (std::size_t page = same; page < layout.pageCount; ++page) {
        const auto stamp = page < layout.pageStamps.size() ? layout.pageStamps[page] : 0;
        auto &cached = pages[page];
        if (const auto found = stamped.find(stamp);
            stamp && found != stamped.end() && !taken[found->second]) {
            cached = std::move(previous[found->second]);
            taken[found->second] = true;
            stamped.erase(found);
            impl_->bytes += cached.bytes;
            continue;
        }
        // A content key is only worth making to reuse a picture now or to record one. A page
        // with released lines has no content to key or record until it is restored.
        const auto old = page - same;
        const bool restored = !layout.released(page, page);
        const bool reusable = restored && old < previous.size() && !taken[old] &&
                              previous[old].picture && previous[old].key.set;
        const bool recording = restored && record && impl_->bytes < impl_->budget;
        const auto key = reusable || recording ? digest(pageKey(layout, page)) : PageDigest{};
        if (reusable && previous[old].key == key) {
            cached = std::move(previous[old]);
            taken[old] = true;
            cached.stamp = stamp;
            impl_->bytes += cached.bytes;
            continue;
        }
        cached = {key, nullptr, stamp};
        // Pages beyond the picture budget are recorded when first drawn.
        if (recording) {
            impl_->keep(cached, impl_->record(layout, page));
            ++rebuilt;
        }
    }
    impl_->trim(layout.pageCount);
    return rebuilt;
}
void PageRenderer::drawPage(SkCanvas &canvas, std::size_t page) const {
    if (page >= impl_->pages.size())
        throw std::out_of_range("Page outside retained scene");
    auto &cached = impl_->pages[page];
    if (!cached.picture)
        throw std::logic_error("Page beyond the picture budget: draw it with its layout");
    cached.used = ++impl_->uses;
    canvas.drawPicture(cached.picture);
}
void PageRenderer::drawPage(SkCanvas &canvas, const Layout &layout, std::size_t page) const {
    if (page >= impl_->pages.size() || page >= layout.pageCount)
        throw std::out_of_range("Page outside retained scene");
    auto &cached = impl_->pages[page];
    if (!cached.picture) {
        if (layout.released(page, page))
            throw std::logic_error("Page with released lines: restore it before drawing");
        // Its content key lets a later synchronize reuse the picture after a recomposition
        // that leaves the page as it was.
        if (!cached.key.set)
            cached.key = digest(pageKey(layout, page));
        impl_->keep(cached, impl_->record(layout, page));
        impl_->trim(page);
    }
    cached.used = ++impl_->uses;
    canvas.drawPicture(cached.picture);
}
std::size_t PageRenderer::pictureBytes() const {
    return impl_->bytes;
}
void PageRenderer::drawSelection(SkCanvas &canvas, const Layout &layout, Selection selection,
                                 std::size_t page, std::uint32_t color) const {
    const auto start = std::min(selection.anchor, selection.focus),
               end = std::max(selection.anchor, selection.focus);
    if (start == end)
        return;
    SkPaint paint;
    paint.setColor(color);
    for (const auto &line : layout.linesOnPages(page, page))
        if (line.paragraph >= start.paragraph &&
            line.paragraph <= end.paragraph) {
            const bool clip = line.box != noBox && layout.cells[line.box].clipContent;
            SkAutoCanvasRestore restore(&canvas, clip);
            if (clip) {
                const auto &cell = layout.cells[line.box];
                canvas.clipRect(SkRect::MakeXYWH(cell.x, cell.y, cell.width, cell.height));
            }
            const auto a = line.paragraph == start.paragraph ? start.offset : line.start;
            const auto b = line.paragraph == end.paragraph ? end.offset : line.end;
            for (std::size_t i = 1; i < line.caretStops.size(); ++i) {
                auto [left, x1] = line.caretStops[i - 1];
                auto [right, x2] = line.caretStops[i];
                if (left >= a && right <= b && right > left)
                    canvas.drawRect(
                        SkRect::MakeXYWH(static_cast<float>(line.x + std::min(x1, x2)),
                                         static_cast<float>(line.baseline - line.shaped.ascent),
                                         static_cast<float>(std::abs(x2 - x1)),
                                         static_cast<float>(line.height)),
                        paint);
            }
        }
}
} // namespace wf
