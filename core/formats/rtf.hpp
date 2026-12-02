#pragma once
#include "core/document/document.hpp"
#include <string_view>

namespace wf {
struct RtfImport {
    Document document;
    std::vector<std::string> warnings;
};

// Malformed files and resource-limit violations throw. Recoverable import loss is
// reported in warnings. Export throws if any document content or formatting falls
// outside the supported subset.
RtfImport parseRtf(std::string_view);
std::string serializeRtf(const Document &);
} // namespace wf
