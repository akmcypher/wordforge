#pragma once
#include "core/layout/layout.hpp"
#include <string>
namespace wf {
// The composed geometry as JSON (schema "wordforge-layout/1", all lengths in points from
// each page's top-left corner): pages with their size, margins and columns; sections; every
// body line with its paragraph, text, position, baseline and shaped runs (font file, family,
// size, emphasis, x and width); table cells; pictures; header, footer and note lines; and the
// note separators. It describes the real layout the editor draws, for fidelity measurement.
std::string inspectLayoutJson(const Document &, const Layout &);
} // namespace wf
