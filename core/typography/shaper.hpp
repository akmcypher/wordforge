#pragma once
#include "core/document/document.hpp"
#include <memory>

namespace wf {
// 32 bytes: one per glyph of the whole layout, so its size matters for long documents.
struct Glyph {
    std::uint16_t id;
    std::uint32_t cluster; // a character offset in the paragraph
    double x, y, advance;
};
// A straight line an equation draws (fraction bars, root signs), relative to the run's
// origin on the baseline, y downwards.
struct MathRule {
    double x0 = 0, y0 = 0, x1 = 0, y1 = 0, width = 0.5;
    bool operator==(const MathRule &) const = default;
};
struct GlyphRun {
    std::string fontPath;
    int faceIndex = 0;
    CharacterStyle style;
    std::size_t start = 0, end = 0;
    bool rtl = false;
    bool tab = false;
    TabAlignment tabAlignment = TabAlignment::Left;
    double x = 0, width = 0, ascent = 0, descent = 0;
    double baselineOffset = 0; // derived drawing offset, not a document font size change
    std::vector<Glyph> glyphs;
    std::optional<InlineImage> image;
    std::vector<MathRule> rules; // drawn in the run's colour
    // The characters [start, end) as shaped (caps applied); a glyph's cluster less `start`
    // indexes it. The renderer passes it with the glyphs, so that PDF text (search, copy,
    // screen readers) reads "fi" rather than the ligature's own code point.
    std::u16string text;
};
struct ShapedLine {
    std::vector<GlyphRun> runs;
    double width = 0, ascent = 0, descent = 0;
};
std::string romanNumeral(std::size_t); // 4 -> "iv"
class Shaper {
  public:
    // A zero limit disables caching. Oversized family or grapheme keys are never retained.
    explicit Shaper(const std::vector<std::string> &fontFiles,
                    std::size_t fontChoiceLimit = 4096);
    ~Shaper();
    Shaper(const Shaper &) = delete;
    Shaper &operator=(const Shaper &) = delete;
    // `firstNote` and `firstEndnote` are the numbers shown for the paragraph's first
    // footnote and endnote references (endnotes as lower-case Roman numerals).
    // How many ranges were shaped so far, the slowest step of layout (for tests).
    std::size_t shapeCount() const { return shapeCount_; }
    ShapedLine shape(const Paragraph &, std::size_t start, std::size_t end,
                     std::size_t firstNote = 1, std::size_t firstEndnote = 1,
                     double lineOrigin = 0);
    std::vector<std::string> families() const;
    std::size_t cachedFontChoices() const;

  private:
    std::size_t shapeCount_ = 0;
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
std::vector<std::string> systemFontFiles();
} // namespace wf
