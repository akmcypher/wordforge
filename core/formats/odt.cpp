#include "core/formats/odt.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <map>
#include <memory>
#include <pugixml.hpp>
#include <set>
#include <string_view>
#include <zip.h>

namespace wf {
namespace {
using namespace std::string_view_literals;
constexpr auto odtMime = "application/vnd.oasis.opendocument.text";
constexpr auto ottMime = "application/vnd.oasis.opendocument.text-template";
constexpr std::size_t maxPackage = 16 * 1024 * 1024, maxExpanded = 64 * 1024 * 1024;
constexpr std::size_t maxEntries = 4096, maxDepth = 64, maxNodes = 300000, maxStyles = 4096;
constexpr std::size_t maxParagraphs = 20000, maxRuns = 100000, maxText = 4 * 1024 * 1024;
using Source = std::unique_ptr<zip_source_t, decltype(&zip_source_free)>;
using Archive = std::unique_ptr<zip_t, decltype(&zip_discard)>;
using Parts = std::map<std::string, std::string>;
constexpr std::size_t maxPictures = 64 * 1024 * 1024; // all pictures together

[[noreturn]] void fail(const char *message) {
    throw std::runtime_error(message);
}

Archive openZip(Source &source, int flags) {
    Archive archive(source ? zip_open_from_source(source.get(), flags, nullptr) : nullptr,
                    zip_discard);
    if (!archive)
        fail("Invalid or unsupported OpenDocument ZIP package");
    source.release();
    return archive;
}

void checkPath(std::string_view path) {
    if (path.empty() || path.size() > 1024 || path.find_first_of("\\:") != path.npos ||
        std::any_of(path.begin(), path.end(),
                    [](unsigned char ch) { return ch < 32 || ch == 127; }))
        fail("Unsafe OpenDocument package path");
    if (path.back() == '/')
        path.remove_suffix(1);
    while (true) {
        const auto slash = path.find('/');
        const auto component = path.substr(0, slash);
        if (component.empty() || component == "." || component == "..")
            fail("Unsafe OpenDocument package path");
        if (slash == path.npos)
            break;
        path.remove_prefix(slash + 1);
    }
}

bool mimeHeader(std::string_view bytes) {
    return bytes.size() >= 38 && bytes.starts_with("PK\x03\x04"sv) &&
           bytes.substr(8, 2) == "\0\0"sv && bytes.substr(26, 4) == "\x08\0\0\0"sv &&
           bytes.substr(30, 8) == "mimetype";
}

Parts readPackage(const std::string &bytes, bool &hasOtherParts) {
    if (bytes.size() > maxPackage || !mimeHeader(bytes))
        fail(
            "OpenDocument requires a first, stored mimetype entry and a package of at most 16 MiB");
    Source source(zip_source_buffer_create(bytes.data(), bytes.size(), 0, nullptr),
                  zip_source_free);
    auto archive = openZip(source, ZIP_RDONLY | ZIP_CHECKCONS);
    const auto count = zip_get_num_entries(archive.get(), 0);
    if (count < 0 || count > static_cast<zip_int64_t>(maxEntries))
        fail("Too many OpenDocument ZIP entries");

    Parts parts;
    std::set<std::string_view> names;
    std::size_t expanded = 0;
    for (zip_uint64_t index = 0; index < static_cast<zip_uint64_t>(count); ++index) {
        zip_stat_t stat;
        zip_stat_init(&stat);
        constexpr auto required = ZIP_STAT_NAME | ZIP_STAT_SIZE | ZIP_STAT_ENCRYPTION_METHOD;
        if (zip_stat_index(archive.get(), index, 0, &stat) || (stat.valid & required) != required ||
            !stat.name || stat.size > maxPackage || stat.size > maxExpanded - expanded)
            fail("OpenDocument ZIP entry exceeds supported limits");
        if (stat.encryption_method != ZIP_EM_NONE)
            fail("Encrypted OpenDocument packages are unsupported");
        expanded += static_cast<std::size_t>(stat.size);
        const std::string_view name(stat.name);
        checkPath(name);
        if (!names.insert(name).second)
            fail("Duplicate OpenDocument ZIP path");
        const bool picture = name.starts_with("Pictures/") && !name.ends_with('/');
        if (name != "mimetype" && name != "META-INF/manifest.xml" && name != "content.xml" &&
            name != "styles.xml" && !picture) {
            hasOtherParts |= !name.ends_with('/');
            continue;
        }
        if (name == "mimetype" && stat.size != std::string_view(odtMime).size() &&
            stat.size != std::string_view(ottMime).size())
            fail("Unsupported OpenDocument package type");
        std::unique_ptr<zip_file_t, decltype(&zip_fclose)> file(
            zip_fopen_index(archive.get(), index, 0), zip_fclose);
        if (!file)
            fail("Could not read OpenDocument ZIP entry");
        auto &data = parts[std::string(name)];
        data.resize(static_cast<std::size_t>(stat.size));
        for (std::size_t offset = 0; offset < data.size();) {
            const auto read = zip_fread(file.get(), data.data() + offset, data.size() - offset);
            if (read <= 0)
                fail("Truncated OpenDocument ZIP entry");
            offset += static_cast<std::size_t>(read);
        }
        char extra;
        if (zip_fread(file.get(), &extra, 1) != 0)
            fail("Invalid OpenDocument ZIP size or checksum");
        if (name == "mimetype" && std::string_view(bytes).substr(38, data.size()) != data)
            fail("Conflicting OpenDocument ZIP mimetype entries");
    }
    return parts;
}

using PackageFiles = std::vector<std::pair<std::string, const std::string *>>;

std::string writePackage(const std::string &content, const std::string &manifest,
                         const PackageFiles &pictures = {}) {
    Source source(zip_source_buffer_create(nullptr, 0, 0, nullptr), zip_source_free);
    auto *raw = source.get();
    auto archive = openZip(source, ZIP_CREATE | ZIP_TRUNCATE);
    zip_source_keep(raw);
    Source result(raw, zip_source_free);
    auto add = [&](const char *name, std::string_view bytes) {
        if (bytes.size() > maxPackage)
            fail("Generated OpenDocument XML exceeds 16 MiB");
        Source entry(zip_source_buffer(archive.get(), bytes.data(), bytes.size(), 0),
                     zip_source_free);
        if (!entry)
            fail("Could not allocate OpenDocument ZIP entry");
        const auto index = zip_file_add(archive.get(), name, entry.get(), ZIP_FL_ENC_UTF_8);
        if (index < 0)
            fail("Could not create OpenDocument ZIP entry");
        entry.release();
        // Fixed timestamp keeps exports deterministic.
        if (zip_file_set_dostime(archive.get(), index, 0, (1 << 5) | 1, 0))
            fail("Could not set OpenDocument ZIP timestamp");
    };
    add("mimetype", odtMime);
    if (zip_set_file_compression(archive.get(), 0, ZIP_CM_STORE, 0))
        fail("Could not store OpenDocument mimetype");
    add("content.xml", content);
    add("META-INF/manifest.xml", manifest);
    for (const auto &[name, bytes] : pictures)
        add(name.c_str(), *bytes);
    if (zip_close(archive.get()))
        fail("Could not finish OpenDocument ZIP package");
    archive.release();

    zip_stat_t stat;
    zip_stat_init(&stat);
    if (zip_source_stat(result.get(), &stat) || !(stat.valid & ZIP_STAT_SIZE) ||
        stat.size > maxPackage || zip_source_open(result.get()))
        fail("Could not read generated OpenDocument ZIP package within 16 MiB");
    std::string bytes(static_cast<std::size_t>(stat.size), '\0');
    for (std::size_t offset = 0; offset < bytes.size();) {
        const auto read =
            zip_source_read(result.get(), bytes.data() + offset, bytes.size() - offset);
        if (read <= 0)
            fail("Could not read generated OpenDocument ZIP package");
        offset += static_cast<std::size_t>(read);
    }
    zip_source_close(result.get());
    return bytes;
}

constexpr std::array namespaces{
    std::pair{"office"sv, "urn:oasis:names:tc:opendocument:xmlns:office:1.0"sv},
    std::pair{"text"sv, "urn:oasis:names:tc:opendocument:xmlns:text:1.0"sv},
    std::pair{"style"sv, "urn:oasis:names:tc:opendocument:xmlns:style:1.0"sv},
    std::pair{"fo"sv, "urn:oasis:names:tc:opendocument:xmlns:xsl-fo-compatible:1.0"sv},
    std::pair{"svg"sv, "urn:oasis:names:tc:opendocument:xmlns:svg-compatible:1.0"sv},
    std::pair{"xlink"sv, "http://www.w3.org/1999/xlink"sv},
    std::pair{"manifest"sv, "urn:oasis:names:tc:opendocument:xmlns:manifest:1.0"sv},
    std::pair{"table"sv, "urn:oasis:names:tc:opendocument:xmlns:table:1.0"sv},
    std::pair{"draw"sv, "urn:oasis:names:tc:opendocument:xmlns:drawing:1.0"sv},
};
constexpr auto xmlNamespace = "http://www.w3.org/XML/1998/namespace"sv;
constexpr auto xmlnsNamespace = "http://www.w3.org/2000/xmlns/"sv;

using Name = std::pair<std::string_view, std::string_view>;
Name expandedName(pugi::xml_node node, std::string_view name, bool attribute = false) {
    const auto colon = name.find(':');
    if (colon == name.npos && attribute)
        return {{}, name};
    const auto local = colon == name.npos ? name : name.substr(colon + 1);
    if (local.empty() || local.find(':') != local.npos || colon == 0)
        fail("Invalid OpenDocument XML qualified name");
    const auto prefix = colon == name.npos ? ""sv : name.substr(0, colon);
    if (prefix == "xml")
        return {xmlNamespace, local};
    const auto declaration = prefix.empty() ? "xmlns" : "xmlns:" + std::string(prefix);
    for (; node.type() == pugi::node_element; node = node.parent())
        if (const auto binding = node.attribute(declaration.c_str()))
            return {binding.value(), local};
    if (!prefix.empty())
        fail("Undeclared OpenDocument XML namespace prefix");
    return {{}, local};
}

Name expectedName(std::string_view name) {
    const auto colon = name.find(':');
    if (name.substr(0, colon) == "xml")
        return {xmlNamespace, name.substr(colon + 1)};
    for (const auto &[prefix, uri] : namespaces)
        if (prefix == name.substr(0, colon))
            return {uri, name.substr(colon + 1)};
    throw std::logic_error("Unknown ODF namespace");
}

bool is(pugi::xml_node node, std::string_view name) {
    return node.type() == pugi::node_element &&
           expandedName(node, node.name()) == expectedName(name);
}

bool namespaceDeclaration(std::string_view name) {
    return name == "xmlns" || name.starts_with("xmlns:");
}

pugi::xml_attribute attribute(pugi::xml_node node, std::string_view name) {
    const auto expected = expectedName(name);
    for (auto attr : node.attributes())
        if (!namespaceDeclaration(attr.name()) && expandedName(node, attr.name(), true) == expected)
            return attr;
    return {};
}

pugi::xml_node child(pugi::xml_node node, std::string_view name) {
    pugi::xml_node result;
    for (auto member : node.children())
        if (is(member, name)) {
            if (result)
                fail("Duplicate OpenDocument XML container");
            result = member;
        }
    return result;
}

void checkXmlCharacters(const std::u16string &text) {
    for (auto ch : text)
        if ((ch < 32 && ch != u'\t' && ch != u'\n' && ch != u'\r') || ch == 0xfffe || ch == 0xffff)
            fail("Invalid OpenDocument XML character");
}

bool xmlSpace(char16_t ch) {
    return ch == u' ' || ch == u'\t' || ch == u'\r' || ch == u'\n';
}

void checkXml(pugi::xml_node node, std::size_t depth, std::size_t &count) {
    if (depth > maxDepth || ++count > maxNodes)
        fail("OpenDocument XML structure exceeds supported limits");
    if (node.type() == pugi::node_doctype || node.type() == pugi::node_pi)
        fail("OpenDocument XML declarations of external content are unsupported");
    if (node.type() == pugi::node_pcdata || node.type() == pugi::node_cdata)
        checkXmlCharacters(utf16(node.value()));
    if (node.type() == pugi::node_element) {
        std::set<Name> attributes;
        std::set<std::string_view> declarations;
        std::size_t countAttributes = 0;
        for (auto attr : node.attributes()) {
            if (++countAttributes > 128)
                fail("Too many OpenDocument XML attributes");
            const std::string_view name(attr.name()), uri(attr.value());
            checkXmlCharacters(utf16(attr.value()));
            if (namespaceDeclaration(name)) {
                if (!declarations.insert(name).second || name == "xmlns:xmlns" ||
                    name == "xmlns:" ||
                    (name.starts_with("xmlns:") && (name.substr(6).find(':') != name.npos)) ||
                    (name.starts_with("xmlns:") && uri.empty()) || uri == xmlnsNamespace ||
                    ((name == "xmlns:xml") != (uri == xmlNamespace)))
                    fail("Invalid OpenDocument XML namespace declaration");
            } else if (!attributes.insert(expandedName(node, name, true)).second) {
                fail("Duplicate OpenDocument XML attribute");
            }
        }
        (void)expandedName(node, node.name());
    }
    for (auto member : node.children())
        checkXml(member, depth + 1, count);
}

pugi::xml_document parseXml(const std::string &bytes, std::string_view rootName) {
    checkXmlCharacters(utf16(bytes)); // Strict UTF-8, including rejection of embedded NULs.
    pugi::xml_document document;
    constexpr auto flags = pugi::parse_default | pugi::parse_ws_pcdata | pugi::parse_doctype |
                           pugi::parse_pi | pugi::parse_declaration;
    if (!document.load_buffer(bytes.data(), bytes.size(), flags, pugi::encoding_utf8))
        fail("Invalid OpenDocument XML");
    std::size_t count = 0;
    checkXml(document, 0, count);
    const auto root = child(document, rootName);
    if (!root || root != document.document_element())
        fail("Unexpected OpenDocument XML root or namespace");
    for (auto node = root.next_sibling(); node; node = node.next_sibling())
        if (node.type() == pugi::node_element)
            fail("Unexpected second OpenDocument XML root");
    return document;
}

void checkManifest(pugi::xml_node root, std::string_view mime, bool hasStyles) {
    std::map<std::string_view, std::string_view> entries;
    for (auto entry : root.children()) {
        if (entry.type() != pugi::node_element)
            continue;
        if (!is(entry, "manifest:file-entry"))
            fail("Unsupported OpenDocument manifest entry");
        const std::string_view path = attribute(entry, "manifest:full-path").value();
        const std::string_view type = attribute(entry, "manifest:media-type").value();
        if (path != "/")
            checkPath(path);
        if (!entries.emplace(path, type).second)
            fail("Duplicate OpenDocument manifest path");
        for (auto property : entry.children())
            if (property.type() == pugi::node_element)
                fail("OpenDocument manifest encryption or entry metadata is unsupported");
    }
    if (entries["/"] != mime || entries["content.xml"] != "text/xml" ||
        (hasStyles && entries["styles.xml"] != "text/xml") ||
        (!hasStyles && entries.contains("styles.xml")))
        fail("OpenDocument manifest disagrees with the ZIP package");
}

using Warnings = std::set<std::string>;
using Properties = std::map<std::string_view, std::string_view>;
constexpr auto formattingLoss = "Some OpenDocument formatting values or properties are omitted.";
constexpr auto namedLoss = "Named OpenDocument styles are applied as direct formatting.";
constexpr auto listLoss = "Some OpenDocument list items are imported without their list markers.";

void warnAttributes(pugi::xml_node node, std::initializer_list<std::string_view> supported,
                    Warnings &warnings);

std::optional<unsigned> unsignedAttribute(pugi::xml_attribute attr) {
    if (!attr)
        return std::nullopt;
    std::string_view value = attr.value();
    if (value.starts_with('+'))
        value.remove_prefix(1);
    unsigned result = 0;
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), result);
    if (error != std::errc{} || end != value.data() + value.size())
        return std::nullopt;
    return result;
}

std::optional<double> number(std::string_view value) {
    if (value.starts_with('+'))
        value.remove_prefix(1);
    double result = 0;
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), result,
                                              std::chars_format::fixed);
    if (error != std::errc{} || end != value.data() + value.size() || !std::isfinite(result))
        return std::nullopt;
    return result;
}

std::optional<double> points(std::string_view value) {
    constexpr std::array units{std::pair{"pt"sv, 1.0}, std::pair{"in"sv, 72.0},
                               std::pair{"cm"sv, 72.0 / 2.54}, std::pair{"mm"sv, 72.0 / 25.4},
                               std::pair{"pc"sv, 12.0}};
    for (const auto &[unit, scale] : units)
        if (value.ends_with(unit)) {
            if (const auto amount = number(value.substr(0, value.size() - unit.size())))
                return *amount * scale;
            return std::nullopt;
        }
    return value == "0" ? std::optional<double>(0) : std::nullopt;
}

std::optional<std::uint32_t> rgb(std::string_view value) {
    if (value.size() != 7 || value.front() != '#')
        return std::nullopt;
    std::uint32_t color = 0;
    const auto [end, error] = std::from_chars(value.data() + 1, value.data() + 7, color, 16);
    if (error != std::errc{} || end != value.data() + 7)
        return std::nullopt;
    return 0xff000000u | color;
}

constexpr std::array paragraphKeys{
    "fo:text-align"sv,     "fo:margin-left"sv,   "fo:margin-right"sv, "fo:text-indent"sv,
    "fo:margin-top"sv,     "fo:margin-bottom"sv, "fo:line-height"sv,  "fo:break-before"sv,
    "style:line-height-at-least"sv,
    "fo:keep-with-next"sv, "fo:keep-together"sv,
};
constexpr std::array textKeys{
    "fo:font-family"sv,
    "style:font-name"sv,
    "fo:font-size"sv,
    "fo:font-weight"sv,
    "fo:font-style"sv,
    "fo:color"sv,
    "fo:background-color"sv,
    "fo:letter-spacing"sv,
    "fo:text-transform"sv,
    "fo:font-variant"sv,
    "style:text-underline-style"sv,
    "style:text-underline-type"sv,
    "style:text-underline-width"sv,
    "style:text-line-through-style"sv,
    "style:text-position"sv,
};

template <std::size_t N>
void collect(Properties &properties, pugi::xml_node node,
             const std::array<std::string_view, N> &keys, Warnings &warnings) {
    for (auto attr : node.attributes()) {
        if (namespaceDeclaration(attr.name()))
            continue;
        const auto name = expandedName(node, attr.name(), true);
        const auto key = std::find_if(keys.begin(), keys.end(),
                                      [&](auto key) { return expectedName(key) == name; });
        if (key == keys.end())
            warnings.emplace(formattingLoss);
        else
            properties[*key] = attr.value();
    }
    for (auto item : node.children())
        if (item.type() == pugi::node_element)
            warnings.emplace(formattingLoss);
}

void overlay(Properties &into, const Properties &from) {
    for (const auto &[key, value] : from)
        into[key] = value;
}

void overlayParagraph(Properties &into, const Properties &from) {
    // An exact height or multiple and a minimum height are spellings of one property: either
    // in a child style replaces whichever its parent has.
    if (from.contains("fo:line-height") || from.contains("style:line-height-at-least")) {
        into.erase("fo:line-height");
        into.erase("style:line-height-at-least");
    }
    overlay(into, from);
}

void overlayCharacter(Properties &into, const Properties &from) {
    // Either spelling sets the face. A child font reference must replace a direct
    // family inherited from its parent, and vice versa.
    if (from.contains("style:font-name") || from.contains("fo:font-family")) {
        into.erase("style:font-name");
        into.erase("fo:font-family");
    }
    overlay(into, from);
}

std::string_view get(const Properties &properties, std::string_view key) {
    const auto value = properties.find(key);
    return value == properties.end() ? ""sv : value->second;
}

struct Rule {
    Properties paragraph, text;
    std::string_view parent;
    bool named = false; // Includes a named ancestor after resolution.
    bool resolved = false;
};

using ListStyle = std::array<std::optional<ListLevel>, listLevels>;

bool listLabelPart(std::u16string_view label) {
    for (std::size_t i = 0; i < label.size(); ++i) {
        const auto ch = label[i];
        if (ch < 32 || (ch == u'%' && i + 1 < label.size() && label[i + 1] >= u'1' &&
                        label[i + 1] <= u'9'))
            return false;
    }
    return true;
}

std::optional<ListLevel> readListLevel(pugi::xml_node node, unsigned level, Warnings &warnings) {
    const auto properties = child(node, "style:text-properties");
    // Label positions come from each paragraph's own indents.
    for (auto item : node.children())
        if (item.type() == pugi::node_element && !is(item, "style:list-level-properties"))
            warnings.emplace("OpenDocument list label formatting and layout are approximated.");
    if (is(node, "text:list-level-style-bullet")) {
        warnAttributes(node, {"text:level", "text:bullet-char", "text:style-name"}, warnings);
        const std::string_view value = attribute(node, "text:bullet-char").value();
        if (value.empty() || value.size() > 4)
            return std::nullopt;
        auto label = utf16(std::string(value));
        if (label == u"\uf0b7" && std::string_view(attribute(properties, "style:font-name").value()) == "Symbol")
            label = u"\u2022";
        if (!listLabelPart(label))
            return std::nullopt;
        return ListLevel{NumberFormat::Bullet, std::move(label), 1};
    }
    if (!is(node, "text:list-level-style-number"))
        return std::nullopt;

    warnAttributes(node, {"text:level", "text:style-name", "text:start-value",
                          "text:display-levels", "style:num-format", "style:num-prefix",
                          "style:num-suffix", "style:num-letter-sync"}, warnings);
    const std::string_view format = attribute(node, "style:num-format").value();
    NumberFormat number;
    if (format == "1")
        number = NumberFormat::Decimal;
    else if (format == "a")
        number = NumberFormat::LowerLetter;
    else if (format == "A")
        number = NumberFormat::UpperLetter;
    else if (format == "i")
        number = NumberFormat::LowerRoman;
    else if (format == "I")
        number = NumberFormat::UpperRoman;
    else if (format.empty())
        number = NumberFormat::None;
    else
        return std::nullopt;
    // Levels shown: this one and the levels above it, joined by ".".
    const auto display = attribute(node, "text:display-levels");
    const auto shown = display ? unsignedAttribute(display) : std::optional<unsigned>{1};
    if (!shown || !*shown || *shown > level)
        return std::nullopt;
    const auto start = attribute(node, "text:start-value");
    const auto value = start ? unsignedAttribute(start) : std::optional<unsigned>{1};
    if (!value || !*value || *value > 32767)
        return std::nullopt;
    const std::string_view prefix = attribute(node, "style:num-prefix").value();
    const std::string_view suffix = attribute(node, "style:num-suffix").value();
    if (prefix.size() + suffix.size() > 120)
        return std::nullopt;
    auto before = utf16(std::string(prefix));
    auto after = utf16(std::string(suffix));
    if (before.size() + after.size() > 30 || !listLabelPart(before) || !listLabelPart(after))
        return std::nullopt;
    if (number == NumberFormat::None)
        return ListLevel{number, before + after, *value};
    for (auto shownLevel = level + 1 - *shown; shownLevel <= level; ++shownLevel) {
        if (shownLevel != level + 1 - *shown)
            before += u'.';
        before += u'%';
        before += static_cast<char16_t>(u'0' + shownLevel);
    }
    before += after;
    return ListLevel{number, std::move(before), *value};
}

struct Styles {
    explicit Styles(Warnings &warnings) : warnings(warnings) {}

    Warnings &warnings;
    std::map<std::pair<std::string_view, std::string_view>, Rule> rules;
    std::map<std::string_view, std::string_view> fonts;
    std::map<std::string_view, ListStyle> lists;
    Rule paragraphDefaults, textDefaults;
    bool hasParagraphDefaults = false, hasTextDefaults = false;

    void addList(pugi::xml_node node) {
        warnAttributes(node, {"style:name", "style:display-name", "text:consecutive-numbering"},
                       warnings);
        const std::string_view name = attribute(node, "style:name").value();
        if (name.empty() || name.size() > 256 || lists.size() >= maxStyles)
            fail("Invalid or excessive OpenDocument list styles");
        ListStyle levels;
        const std::string_view consecutive = attribute(node, "text:consecutive-numbering").value();
        for (auto item : node.children()) {
            if (item.type() != pugi::node_element)
                continue;
            const auto level = unsignedAttribute(attribute(item, "text:level"));
            if (!level || !*level || *level > listLevels || levels[*level - 1] ||
                (*level > 1 && (consecutive == "true" || consecutive == "1"))) {
                warnings.emplace(listLoss);
                continue;
            }
            levels[*level - 1] = readListLevel(item, *level, warnings);
        }
        lists.insert_or_assign(name, std::move(levels));
    }

    void add(pugi::xml_node root, bool contentPart) {
        auto declarations = child(root, "office:font-face-decls");
        for (auto font : declarations.children()) {
            if (font.type() != pugi::node_element)
                continue;
            const std::string_view name = attribute(font, "style:name").value();
            const std::string_view family = attribute(font, "svg:font-family").value();
            if (!is(font, "style:font-face") || name.empty()) {
                warnings.emplace(formattingLoss);
                continue;
            }
            if (!family.empty()) {
                const auto [found, inserted] = fonts.emplace(name, family);
                if ((!inserted && found->second != family) || fonts.size() > maxStyles)
                    fail("Conflicting or excessive OpenDocument font declarations");
            }
            for (auto node : font.children())
                if (node.type() == pugi::node_element)
                    warnings.emplace("Embedded and external OpenDocument fonts are omitted.");
        }
        for (const auto containerName : {"office:styles", "office:automatic-styles"}) {
            const auto container = child(root, containerName);
            if (!contentPart && std::string_view(containerName) == "office:automatic-styles") {
                // These styles are local to styles.xml (page layouts and master-page content).
                if (std::ranges::any_of(container.children(), [](auto node) {
                        return node.type() == pugi::node_element;
                    }))
                    warnings.emplace(
                        "Some OpenDocument style or page layout definitions are omitted.");
                continue;
            }
            for (auto node : container.children()) {
                if (node.type() != pugi::node_element)
                    continue;
                if (is(node, "text:list-style")) {
                    addList(node);
                    continue;
                }
                const bool defaults = is(node, "style:default-style");
                const std::string_view family = attribute(node, "style:family").value();
                if ((!defaults && !is(node, "style:style")) ||
                    (family != "paragraph" && family != "text")) {
                    warnings.emplace(
                        "Some OpenDocument style or page layout definitions are omitted.");
                    continue;
                }
                Rule rule;
                rule.named = !defaults && std::string_view(containerName) == "office:styles";
                rule.parent = attribute(node, "style:parent-style-name").value();
                for (auto item : node.children()) {
                    if (is(item, "style:paragraph-properties") && family == "paragraph")
                        collect(rule.paragraph, item, paragraphKeys, warnings);
                    else if (is(item, "style:text-properties"))
                        collect(rule.text, item, textKeys, warnings);
                    else if (item.type() == pugi::node_element)
                        warnings.emplace(formattingLoss);
                }
                for (auto attr : node.attributes()) {
                    if (namespaceDeclaration(attr.name()))
                        continue;
                    const auto key = expandedName(node, attr.name(), true);
                    if (key != expectedName("style:name") && key != expectedName("style:family") &&
                        key != expectedName("style:display-name") &&
                        key != expectedName("style:parent-style-name"))
                        warnings.emplace(formattingLoss);
                }
                if (defaults) {
                    auto &seen = family == "paragraph" ? hasParagraphDefaults : hasTextDefaults;
                    if (seen || !rule.parent.empty())
                        fail("Invalid or duplicate OpenDocument default style");
                    seen = true;
                    (family == "paragraph" ? paragraphDefaults : textDefaults) = std::move(rule);
                    continue;
                }
                const std::string_view name = attribute(node, "style:name").value();
                if (name.empty() || name.size() > 256 || rule.parent.size() > 256 ||
                    rules.size() >= maxStyles ||
                    !rules.emplace(std::pair{family, name}, std::move(rule)).second)
                    fail("Invalid, duplicate or excessive OpenDocument styles");
            }
        }
    }

    const Rule *resolve(std::string_view family, std::string_view name, std::size_t depth = 0) {
        if (name.empty())
            return nullptr;
        if (depth >= maxDepth)
            fail("Cyclic or too deeply nested OpenDocument style inheritance");
        const auto found = rules.find({family, name});
        if (found == rules.end()) {
            warnings.emplace("An OpenDocument style reference could not be resolved.");
            return nullptr;
        }
        auto &rule = found->second;
        if (!rule.resolved) {
            if (const auto *parent = resolve(family, rule.parent, depth + 1)) {
                auto combined = *parent;
                overlayParagraph(combined.paragraph, rule.paragraph);
                overlayCharacter(combined.text, rule.text);
                combined.named |= rule.named;
                rule = std::move(combined);
            }
            rule.resolved = true;
        }
        if (rule.named)
            warnings.emplace(namedLoss);
        return &rule;
    }
};

template <class T>
void applyNumber(T &field, std::optional<T> value, T minimum, T maximum, Warnings &warnings) {
    if (value && *value >= minimum && *value <= maximum)
        field = *value;
    else
        warnings.emplace(formattingLoss);
}

void applyParagraph(Paragraph &p, const Properties &properties, Warnings &warnings) {
    for (const auto &[name, value] : properties) {
        if (name == "fo:text-align") {
            if (value == "left" || value == "start")
                p.alignment = Alignment::Left;
            else if (value == "right" || value == "end")
                p.alignment = Alignment::Right;
            else if (value == "center")
                p.alignment = Alignment::Center;
            else if (value == "justify")
                p.alignment = Alignment::Justify;
            else
                warnings.emplace(formattingLoss);
        } else if (name == "fo:margin-left") {
            applyNumber(p.indentLeft, points(value), 0.0, 360.0, warnings);
        } else if (name == "fo:margin-right") {
            applyNumber(p.indentRight, points(value), 0.0, 360.0, warnings);
        } else if (name == "fo:text-indent") {
            applyNumber(p.indentFirstLine, points(value), -360.0, 360.0, warnings);
        } else if (name == "fo:margin-top") {
            applyNumber(p.spaceBefore, points(value), 0.0, 200.0, warnings);
        } else if (name == "fo:margin-bottom") {
            applyNumber(p.spaceAfter, points(value), 0.0, 200.0, warnings);
        } else if (name == "fo:line-height") {
            if (value == "normal")
                p.setLineMultiple(1);
            else if (value.ends_with('%')) {
                auto ratio = number(value.substr(0, value.size() - 1));
                if (ratio)
                    *ratio /= 100;
                p.lineHeight = {};
                applyNumber(p.lineSpacing, ratio, 1.0, 3.0, warnings);
            } else if (const auto height = points(value); height && *height > 0 && *height <= 1584) {
                p.setLineHeight(LineRule::Exactly, *height);
            } else {
                warnings.emplace(formattingLoss);
            }
        } else if (name == "style:line-height-at-least") {
            if (const auto height = points(value); height && *height > 0 && *height <= 1584)
                p.setLineHeight(LineRule::AtLeast, *height);
            else
                warnings.emplace(formattingLoss);
        } else if (name == "fo:break-before" || name == "fo:keep-with-next" ||
                   name == "fo:keep-together") {
            auto &flag = name == "fo:break-before"     ? p.pageBreakBefore
                         : name == "fo:keep-with-next" ? p.keepWithNext
                                                       : p.keepLines;
            if (value == "auto")
                flag = false;
            else if (value == (name == "fo:break-before" ? "page" : "always"))
                flag = true;
            else
                warnings.emplace(formattingLoss);
        }
    }
    if (p.indentFirstLine < -p.indentLeft) {
        p.indentFirstLine = -p.indentLeft;
        warnings.emplace(formattingLoss);
    }
}

void applyCharacter(CharacterStyle &style, const Properties &properties, Styles &styles) {
    auto &warnings = styles.warnings;
    auto onOff = [&](bool &field, std::string_view value, std::string_view on,
                     std::string_view off) {
        if (value == on || value == off)
            field = value == on;
        else
            warnings.emplace(formattingLoss);
    };
    auto family = get(properties, "fo:font-family");
    if (family.empty()) {
        if (const auto name = get(properties, "style:font-name"); !name.empty()) {
            const auto font = styles.fonts.find(name);
            if (font == styles.fonts.end())
                warnings.emplace(formattingLoss);
            else {
                family = font->second;
                if (family.size() >= 2 && (family.front() == '\'' || family.front() == '"') &&
                    family.front() == family.back())
                    family = family.substr(1, family.size() - 2);
            }
        }
    }
    if (!family.empty()) {
        if (family.size() <= 256 && family.find_first_of("\r\n\t") == family.npos)
            style.family = family;
        else
            warnings.emplace(formattingLoss);
    }
    for (const auto &[name, value] : properties) {
        if (name == "fo:font-size")
            applyNumber(style.size, points(value), 1.0, 200.0, warnings);
        else if (name == "fo:letter-spacing")
            applyNumber(style.spacing, value == "normal" ? std::optional<double>(0) : points(value),
                        -1584.0, 1584.0, warnings);
        else if (name == "fo:font-weight")
            onOff(style.bold, value, "bold", "normal");
        else if (name == "fo:font-style")
            onOff(style.italic, value, "italic", "normal");
        else if (name == "fo:color" || name == "fo:background-color") {
            if (name == "fo:background-color" && value == "transparent")
                style.highlight = 0;
            else if (const auto color = rgb(value))
                (name == "fo:color" ? style.color : style.highlight) = *color;
            else
                warnings.emplace(formattingLoss);
        } else if (name == "fo:text-transform")
            onOff(style.caps, value, "uppercase", "none");
        else if (name == "fo:font-variant")
            onOff(style.smallCaps, value, "small-caps", "normal");
        else if (name == "style:text-line-through-style")
            onOff(style.strike, value, "solid", "none");
        else if (name == "style:text-position") {
            if (value == "super 58%" || value == "super")
                style.baseline = TextBaseline::Superscript;
            else if (value == "sub 58%" || value == "sub")
                style.baseline = TextBaseline::Subscript;
            else if (value == "0% 100%" || value == "0%")
                style.baseline = TextBaseline::Normal;
            else
                warnings.emplace(formattingLoss);
        }
    }
    const auto line = get(properties, "style:text-underline-style");
    const auto type = get(properties, "style:text-underline-type");
    const auto width = get(properties, "style:text-underline-width");
    if (!line.empty() || !type.empty() || !width.empty()) {
        if (!line.empty())
            style.underline = line != "none";
        if (type == "none")
            style.underline = false;
        if (!line.empty() || !style.underline ||
            (type == "single" && style.underlineStyle == UnderlineStyle::Double))
            style.underlineStyle = UnderlineStyle::Single;
        if (style.underline) {
            if (type == "double")
                style.underlineStyle = UnderlineStyle::Double;
            else if (line == "dotted")
                style.underlineStyle = UnderlineStyle::Dotted;
            else if (line == "dash")
                style.underlineStyle = UnderlineStyle::Dashed;
            else if (line == "wave")
                style.underlineStyle = UnderlineStyle::Wavy;
            else if (width == "bold")
                style.underlineStyle = UnderlineStyle::Thick;
            if ((!line.empty() && line != "dotted" && line != "dash" && line != "solid" &&
                 line != "wave") ||
                (!type.empty() && type != "single" && type != "double") ||
                (!width.empty() && width != "auto" && width != "bold") ||
                (type == "double" && line != "solid" && !line.empty()) ||
                (width == "bold" && (type == "double" || (line != "solid" && !line.empty()))))
                warnings.emplace(formattingLoss);
        }
    }
}

void warnAttributes(pugi::xml_node node, std::initializer_list<std::string_view> supported,
                    Warnings &warnings) {
    for (auto attr : node.attributes()) {
        if (namespaceDeclaration(attr.name()))
            continue;
        const auto name = expandedName(node, attr.name(), true);
        if (std::none_of(supported.begin(), supported.end(),
                         [&](auto key) { return name == expectedName(key); }))
            warnings.emplace("Some OpenDocument content attributes are omitted.");
    }
}

bool safeLink(const std::string &target) {
    if (!externalLink(target) || target.find('\\') != target.npos)
        return false;
    try {
        validateLink(target);
        checkXmlCharacters(utf16(target));
        return true;
    } catch (const std::invalid_argument &) {
        return false;
    }
}

struct InlineFormat {
    CharacterStyle style;
    std::string link;
};

struct ListMarker {
    ListKind kind = ListKind::None;
    std::uint64_t id = 0;
    std::uint8_t level = 0;
};

struct Importer {
    Warnings warnings;
    Styles styles{warnings};
    Document document;
    std::size_t textUnits = 0, runs = 0, contentVisits = 0, pictureBytes = 0;
    bool omittedBlock = false;
    const Parts *parts = nullptr; // the package, for its pictures

    struct ListInstance {
        std::string_view style;
        std::size_t index;
    };
    std::optional<ListInstance> precedingList;
    std::map<std::string_view, ListInstance> namedLists;

    void visitContent() {
        if (++contentVisits > maxNodes)
            fail("Expanded OpenDocument content exceeds the XML structure limit");
    }

    static bool nonWhitespaceText(pugi::xml_node node) {
        return (node.type() == pugi::node_pcdata || node.type() == pugi::node_cdata) &&
               !std::ranges::all_of(utf16(node.value()), xmlSpace);
    }

    static std::size_t repeatCount(pugi::xml_node node, const char *name, std::size_t limit) {
        const auto count = attribute(node, name);
        if (!count)
            return limit ? 1 : 0;
        const std::string_view value = count.value();
        std::size_t result = 0;
        const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), result);
        return error == std::errc{} && end == value.data() + value.size() && result <= limit
                   ? result : 0;
    }

    struct InlineReader {
        Importer &import;
        Paragraph paragraph;
        const InlineFormat base;
        std::optional<InlineFormat> pendingSpace;
        bool seenContent = false;

        void append(std::u16string text, const InlineFormat &format) {
            if (text.size() > maxText - import.textUnits)
                fail("OpenDocument editable text exceeds 4 Mi UTF-16 units");
            import.textUnits += text.size();
            auto &out = paragraph.runs;
            if (!out.empty() && !out.back().atom() && out.back().style == format.style &&
                out.back().link == format.link) {
                out.back().appendText(text);
            } else {
                if (++import.runs > maxRuns)
                    fail("Too many OpenDocument text runs");
                out.emplace_back(std::move(text), format.style);
                out.back().direct = AllCharacterFields;
                out.back().link = format.link;
            }
        }

        void emit(std::u16string text, const InlineFormat &format) {
            if (pendingSpace) {
                append(u" ", *pendingSpace);
                pendingSpace.reset();
            }
            append(std::move(text), format);
            seenContent = true;
        }

        void finishParagraph() {
            if (import.document.paragraphs.size() >= maxParagraphs)
                fail("Too many OpenDocument paragraphs");
            if (paragraph.runs.empty())
                append({}, base);
            paragraph.id = import.document.allocateId();
            import.document.paragraphs.push_back(std::move(paragraph));
        }

        void text(const std::u16string &value, const InlineFormat &format) {
            for (std::size_t start = 0; start < value.size();) {
                if (xmlSpace(value[start])) {
                    if (seenContent && !pendingSpace)
                        pendingSpace = format;
                    ++start;
                } else {
                    auto end = start + 1;
                    while (end < value.size() && !xmlSpace(value[end]))
                        ++end;
                    emit(value.substr(start, end - start), format);
                    start = end;
                }
            }
        }

        void atom(Run run) {
            if (pendingSpace) {
                append(u" ", *pendingSpace);
                pendingSpace.reset();
            }
            if (++import.runs > maxRuns)
                fail("Too many OpenDocument text runs");
            paragraph.runs.push_back(std::move(run));
            paragraph.runs.back().direct = AllCharacterFields;
            seenContent = true;
        }

        // A footnote or endnote: Wordforge keeps its text as one line, so its paragraphs,
        // tabs and line breaks become single spaces.
        void note(pugi::xml_node node, const InlineFormat &format) {
            const std::string_view kind = attribute(node, "text:note-class").value();
            std::u16string text;
            const auto collect = [&](auto &self, pugi::xml_node at) -> void {
                for (auto item : at.children()) {
                    import.visitContent();
                    if (item.type() == pugi::node_pcdata || item.type() == pugi::node_cdata)
                        text += utf16(item.value());
                    else if (is(item, "text:s") || is(item, "text:tab") || is(item, "text:line-break"))
                        text += u' ';
                    else if (item.type() == pugi::node_element)
                        self(self, item);
                }
            };
            for (auto block : child(node, "text:note-body").children())
                if (block.type() == pugi::node_element) {
                    text += u' ';
                    collect(collect, block);
                }
            std::u16string collapsed;
            for (const auto ch : text)
                if (!(xmlSpace(ch) || ch < 32) )
                    collapsed += ch;
                else if (!collapsed.empty() && collapsed.back() != u' ')
                    collapsed += u' ';
            while (!collapsed.empty() && collapsed.back() == u' ')
                collapsed.pop_back();
            text = std::move(collapsed);
            if (text.size() > maxText - import.textUnits)
                fail("OpenDocument editable text exceeds 4 Mi UTF-16 units");
            try {
                validateFootnoteText(text);
            } catch (const std::exception &) {
                import.warnings.emplace("An OpenDocument note that is too long was omitted.");
                return;
            }
            import.textUnits += text.size();
            const auto id = import.document.allocateId();
            import.document.footnotes.push_back({id, std::move(text)});
            atom(Run::fromNote({id, kind == "endnote"}, format.style));
        }

        // An inline PNG picture (draw:frame with draw:image) from the package's Pictures folder.
        void picture(pugi::xml_node frame, const InlineFormat &format) {
            auto &warnings = import.warnings;
            const auto image = child(frame, "draw:image");
            const std::string href = attribute(image, "xlink:href").value();
            const auto found = import.parts ? import.parts->find(href) : Parts::const_iterator{};
            if (!import.parts || found == import.parts->end()) {
                warnings.emplace("OpenDocument pictures outside the package were omitted.");
                return;
            }
            const auto &png = found->second;
            if (png.size() < 24 || png.compare(0, 8, std::string("\x89PNG\r\n\x1a\n", 8)) != 0) {
                warnings.emplace("OpenDocument pictures other than PNG were omitted.");
                return;
            }
            const auto dimension = [&](std::size_t offset) {
                std::uint32_t value = 0;
                for (auto index = offset; index < offset + 4; ++index)
                    value = (value << 8) | static_cast<unsigned char>(png[index]);
                return value;
            };
            auto resource = std::make_shared<ImageResource>(ImageResource{dimension(16), dimension(20), png});
            try {
                validateImageResource(*resource);
            } catch (const std::exception &) {
                warnings.emplace("An OpenDocument picture larger than the preview limits was omitted.");
                return;
            }
            if (png.size() > maxPictures - import.pictureBytes) {
                warnings.emplace("OpenDocument pictures beyond the 64 MiB document limit were omitted.");
                return;
            }
            import.pictureBytes += png.size();
            const std::string_view anchor = attribute(frame, "text:anchor-type").value();
            if (!anchor.empty() && anchor != "as-char")
                warnings.emplace("Anchored OpenDocument pictures are shown inline.");
            double width = length(attribute(frame, "svg:width").value());
            double height = length(attribute(frame, "svg:height").value());
            if (!(width >= 1 && height >= 1)) {
                width = resource->pixelWidth * 0.75;
                height = resource->pixelHeight * 0.75;
            }
            const auto fit = std::min({1.0, import.document.page.contentWidth() / width, 2880 / height});
            std::string description = child(frame, "svg:desc").child_value();
            if (description.empty())
                description = attribute(frame, "draw:name").value();
            if (description.size() > 4096)
                description.resize(4096);
            for (auto &ch : description)
                if (static_cast<unsigned char>(ch) < 32)
                    ch = ' ';
            const auto id = import.document.allocateId();
            import.document.images[id] = std::move(resource);
            atom(Run::fromImage({id, std::max(1.0, width * fit), std::max(1.0, height * fit), description},
                                format.style));
        }

        // An OpenDocument length in points (pt, in, cm, mm, pc, px); 0 if unreadable.
        static double length(std::string_view value) {
            double number = 0;
            const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), number);
            if (error != std::errc{} || !std::isfinite(number))
                return 0;
            const std::string_view unit(end, static_cast<std::size_t>(value.data() + value.size() - end));
            static constexpr std::pair<std::string_view, double> units[]{
                {"pt", 1}, {"in", 72}, {"cm", 72 / 2.54}, {"mm", 72 / 25.4}, {"pc", 12}, {"px", 0.75}};
            for (const auto &[name, scale] : units)
                if (unit == name)
                    return number * scale;
            return 0;
        }

        void read(pugi::xml_node node, const InlineFormat &format) {
            auto &warnings = import.warnings;
            for (auto item : node.children()) {
                import.visitContent();
                if (item.type() == pugi::node_pcdata || item.type() == pugi::node_cdata) {
                    text(utf16(item.value()), format);
                } else if (is(item, "text:span")) {
                    warnAttributes(item, {"text:style-name"}, warnings);
                    auto span = format;
                    if (const auto *rule = import.styles.resolve(
                            "text", attribute(item, "text:style-name").value())) {
                        auto properties = import.styles.textDefaults.text;
                        overlayCharacter(properties, rule->text);
                        applyCharacter(span.style, properties, import.styles);
                    }
                    read(item, span);
                } else if (is(item, "text:a")) {
                    warnAttributes(item,
                                   {"xlink:href", "xlink:type", "xlink:show", "xlink:actuate"},
                                   warnings);
                    auto link = format;
                    link.link = attribute(item, "xlink:href").value();
                    const auto type = attribute(item, "xlink:type");
                    const auto show = attribute(item, "xlink:show");
                    const auto actuate = attribute(item, "xlink:actuate");
                    if (!format.link.empty() || !safeLink(link.link) ||
                        (type && std::string_view(type.value()) != "simple") ||
                        (show && std::string_view(show.value()) != "replace" &&
                         std::string_view(show.value()) != "new") ||
                        (actuate && std::string_view(actuate.value()) != "onRequest")) {
                        warnings.emplace("Hyperlink targets outside the supported web and mail "
                                         "subset are omitted.");
                        link.link.clear();
                    }
                    read(item, link);
                } else if (is(item, "text:s")) {
                    warnAttributes(item, {"text:c"}, warnings);
                    std::size_t spaces = 1;
                    if (const auto count = attribute(item, "text:c")) {
                        std::string_view value(count.value());
                        if (value.starts_with('+'))
                            value.remove_prefix(1);
                        const auto [end, error] =
                            std::from_chars(value.data(), value.data() + value.size(), spaces);
                        if (error != std::errc{} || end != value.data() + value.size() || !spaces ||
                            spaces > maxText - import.textUnits)
                            fail("Invalid or excessive OpenDocument space count");
                    }
                    if (item.first_child())
                        fail("Unexpected content inside an OpenDocument space element");
                    emit(std::u16string(spaces, u' '), format);
                } else if (is(item, "text:tab")) {
                    warnAttributes(item, {}, warnings);
                    if (item.first_child())
                        fail("Unexpected content inside an OpenDocument tab element");
                    emit(u"\t", format);
                } else if (is(item, "text:line-break")) {
                    warnAttributes(item, {}, warnings);
                    if (item.first_child())
                        fail("Unexpected content inside an OpenDocument line break");
                    warnings.emplace("OpenDocument line breaks are converted to paragraph breaks.");
                    Paragraph next;
                    static_cast<ParagraphFormat &>(next) = paragraph;
                    next.direct = paragraph.direct;
                    next.style = paragraph.style;
                    next.cell = paragraph.cell;
                    next.pageBreakBefore = false;
                    next.list = ListKind::None;
                    next.listId = 0;
                    next.listLevel = 0;
                    next.runs.clear();
                    if (pendingSpace) {
                        append(u" ", *pendingSpace);
                        pendingSpace.reset();
                    }
                    finishParagraph();
                    paragraph = std::move(next);
                    seenContent = true; // Collapsing whitespace spans the original paragraph.
                } else if (is(item, "text:page-number") || is(item, "text:page-count") ||
                           is(item, "text:date") || is(item, "text:time")) {
                    warnings.emplace(
                        "Some OpenDocument fields are imported as their displayed text.");
                    read(item, format);
                } else if (is(item, "text:soft-page-break")) {
                    // Cached pagination is recomputed by Wordforge.
                } else if (is(item, "text:note")) {
                    note(item, format);
                } else if (is(item, "draw:frame") && child(item, "draw:image")) {
                    picture(item, format);
                } else if (item.type() == pugi::node_element) {
                    warnings.emplace("Unsupported OpenDocument inline content is omitted, "
                                     "including objects, notes, bookmarks or change markers.");
                }
            }
        }
    };

    void addParagraph(pugi::xml_node node, std::optional<TableCell> cell = {},
                      ListMarker marker = {}) {
        const bool heading = is(node, "text:h");
        warnAttributes(node, {"text:style-name", "text:outline-level"}, warnings);
        Paragraph p;
        p.cell = cell;
        p.list = marker.kind;
        p.listId = marker.id;
        p.listLevel = marker.level;
        p.runs.clear();
        p.direct = AllParagraphFields;
        p.spaceAfter = 0;
        p.setLineMultiple(1);
        if (heading) {
            const std::string_view level = attribute(node, "text:outline-level").value();
            if (level == "1" || level.empty())
                p.style = "Heading1";
            else if (level == "2")
                p.style = "Heading2";
            else
                warnings.emplace("OpenDocument outline levels above 2 or unknown levels are "
                                 "imported as ordinary paragraphs.");
        }

        Properties paragraph = styles.paragraphDefaults.paragraph;
        Properties character = styles.paragraphDefaults.text;
        if (const auto *rule =
                styles.resolve("paragraph", attribute(node, "text:style-name").value())) {
            overlayParagraph(paragraph, rule->paragraph);
            overlayCharacter(character, rule->text);
        }
        applyParagraph(p, paragraph, warnings);
        if (p.list != ListKind::None) {
            // OpenDocument (like Word) puts the label at margin-left + text-indent and the text
            // at margin-left; Wordforge puts the label at indentLeft + indentFirstLine and the
            // text 18 pt after indentLeft.
            const double labelAt = p.indentLeft + p.indentFirstLine;
            p.indentLeft = std::max(0.0, p.indentLeft - 18);
            p.indentFirstLine = std::max(-p.indentLeft, labelAt - p.indentLeft);
        }
        if (cell && p.pageBreakBefore) {
            warnings.emplace("OpenDocument page breaks in table cells are omitted.");
            p.pageBreakBefore = false;
        }
        InlineFormat base;
        base.style.color = 0xff000000u;
        applyCharacter(base.style, character, styles);
        InlineReader reader{*this, std::move(p), std::move(base), {}, false};
        reader.read(node, reader.base);
        reader.finishParagraph();
    }

    void addListItems(pugi::xml_node list, std::optional<ListInstance> instance, std::size_t level) {
        const auto styleName = attribute(list, "text:style-name");
        if (level) {
            warnAttributes(list, {"text:style-name", "xml:id"}, warnings);
            if (styleName && instance && styleName.value() != instance->style)
                instance.reset();
        }
        for (auto item : list.children()) {
            visitContent();
            const bool header = is(item, "text:list-header");
            if (!header && !is(item, "text:list-item")) {
                if (item.type() == pugi::node_element || nonWhitespaceText(item))
                    warnings.emplace("Unsupported OpenDocument list content is omitted.");
                continue;
            }
            warnAttributes(item, {"xml:id"}, warnings);
            ListMarker marker;
            if (!header && instance && level < listLevels &&
                !attribute(item, "text:style-override")) {
                const auto &definition = document.lists[instance->index];
                if (const auto &format = styles.lists.at(instance->style)[level]) {
                    marker = {format->format == NumberFormat::Bullet ? ListKind::Bullet
                                                                    : ListKind::Decimal,
                              definition.id, static_cast<std::uint8_t>(level)};
                }
            }
            bool first = !header;
            for (auto block : item.children()) {
                visitContent();
                if (is(block, "text:p") || is(block, "text:h")) {
                    if (first && marker.kind == ListKind::None)
                        warnings.emplace(listLoss);
                    addParagraph(block, {}, first ? marker : ListMarker{});
                    first = false;
                } else if (is(block, "text:list")) {
                    addListItems(block, instance, level + 1);
                    first = false;
                } else if (!is(block, "text:soft-page-break") &&
                           (block.type() == pugi::node_element || nonWhitespaceText(block))) {
                    warnings.emplace("Unsupported OpenDocument list content is omitted.");
                }
            }
        }
    }

    void addList(pugi::xml_node node) {
        warnAttributes(node, {"text:style-name", "text:continue-numbering", "text:continue-list",
                              "xml:id"}, warnings);
        const std::string_view name = attribute(node, "text:style-name").value();
        const auto style = styles.lists.find(name);
        std::optional<ListInstance> instance;
        if (style != styles.lists.end()) {
            if (const auto reference = attribute(node, "text:continue-list")) {
                const auto found = namedLists.find(reference.value());
                if (found != namedLists.end() && found->second.style == name)
                    instance = found->second;
                else
                    warnings.emplace("An OpenDocument list continuation could not be resolved.");
            } else {
                const std::string_view value = attribute(node, "text:continue-numbering").value();
                if ((value == "true" || value == "1") && precedingList && precedingList->style == name)
                    instance = precedingList;
            }
            if (!instance) {
                if (document.lists.size() >= maxStyles)
                    fail("Too many OpenDocument list instances");
                instance = ListInstance{name, document.lists.size()};
                ListDefinition definition;
                definition.id = document.allocateId();
                for (std::size_t i = 0; i < listLevels; ++i)
                    if (style->second[i])
                        definition.levels[i] = *style->second[i];
                document.lists.push_back(std::move(definition));
            }
            if (const auto id = attribute(node, "xml:id"); id &&
                !namedLists.emplace(id.value(), *instance).second)
                fail("Duplicate OpenDocument list identifier");
        }
        precedingList = instance;
        addListItems(node, instance, 0);
    }

    bool cellParagraphs(pugi::xml_node parent, std::optional<TableCell> cell = {}) {
        const bool list = is(parent, "text:list");
        for (auto block : parent.children()) {
            if (cell)
                visitContent();
            if (nonWhitespaceText(block))
                return false;
            if (block.type() != pugi::node_element)
                continue;
            if (list) {
                if ((!is(block, "text:list-item") && !is(block, "text:list-header")) ||
                    !cellParagraphs(block, cell))
                    return false;
            } else if (is(block, "text:p") || is(block, "text:h")) {
                if (cell)
                    addParagraph(block, cell);
            } else if (is(block, "text:list")) {
                if (cell)
                    warnings.emplace("OpenDocument list items in table cells are imported as "
                                     "paragraphs without their numbering or bullets.");
                if (!cellParagraphs(block, cell))
                    return false;
            } else {
                return false;
            }
        }
        return true;
    }

    bool addTable(pugi::xml_node node) {
        // Preflight the entire grid before appending anything to the document. The native
        // model requires a rectangular grid and a paragraph in each cell.
        Table table;
        using Row = std::vector<pugi::xml_node>;
        std::vector<Row> rows;
        auto addRow = [&](pugi::xml_node row) {
            if (!is(row, "table:table-row"))
                return false;
            const auto repeat = repeatCount(row, "table:number-rows-repeated", 1000 - rows.size());
            if (!repeat)
                return false;
            warnAttributes(row, {"table:number-rows-repeated"}, warnings);
            Row cells;
            for (auto cell : row.children()) {
                if (nonWhitespaceText(cell))
                    return false;
                if (cell.type() != pugi::node_element)
                    continue;
                const bool covered = is(cell, "table:covered-table-cell");
                if ((!covered && !is(cell, "table:table-cell")) ||
                    attribute(cell, "table:number-matrix-rows-spanned") ||
                    attribute(cell, "table:number-matrix-columns-spanned"))
                    return false;
                const auto count = repeatCount(cell, "table:number-columns-repeated",
                                               10 - cells.size());
                if (!count)
                    return false;
                if (covered)
                    warnAttributes(cell, {"table:number-columns-repeated"}, warnings);
                else
                    warnAttributes(cell, {"table:number-columns-repeated", "table:number-rows-spanned",
                                          "table:number-columns-spanned"}, warnings);
                if (!cellParagraphs(cell))
                    return false;
                cells.insert(cells.end(), count, cell);
            }
            if (cells.empty() || (!rows.empty() && table.columns != cells.size()))
                return false;
            table.columns = cells.size();
            rows.insert(rows.end(), repeat, cells);
            return true;
        };

        warnAttributes(node, {"table:name"}, warnings);
        bool headerSeen = false;
        for (auto item : node.children()) {
            if (nonWhitespaceText(item))
                return false;
            if (item.type() != pugi::node_element)
                continue;
            if (is(item, "table:table-column")) {
                warnAttributes(item, {"table:number-columns-repeated"}, warnings);
            } else if (is(item, "table:table-columns")) {
                warnAttributes(item, {}, warnings);
                for (auto column : item.children()) {
                    if (is(column, "table:table-column"))
                        warnAttributes(column, {"table:number-columns-repeated"}, warnings);
                    else if (nonWhitespaceText(column) || column.type() == pugi::node_element)
                        return false;
                }
            } else if (is(item, "table:table-header-rows") || is(item, "table:table-rows")) {
                const bool header = is(item, "table:table-header-rows");
                if (header && (headerSeen || !rows.empty()))
                    return false;
                warnAttributes(item, {}, warnings);
                for (auto row : item.children())
                    if (nonWhitespaceText(row) || (row.type() == pugi::node_element && !addRow(row)))
                        return false;
                if (header) {
                    headerSeen = true;
                    table.headerRows = rows.size();
                }
            } else if (!addRow(item)) {
                return false;
            }
        }
        if (rows.empty())
            return false;
        table.rows = rows.size();
        std::vector<bool> covered(table.rows * table.columns);
        for (std::size_t row = 0; row < table.rows; ++row) {
            for (std::size_t column = 0; column < table.columns; ++column) {
                const auto slot = row * table.columns + column;
                const auto node = rows[row][column];
                if (covered[slot] != is(node, "table:covered-table-cell"))
                    return false;
                if (covered[slot])
                    continue;
                const auto height = repeatCount(node, "table:number-rows-spanned", table.rows - row);
                const auto width = repeatCount(node, "table:number-columns-spanned",
                                               table.columns - column);
                if (!height || !width)
                    return false;
                if (height == 1 && width == 1)
                    continue;
                table.merges.push_back({row, column, height, width});
                for (std::size_t r = row; r < row + height; ++r) {
                    for (std::size_t c = column; c < column + width; ++c) {
                        const auto index = r * table.columns + c;
                        if (covered[index])
                            return false;
                        covered[index] = index != slot;
                    }
                }
            }
        }
        warnings.emplace("OpenDocument table geometry and cell formatting are approximated.");
        finishTableBlock();
        table.id = document.allocateId();
        for (std::size_t row = 0; row < table.rows; ++row) {
            for (std::size_t column = 0; column < table.columns; ++column) {
                const auto first = document.paragraphs.size();
                const TableCell cell{table.id, row, column};
                cellParagraphs(rows[row][column], cell);
                if (document.paragraphs.size() == first)
                    addParagraph({}, cell);
            }
        }
        document.tables.push_back(std::move(table));
        return true;
    }

    void finishTableBlock() {
        if (!document.paragraphs.empty() && document.paragraphs.back().cell)
            addParagraph({});
    }

    void addBody(pugi::xml_node root) {
        const auto body = child(root, "office:body");
        const auto text = child(body, "office:text");
        if (!text)
            fail("OpenDocument content is missing its text body");
        for (auto node : body.children())
            if (node.type() == pugi::node_element && node != text)
                fail("OpenDocument body contains conflicting document types");
        warnAttributes(text, {}, warnings);
        document.paragraphs.clear();
        document.nextId = 1;
        for (auto node : text.children()) {
            if (is(node, "text:p") || is(node, "text:h")) {
                addParagraph(node);
            } else if (is(node, "text:list")) {
                addList(node);
            } else if (is(node, "text:soft-page-break") ||
                       (is(node, "table:table") && addTable(node))) {
                continue;
            } else if (node.type() == pugi::node_element) {
                omittedBlock = true;
                if (is(node, "table:table"))
                    warnings.emplace("OpenDocument tables and their contents are omitted.");
                else
                    warnings.emplace("Unsupported OpenDocument blocks are omitted, including "
                                     "sections, indexes or tracked change definitions.");
            } else if (nonWhitespaceText(node)) {
                fail("Unexpected text outside an OpenDocument paragraph");
            }
        }
        finishTableBlock();
        if (document.paragraphs.empty()) {
            if (omittedBlock)
                fail("OpenDocument body contains no supported paragraphs");
            document.paragraphs.push_back(Paragraph{document.allocateId()});
        }
    }
};

void warnRootContent(pugi::xml_node root, Warnings &warnings) {
    for (auto node : root.children()) {
        if (node.type() == pugi::node_element && !is(node, "office:font-face-decls") &&
            !is(node, "office:styles") && !is(node, "office:automatic-styles") &&
            !is(node, "office:body"))
            warnings.emplace("Some OpenDocument page layouts, headers, footers or document "
                             "definitions are omitted.");
    }
}

std::string decimal(double value) {
    char buffer[128];
    const auto [end, error] =
        std::to_chars(buffer, buffer + sizeof(buffer), value, std::chars_format::fixed);
    if (error != std::errc{})
        fail("OpenDocument formatting value cannot be serialized");
    return {buffer, end};
}

std::string colorText(std::uint32_t color) {
    constexpr std::string_view digits = "0123456789abcdef";
    std::string result = "#000000";
    for (std::size_t i = 6; i > 0; --i, color >>= 4)
        result[i] = digits[color & 0xf];
    return result;
}

using Attributes = std::vector<std::pair<const char *, std::string>>;

void writeAttributes(pugi::xml_node node, const Attributes &properties) {
    for (const auto &[name, value] : properties)
        node.append_attribute(name).set_value(value.c_str());
}

Attributes paragraphAttributes(const Paragraph &p) {
    constexpr std::array alignments{"left", "center", "right", "justify"};
    // A list paragraph's label sits at margin-left + text-indent and its text at margin-left.
    const double listed = p.list != ListKind::None ? 18 : 0;
    return {
        {"fo:text-align", alignments[static_cast<std::size_t>(p.alignment)]},
        {"fo:margin-left", decimal(p.indentLeft + listed) + "pt"},
        {"fo:margin-right", decimal(p.indentRight) + "pt"},
        {"fo:text-indent", decimal(p.indentFirstLine - listed) + "pt"},
        {"fo:margin-top", decimal(p.spaceBefore) + "pt"},
        {"fo:margin-bottom", decimal(p.spaceAfter) + "pt"},
        p.lineHeight.rule == LineRule::Multiple
            ? Attributes::value_type{"fo:line-height", decimal(p.lineSpacing * 100) + "%"}
        : p.lineHeight.rule == LineRule::Exactly
            ? Attributes::value_type{"fo:line-height", decimal(p.lineHeight.points()) + "pt"}
            : Attributes::value_type{"style:line-height-at-least",
                                     decimal(p.lineHeight.points()) + "pt"},
        {"fo:break-before", p.pageBreakBefore ? "page" : "auto"},
        {"fo:keep-with-next", p.keepWithNext ? "always" : "auto"},
        {"fo:keep-together", p.keepLines ? "always" : "auto"},
    };
}

Attributes characterAttributes(const CharacterStyle &style) {
    constexpr std::array underline{"solid", "solid", "solid", "dotted", "dash", "wave"};
    constexpr std::array baseline{"0% 100%", "super 58%", "sub 58%"};
    return {
        {"fo:font-family", style.family},
        {"fo:font-size", decimal(style.size) + "pt"},
        {"fo:font-weight", style.bold ? "bold" : "normal"},
        {"fo:font-style", style.italic ? "italic" : "normal"},
        {"fo:color", colorText(style.color)},
        {"fo:background-color", style.highlight ? colorText(style.highlight) : "transparent"},
        {"fo:letter-spacing", decimal(style.spacing) + "pt"},
        {"fo:text-transform", style.caps ? "uppercase" : "none"},
        {"fo:font-variant", style.smallCaps ? "small-caps" : "normal"},
        {"style:text-underline-style",
         style.underline ? underline[static_cast<std::size_t>(style.underlineStyle)] : "none"},
        {"style:text-underline-type",
         style.underlineStyle == UnderlineStyle::Double ? "double" : "single"},
        {"style:text-underline-width",
         style.underlineStyle == UnderlineStyle::Thick ? "bold" : "auto"},
        {"style:text-line-through-style", style.strike ? "solid" : "none"},
        {"style:text-position", baseline[static_cast<std::size_t>(style.baseline)]},
    };
}

// Property names have a fixed order in each family. The key needs only the values.
struct AutomaticStyles {
    pugi::xml_node node;
    std::map<std::vector<std::string>, std::string> names;

    std::string name(const Attributes &paragraph, const Attributes &character) {
        std::vector<std::string> key;
        key.reserve(paragraph.size() + character.size());
        for (const auto *properties : {&paragraph, &character})
            for (const auto &property : *properties)
                key.push_back(property.second);
        if (const auto old = names.find(key); old != names.end())
            return old->second;
        if (names.size() >= maxStyles)
            fail("Too many distinct styles for OpenDocument export");
        const auto id = "WF" + std::to_string(names.size() + 1);
        auto style = node.append_child("style:style");
        style.append_attribute("style:name").set_value(id.c_str());
        style.append_attribute("style:family").set_value(paragraph.empty() ? "text" : "paragraph");
        if (!paragraph.empty())
            writeAttributes(style.append_child("style:paragraph-properties"), paragraph);
        writeAttributes(style.append_child("style:text-properties"), character);
        names.emplace(std::move(key), id);
        return id;
    }
};

void writeText(pugi::xml_node node, std::u16string_view text, std::size_t &tokens) {
    for (std::size_t start = 0; start < text.size();) {
        if (++tokens >= maxNodes)
            fail("OpenDocument text exceeds the XML structure limit");
        auto end = start + 1;
        if (text[start] == u'\t') {
            node.append_child("text:tab");
        } else if (text[start] == u' ') {
            while (end < text.size() && text[end] == u' ')
                ++end;
            auto space = node.append_child("text:s");
            if (end - start > 1)
                space.append_attribute("text:c").set_value(static_cast<unsigned>(end - start));
        } else {
            while (end < text.size() && text[end] != u' ' && text[end] != u'\t')
                ++end;
            node.append_child(pugi::node_pcdata)
                .set_value(utf8(std::u16string(text.substr(start, end - start))).c_str());
        }
        start = end;
    }
}

void setNamespace(pugi::xml_node node, std::string_view prefix) {
    const auto declaration = "xmlns:" + std::string(prefix);
    const auto uri = expectedName(std::string(prefix) + ":").first;
    node.append_attribute(declaration.c_str()).set_value(uri.data());
}

struct XmlWriter : pugi::xml_writer {
    std::string bytes;
    void write(const void *data, std::size_t size) override {
        if (size > maxPackage - bytes.size())
            fail("Generated OpenDocument XML exceeds 16 MiB");
        bytes.append(static_cast<const char *>(data), size);
    }
};

std::string renderXml(const pugi::xml_document &xml) {
    std::size_t nodes = 0;
    checkXml(xml, 0, nodes);
    XmlWriter writer;
    xml.save(writer, "", pugi::format_raw, pugi::encoding_utf8);
    return std::move(writer.bytes);
}

std::string manifestXml(const PackageFiles &pictures = {}) {
    pugi::xml_document xml;
    auto root = xml.append_child("manifest:manifest");
    setNamespace(root, "manifest");
    root.append_attribute("manifest:version") = "1.3";
    auto entry = [&](const char *path, const char *mime) {
        auto node = root.append_child("manifest:file-entry");
        node.append_attribute("manifest:full-path") = path;
        node.append_attribute("manifest:media-type") = mime;
        return node;
    };
    entry("/", odtMime).append_attribute("manifest:version") = "1.3";
    entry("content.xml", "text/xml");
    for (const auto &picture : pictures)
        entry(picture.first.c_str(), "image/png");
    return renderXml(xml);
}

// A list level in OpenDocument terms: its number format, prefix, suffix and the levels its
// label shows ("%1.%2." at level 2 shows two levels joined by "."). Nothing if the label
// cannot be written that way.
struct OdtListLevel {
    bool bullet = false;
    std::string format, prefix, suffix;
    std::size_t shown = 1;
};
std::optional<OdtListLevel> odtListLevel(const ListLevel &level, std::size_t index) {
    OdtListLevel result;
    if (level.format == NumberFormat::Bullet) {
        result.bullet = true;
        result.prefix = utf8(level.text);
        return level.text.empty() || level.text.size() > 4 ? std::nullopt : std::optional{result};
    }
    static const char *formats[]{"1", "a", "A", "i", "I", "", ""};
    result.format = formats[static_cast<int>(level.format)];
    const auto &text = level.text;
    std::vector<std::size_t> at; // positions of "%n"
    for (std::size_t i = 0; i + 1 < text.size(); ++i)
        if (text[i] == u'%' && text[i + 1] >= u'1' && text[i + 1] <= u'9')
            at.push_back(i);
    if (level.format == NumberFormat::None) {
        if (!at.empty())
            return std::nullopt;
        result.prefix = utf8(text);
        return result;
    }
    if (at.empty() || at.size() > index + 1)
        return std::nullopt;
    for (std::size_t k = 0; k < at.size(); ++k) {
        // The levels shown end at this one, in order, joined by ".".
        if (text[at[k] + 1] != static_cast<char16_t>(u'1' + index + 1 - at.size() + k))
            return std::nullopt;
        if (k + 1 < at.size() && (at[k + 1] != at[k] + 3 || text[at[k] + 2] != u'.'))
            return std::nullopt;
    }
    result.prefix = utf8(text.substr(0, at.front()));
    result.suffix = utf8(text.substr(at.back() + 2));
    result.shown = at.size();
    return result;
}

void checkExport(const Document &document) {
    if (!document.comments.empty() || !document.bookmarks.empty() || !document.fields.empty() ||
        !document.controls.empty() || !document.editableRegions.empty() || document.protection != Protection{} ||
        !document.revisions.empty() || document.trackChanges || document.preserved || document.docxSource)
        fail("ODT export would omit annotations, links to bookmarks, fields, revisions or "
             "preserved source data");
    for (const auto &definition : document.lists)
        for (std::size_t level = 0; level < listLevels; ++level)
            if (!odtListLevel(definition.levels[level], level))
                fail("ODT export does not support this list label");
    if (document.page != PageStyle{})
        fail("ODT export does not support custom page geometry, columns, headers or footers");
    if (document.styles != builtinStyles())
        fail("ODT export does not preserve custom or modified named styles");
    if (document.paragraphs.size() > maxParagraphs)
        fail("Too many paragraphs for OpenDocument export");
    for (const auto &table : document.tables) {
        if (table.parent)
            fail("ODT export does not support tables inside table cells");
        Table supported;
        supported.id = table.id;
        supported.rows = table.rows;
        supported.columns = table.columns;
        supported.headerRows = table.headerRows;
        supported.merges = table.merges;
        if (table != supported)
            fail("ODT export does not support custom table geometry and styling");
    }
    std::size_t textUnits = 0, runs = 0;
    for (const auto &p : document.paragraphs) {
        if (p.sectionBreak || !p.tabs.empty() || p.contextualSpacing || p.widowControl ||
            (p.style != "Normal" && p.style != "Heading1" && p.style != "Heading2"))
            fail("ODT export does not support this paragraph's style, section or layout");
        for (const auto &run : p.runs) {
            if (const auto *image = run.image(); image && image->floating)
                fail("ODT export does not support floating pictures");
            if ((run.atom() && !run.image() && !run.note()) || run.tracked() || !run.characterStyle.empty() ||
                run.style.theme.index || (run.style.color >> 24) != 0xff ||
                (run.style.highlight && (run.style.highlight >> 24) != 0xff) ||
                run.style.family.empty() ||
                (run.text().empty() && (p.runs.size() > 1 || !run.link.empty())) ||
                (!run.link.empty() && !safeLink(run.link)))
                fail("ODT export does not support this run's object, style, color or hyperlink");
            if (++runs > maxRuns || run.text().size() > maxText - textUnits)
                fail("OpenDocument text or run count exceeds supported limits");
            textUnits += run.text().size();
        }
    }
    validateDocument(document);
}
} // namespace

OdtImport parseOdt(const std::string &bytes, std::optional<OdtKind> expected) {
    bool hasOtherParts = false;
    const auto parts = readPackage(bytes, hasOtherParts);
    const auto mime = parts.find("mimetype");
    const auto manifest = parts.find("META-INF/manifest.xml");
    const auto content = parts.find("content.xml");
    const auto styles = parts.find("styles.xml");
    if (mime == parts.end() || manifest == parts.end() || content == parts.end())
        fail("OpenDocument package is missing mimetype, manifest or content");
    const auto kind = mime->second == odtMime ? OdtKind::Document : OdtKind::Template;
    if ((mime->second != odtMime && mime->second != ottMime) || (expected && *expected != kind))
        fail("Unexpected OpenDocument package type");

    try {
        const auto manifestXml = parseXml(manifest->second, "manifest:manifest");
        checkManifest(manifestXml.document_element(), mime->second, styles != parts.end());
        const auto contentXml = parseXml(content->second, "office:document-content");
        pugi::xml_document stylesXml;
        Importer importer;
        importer.parts = &parts;
        if (hasOtherParts)
            importer.warnings.emplace("Additional OpenDocument package parts are omitted, "
                                      "including any metadata, media, scripts or settings.");
        if (styles != parts.end()) {
            stylesXml = parseXml(styles->second, "office:document-styles");
            warnRootContent(stylesXml.document_element(), importer.warnings);
            importer.styles.add(stylesXml.document_element(), false);
        }
        warnRootContent(contentXml.document_element(), importer.warnings);
        importer.styles.add(contentXml.document_element(), true);
        importer.addBody(contentXml.document_element());
        validateDocument(importer.document);
        return {std::move(importer.document), {importer.warnings.begin(), importer.warnings.end()}};
    } catch (const std::invalid_argument &error) {
        throw std::runtime_error(std::string("Invalid OpenDocument data: ") + error.what());
    }
}

std::string serializeOdt(const Document &document) {
    checkExport(document);
    pugi::xml_document xml;
    auto root = xml.append_child("office:document-content");
    for (const auto prefix : {"office", "text", "style", "fo", "xlink", "table", "draw", "svg"})
        setNamespace(root, prefix);
    root.append_attribute("office:version") = "1.3";
    AutomaticStyles styles{root.append_child("office:automatic-styles"), {}};
    auto text = root.append_child("office:body").append_child("office:text");
    std::size_t tokens = 0;
    // Pictures as Pictures/imageN.png, each resource once.
    PackageFiles pictures;
    std::map<std::uint64_t, std::string> pictureNames;
    auto writePicture = [&](pugi::xml_node parent, const InlineImage &image) {
        auto [entry, added] = pictureNames.try_emplace(image.resourceId);
        if (added) {
            entry->second = "Pictures/image" + std::to_string(pictureNames.size()) + ".png";
            pictures.emplace_back(entry->second, &document.images.at(image.resourceId)->png);
        }
        auto frame = parent.append_child("draw:frame");
        const auto frameName = "Picture" + std::to_string(++tokens);
        frame.append_attribute("draw:name").set_value(frameName.c_str());
        frame.append_attribute("text:anchor-type") = "as-char";
        frame.append_attribute("svg:width").set_value((decimal(image.width) + "pt").c_str());
        frame.append_attribute("svg:height").set_value((decimal(image.height) + "pt").c_str());
        auto picture = frame.append_child("draw:image");
        picture.append_attribute("xlink:href").set_value(entry->second.c_str());
        picture.append_attribute("xlink:type") = "simple";
        picture.append_attribute("xlink:show") = "embed";
        picture.append_attribute("xlink:actuate") = "onLoad";
        if (!image.description.empty()) {
            checkXmlCharacters(utf16(image.description));
            frame.append_child("svg:desc").text().set(image.description.c_str());
        }
    };
    // Footnotes and endnotes numbered in document order.
    std::size_t footnotes = 0, endnotes = 0;
    auto writeNote = [&](pugi::xml_node parent, const NoteReference &reference) {
        const auto found = std::ranges::find(document.footnotes, reference.id, &Footnote::id);
        auto node = parent.append_child("text:note");
        const auto id = "note" + std::to_string(reference.id);
        node.append_attribute("text:id").set_value(id.c_str());
        node.append_attribute("text:note-class") = reference.endnote ? "endnote" : "footnote";
        const auto number = reference.endnote ? ++endnotes : ++footnotes;
        const auto citation = reference.endnote ? utf8(formatListNumber(static_cast<std::uint32_t>(number), NumberFormat::LowerRoman))
                                                : std::to_string(number);
        node.append_child("text:note-citation").text().set(citation.c_str());
        auto body = node.append_child("text:note-body");
        const std::u16string_view text = found == document.footnotes.end() ? u"" : std::u16string_view(found->text);
        checkXmlCharacters(std::u16string(text));
        writeText(body.append_child("text:p"), text, tokens); // a note is one line of plain text
    };
    // List styles, written once each: Wordforge's bullets and numbers, and each definition.
    std::set<std::string> listStyles;
    auto listStyle = [&](const Paragraph &p) {
        const auto *definition = p.listId ? &*std::ranges::find(document.lists, p.listId, &ListDefinition::id) : nullptr;
        const auto name = definition ? "WFList" + std::to_string(p.listId)
                                     : p.list == ListKind::Bullet ? std::string("WFBullet") : std::string("WFNumber");
        if (!listStyles.insert(name).second)
            return name;
        auto style = styles.node.append_child("text:list-style");
        style.append_attribute("style:name").set_value(name.c_str());
        for (std::size_t level = 0; level < listLevels; ++level) {
            const auto value = odtListLevel(definition ? definition->levels[level] : builtinListLevel(p.list, level), level);
            auto node = style.append_child(value->bullet ? "text:list-level-style-bullet" : "text:list-level-style-number");
            node.append_attribute("text:level") = static_cast<unsigned>(level + 1);
            if (value->bullet) {
                node.append_attribute("text:bullet-char").set_value(value->prefix.c_str());
            } else {
                if (!value->prefix.empty())
                    node.append_attribute("style:num-prefix").set_value(value->prefix.c_str());
                if (!value->suffix.empty())
                    node.append_attribute("style:num-suffix").set_value(value->suffix.c_str());
                node.append_attribute("style:num-format").set_value(value->format.c_str());
                if (value->shown > 1)
                    node.append_attribute("text:display-levels") = static_cast<unsigned>(value->shown);
                const auto start = definition ? definition->levels[level].start : 1u;
                if (start != 1)
                    node.append_attribute("text:start-value") = start;
            }
            auto properties = node.append_child("style:list-level-properties");
            properties.append_attribute("text:list-level-position-and-space-mode") = "label-alignment";
            auto alignment = properties.append_child("style:list-level-label-alignment");
            alignment.append_attribute("text:label-followed-by") = "listtab";
            const auto margin = decimal(18.0 * static_cast<double>(level + 2)) + "pt";
            alignment.append_attribute("text:list-tab-stop-position").set_value(margin.c_str());
            alignment.append_attribute("fo:text-indent") = "-18pt";
            alignment.append_attribute("fo:margin-left").set_value(margin.c_str());
        }
        return name;
    };
    auto writeParagraph = [&](pugi::xml_node parent, const Paragraph &p) {
        const bool heading = p.style == "Heading1" || p.style == "Heading2";
        auto node = parent.append_child(heading ? "text:h" : "text:p");
        if (heading)
            node.append_attribute("text:outline-level") = p.style == "Heading1" ? 1 : 2;
        const auto &base = p.runs.front().style;
        auto name = styles.name(paragraphAttributes(p), characterAttributes(base));
        node.append_attribute("text:style-name").set_value(name.c_str());
        pugi::xml_node target = node;
        std::string_view previousLink;
        for (const auto &run : p.runs) {
            checkXmlCharacters(run.text());
            if (run.link != previousLink) {
                previousLink = run.link;
                target = node;
                if (!run.link.empty()) {
                    target = node.append_child("text:a");
                    target.append_attribute("xlink:type") = "simple";
                    target.append_attribute("xlink:href").set_value(run.link.c_str());
                }
            }
            auto span = target;
            if (run.style != base) {
                span = target.append_child("text:span");
                name = styles.name({}, characterAttributes(run.style));
                span.append_attribute("text:style-name").set_value(name.c_str());
            }
            if (const auto *image = run.image())
                writePicture(span, *image);
            else if (const auto *note = run.note())
                writeNote(span, *note);
            else
                writeText(span, run.text(), tokens);
        }
    };

    // Consecutive list paragraphs in one parent share a text:list; deeper levels nest inside
    // the last item. A definition's later lists continue its numbering.
    struct OpenList {
        pugi::xml_node parent;
        std::string style;
        std::vector<std::pair<pugi::xml_node, pugi::xml_node>> levels; // text:list, last text:list-item
    } open;
    std::set<std::string> started;
    auto writeBlock = [&](pugi::xml_node parent, const Paragraph &p) {
        if (p.list == ListKind::None) {
            open = {};
            writeParagraph(parent, p);
            return;
        }
        const auto style = listStyle(p);
        if (open.parent != parent || open.style != style)
            open = {parent, style, {}};
        const std::size_t level = p.listLevel;
        if (open.levels.size() > level + 1)
            open.levels.resize(level + 1);
        while (open.levels.size() < level + 1) {
            pugi::xml_node list;
            if (open.levels.empty()) {
                list = parent.append_child("text:list");
                list.append_attribute("text:style-name").set_value(style.c_str());
                if (p.listId && !started.insert(style).second)
                    list.append_attribute("text:continue-numbering") = "true";
            } else {
                auto &above = open.levels.back();
                if (!above.second)
                    above.second = above.first.append_child("text:list-item");
                list = above.second.append_child("text:list");
            }
            open.levels.emplace_back(list, pugi::xml_node{});
        }
        auto &current = open.levels.back();
        current.second = current.first.append_child("text:list-item");
        writeParagraph(current.second, p);
    };

    std::map<std::uint64_t, const Table *> tables;
    for (const auto &table : document.tables)
        tables.emplace(table.id, &table);
    std::map<std::size_t, std::string> columnStyles;
    auto paragraph = document.paragraphs.begin();
    const auto end = document.paragraphs.end();
    while (paragraph != end) {
        if (!paragraph->cell) {
            writeBlock(text, *paragraph++);
            continue;
        }
        open = {};

        // validateDocument guarantees a complete, contiguous grid in row-major order.
        const auto &table = *tables.at(paragraph->cell->tableId);
        auto tableNode = text.append_child("table:table");
        const auto tableName = "Table" + std::to_string(table.id);
        tableNode.append_attribute("table:name").set_value(tableName.c_str());
        if (table.merges.empty()) {
            auto columns = tableNode.append_child("table:table-column");
            if (table.columns > 1)
                columns.append_attribute("table:number-columns-repeated") =
                    static_cast<unsigned>(table.columns);
        } else {
            // Word needs explicit column widths to resolve spans in an ODT text table.
            const auto [entry, inserted] = columnStyles.try_emplace(table.columns);
            if (inserted) {
                entry->second = "WFColumn" + std::to_string(table.columns);
                auto style = styles.node.append_child("style:style");
                style.append_attribute("style:name").set_value(entry->second.c_str());
                style.append_attribute("style:family") = "table-column";
                const auto width = decimal(document.page.contentWidth() / table.columns) + "pt";
                style.append_child("style:table-column-properties")
                    .append_attribute("style:column-width").set_value(width.c_str());
            }
            auto columns = tableNode.append_child("table:table-columns");
            for (std::size_t column = 0; column < table.columns; ++column)
                columns.append_child("table:table-column")
                    .append_attribute("table:style-name").set_value(entry->second.c_str());
        }
        auto headers = table.headerRows ? tableNode.append_child("table:table-header-rows")
                                        : tableNode;
        std::vector<const CellMerge *> merges(table.rows * table.columns);
        for (const auto &merge : table.merges)
            for (std::size_t row = merge.row; row < merge.row + merge.rows; ++row)
                for (std::size_t column = merge.column; column < merge.column + merge.columns; ++column)
                    merges[row * table.columns + column] = &merge;
        for (std::size_t row = 0; row < table.rows; ++row) {
            auto rowParent = row < table.headerRows ? headers : tableNode;
            auto rowNode = rowParent.append_child("table:table-row");
            for (std::size_t column = 0; column < table.columns; ++column) {
                const auto *merge = merges[row * table.columns + column];
                const bool covered = merge && (merge->row != row || merge->column != column);
                auto cellNode = rowNode.append_child(covered ? "table:covered-table-cell"
                                                             : "table:table-cell");
                if (merge && !covered) {
                    if (merge->rows > 1)
                        cellNode.append_attribute("table:number-rows-spanned") =
                            static_cast<unsigned>(merge->rows);
                    if (merge->columns > 1)
                        cellNode.append_attribute("table:number-columns-spanned") =
                            static_cast<unsigned>(merge->columns);
                }
                const TableCell cell{table.id, row, column};
                do {
                    if (covered && !paragraph->text().empty())
                        fail("ODT export would hide text in a cell covered by a merge");
                    // Word accepts a paragraph in the first column of a vertical continuation.
                    // Covered slots to its right are represented by empty elements.
                    if (!covered || column == merge->column)
                        writeBlock(cellNode, *paragraph);
                    ++paragraph;
                } while (paragraph != end && paragraph->cell == cell);
            }
        }
    }
    return writePackage(renderXml(xml), manifestXml(pictures), pictures);
}
} // namespace wf
