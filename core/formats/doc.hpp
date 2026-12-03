#pragma once
#include "core/document/document.hpp"
#include <string>
#include <vector>

namespace wf {
struct DocImport {
    Document document;
    std::vector<std::string> warnings;
};

// Word 97-2003 binary documents (.doc, .dot): the main text with its paragraph and
// character formatting, built-in heading styles, lists, tables, fields (their results,
// hyperlinks as links) and page setup. Content outside that subset is reported in
// warnings. Encrypted files, Word 6/95 files and malformed or oversized files throw.
DocImport parseDoc(const std::string &bytes);

// A Word 97-2003 document with the text, paragraph and character formatting, styles, lists,
// tables (with merged cells) and hyperlinks, and each section's page setup. Throws
// std::invalid_argument for content it cannot write yet (pictures, notes, comments, tracked
// changes, fields, bookmarks, headers and footers, cell shading and cell borders).
std::string serializeDoc(const Document &);
} // namespace wf
