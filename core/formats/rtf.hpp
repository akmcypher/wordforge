#pragma once
#include "core/document/document.hpp"
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace wf {
struct RtfImport {
    Document document;
    std::vector<std::string> warnings;
};

// Converts a picture to PNG (or gives nothing); the same as DOCX's PictureConverter.
using PictureConverter = std::function<std::optional<std::string>(const std::string &)>;

// Malformed files and resource-limit violations throw. Recoverable import loss is
// reported in warnings. Export throws if any document content or formatting falls
// outside the supported subset. PNG pictures are read as they are; JPEG pictures need
// `convertPicture`.
RtfImport parseRtf(std::string_view, const PictureConverter &convertPicture = {});
std::string serializeRtf(const Document &);
} // namespace wf
