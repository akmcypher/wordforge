#pragma once
// Office Math Markup (OMML, ECMA-376 part 1, 22.1): Word's equations inside DOCX.
#include "core/document/math.hpp"

#include <pugixml.hpp>
#include <string>
#include <vector>

namespace wf {
inline constexpr const char *mathNs = "http://schemas.openxmlformats.org/officeDocument/2006/math";
// Whether `node` is the element m:`name` (by namespace, whatever its prefix).
bool isOmml(pugi::xml_node node, const char *name);
// An m:oMath element as an equation tree. Structures the tree has no form for (accents, group
// characters, pre-scripts...) are simplified to their content and named once in `warnings`.
// Throws std::runtime_error for excessively nested input.
MathNode readOmml(pugi::xml_node oMath, std::vector<std::string> &warnings);
// Writes the tree into `oMath` (an m:oMath element) with the "m:" prefix.
void writeOmml(const MathNode &, pugi::xml_node oMath);
} // namespace wf
