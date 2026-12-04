#pragma once

#include "core/formats/docx.hpp"
#include "core/formats/plain_text.hpp"
#include <span>

namespace wf {
enum class DocumentFormat {
    Native, Docx, Docm, Dotx, Dotm, PlainText, Rtf, Markdown, Odt, Ott, Html, Mhtml, Doc, Wps
};

struct DocumentFormatInfo {
    DocumentFormat format;
    std::string_view extension;
    std::string_view name;
    bool canSave;
    bool opensAsCopy;
};

struct DocumentFileImport {
    Document document;
    std::vector<std::string> warnings;
    std::optional<PlainTextFormat> textFormat;
};

std::span<const DocumentFormatInfo> documentFormats();
const DocumentFormatInfo *documentFormatForExtension(std::string_view extension);
DocumentFileImport readDocumentFile(DocumentFormat, const std::string &bytes,
                                    const PictureConverter & = {}, std::string_view textEncoding = {});
std::string writeDocumentFile(DocumentFormat, const Document &, const PlainTextFormat & = {});
} // namespace wf
