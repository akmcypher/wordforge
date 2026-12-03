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
} // namespace wf
