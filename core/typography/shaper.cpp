#include "core/typography/shaper.hpp"
#include "core/typography/math_layout.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <ft2build.h>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <tuple>
#include FT_FREETYPE_H
#include FT_TRUETYPE_TABLES_H
#include FT_SFNT_NAMES_H
#include FT_TRUETYPE_IDS_H
#include <hb-ft.h>
#include <unicode/ubidi.h>
#include <unicode/uchar.h>
#include <unicode/uscript.h>
#include <unicode/utf16.h>
namespace wf {
namespace {
std::string lower(std::string value) {
    for (auto &ch : value)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return value;
}
// The face's Windows family name (name ID 1: "Arial Narrow", "Aptos Display"), the name
// Word and GDI select fonts by, lower-cased ASCII; empty when the face has none. FreeType's
// family_name is the typographic family (ID 16, "Arial", "Aptos") where one exists, which
// several widths and optical sizes share.
std::string windowsFamily(FT_Face face) {
    std::string best;
    int rank = 3;
    for (FT_UInt i = 0, count = FT_Get_Sfnt_Name_Count(face); i < count; ++i) {
        FT_SfntName name;
        if (FT_Get_Sfnt_Name(face, i, &name) || name.name_id != TT_NAME_ID_FONT_FAMILY ||
            name.platform_id != TT_PLATFORM_MICROSOFT || name.encoding_id != TT_MS_ID_UNICODE_CS)
            continue;
        const int r = name.language_id == TT_MS_LANGID_ENGLISH_UNITED_STATES ? 0 : (name.language_id & 0x3ff) == 0x09 ? 1 : 2;
        if (r >= rank)
            continue;
        std::string text;
        for (FT_UInt k = 0; k + 1 < name.string_len; k += 2) {
            const unsigned code = (unsigned(name.string[k]) << 8) | name.string[k + 1];
            text += code < 0x80 ? static_cast<char>(code) : '?';
        }
        best = lower(text);
        rank = r;
    }
    return best;
}
// A scalable face's ascent and descent at `size` points as Microsoft Word lays out lines:
// the OS/2 typographic ascender and descender plus line gap when the font asks for them
// (USE_TYPO_METRICS, as Aptos does), otherwise the Windows ascent and descent (GDI's
// tmAscent/tmDescent, as for Calibri and Arial) and external leading, unrounded. FreeType's size metrics are
// rounded to whole pixels, at 72 dpi whole points: Aptos at 12 pt became 12 + 4 points
// against Word's 11.27 + 3.38. Nothing for bitmap faces or fonts without an OS/2 table.
std::optional<std::pair<double, double>> wordMetrics(FT_Face face, double size) {
    if (!FT_IS_SCALABLE(face) || !face->units_per_EM)
        return std::nullopt;
    const auto *os2 = static_cast<const TT_OS2 *>(FT_Get_Sfnt_Table(face, FT_SFNT_OS2));
    if (!os2 || os2->version == 0xffff)
        return std::nullopt;
    const double scale = size / face->units_per_EM;
    if (os2->fsSelection & (1u << 7))
        return std::pair{os2->sTypoAscender * scale,
                         (-os2->sTypoDescender + std::max<int>(0, os2->sTypoLineGap)) * scale};
    const int win = os2->usWinAscent + os2->usWinDescent;
    if (win == 0)
        return std::nullopt;
    // GDI's external leading, which Word adds to single spacing: the hhea line gap less the
    // room the Windows metrics already give beyond hhea's ascender and descender. Arial and
    // Times New Roman at 12 pt are 13.8 pt lines; Calibri at 11 pt 13.43 pt. Word puts
    // it above the text: its first Arial 12 pt baseline is 11.3 pt down, not 10.86.
    int leading = 0;
    if (const auto *hhea = static_cast<const TT_HoriHeader *>(FT_Get_Sfnt_Table(face, FT_SFNT_HHEA)))
        leading = std::max(0, hhea->Line_Gap - (win - (hhea->Ascender - hhea->Descender)));
    return std::pair{(os2->usWinAscent + leading) * scale, os2->usWinDescent * scale};
}
using Bidi = std::unique_ptr<UBiDi, decltype(&ubidi_close)>;
using Buffer = std::unique_ptr<hb_buffer_t, decltype(&hb_buffer_destroy)>;
using HbFont = std::unique_ptr<hb_font_t, decltype(&hb_font_destroy)>;
// The paragraph text as shown: runs in all caps or small caps have each letter in its
// capital form. Only same-length mappings are applied, so every index still names the
// same character (a letter such as German sharp s, whose capital is two letters, stays).
std::u16string capitalised(const Paragraph &paragraph, std::u16string text) {
    std::size_t runStart = 0;
    for (const auto &run : paragraph.runs) {
        const auto size = run.text().size();
        if (!run.atom() && (run.style.caps || run.style.smallCaps))
            for (auto i = static_cast<int32_t>(runStart);
                 i < static_cast<int32_t>(runStart + size);) {
                const auto at = i;
                UChar32 cp;
                U16_NEXT(text.data(), i, static_cast<int32_t>(runStart + size), cp);
                const auto upper = u_toupper(cp);
                if (upper != cp && U16_LENGTH(upper) == i - at) {
                    int32_t out = at;
                    UBool error = false;
                    U16_APPEND(text.data(), out, i, upper, error);
                }
            }
        runStart += size;
    }
    return text;
}
// Whether the character at `pos` is drawn as a reduced capital (small caps on, all caps
// off, and the character has a capital form of its own).
bool reducedCapital(const CharacterStyle &style, const std::u16string &text, std::size_t pos) {
    if (!style.smallCaps || style.caps)
        return false;
    int32_t at = static_cast<int32_t>(pos);
    UChar32 cp;
    U16_NEXT(text.data(), at, static_cast<int32_t>(text.size()), cp);
    return u_toupper(cp) != cp;
}
} // namespace
// Fallback order when a requested family is not installed (e.g. Calibri in a DOCX).
constexpr const char *preferredFallbacks[] = {"arial", "liberation sans", "dejavu sans",
                                              "noto sans", "times new roman"};
struct Shaper::Impl {
    // Faces are catalogued at startup but opened only when text needs them, so that
    // hundreds of installed fonts cost little memory and few open files.
    struct Face {
        FT_Face face = nullptr;
        std::string path, family, name;
        int index = 0;
        bool bold = false, italic = false, broken = false;
        // OpenType width class (5 normal; 3 condensed, as Arial Narrow) and weight (400
        // regular, 700 bold), so that a family's normal-width regular or bold face is
        // preferred to its narrow, black or light members.
        int width = 5, weight = 400;
        std::string windowsFamily; // name ID 1, lower-cased; empty if none
    };
    FT_Library library = nullptr;
    std::vector<Face> faces;
    using FontChoice = std::tuple<std::string, bool, bool, std::u16string>;
    std::map<FontChoice, std::size_t> choices;
    // Stable map iterators keep insertion order without storing the keys twice.
    std::deque<decltype(choices)::iterator> choiceOrder;
    const std::size_t choiceLimit;
    explicit Impl(std::size_t limit) : choiceLimit(limit) {}
    ~Impl() {
        for (auto &f : faces)
            if (f.face)
                FT_Done_Face(f.face);
        if (library)
            FT_Done_FreeType(library);
    }
    bool open(Face &f) {
        if (!f.face && !f.broken && FT_New_Face(library, f.path.c_str(), f.index, &f.face)) {
            f.face = nullptr;
            f.broken = true;
        }
        return f.face;
    }
    Face &select(const std::u16string &text, std::size_t begin, std::size_t end,
                 const CharacterStyle &style) {
        auto family = lower(style.family);
        std::optional<FontChoice> key;
        if (choiceLimit && family.size() <= 256 && end - begin <= 64) {
            key.emplace(family, style.bold, style.italic, text.substr(begin, end - begin));
            if (auto found = choices.find(*key); found != choices.end())
                return faces[found->second];
        }
        // Rank by family and style without opening anything, then check glyph coverage
        // in that order; the first face that covers the text cannot be beaten.
        std::vector<std::pair<int, std::size_t>> ranked;
        ranked.reserve(faces.size());
        for (std::size_t i = 0; i < faces.size(); ++i) {
            const auto &candidate = faces[i];
            int score = 100;
            // Word's family name (ID 1) first; a typographic family only after it, so "Aptos"
            // is Aptos rather than Aptos Display.
            if (candidate.windowsFamily == family)
                score = 0;
            else if (candidate.family == family)
                score = candidate.windowsFamily.empty() ? 0 : 2;
            else
                for (int p = 0; p < int(std::size(preferredFallbacks)); ++p)
                    if (candidate.family == preferredFallbacks[p])
                        score = 50 + p;
            if (candidate.bold != style.bold)
                score += 10;
            if (candidate.italic != style.italic)
                score += 10;
            // Typographic families group widths and weights ("Arial" holds Arial Narrow and
            // Arial Black); nothing in a document asks for those by family alone.
            score += 3 * std::abs(candidate.width - 5);
            score += std::min(6, std::abs(candidate.weight - (style.bold ? 700 : 400)) / 100);
            ranked.emplace_back(score, i);
        }
        std::stable_sort(ranked.begin(), ranked.end(),
                         [](const auto &l, const auto &r) { return l.first < r.first; });
        std::size_t best = faces.size();
        int bestScore = std::numeric_limits<int>::max();
        for (const auto &[base, i] : ranked) {
            if (base >= bestScore)
                break;
            if (!open(faces[i]))
                continue;
            int score = base;
            for (int32_t pos = static_cast<int32_t>(begin); pos < static_cast<int32_t>(end);) {
                UChar32 cp;
                U16_NEXT(text.data(), pos, static_cast<int32_t>(end), cp);
                // A tab is a gap in the text's own font, which need not have a glyph for it.
                if (cp != u'\t' && cp != 0x200d && !(cp >= 0xfe00 && cp <= 0xfe0f) &&
                    !FT_Get_Char_Index(faces[i].face, cp))
                    score += 10000;
            }
            if (score < bestScore) {
                bestScore = score;
                best = i;
            }
            if (score == base)
                break;
        }
        if (best == faces.size())
            throw std::runtime_error("No usable fonts found");
        if (key) {
            if (choices.size() == choiceLimit) {
                choices.erase(choiceOrder.front());
                choiceOrder.pop_front();
            }
            const auto inserted = choices.emplace(std::move(*key), best).first;
            try {
                choiceOrder.push_back(inserted);
            } catch (...) {
                choices.erase(inserted);
                throw;
            }
        }
        return faces[best];
    }
};
Shaper::Shaper(const std::vector<std::string> &paths, std::size_t fontChoiceLimit)
    : impl_(std::make_unique<Impl>(fontChoiceLimit)) {
    if (FT_Init_FreeType(&impl_->library))
        throw std::runtime_error("Cannot initialize FreeType");
    for (const auto &path : paths) {
        FT_Long count = 1;
        for (FT_Long index = 0; index < count; ++index) {
            FT_Face face = nullptr;
            if (FT_New_Face(impl_->library, path.c_str(), index, &face))
                continue;
            count = face->num_faces;
            if (face->family_name) {
                Impl::Face entry{nullptr, path, lower(face->family_name), face->family_name,
                                 int(index), bool(face->style_flags & FT_STYLE_FLAG_BOLD),
                                 bool(face->style_flags & FT_STYLE_FLAG_ITALIC)};
                entry.windowsFamily = windowsFamily(face);
                if (const auto *os2 = static_cast<const TT_OS2 *>(FT_Get_Sfnt_Table(face, FT_SFNT_OS2));
                    os2 && os2->version != 0xffff) {
                    if (os2->usWidthClass >= 1 && os2->usWidthClass <= 9)
                        entry.width = os2->usWidthClass;
                    if (os2->usWeightClass >= 100 && os2->usWeightClass <= 1000)
                        entry.weight = os2->usWeightClass;
                }
                impl_->faces.push_back(std::move(entry));
            }
            FT_Done_Face(face);
        }
    }
    if (impl_->faces.empty())
        throw std::runtime_error("No usable fonts found");
}
Shaper::~Shaper() = default;
std::size_t Shaper::cachedFontChoices() const {
    return impl_->choices.size();
}
std::vector<std::string> Shaper::families() const {
    std::vector<std::string> names;
    for (const auto &face : impl_->faces)
        names.push_back(face.name);
    std::sort(names.begin(), names.end());
    names.erase(std::unique(names.begin(), names.end()), names.end());
    return names;
}
// i, ii, iii, iv... (Word's default endnote numbering).
std::string romanNumeral(std::size_t number) {
    static const std::pair<std::size_t, const char *> parts[] = {
        {1000, "m"}, {900, "cm"}, {500, "d"}, {400, "cd"}, {100, "c"}, {90, "xc"}, {50, "l"},
        {40, "xl"},  {10, "x"},   {9, "ix"},  {5, "v"},    {4, "iv"},  {1, "i"}};
    std::string text;
    for (const auto &[value, letters] : parts)
        while (number >= value) {
            text += letters;
            number -= value;
        }
    return text;
}
ShapedLine Shaper::shape(const Paragraph &paragraph, std::size_t start, std::size_t end,
                         std::size_t firstNote, std::size_t firstEndnote, double lineOrigin) {
    ++shapeCount_;
    const auto text = paragraph.text();
    // Only paragraphs with capitals pay for a shown copy of the text.
    std::u16string capitals;
    const bool capitalRuns = std::any_of(paragraph.runs.begin(), paragraph.runs.end(),
                                         [](const Run &run) {
                                             return run.style.caps || run.style.smallCaps;
                                         });
    if (capitalRuns)
        capitals = capitalised(paragraph, text);
    const auto &shownText = capitalRuns ? capitals : text;
    if (start > end || end > text.size())
        throw std::out_of_range("Shaping range outside paragraph");
    ShapedLine result;
    if (start == end) {
        // An empty line is as tall as its font's line, like Word's empty paragraph (its mark's
        // font): the metrics of a space in the style of the run at `start`.
        CharacterStyle style;
        std::size_t offset = 0;
        for (const auto &run : paragraph.runs) {
            if (run.image())
                continue;
            style = run.style;
            if (offset + run.text().size() >= start)
                break;
            offset += run.text().size();
        }
        Paragraph space(paragraph.id);
        static_cast<ParagraphFormat &>(space) = paragraph;
        space.runs = {Run(u" ", style)};
        const auto measured = shape(space, 0, 1);
        result.ascent = measured.ascent;
        result.descent = measured.descent;
        return result;
    }
    const auto boundaries = paragraph.boundaries();
    UErrorCode error = U_ZERO_ERROR;
    Bidi paragraphBidi(ubidi_open(), ubidi_close), lineBidi(ubidi_open(), ubidi_close);
    ubidi_setPara(paragraphBidi.get(), reinterpret_cast<const UChar *>(text.data()),
                  static_cast<int32_t>(text.size()), UBIDI_DEFAULT_LTR, nullptr, &error);
    ubidi_setLine(paragraphBidi.get(), static_cast<int32_t>(start), static_cast<int32_t>(end),
                  lineBidi.get(), &error);
    const auto count = ubidi_countRuns(lineBidi.get(), &error);
    if (U_FAILURE(error))
        throw std::runtime_error(u_errorName(error));
    struct Span {
        std::size_t begin, end;
        CharacterStyle style;
        Impl::Face *face;
        UScriptCode script;
        bool tab;
        const InlineImage *image;
        const NoteReference *note = nullptr;
        std::size_t number = 0;
        bool reduced = false; // a small capital, drawn smaller
        const Equation *equation = nullptr;
    };
    for (int32_t visual = 0; visual < count; ++visual) {
        int32_t logical = 0, length = 0;
        const bool rtl = ubidi_getVisualRun(lineBidi.get(), visual, &logical, &length) == UBIDI_RTL;
        const auto a = start + logical, b = a + length;
        std::vector<Span> spans;
        std::size_t runStart = 0, notesBefore = 0, endnotesBefore = 0;
        UScriptCode previousScript = USCRIPT_LATIN;
        for (const auto &run : paragraph.runs) {
            const auto begin = std::max(a, runStart),
                       finish = std::min(b, runStart + run.text().size());
            const auto shown = shownStyle(run); // tracked changes marked
            if (run.atom()) {
                const bool endnote = run.note() && run.note()->endnote;
                if (begin < finish)
                    spans.push_back(
                        {begin, finish, shown, nullptr, previousScript, false, run.image(),
                         run.note(),
                         endnote ? firstEndnote + endnotesBefore : firstNote + notesBefore, false,
                         run.equation()});
                if (run.note())
                    ++(endnote ? endnotesBefore : notesBefore);
                runStart += 1;
                continue;
            }
            for (auto pos = begin; pos < finish;) {
                const auto next =
                    std::min(*std::upper_bound(boundaries.begin(), boundaries.end(), pos), finish);
                auto &face = impl_->select(shownText, pos, next, shown);
                const bool reduced = reducedCapital(shown, text, pos);
                int32_t cursor = static_cast<int32_t>(pos);
                UChar32 cp;
                U16_NEXT(text.data(), cursor, static_cast<int32_t>(next), cp);
                auto script = uscript_getScript(cp, &error);
                if (script == USCRIPT_COMMON || script == USCRIPT_INHERITED)
                    script = previousScript;
                else
                    previousScript = script;
                const bool tab = text[pos] == u'\t';
                if (!tab && !spans.empty() && !spans.back().tab && spans.back().end == pos &&
                    spans.back().face == &face && spans.back().style == shown &&
                    spans.back().script == script && spans.back().reduced == reduced)
                    spans.back().end = next;
                else
                    spans.push_back({pos, next, shown, &face, script, tab, nullptr, nullptr, 0,
                                     reduced});
                pos = next;
            }
            runStart += run.text().size();
        }
        if (rtl)
            std::reverse(spans.begin(), spans.end());
        for (auto span : spans) {
            if (span.equation) {
                // Every piece starts at the equation's origin; only the last carries its
                // width, so the runs after it follow the whole equation.
                auto box = layoutEquation(*this, *span.equation, span.style);
                if (box.runs.empty()) {
                    GlyphRun blank;
                    blank.style = span.style;
                    box.runs.push_back(std::move(blank));
                }
                box.runs.back().rules = std::move(box.rules);
                for (auto &run : box.runs) {
                    run.start = span.begin;
                    run.end = span.end;
                    run.rtl = false;
                    run.x = result.width;
                    run.width = 0;
                    run.ascent = box.ascent;
                    run.descent = box.descent;
                    for (auto &glyph : run.glyphs)
                        glyph.cluster = static_cast<std::uint32_t>(span.begin);
                }
                box.runs.back().width = box.width;
                result.width += box.width;
                result.ascent = std::max(result.ascent, box.ascent);
                result.descent = std::max(result.descent, box.descent);
                for (auto &run : box.runs)
                    result.runs.push_back(std::move(run));
                continue;
            }
            if (span.note) {
                // A superscript number, shaped as its own small label.
                auto style = span.style;
                style.baseline = TextBaseline::Normal;
                style.size = std::max(1.0, span.style.size * 0.62);
                style.underline = style.strike = false;
                Paragraph label;
                const auto digits = span.note->endnote ? utf16(romanNumeral(span.number))
                                                       : utf16(std::to_string(span.number));
                label.runs = {{digits, style}};
                const auto mark = shape(label, 0, digits.size());
                const double raise = span.style.size * 0.38;
                for (auto run : mark.runs) {
                    run.start = span.begin;
                    run.end = span.end;
                    run.rtl = rtl;
                    run.x = result.width;
                    for (auto &glyph : run.glyphs) {
                        glyph.cluster = static_cast<std::uint32_t>(span.begin);
                        glyph.y -= raise;
                    }
                    run.ascent = mark.ascent + raise;
                    result.width += run.width;
                    result.runs.push_back(std::move(run));
                }
                result.ascent = std::max(result.ascent, mark.ascent + raise);
                result.descent = std::max(result.descent, mark.descent);
                continue;
            }
            if (span.image) {
                // Keep the logical atom/caret range; floating geometry is placed by layout.
                if (span.image->floating) {
                    Paragraph probe;
                    probe.runs = {{u" ", span.style}};
                    const auto metrics = shape(probe, 0, 1);
                    result.ascent = std::max(result.ascent, metrics.ascent);
                    result.descent = std::max(result.descent, metrics.descent);
                    continue;
                }
                GlyphRun shaped;
                shaped.image = *span.image;
                shaped.style = span.style;
                shaped.start = span.begin;
                shaped.end = span.end;
                shaped.rtl = rtl;
                shaped.x = result.width;
                shaped.width = span.image->width;
                shaped.ascent = span.image->height;
                result.width += shaped.width;
                result.ascent = std::max(result.ascent, shaped.ascent);
                result.runs.push_back(std::move(shaped));
                continue;
            }
            // Keep the model's nominal size intact; only the measured/drawn run shrinks.
            const double offset = span.style.baseline == TextBaseline::Superscript ? -span.style.size * 0.38 :
                                  span.style.baseline == TextBaseline::Subscript ? span.style.size * 0.2 : 0;
            if (span.style.baseline != TextBaseline::Normal)
                span.style.size = std::max(1.0, span.style.size * 0.65);
            span.style.baseline = TextBaseline::Normal; // already resolved into size/offset
            // Small capitals are synthesised at 80% of the size, like Word without an
            // OpenType small-caps face.
            if (span.reduced)
                span.style.size = std::max(1.0, span.style.size * 0.8);
            auto *face = span.face->face;
            double metricScale = 1;
            if (!FT_IS_SCALABLE(face) && face->num_fixed_sizes > 0) {
                int nearest = 0;
                for (int i = 1; i < face->num_fixed_sizes; ++i)
                    if (std::abs(face->available_sizes[i].y_ppem / 64.0 - span.style.size) <
                        std::abs(face->available_sizes[nearest].y_ppem / 64.0 - span.style.size))
                        nearest = i;
                if (FT_Select_Size(face, nearest))
                    throw std::runtime_error("Cannot select bitmap font strike");
                metricScale = span.style.size / (face->available_sizes[nearest].y_ppem / 64.0);
            } else if (FT_Set_Char_Size(face, 0, static_cast<FT_F26Dot6>(span.style.size * 64), 72,
                                        72))
                throw std::runtime_error("Cannot set font size");
            HbFont font(hb_ft_font_create_referenced(span.face->face), hb_font_destroy);
            Buffer buffer(hb_buffer_create(), hb_buffer_destroy);
            hb_buffer_set_cluster_level(buffer.get(), HB_BUFFER_CLUSTER_LEVEL_MONOTONE_GRAPHEMES);
            hb_buffer_add_utf16(buffer.get(), reinterpret_cast<const uint16_t *>(shownText.data()),
                                static_cast<int>(shownText.size()), static_cast<unsigned>(span.begin),
                                static_cast<int>(span.end - span.begin));
            hb_buffer_set_direction(buffer.get(), rtl ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
            hb_buffer_set_script(buffer.get(),
                                 hb_script_from_string(uscript_getShortName(span.script), -1));
            hb_buffer_set_language(buffer.get(), hb_language_from_string("und", -1));
            // Letter-spaced text is not joined into ligatures, as in Word.
            const hb_feature_t unjoined[] = {{HB_TAG('l', 'i', 'g', 'a'), 0, 0, ~0u},
                                             {HB_TAG('c', 'l', 'i', 'g'), 0, 0, ~0u}};
            const bool spaced = span.style.spacing != 0;
            hb_shape(font.get(), buffer.get(), spaced ? unjoined : nullptr, spaced ? 2u : 0u);
            unsigned glyphCount = 0;
            auto info = hb_buffer_get_glyph_infos(buffer.get(), &glyphCount);
            auto positions = hb_buffer_get_glyph_positions(buffer.get(), nullptr);
            GlyphRun shaped;
            shaped.fontPath = span.face->path;
            shaped.faceIndex = span.face->index;
            shaped.style = span.style;
            shaped.baselineOffset = offset;
            shaped.start = span.begin;
            shaped.end = span.end;
            shaped.text = shownText.substr(span.begin, span.end - span.begin);
            shaped.rtl = rtl;
            shaped.x = result.width;
            if (const auto metrics = wordMetrics(face, span.style.size)) {
                shaped.ascent = metrics->first;
                shaped.descent = metrics->second;
            } else {
                shaped.ascent = face->size->metrics.ascender / 64.0 * metricScale;
                shaped.descent = -face->size->metrics.descender / 64.0 * metricScale;
            }
            shaped.ascent = std::max(0.0, shaped.ascent - offset);
            shaped.descent = std::max(0.0, shaped.descent + offset);
            if (span.tab)
                shaped.width = 36 - std::fmod(result.width, 36);
            for (unsigned i = 0; !span.tab && i < glyphCount; ++i) {
                const auto &p = positions[i];
                // Character spacing follows each character: the last glyph of each cluster.
                const bool last = i + 1 == glyphCount || info[i + 1].cluster != info[i].cluster;
                const double advance =
                    p.x_advance / 64.0 * metricScale + (last ? span.style.spacing : 0);
                shaped.glyphs.push_back(
                    {static_cast<std::uint16_t>(info[i].codepoint), info[i].cluster,
                     shaped.width + p.x_offset / 64.0 * metricScale,
                     -p.y_offset / 64.0 * metricScale + offset, advance});
                shaped.width += advance;
            }
            result.width += shaped.width;
            result.ascent = std::max(result.ascent, shaped.ascent);
            result.descent = std::max(result.descent, shaped.descent);
            result.runs.push_back(std::move(shaped));
        }
    }
    // Resolve fields after shaping, using their actual widths and retaining each tab range.
    double x = 0;
    for (std::size_t i = 0; i < result.runs.size(); ++i) {
        auto &run = result.runs[i];
        run.x = x;
        if (run.end == run.start + 1 && text[run.start] == u'\t') {
            double field = 0;
            for (auto j = i + 1; j < result.runs.size(); ++j) {
                const auto &next = result.runs[j];
                if (text[next.start] == u'\t')
                    break;
                field += next.width;
            }
            const TabStop *chosen = nullptr;
            auto fieldAlignment = TabAlignment::Left;
            double target = lineOrigin + x;
            for (const auto &tab : paragraph.tabs) {
                if (tab.position <= target + 0.001)
                    continue;
                fieldAlignment = tab.alignment;
                const double offset = tab.alignment == TabAlignment::Right    ? field
                                      : tab.alignment == TabAlignment::Center ? field / 2
                                                                              : 0;
                if (tab.position - offset >= lineOrigin + x) {
                    chosen = &tab;
                    target = tab.position - offset;
                    break;
                }
                target = tab.position;
            }
            if (!chosen)
                target = (std::floor(target / 36) + 1) * 36;
            run.tab = true;
            run.tabAlignment = fieldAlignment;
            run.width = std::max(0.0, target - lineOrigin - x);
            if (chosen && chosen->leader == TabLeader::Dots) {
                Paragraph dots;
                auto dotStyle = run.style;
                dotStyle.spacing = 0;
                dots.runs = {{u".", dotStyle}};
                const auto dot = shape(dots, 0, 1);
                if (!dot.runs.empty() && dot.width > 0) {
                    run.fontPath = dot.runs[0].fontPath;
                    run.faceIndex = dot.runs[0].faceIndex;
                    for (double at = dot.width; at + dot.width < run.width; at += dot.width)
                        for (auto glyph : dot.runs[0].glyphs) {
                            glyph.x += at;
                            glyph.y += run.baselineOffset;
                            glyph.cluster = static_cast<std::uint32_t>(run.start);
                            run.glyphs.push_back(glyph);
                        }
                }
            }
        }
        x += run.width;
    }
    result.width = x;
    return result;
}
std::vector<std::string> systemFontFiles() {
    std::vector<std::filesystem::path> directories;
#ifdef _WIN32
    const auto *windows = std::getenv("WINDIR");
    directories.emplace_back(std::filesystem::path(windows ? windows : "C:/Windows") / "Fonts");
    if (auto local = std::getenv("LOCALAPPDATA")) {
        directories.emplace_back(std::filesystem::path(local) / "Microsoft/Windows/Fonts");
        // Microsoft 365 downloads its cloud fonts (Aptos, Word's default since 2023, and
        // others) for the user to FontCache/<n>/CloudFonts, outside the Windows font
        // folders; Word lays documents out with them.
        std::error_code error;
        for (std::filesystem::directory_iterator it(std::filesystem::path(local) / "Microsoft/FontCache", error), end;
             !error && it != end; it.increment(error))
            if (it->is_directory(error))
                directories.emplace_back(it->path() / "CloudFonts");
    }
#else
    directories = {"/usr/share/fonts", "/usr/local/share/fonts"};
    // Inside a Snap, the desktop interface mounts the host's fonts at /usr/share/fonts;
    // the snap's own fallback fonts live under $SNAP, and HOME is the snap's private
    // directory (SNAP_REAL_HOME is the user's).
    if (const auto snap = std::getenv("SNAP"))
        directories.emplace_back(std::filesystem::path(snap) / "usr/share/fonts");
    for (const auto *variable : {"HOME", "SNAP_REAL_HOME"})
        if (auto home = std::getenv(variable)) {
            directories.emplace_back(std::filesystem::path(home) / ".local/share/fonts");
            directories.emplace_back(std::filesystem::path(home) / ".fonts");
        }
#endif
    std::vector<std::string> result;
    for (const auto &directory : directories) {
        std::error_code error;
        for (std::filesystem::recursive_directory_iterator it(directory, error), end; it != end;
             it.increment(error)) {
            if (error)
                break;
            auto extension = lower(it->path().extension().string());
            if (extension == ".ttf" || extension == ".otf" || extension == ".ttc")
                result.push_back(it->path().generic_string());
        }
    }
    // Same order everywhere, so fallback choices do not depend on directory listing order.
    std::sort(result.begin(), result.end());
    result.erase(std::unique(result.begin(), result.end()), result.end());
    return result;
}
} // namespace wf
