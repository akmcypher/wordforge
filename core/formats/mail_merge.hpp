#pragma once

#include "core/document/document.hpp"

namespace wf {
struct MailMergeData {
    std::vector<std::u16string> columns;
    std::vector<std::vector<std::u16string>> records;
};

inline constexpr std::size_t maxMailMergeCsvBytes = 16 * 1024 * 1024;

// UTF-8 comma-separated data. The first row supplies unique field names.
MailMergeData readMailMergeCsv(const std::string &bytes);
// Substitute {{Column}} fields in the body of a copy of the template.
Document mergeMailRecord(const Document &document, const MailMergeData &data, std::size_t record);
} // namespace wf
