#include "core/formats/document_file.hpp"
#include "core/formats/native.hpp"

#include <algorithm>
#include <cctype>
#include <stdexcept>

namespace wf {
namespace {
constexpr DocumentFormatInfo formats[]{
    {DocumentFormat::Native, "wfg", "Wordforge document", true, false},
    {DocumentFormat::Docx, "docx", "Word document", true, true},
    {DocumentFormat::Docm, "docm", "Macro-enabled Word document", false, true},
    {DocumentFormat::Dotx, "dotx", "Word template", false, true},
    {DocumentFormat::Dotm, "dotm", "Macro-enabled Word template", false, true},
    {DocumentFormat::PlainText, "txt", "Plain text", true, false},
};
}

std::span<const DocumentFormatInfo> documentFormats() {
    return formats;
}

const DocumentFormatInfo *documentFormatForExtension(std::string_view extension) {
    if (extension.starts_with('.'))
        extension.remove_prefix(1);
    for (const auto &entry : formats)
        if (std::ranges::equal(entry.extension, extension, [](char expected, unsigned char actual) {
                return expected == std::tolower(actual);
            }))
            return &entry;
    return nullptr;
}

DocumentFileImport readDocumentFile(DocumentFormat format, const std::string &bytes,
                                    const PictureConverter &convertPicture, std::string_view textEncoding) {
    switch (format) {
    case DocumentFormat::Native:
        return {parseNative(bytes), {}, {}};
    case DocumentFormat::PlainText: {
        auto decoded = decodePlainText(bytes, textEncoding);
        Editor editor;
        editor.replace(decoded.text);
        DocumentFileImport result{std::move(editor.document), {}, std::move(decoded.format)};
        if (decoded.discardedControls)
            result.warnings.emplace_back("Unsupported text control characters were omitted.");
        return result;
    }
    case DocumentFormat::Docx:
    case DocumentFormat::Docm:
    case DocumentFormat::Dotx:
    case DocumentFormat::Dotm: {
        auto imported = parseDocx(bytes, convertPicture);
        if (format == DocumentFormat::Docm || format == DocumentFormat::Dotm)
            imported.warnings.insert(imported.warnings.begin(), "Macros are removed from the editable copy.");
        return {std::move(imported.document), std::move(imported.warnings), {}};
    }
    }
    throw std::invalid_argument("Unsupported document format");
}

std::string writeDocumentFile(DocumentFormat format, const Document &document,
                              const PlainTextFormat &textFormat) {
    switch (format) {
    case DocumentFormat::Native:
        return serializeNative(document);
    case DocumentFormat::Docx:
        return serializeDocx(document);
    case DocumentFormat::PlainText:
        return encodePlainText(document.text(), textFormat);
    case DocumentFormat::Docm:
    case DocumentFormat::Dotx:
    case DocumentFormat::Dotm:
        throw std::invalid_argument("This format currently supports import only");
    }
    throw std::invalid_argument("Unsupported document format");
}
} // namespace wf
