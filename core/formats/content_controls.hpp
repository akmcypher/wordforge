#pragma once
// Word's content controls (w:sdt, ECMA-376 part 1, 17.5.2) and their properties.
#include "core/document/document.hpp"

#include <pugixml.hpp>
#include <string>

namespace wf {
inline constexpr const char *word2010Ns = "http://schemas.microsoft.com/office/word/2010/wordml";
// A control from its w:sdtPr (without its range). Word's own properties are kept, with the
// namespaces they use, in `wordProperties`.
ContentControl readContentControl(pugi::xml_node sdtPr);
// Appends the w:sdtPr of `control` to `sdt`: its kept Word properties with Wordforge's fields
// applied (title, tag, locks, placeholder, check box, items, date). `text` is the control's
// text, which names the chosen item of a list.
void writeContentControl(const ContentControl &control, const std::u16string &text, pugi::xml_node sdt,
                         int id);
} // namespace wf
