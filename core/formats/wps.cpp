// .wps documents: Microsoft Works through libwps, and Word documents under a .wps name.
//
// libwps reports a Works document to a librevenge text interface. librevenge's HTML generator
// turns those calls into HTML, which the HTML importer reads; the generator subclass below
// also keeps the page setup and counts the content the HTML route leaves out.
#include "core/formats/wps.hpp"
#include "core/formats/doc.hpp"
#include "core/formats/docx.hpp"
#include "core/formats/html.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <stdexcept>

#ifdef WORDFORGE_HAS_LIBWPS
#include <librevenge-generators/librevenge-generators.h>
#include <librevenge-stream/librevenge-stream.h>
#include <libwps/libwps.h>
#endif

namespace wf {
namespace {
constexpr std::size_t maxInput = 64u << 20;

bool compoundFile(const std::string &bytes) {
    return bytes.starts_with(std::string_view("\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", 8));
}
bool zipPackage(const std::string &bytes) {
    return bytes.starts_with("PK\x03\x04");
}
// The UTF-16 name of a compound file's "WordDocument" stream, as it appears in a directory
// entry: Word documents (and Kingsoft's .wps, which are Word documents) have one, Works
// documents do not.
bool hasWordDocumentStream(const std::string &bytes) {
    static const std::string name = [] {
        std::string utf16;
        for (char c : std::string_view("WordDocument"))
            utf16 += {c, '\0'};
        return utf16;
    }();
    return bytes.find(name) != std::string::npos;
}

#ifdef WORDFORGE_HAS_LIBWPS
class Collector : public librevenge::RVNGHTMLTextGenerator {
  public:
    explicit Collector(librevenge::RVNGString &html) : RVNGHTMLTextGenerator(html) {}
    std::map<std::string, std::size_t> omitted;
    std::optional<PageStyle> page;

    void openPageSpan(const librevenge::RVNGPropertyList &properties) override {
        if (!page) {
            PageStyle style;
            auto points = [&](const char *name, double &value) {
                if (const auto *property = properties[name]) {
                    // Values are in inches; a page between 1 and 22 inches, margins within it.
                    const double inches = property->getDouble();
                    if (std::isfinite(inches) && inches >= 0 && inches <= 22)
                        value = inches * 72;
                }
            };
            points("fo:page-width", style.width);
            points("fo:page-height", style.height);
            points("fo:margin-left", style.marginLeft);
            points("fo:margin-right", style.marginRight);
            points("fo:margin-top", style.marginTop);
            points("fo:margin-bottom", style.marginBottom);
            if (style.width >= 72 && style.height >= 72 && style.contentWidth() >= 36 && style.contentHeight() >= 36)
                page = style;
        }
        RVNGHTMLTextGenerator::openPageSpan(properties);
    }
    void openHeader(const librevenge::RVNGPropertyList &properties) override {
        ++omitted["headers"];
        RVNGHTMLTextGenerator::openHeader(properties);
    }
    void openFooter(const librevenge::RVNGPropertyList &properties) override {
        ++omitted["footers"];
        RVNGHTMLTextGenerator::openFooter(properties);
    }
    void openFootnote(const librevenge::RVNGPropertyList &properties) override {
        ++omitted["footnotes"];
        RVNGHTMLTextGenerator::openFootnote(properties);
    }
    void openEndnote(const librevenge::RVNGPropertyList &properties) override {
        ++omitted["endnotes"];
        RVNGHTMLTextGenerator::openEndnote(properties);
    }
    void openComment(const librevenge::RVNGPropertyList &properties) override {
        ++omitted["comments"];
        RVNGHTMLTextGenerator::openComment(properties);
    }
    void openTable(const librevenge::RVNGPropertyList &properties) override {
        ++omitted["tables"];
        RVNGHTMLTextGenerator::openTable(properties);
    }
    void openFrame(const librevenge::RVNGPropertyList &properties) override {
        ++omitted["frames, text boxes and pictures"];
        RVNGHTMLTextGenerator::openFrame(properties);
    }
    void insertField(const librevenge::RVNGPropertyList &properties) override {
        ++omitted["fields (page numbers, dates)"];
        RVNGHTMLTextGenerator::insertField(properties);
    }
    void insertEquation(const librevenge::RVNGPropertyList &properties) override {
        ++omitted["equations"];
        RVNGHTMLTextGenerator::insertEquation(properties);
    }
};
#endif
} // namespace

bool worksImportAvailable() {
#ifdef WORDFORGE_HAS_LIBWPS
    return true;
#else
    return false;
#endif
}

WpsImport parseWps(const std::string &bytes) {
    if (bytes.size() > maxInput)
        throw std::runtime_error("The .wps document exceeds the 64 MiB import limit");
    // Kingsoft WPS Office saves Word documents under its .wps name.
    if (zipPackage(bytes)) {
        auto imported = parseDocx(bytes);
        imported.warnings.insert(imported.warnings.begin(),
                                 "This .wps file is a Word document; it was read as one.");
        return {std::move(imported.document), std::move(imported.warnings)};
    }
    if (compoundFile(bytes) && hasWordDocumentStream(bytes)) {
        auto imported = parseDoc(bytes);
        imported.warnings.insert(imported.warnings.begin(),
                                 "This .wps file is a Word 97-2003 document; it was read as one.");
        return {std::move(imported.document), std::move(imported.warnings)};
    }
#ifndef WORDFORGE_HAS_LIBWPS
    throw std::runtime_error("This build of Wordforge cannot read Microsoft Works documents");
#else
    librevenge::RVNGStringStream input(reinterpret_cast<const unsigned char *>(bytes.data()),
                                       static_cast<unsigned>(bytes.size()));
    libwps::WPSKind kind = libwps::WPS_TEXT;
    libwps::WPSCreator creator = libwps::WPS_MSWORKS;
    bool needsEncoding = false;
    const auto confidence = libwps::WPSDocument::isFileFormatSupported(&input, kind, creator, needsEncoding);
    if (confidence == libwps::WPS_CONFIDENCE_SUPPORTED_ENCRYPTION)
        throw std::runtime_error("Password-protected Works documents are not supported");
    if (confidence != libwps::WPS_CONFIDENCE_EXCELLENT || creator != libwps::WPS_MSWORKS)
        throw std::runtime_error("The file is not a Microsoft Works or Word document");
    if (kind != libwps::WPS_TEXT)
        throw std::runtime_error("Works spreadsheets and databases are not word-processing documents");
    librevenge::RVNGString html;
    Collector collector(html);
    input.seek(0, librevenge::RVNG_SEEK_SET);
    // DOS and Windows 3 Works files do not name their code page; libwps assumes CP850.
    const auto result = libwps::WPSDocument::parse(&input, &collector, "", needsEncoding ? "CP1252" : "");
    if (result != libwps::WPS_OK)
        throw std::runtime_error(result == libwps::WPS_ENCRYPTION_ERROR ? "Password-protected Works documents are not supported"
                                                                        : "The Works document could not be read");
    WpsImport imported{parseHtml(std::string_view(html.cstr(), html.size())), {}};
    if (collector.page)
        imported.document.page = *collector.page;
    imported.warnings.emplace_back("Microsoft Works documents open as editable copies of their text, formatting "
                                   "and lists; the original file is not changed.");
    if (needsEncoding)
        imported.warnings.emplace_back("This older Works document does not name its character set; "
                                       "Windows Western (1252) was assumed.");
    for (const auto &[what, count] : collector.omitted)
        imported.warnings.push_back("Works " + what + " (" + std::to_string(count) +
                                    ") were omitted or simplified.");
    return imported;
#endif
}
} // namespace wf
