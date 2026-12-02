#pragma once
#include "core/document/document.hpp"

namespace wf {
struct MarkdownImport {
    Document document;
    std::vector<std::string> warnings;
};

MarkdownImport parseMarkdown(const std::string &);
std::string serializeMarkdown(const Document &);
} // namespace wf
