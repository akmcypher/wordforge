#pragma once
#include "core/typography/shaper.hpp"

namespace wf {
// An equation set as glyph runs and rules. Every run's glyph positions are relative to the
// equation's origin on the baseline (run.x is 0); y grows downwards.
struct MathBox {
    std::vector<GlyphRun> runs;
    std::vector<MathRule> rules;
    double width = 0, ascent = 0, descent = 0;
};
// `style` gives the size and colour; display equations set n-ary limits above and below.
MathBox layoutEquation(Shaper &, const Equation &, const CharacterStyle &style);
} // namespace wf
