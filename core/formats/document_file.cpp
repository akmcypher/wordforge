#include "core/formats/document_file.hpp"
#include "core/formats/doc.hpp"
#include "core/formats/html.hpp"
#include "core/formats/markdown.hpp"
#include "core/formats/native.hpp"
#include "core/formats/odt.hpp"
#include "core/formats/rtf.hpp"
#include "core/formats/wps.hpp"

#include <algorithm>
#include <cctype>
#include <stdexcept>

namespace wf {
namespace {
constexpr DocumentFormatInfo formats[]{
    {DocumentFormat::Native, "wfg", "Wordforge document", true, false},
    {DocumentFormat::Docx, "docx", "Word document", true, true},
    {DocumentFormat::Docm, "docm", "Macro-enabled Word document", true, true},
    {DocumentFormat::Dotx, "dotx", "Word template", false, true},
    {DocumentFormat::Dotm, "dotm", "Macro-enabled Word template", true, true},
    {DocumentFormat::PlainText, "txt", "Plain text", true, false},
    {DocumentFormat::Rtf, "rtf", "Rich Text Format", true, false},
    {DocumentFormat::Markdown, "md", "Markdown", true, false},
    {DocumentFormat::Markdown, "markdown", "Markdown", true, false},
    {DocumentFormat::Odt, "odt", "OpenDocument text", true, false},
    {DocumentFormat::Ott, "ott", "OpenDocument template", false, true},
    {DocumentFormat::Html, "html", "HTML document", true, true},
    {DocumentFormat::Html, "htm", "HTML document", true, true},
    {DocumentFormat::Mhtml, "mhtml", "MHTML archive", true, true},
    {DocumentFormat::Mhtml, "mht", "MHTML archive", true, true},
    {DocumentFormat::Doc, "doc", "Word 97-2003 document", true, true},
    {DocumentFormat::Doc, "dot", "Word 97-2003 template", false, true},
    {DocumentFormat::Wps, "wps", "Works or WPS Office document", false, true},
};

std::optional<WordMacroPackage> expectedMacroPackage(DocumentFormat format) {
    if (format == DocumentFormat::Docm)
        return WordMacroPackage::Document;
    if (format == DocumentFormat::Dotm)
        return WordMacroPackage::Template;
    return {};
}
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

namespace {
bool taller(const Document &document) {
    double room = document.page.contentHeight(); // of the section holding the paragraph
    for (auto i = document.paragraphs.size(); i-- > 0;) {
        const auto &paragraph = document.paragraphs[i];
        if (paragraph.sectionBreak)
            room = paragraph.sectionBreak->page.contentHeight();
        if (paragraph.lineHeight.points() > room)
            return true;
    }
    return false;
}
DocumentFileImport readFormat(DocumentFormat format, const std::string &bytes,
                                    const PictureConverter &convertPicture, std::string_view textEncoding) {
    switch (format) {
    case DocumentFormat::Native:
        return {parseNative(bytes), {}, {}};
    case DocumentFormat::Rtf: {
        auto imported = parseRtf(bytes, convertPicture);
        return {std::move(imported.document), std::move(imported.warnings), {}};
    }
    case DocumentFormat::Markdown: {
        auto imported = parseMarkdown(bytes);
        return {std::move(imported.document), std::move(imported.warnings), {}};
    }
    case DocumentFormat::Html:
        return {parseHtml(bytes),
                {"HTML imports an editable copy of supported text, formatting and tables. Images, "
                 "nested tables, table borders, local or internal links, and unsupported styles "
                 "may be omitted or simplified."},
                {}};
    case DocumentFormat::Mhtml:
        return {parseMhtml(bytes),
                {"MHTML imports supported text and formatting from the archived HTML page. "
                 "Embedded resources, tables, images and unsupported styles may be omitted."},
                {}};
    case DocumentFormat::Odt:
    case DocumentFormat::Ott: {
        auto imported = parseOdt(bytes, format == DocumentFormat::Ott ? OdtKind::Template : OdtKind::Document);
        return {std::move(imported.document), std::move(imported.warnings), {}};
    }
    case DocumentFormat::Doc: {
        auto imported = parseDoc(bytes);
        return {std::move(imported.document), std::move(imported.warnings), {}};
    }
    case DocumentFormat::Wps: {
        auto imported = parseWps(bytes);
        return {std::move(imported.document), std::move(imported.warnings), {}};
    }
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
        if (wordMacroPackage(imported.document) != expectedMacroPackage(format))
            throw std::runtime_error("The file extension does not match the macro-enabled Word package type.");
        return {std::move(imported.document), std::move(imported.warnings), {}};
    }
    }
    throw std::invalid_argument("Unsupported document format");
}

} // namespace
DocumentFileImport readDocumentFile(DocumentFormat format, const std::string &bytes,
                                    const PictureConverter &convertPicture, std::string_view textEncoding) {
    auto imported = readFormat(format, bytes, convertPicture, textEncoding);
    if (format != DocumentFormat::Native && taller(imported.document))
        imported.warnings.emplace_back(tallLineWarning);
    return imported;
}

std::string writeDocumentFile(DocumentFormat format, const Document &document,
                              const PlainTextFormat &textFormat) {
    switch (format) {
    case DocumentFormat::Native:
        return serializeNative(document);
    case DocumentFormat::Docx:
    case DocumentFormat::Docm:
    case DocumentFormat::Dotm:
        return serializeDocx(document, expectedMacroPackage(format));
    case DocumentFormat::PlainText:
        return encodePlainText(document.text(), textFormat);
    case DocumentFormat::Rtf:
        return serializeRtf(document);
    case DocumentFormat::Markdown:
        return serializeMarkdown(document);
    case DocumentFormat::Odt:
        return serializeOdt(document);
    case DocumentFormat::Html:
        return serializeHtml(document);
    case DocumentFormat::Mhtml:
        return serializeMhtml(document);
    case DocumentFormat::Dotx:
    case DocumentFormat::Doc:
        return serializeDoc(document);
    case DocumentFormat::Ott:
    case DocumentFormat::Wps:
        throw std::invalid_argument("This format currently supports import only");
    }
    throw std::invalid_argument("Unsupported document format");
}
} // namespace wf
