#pragma once
#include "core/document/document.hpp"
#include <string>
#include <vector>

namespace wf {
struct WpsImport {
    Document document;
    std::vector<std::string> warnings;
};

// Whether this build reads Microsoft Works documents (it uses libwps when it is available).
bool worksImportAvailable();

// A .wps document as an editable copy:
// - Microsoft Works text documents (Works 2 for DOS through Works 9) are read through libwps.
//   Their text, character and paragraph formatting and lists are kept, as is the first
//   page's size and margins. Tables, pictures, headers, footers, notes and other objects
//   are omitted or simplified, and each import says which.
// - A Word document saved under a .wps name, as Kingsoft WPS Office does, is read as the
//   Word document it is.
// Encrypted, unrecognised or malformed files throw.
WpsImport parseWps(const std::string &bytes);
} // namespace wf
