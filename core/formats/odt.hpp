#pragma once
#include "core/document/document.hpp"

namespace wf {
enum class OdtKind { Document, Template };

struct OdtImport {
    Document document;
    std::vector<std::string> warnings;
};

// Reads the package type from its MIME declarations. Pass the expected type when
// the caller already dispatched on the extension. Invalid packages throw.
OdtImport parseOdt(const std::string &bytes, std::optional<OdtKind> expected = std::nullopt);

// Produces an ODT document. Throws if the document contains unsupported features.
std::string serializeOdt(const Document &);
} // namespace wf
