#include "core/formats/native.hpp"
#include "core/formats/zip_package.hpp"
#include <utility>
#include <functional>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <pugixml.hpp>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string_view>
namespace wf {
namespace {
// Up to 16 MiB the document XML may be stored as plain XML; beyond that it is always
// written in a ZIP package, so the file stays within the 16 MiB file limit. Inside a
// package it may expand to 256 MiB (about 44,000 pages of short paragraphs). Other
// packages (DOCX, ODT) keep the 64 MiB expanded limit.
constexpr std::size_t maxBytes = 256 * 1024 * 1024, maxPlainBytes = 16 * 1024 * 1024;
constexpr opc::Limits nativePackage{16 * 1024 * 1024, maxBytes};
std::uint64_t identifier(pugi::xml_node node, const char *name, bool allowZero = false) {
    const std::string_view text = node.attribute(name).value();
    std::uint64_t result = 0;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), result);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() ||
        (!result && !allowZero))
        throw std::runtime_error("Invalid native identifier or allocator");
    return result;
}
std::size_t index(pugi::xml_node node, const char *name, bool allowZero = false) {
    const auto value = identifier(node, name, allowZero);
    if (value > std::numeric_limits<std::size_t>::max())
        throw std::runtime_error("Native table index exceeds index size");
    return static_cast<std::size_t>(value);
}
double number(pugi::xml_node node, const char *key, double fallback, double low, double high) {
    auto attr = node.attribute(key);
    if (!attr)
        return fallback;
    char *end = nullptr;
    const double value = std::strtod(attr.value(), &end);
    if (end == attr.value() || *end || !std::isfinite(value) || value < low || value > high)
        throw std::runtime_error(std::string("Invalid document value: ") + key);
    return value;
}
void attributes(pugi::xml_node node, std::initializer_list<std::string_view> known) {
    std::set<std::string_view> seen;
    for (auto attr : node.attributes()) {
        bool found = false;
        for (auto key : known)
            if (attr.name() == key)
                found = true;
        if (!found || !seen.insert(attr.name()).second)
            throw std::runtime_error("Unknown native-format attribute; refusing lossy import");
    }
}
void pageGeometry(const PageStyle &page) {
    try {
        validatePage(page);
    } catch (const std::invalid_argument &error) {
        throw std::runtime_error(error.what());
    }
}
constexpr const char *borderStyleNames[] = {"single", "dashed", "dotted", "double"};
// A border style attribute; single when absent.
BorderStyle borderStyle(pugi::xml_node node, const char *key) {
    const auto attribute = node.attribute(key);
    if (!attribute)
        return BorderStyle::Single;
    for (int i = 1; i < 4; ++i)
        if (std::string_view(attribute.value()) == borderStyleNames[i])
            return static_cast<BorderStyle>(i);
    throw std::runtime_error("Invalid native border style");
}
constexpr const char *underlineStyleNames[] = {"single", "double", "thick",
                                               "dotted", "dashed", "wavy"};
// An underline style attribute (WFG21); single when absent, which is never written.
std::optional<UnderlineStyle> underlineStyleAttribute(pugi::xml_node node) {
    const auto attribute = node.attribute("underlineStyle");
    if (!attribute)
        return std::nullopt;
    for (int i = 1; i < 6; ++i)
        if (std::string_view(attribute.value()) == underlineStyleNames[i])
            return static_cast<UnderlineStyle>(i);
    throw std::runtime_error("Invalid native underline style");
}
bool boolean(pugi::xml_node node, const char *key) {
    auto attr = node.attribute(key);
    if (!attr)
        return false;
    if (std::string_view(attr.value()) == "true")
        return true;
    if (std::string_view(attr.value()) == "false")
        return false;
    throw std::runtime_error("Invalid boolean");
}
bool indentation(pugi::xml_node node) {
    return node.type() == pugi::node_pcdata &&
           std::string_view(node.value()).find_first_not_of(" \t\r\n") == std::string_view::npos;
}
std::string writeTabs(const std::vector<TabStop> &tabs) {
    std::ostringstream out;
    out.precision(17);
    for (const auto &tab : tabs)
        out << tab.position << '/' << static_cast<int>(tab.alignment) << '/'
            << static_cast<int>(tab.leader) << ' ';
    return out.str();
}
std::vector<TabStop> readTabs(pugi::xml_node node) {
    std::istringstream in(node.attribute("tabs").value());
    std::vector<TabStop> tabs;
    while (in >> std::ws && !in.eof()) {
        double position;
        int alignment, leader;
        char a, b;
        if (!(in >> position >> a >> alignment >> b >> leader) || a != '/' || b != '/' ||
            alignment < 0 || alignment > 2 || leader < 0 || leader > 1 || tabs.size() >= 64)
            throw std::runtime_error("Invalid native tab stops");
        tabs.push_back(
            {position, static_cast<TabAlignment>(alignment), static_cast<TabLeader>(leader)});
    }
    ParagraphFormat format;
    format.tabs = tabs;
    validateParagraphFormat(format);
    return tabs;
}
constexpr const char *alignmentNames[] = {"top", "center", "bottom"};
constexpr const char *heightRuleNames[] = {"auto", "atLeast", "exact"};
void writePadding(pugi::xml_node node, const CellPadding &padding) {
    node.append_attribute("paddingTop").set_value(padding.top, 17);
    node.append_attribute("paddingRight").set_value(padding.right, 17);
    node.append_attribute("paddingBottom").set_value(padding.bottom, 17);
    node.append_attribute("paddingLeft").set_value(padding.left, 17);
}
CellPadding readPadding(pugi::xml_node node, const CellPadding &fallback) {
    return {number(node, "paddingTop", fallback.top, 0, 144),
            number(node, "paddingRight", fallback.right, 0, 144),
            number(node, "paddingBottom", fallback.bottom, 0, 144),
            number(node, "paddingLeft", fallback.left, 0, 144)};
}
void writeCharacterProperties(pugi::xml_node node, const CharacterProperties &c);
// WFG27: a section's page numbers and header and footer distances, `prefix`ed in a paragraph.
constexpr const char *pageNumberFormats[] = {"decimal", "lowerLetter", "upperLetter",
                                             "lowerRoman", "upperRoman"};
// Distances matter, and are kept, only where a header or footer is shown (`banded`).
bool plainNumbers(const PageStyle &page, bool banded) {
    return !page.firstPageNumber && page.pageNumberFormat == NumberFormat::Decimal &&
           (!banded || (page.headerDistance < 0 && page.footerDistance < 0));
}
bool showsBands(const Document &document, const SectionBreak &end) {
    return end.ownBands ? end.page.anyBand() : document.page.anyBand();
}
void writePageNumbers(pugi::xml_node node, const PageStyle &page, const std::string &prefix,
                      bool banded, bool formatted) {
    // WFG28: a margin that a tall header or footer does not move.
    if (formatted && page.fixedTop)
        node.append_attribute((prefix + "FixedTop").c_str()) = true;
    if (formatted && page.fixedBottom)
        node.append_attribute((prefix + "FixedBottom").c_str()) = true;
    if (page.firstPageNumber)
        node.append_attribute((prefix + "FirstNumber").c_str()) = *page.firstPageNumber;
    if (page.pageNumberFormat != NumberFormat::Decimal)
        node.append_attribute((prefix + "NumberFormat").c_str()) =
            pageNumberFormats[static_cast<int>(page.pageNumberFormat)];
    if (banded && page.headerDistance >= 0)
        node.append_attribute((prefix + "HeaderDistance").c_str()) = page.headerDistance;
    if (banded && page.footerDistance >= 0)
        node.append_attribute((prefix + "FooterDistance").c_str()) = page.footerDistance;
}
void readPageNumbers(pugi::xml_node node, PageStyle &page, const std::string &prefix) {
    page.fixedTop = boolean(node, (prefix + "FixedTop").c_str());
    page.fixedBottom = boolean(node, (prefix + "FixedBottom").c_str());
    if (const auto name = prefix + "FirstNumber"; node.attribute(name.c_str())) {
        const auto first = number(node, name.c_str(), 0, 0, 1000000);
        if (std::floor(first) != first)
            throw std::runtime_error("Invalid page number");
        page.firstPageNumber = static_cast<std::uint32_t>(first);
    }
    if (const auto format = node.attribute((prefix + "NumberFormat").c_str())) {
        const auto known = std::find(std::begin(pageNumberFormats), std::end(pageNumberFormats),
                                     std::string_view(format.value()));
        if (known == std::end(pageNumberFormats))
            throw std::runtime_error("Invalid page number format");
        page.pageNumberFormat = static_cast<NumberFormat>(known - std::begin(pageNumberFormats));
    }
    for (const auto &[name, distance] : {std::pair{"HeaderDistance", &page.headerDistance},
                                         std::pair{"FooterDistance", &page.footerDistance}})
        if (const auto key = prefix + name; node.attribute(key.c_str()))
            *distance = number(node, key.c_str(), 0, 0, 1584);
}
void writeTable(pugi::xml_node root, const Table &table) {
    auto node = root.append_child("table");
    node.append_attribute("id") = static_cast<unsigned long long>(table.id);
    node.append_attribute("rows") = static_cast<unsigned long long>(table.rows);
    node.append_attribute("columns") = static_cast<unsigned long long>(table.columns);
    if (table.parent) {
        node.append_attribute("inTable") = static_cast<unsigned long long>(table.parent->tableId);
        node.append_attribute("inRow") = static_cast<unsigned long long>(table.parent->row);
        node.append_attribute("inColumn") = static_cast<unsigned long long>(table.parent->column);
    }
    if (table.headerRows)
        node.append_attribute("headerRows") = static_cast<unsigned long long>(table.headerRows);
    if (std::any_of(table.rowCantSplit.begin(), table.rowCantSplit.end(),
                    [](bool value) { return value; }))
        for (bool value : table.rowCantSplit)
            node.append_child("rowPagination").append_attribute("cantSplit") = value ? "true" : "false";
    if (table.padding != CellPadding{})
        writePadding(node, table.padding);
    if (table.minimumRowHeight != 24)
        node.append_attribute("minimumRowHeight").set_value(table.minimumRowHeight, 17);
    if (table.border != TableBorder{}) {
        node.append_attribute("borderWidth") = table.border.width;
        node.append_attribute("borderColor") =
            static_cast<unsigned long long>(table.border.color);
        if (table.border.style != BorderStyle::Single)
            node.append_attribute("borderStyle") =
                borderStyleNames[static_cast<int>(table.border.style)];
    }
    for (const auto width : table.widths)
        node.append_child("column").append_attribute("width") = width;
    for (const auto &shade : table.shading) {
        auto item = node.append_child("shade");
        item.append_attribute("row") = static_cast<unsigned long long>(shade.row);
        item.append_attribute("column") = static_cast<unsigned long long>(shade.column);
        item.append_attribute("color") = static_cast<unsigned long long>(shade.color);
    }
    for (const auto &merge : table.merges) {
        auto item = node.append_child("merge");
        item.append_attribute("row") = static_cast<unsigned long long>(merge.row);
        item.append_attribute("column") = static_cast<unsigned long long>(merge.column);
        item.append_attribute("rows") = static_cast<unsigned long long>(merge.rows);
        item.append_attribute("columns") = static_cast<unsigned long long>(merge.columns);
    }
    for (const auto &format : table.cellFormats) {
        auto item = node.append_child("cellFormat");
        item.append_attribute("row") = static_cast<unsigned long long>(format.row);
        item.append_attribute("column") = static_cast<unsigned long long>(format.column);
        writePadding(item, format.padding);
        item.append_attribute("alignment") = alignmentNames[static_cast<int>(format.alignment)];
    }
    for (const auto &height : table.rowHeights) {
        auto item = node.append_child("rowHeight");
        item.append_attribute("rule") = heightRuleNames[static_cast<int>(height.rule)];
        item.append_attribute("points").set_value(height.points, 17);
    }
    static constexpr const char *sides[] = {"top",  "right",        "bottom",
                                            "left", "diagonalDown", "diagonalUp"};
    for (const auto &border : table.cellBorders) {
        auto item = node.append_child("cellBorder");
        item.append_attribute("row") = static_cast<unsigned long long>(border.row);
        item.append_attribute("column") = static_cast<unsigned long long>(border.column);
        item.append_attribute("side") = sides[static_cast<int>(border.side)];
        item.append_attribute("width") = border.border.width;
        item.append_attribute("color") = static_cast<unsigned long long>(border.border.color);
        if (border.border.style != BorderStyle::Single)
            item.append_attribute("style") =
                borderStyleNames[static_cast<int>(border.border.style)];
    }
}
constexpr std::pair<const char *, PageBand PageStyle::*> bandNames[] = {
    {"header", &PageStyle::header},           {"footer", &PageStyle::footer},
    {"evenHeader", &PageStyle::evenHeader},   {"evenFooter", &PageStyle::evenFooter},
    {"firstHeader", &PageStyle::firstHeader}, {"firstFooter", &PageStyle::firstFooter}};
using ParagraphWriter = std::function<void(pugi::xml_node, const Paragraph &)>;
void writeBands(pugi::xml_node parent, const PageStyle &page, const ParagraphWriter &paragraphs) {
    for (const auto &[name, member] : bandNames) {
        const auto &band = page.*member;
        if (band.empty())
            continue;
        auto node = parent.append_child(name);
        for (auto [key, text] : {std::pair{"left", &band.left}, std::pair{"center", &band.center},
                                 std::pair{"right", &band.right}})
            if (!text->empty())
                node.append_attribute(key) = utf8(*text).c_str();
        if (band.content) { // WFG28; WFG31 with tables, which come first
            for (const auto &table : band.content->tables)
                writeTable(node, table);
            for (auto paragraph : band.content->paragraphs) {
                paragraph.id = 1; // not a paragraph of the document: the id says nothing
                paragraphs(node, paragraph);
            }
        }
    }
}
// WFG27: a line height in twips, with `lineRule` exactly or atLeast.
void writeLineHeight(pugi::xml_node node, const LineHeight &height) {
    if (height.rule == LineRule::Multiple)
        return;
    node.append_attribute("lineRule") = height.rule == LineRule::Exactly ? "exactly" : "atLeast";
    node.append_attribute("lineHeight") = static_cast<unsigned>(height.twips);
}
void writeStyle(pugi::xml_node root, const ParagraphStyle &style) {
    auto node = root.append_child("style");
    node.append_attribute("id") = style.id.c_str();
    node.append_attribute("name") = style.name.c_str();
    if (!style.basedOn.empty())
        node.append_attribute("basedOn") = style.basedOn.c_str();
    if (!style.next.empty())
        node.append_attribute("next") = style.next.c_str();
    const auto &p = style.paragraph;
    if (p.tabs)
        node.append_attribute("tabs") = writeTabs(*p.tabs).c_str();
    if (p.alignment)
        node.append_attribute("align") = static_cast<int>(*p.alignment);
    if (p.list)
        node.append_attribute("list") = static_cast<int>(*p.list);
    if (p.indentLeft)
        node.append_attribute("indent") = *p.indentLeft;
    if (p.indentFirstLine)
        node.append_attribute("firstLine") = *p.indentFirstLine;
    if (p.indentRight)
        node.append_attribute("rightIndent") = *p.indentRight;
    if (p.spaceBefore)
        node.append_attribute("before") = *p.spaceBefore;
    if (p.spaceAfter)
        node.append_attribute("after") = *p.spaceAfter;
    if (p.lineSpacing)
        node.append_attribute("line") = *p.lineSpacing;
    if (p.lineSpacing && p.lineHeight)
        writeLineHeight(node, *p.lineHeight);
    if (p.keepWithNext)
        node.append_attribute("keepNext") = *p.keepWithNext;
    if (p.keepLines)
        node.append_attribute("keepLines") = *p.keepLines;
    if (p.widowControl)
        node.append_attribute("widow") = *p.widowControl;
    if (p.contextualSpacing)
        node.append_attribute("contextual") = *p.contextualSpacing;
    writeCharacterProperties(node, style.character);
}
std::optional<LineHeight> readLineHeight(pugi::xml_node node) {
    const auto rule = node.attribute("lineRule"), height = node.attribute("lineHeight");
    if (!rule && !height)
        return std::nullopt;
    const std::string_view name = rule.value();
    const double twips = number(node, "lineHeight", 0, 1, 31680);
    if (!rule || !height || (name != "exactly" && name != "atLeast") || std::floor(twips) != twips ||
        number(node, "line", 0, 0, 3) != 1)
        throw std::runtime_error("Invalid line height");
    return LineHeight{name == "exactly" ? LineRule::Exactly : LineRule::AtLeast,
                      static_cast<std::uint16_t>(twips)};
}
// WFG26: the theme font a font name came from.
void writeThemeFont(pugi::xml_node node, const ThemeFont &font, const std::string &family) {
    const auto slot = activeThemeFont(font, family);
    if (slot != ThemeFontSlot::None)
        node.append_attribute("themeFont") = slot == ThemeFontSlot::Major ? "major" : "minor";
}
ThemeFont readThemeFont(pugi::xml_node node, const std::string &family) {
    const auto attribute = node.attribute("themeFont");
    if (!attribute)
        return {};
    const std::string_view value = attribute.value();
    if (value != "major" && value != "minor")
        throw std::runtime_error("Invalid theme font");
    return makeThemeFont(value == "major" ? ThemeFontSlot::Major : ThemeFontSlot::Minor, family);
}
void writeCharacterProperties(pugi::xml_node node, const CharacterProperties &c) {
    if (c.family)
        node.append_attribute("family") = c.family->c_str();
    if (c.family && c.themeFont)
        writeThemeFont(node, *c.themeFont, *c.family);
    if (c.size)
        node.append_attribute("size") = *c.size;
    if (c.bold)
        node.append_attribute("bold") = *c.bold;
    if (c.italic)
        node.append_attribute("italic") = *c.italic;
    if (c.underline)
        node.append_attribute("underline") = *c.underline;
    if (c.underline && *c.underline && c.underlineStyle &&
        *c.underlineStyle != UnderlineStyle::Single)
        node.append_attribute("underlineStyle") =
            underlineStyleNames[static_cast<int>(*c.underlineStyle)];
    if (c.strike)
        node.append_attribute("strike") = *c.strike;
    if (c.caps)
        node.append_attribute("caps") = *c.caps;
    if (c.smallCaps)
        node.append_attribute("smallCaps") = *c.smallCaps;
    if (c.color)
        node.append_attribute("color") = static_cast<unsigned long long>(*c.color);
    if (c.color && c.theme && activeTheme(*c.theme, *c.color))
        node.append_attribute("theme") = themeColorText(*c.theme).c_str();
    if (c.highlight)
        node.append_attribute("highlight") = static_cast<unsigned long long>(*c.highlight);
    if (c.baseline)
        node.append_attribute("baseline") = static_cast<unsigned>(*c.baseline);
    if (c.spacing)
        node.append_attribute("spacing") = *c.spacing;
}
template <typename T> std::optional<T> whole(pugi::xml_node node, const char *key, double high) {
    if (!node.attribute(key))
        return std::nullopt;
    const auto value = number(node, key, 0, 0, high);
    if (std::floor(value) != value)
        throw std::runtime_error(std::string("Invalid style value: ") + key);
    return static_cast<T>(static_cast<long long>(value));
}
std::optional<double> real(pugi::xml_node node, const char *key, double low, double high) {
    if (!node.attribute(key))
        return std::nullopt;
    return number(node, key, 0, low, high);
}
std::optional<bool> flag(pugi::xml_node node, const char *key) {
    if (!node.attribute(key))
        return std::nullopt;
    return boolean(node, key);
}
CharacterProperties readCharacterProperties(pugi::xml_node node) {
    CharacterProperties character;
    if (node.attribute("family"))
        character.family = node.attribute("family").value();
    if (node.attribute("themeFont")) {
        if (!character.family)
            throw std::runtime_error("A style theme font needs a font");
        character.themeFont = readThemeFont(node, *character.family);
    }
    character.size = real(node, "size", 1, 200);
    character.bold = flag(node, "bold");
    character.italic = flag(node, "italic");
    character.underline = flag(node, "underline");
    character.underlineStyle = underlineStyleAttribute(node);
    if (character.underlineStyle && !character.underline.value_or(false))
        throw std::runtime_error("An underline style needs an underline");
    character.strike = flag(node, "strike");
    character.caps = flag(node, "caps");
    character.smallCaps = flag(node, "smallCaps");
    character.color = whole<std::uint32_t>(node, "color", 4294967295.0);
    character.highlight = whole<std::uint32_t>(node, "highlight", 4294967295.0);
    if (auto baseline = whole<unsigned>(node, "baseline", 2))
        character.baseline = static_cast<TextBaseline>(*baseline);
    character.spacing = real(node, "spacing", -1584, 1584);
    if (node.attribute("theme")) {
        if (!character.color)
            throw std::runtime_error("A style theme colour needs a colour");
        character.theme = parseThemeColorText(node.attribute("theme").value(), *character.color);
    }
    return character;
}
// `indented`: WFG11, which adds first-line and right indents and justified alignment.
// `themed`: WFG12, which adds Word theme colours.
// `spaced`: WFG18, which adds contextual spacing, character spacing and list levels.
// `styledLines`: WFG21, which adds underline styles, all caps and small caps.
// `themeFonts`: WFG26, which adds theme font references.
// `fixedLines`: WFG27, which adds exact and minimum line heights.
ParagraphStyle readStyle(pugi::xml_node node, bool indented, bool themed, bool tabbed, bool kept,
                         bool widowed, bool baseline, bool spaced, bool styledLines,
                         bool themeFonts, bool fixedLines) {
    if (indented)
        attributes(node, {"id",
                          "name",
                          "basedOn",
                          "next",
                          "align",
                          "list",
                          "indent",
                          "firstLine",
                          "rightIndent",
                          "before",
                          "after",
                          "line",
                          "family",
                          "size",
                          "bold",
                          "italic",
                          "underline",
                          "strike",
                          "color",
                          "highlight",
                          themed ? "theme" : "id",
                          tabbed ? "tabs" : "id", kept ? "keepNext" : "id",
                          kept ? "keepLines" : "id", widowed ? "widow" : "id", baseline ? "baseline" : "id",
                          spaced ? "contextual" : "id", spaced ? "spacing" : "id",
                          styledLines ? "underlineStyle" : "id",
                          styledLines ? "caps" : "id", styledLines ? "smallCaps" : "id",
                          themeFonts ? "themeFont" : "id", fixedLines ? "lineRule" : "id",
                          fixedLines ? "lineHeight" : "id"});
    else
        attributes(node, {"id", "name", "basedOn", "next", "align", "list", "indent", "before",
                          "after", "line", "family", "size", "bold", "italic", "underline",
                          "strike", "color", "highlight"});
    for (auto child : node.children())
        if (!indentation(child))
            throw std::runtime_error("Unexpected style content");
    ParagraphStyle style;
    style.id = node.attribute("id").value();
    style.name = node.attribute("name").value();
    style.basedOn = node.attribute("basedOn").value();
    style.next = node.attribute("next").value();
    style.paragraph.alignment = whole<Alignment>(node, "align", indented ? 3 : 2);
    style.paragraph.list = whole<ListKind>(node, "list", 2);
    style.paragraph.indentLeft = real(node, "indent", 0, 360);
    style.paragraph.indentFirstLine = real(node, "firstLine", -360, 360);
    style.paragraph.indentRight = real(node, "rightIndent", 0, 360);
    style.paragraph.spaceBefore = real(node, "before", 0, 200);
    style.paragraph.spaceAfter = real(node, "after", 0, 200);
    style.paragraph.lineSpacing = real(node, "line", 1, 3);
    style.paragraph.lineHeight = readLineHeight(node);
    style.paragraph.keepWithNext = flag(node, "keepNext");
    style.paragraph.keepLines = flag(node, "keepLines");
    style.paragraph.widowControl = flag(node, "widow");
    style.paragraph.contextualSpacing = flag(node, "contextual");
    if (node.attribute("tabs"))
        style.paragraph.tabs = readTabs(node);
    style.character = readCharacterProperties(node);
    return style;
}
NamedCharacterStyle readCharacterStyle(pugi::xml_node node, bool themed, bool baseline, bool spaced,
                                       bool styledLines, bool themeFonts) {
    attributes(node, {"id", "name", "basedOn", "family", "size", "bold", "italic", "underline",
                      "strike", "color", "highlight", themed ? "theme" : "id", baseline ? "baseline" : "id",
                      spaced ? "spacing" : "id", styledLines ? "underlineStyle" : "id",
                          styledLines ? "caps" : "id", styledLines ? "smallCaps" : "id",
                          themeFonts ? "themeFont" : "id"});
    for (auto child : node.children())
        if (!indentation(child))
            throw std::runtime_error("Unexpected style content");
    NamedCharacterStyle style;
    style.id = node.attribute("id").value();
    style.name = node.attribute("name").value();
    style.basedOn = node.attribute("basedOn").value();
    style.character = readCharacterProperties(node);
    return style;
}
std::uint16_t mask(pugi::xml_node node, std::uint16_t all) {
    const auto value = identifier(node, "direct", true);
    if (value & ~static_cast<std::uint64_t>(all))
        throw std::runtime_error("Invalid direct-formatting mask");
    return static_cast<std::uint16_t>(value);
}
} // namespace
std::string serializeNative(const Document &document) {
    if (document.docxSource)
        throw std::runtime_error("Cannot save this DOCX as WFG: native persistence does not yet "
                                 "retain its original unsupported content. Save as DOCX instead.");
    validateDocument(document);
    pageGeometry(document.page);
    pugi::xml_document xml;
    auto root = xml.append_child("wordforge");
    std::set<std::uint64_t> imageIds;
    for (const auto &paragraph : document.paragraphs)
        for (const auto &run : paragraph.runs)
            if (const auto *image = run.image())
                imageIds.insert(image->resourceId);
    const bool tables = !document.tables.empty();
    // WFG9 only for footnotes or kept DOCX package parts (which need the ZIP transport).
    const bool preserving = document.preserved != nullptr;
    const bool noted = !document.footnotes.empty() || !document.comments.empty();
    // WFG10 only for tracked changes, so other files stay readable by 0.6.5.
    const bool reviewed = document.trackChanges || !document.revisions.empty();
    // WFG11 only for table borders, cell shading, first-line or right indents or justified
    // text, so other files stay readable by 0.6.6.
    auto indented = [](const auto &p) {
        return p.indentFirstLine != decltype(p.indentFirstLine){} ||
               p.indentRight != decltype(p.indentRight){} ||
               p.alignment == decltype(p.alignment){Alignment::Justify};
    };
    const bool decorated =
        std::any_of(
            document.tables.begin(), document.tables.end(),
                    [](const Table &t) { return t.border != TableBorder{} || !t.shading.empty(); }) ||
        std::any_of(document.paragraphs.begin(), document.paragraphs.end(),
                    [&](const Paragraph &p) { return indented(p); }) ||
        std::any_of(document.styles.paragraphStyles.begin(), document.styles.paragraphStyles.end(),
                    [&](const ParagraphStyle &s) { return indented(s.paragraph); });
    bool formattedBands = false, tabledBands = false;
    forEachBand(document, [&](const PageBand &band) {
        if (!band.content)
            return;
        formattedBands = true;
        tabledBands = tabledBands || !band.content->tables.empty();
        for (const auto &paragraph : band.content->paragraphs)
            for (const auto &run : paragraph.runs)
                if (const auto *image = run.image())
                    imageIds.insert(image->resourceId);
    });
    // So are margins that a tall header or footer does not move.
    formattedBands = formattedBands || document.page.fixedTop || document.page.fixedBottom ||
                     std::any_of(document.paragraphs.begin(), document.paragraphs.end(), [](const Paragraph &p) {
                         return p.sectionBreak &&
                                (p.sectionBreak->page.fixedTop || p.sectionBreak->page.fixedBottom);
                     });
    const bool packaged = tables || !imageIds.empty() || preserving;
    // WFG6 only when styles were customized; built-in styles keep files readable by 0.6.0.
    const bool styled = document.styles != builtinStyles();
    // WFG7 only when character styles exist, so other styled files stay readable by 0.6.2.
    const bool characterStyled = !document.styles.characterStyles.empty();
    // WFG8 only for headers/footers or table widths/merges, so other files stay readable
    // by 0.6.3.
    const bool banded =
        !document.page.header.empty() || !document.page.footer.empty() ||
        document.page.differentFirstPage ||
        std::any_of(document.tables.begin(), document.tables.end(),
                    [](const Table &t) { return !t.widths.empty() || !t.merges.empty(); });
    // WFG6 and later store paragraph style names and direct-formatting masks.
    // WFG12 only for Word theme colours, links, endnotes or fields, so other files stay
    // readable by 0.6.7.
    auto themedCharacter = [](const CharacterProperties &c) {
        return c.color && c.theme && activeTheme(*c.theme, *c.color);
    };
    const bool themed =
        !document.fields.empty() ||
        std::any_of(document.paragraphs.begin(), document.paragraphs.end(),
                    [](const Paragraph &p) {
                        return std::any_of(p.runs.begin(), p.runs.end(), [](const Run &r) {
                            return activeTheme(r.style.theme, r.style.color).has_value() ||
                                   !r.link.empty() || (r.note() && r.note()->endnote);
                        });
                    }) ||
        std::any_of(document.styles.paragraphStyles.begin(), document.styles.paragraphStyles.end(),
                    [&](const ParagraphStyle &s) { return themedCharacter(s.character); }) ||
        std::any_of(document.styles.characterStyles.begin(), document.styles.characterStyles.end(),
                    [&](const NamedCharacterStyle &s) { return themedCharacter(s.character); });
    // WFG13 only for sections or columns, so other files stay readable by 0.6.8.
    const bool sectioned =
        document.page.columns != 1 || document.page.columnGap != 36 ||
        std::any_of(document.paragraphs.begin(), document.paragraphs.end(),
                    [](const Paragraph &p) { return p.sectionBreak.has_value(); });
    const bool tabbed =
        std::any_of(document.paragraphs.begin(), document.paragraphs.end(),
                    [](const auto &p) { return !p.tabs.empty() || (p.direct & TabsField); }) ||
        std::any_of(document.styles.paragraphStyles.begin(), document.styles.paragraphStyles.end(),
                    [](const auto &s) { return s.paragraph.tabs.has_value(); });
    const bool kept =
        std::any_of(document.paragraphs.begin(), document.paragraphs.end(),
                    [](const Paragraph &p) {
                        return p.keepWithNext || p.keepLines ||
                               (p.direct & (KeepWithNextField | KeepLinesField));
                    }) ||
        std::any_of(document.styles.paragraphStyles.begin(), document.styles.paragraphStyles.end(),
                    [](const ParagraphStyle &s) {
                        return s.paragraph.keepWithNext.has_value() || s.paragraph.keepLines.has_value();
                    });
    const bool widowed = std::any_of(document.paragraphs.begin(), document.paragraphs.end(),
        [](const Paragraph &p) { return p.widowControl || (p.direct & WidowControlField); }) ||
        std::any_of(document.styles.paragraphStyles.begin(), document.styles.paragraphStyles.end(),
        [](const ParagraphStyle &s) { return s.paragraph.widowControl.has_value(); });
    const bool baseline = std::any_of(document.paragraphs.begin(), document.paragraphs.end(),
        [](const Paragraph &p) { return std::any_of(p.runs.begin(), p.runs.end(), [](const Run &r) {
            return r.style.baseline != TextBaseline::Normal || (r.direct & BaselineField);
        }); }) || std::any_of(document.styles.paragraphStyles.begin(), document.styles.paragraphStyles.end(),
        [](const ParagraphStyle &s) { return s.character.baseline.has_value(); }) ||
        std::any_of(document.styles.characterStyles.begin(), document.styles.characterStyles.end(),
        [](const NamedCharacterStyle &s) { return s.character.baseline.has_value(); });
    // WFG18 only for contextual or character spacing or list levels and definitions, so
    // other files stay readable by 0.6.12.
    const bool spaced =
        std::any_of(document.paragraphs.begin(), document.paragraphs.end(),
                    [](const Paragraph &p) {
                        return p.contextualSpacing || (p.direct & ContextualSpacingField) ||
                               std::any_of(p.runs.begin(), p.runs.end(), [](const Run &r) {
                                   return r.style.spacing != 0 || (r.direct & SpacingField);
                               });
                    }) ||
        std::any_of(document.styles.paragraphStyles.begin(), document.styles.paragraphStyles.end(),
                    [](const ParagraphStyle &s) {
                        return s.paragraph.contextualSpacing.has_value() ||
                               s.character.spacing.has_value();
                    }) ||
        std::any_of(document.styles.characterStyles.begin(), document.styles.characterStyles.end(),
                    [](const NamedCharacterStyle &s) { return s.character.spacing.has_value(); }) ||
        // and for list levels and numbering definitions
        !document.lists.empty() ||
        std::any_of(document.paragraphs.begin(), document.paragraphs.end(),
                    [](const Paragraph &p) { return p.listId || p.listLevel; });
    // WFG19 only for even-page headers and footers, bookmark ranges or cell borders, so
    // other files stay readable by 0.6.13.
    const bool paired =
        document.page.differentOddEven || !document.page.evenHeader.empty() ||
        !document.page.evenFooter.empty() ||
        std::any_of(document.bookmarks.begin(), document.bookmarks.end(),
                    [](const Bookmark &b) { return b.end.has_value(); }) ||
        std::any_of(document.tables.begin(), document.tables.end(),
                    [](const Table &t) { return !t.cellBorders.empty(); });
    // WFG20 only for first-page headers and footers, dashed, dotted and double borders or
    // diagonal cell borders,
    // so other files stay readable by 0.6.14.
    auto styledBorder = [](const TableBorder &b) { return b.style != BorderStyle::Single; };
    const bool titled =
        !document.page.firstHeader.empty() || !document.page.firstFooter.empty() ||
        std::any_of(document.tables.begin(), document.tables.end(), [&](const Table &t) {
            return styledBorder(t.border) ||
                   std::any_of(t.cellBorders.begin(), t.cellBorders.end(), [&](const CellBorder &c) {
                       return styledBorder(c.border) ||
                              static_cast<int>(c.side) > static_cast<int>(CellSide::Left);
                   });
        });
    // WFG21 only for unequal page margins, underline styles or capitals, so other files stay
    // readable by 0.6.15.
    auto styledLine = [](const CharacterProperties &c) {
        return c.underlineStyle.has_value() || c.caps.has_value() || c.smallCaps.has_value();
    };
    const bool margined =
        !document.page.uniformMargins() ||
        std::any_of(document.paragraphs.begin(), document.paragraphs.end(), [](const Paragraph &p) {
            return (p.sectionBreak && !p.sectionBreak->page.uniformMargins()) ||
                   std::any_of(p.runs.begin(), p.runs.end(), [](const Run &r) {
                       return (r.style.underline &&
                               r.style.underlineStyle != UnderlineStyle::Single) ||
                              r.style.caps || r.style.smallCaps || (r.direct & CapsField);
                   });
        }) ||
        std::any_of(document.styles.paragraphStyles.begin(), document.styles.paragraphStyles.end(),
                    [&](const ParagraphStyle &s) { return styledLine(s.character); }) ||
        std::any_of(document.styles.characterStyles.begin(), document.styles.characterStyles.end(),
                    [&](const NamedCharacterStyle &s) { return styledLine(s.character); });
    const bool tableGeometry = std::any_of(document.tables.begin(), document.tables.end(),
        [](const Table &table) {
            return table.padding != CellPadding{} || table.minimumRowHeight != 24 ||
                   !table.rowHeights.empty() || !table.cellFormats.empty();
        });
    const bool rowPagination = std::any_of(document.tables.begin(), document.tables.end(),
        [](const Table &table) {
            return table.headerRows != 0 || std::any_of(table.rowCantSplit.begin(),
                table.rowCantSplit.end(), [](bool value) { return value; });
        });
    const bool floating = std::any_of(document.paragraphs.begin(), document.paragraphs.end(),
        [](const Paragraph &p) { return std::any_of(p.runs.begin(), p.runs.end(),
            [](const Run &r) { return r.image() && r.image()->floating.has_value(); }); });
    const bool equations = std::any_of(document.paragraphs.begin(), document.paragraphs.end(),
        [](const Paragraph &p) { return std::any_of(p.runs.begin(), p.runs.end(),
            [](const Run &r) { return r.equation() != nullptr; }); });
    // WFG25: content controls, editable regions and editing restrictions.
    const bool controlled = !document.controls.empty() || !document.editableRegions.empty() ||
                            document.protection != Protection{};
    // WFG26 only for fonts taken from the Word theme, so other files stay readable by 0.6.26.
    auto themeFonted = [](const CharacterProperties &c) {
        return c.family && c.themeFont &&
               activeThemeFont(*c.themeFont, *c.family) != ThemeFontSlot::None;
    };
    const bool fontThemed =
        std::any_of(document.styles.paragraphStyles.begin(), document.styles.paragraphStyles.end(),
                    [&](const ParagraphStyle &s) { return themeFonted(s.character); }) ||
        std::any_of(document.styles.characterStyles.begin(), document.styles.characterStyles.end(),
                    [&](const NamedCharacterStyle &s) { return themeFonted(s.character); }) ||
        std::any_of(document.paragraphs.begin(), document.paragraphs.end(), [](const Paragraph &p) {
            return std::any_of(p.runs.begin(), p.runs.end(), [](const Run &r) {
                return activeThemeFont(r.style.themeFont, r.style.family) != ThemeFontSlot::None;
            });
        });
    // WFG27 only for exact and minimum line heights, sections with their own headers, page
    // number starts and formats and header distances, so other files stay readable by 0.6.27.
    const bool fixedLines =
        std::any_of(document.styles.paragraphStyles.begin(), document.styles.paragraphStyles.end(),
                    [](const ParagraphStyle &s) { return s.paragraph.lineHeight.has_value(); }) ||
        !plainNumbers(document.page, document.page.anyBand()) ||
        std::any_of(document.paragraphs.begin(), document.paragraphs.end(), [&](const Paragraph &p) {
            return p.lineHeight.rule != LineRule::Multiple ||
                   (p.sectionBreak &&
                    (p.sectionBreak->ownBands ||
                     !plainNumbers(p.sectionBreak->page, showsBands(document, *p.sectionBreak))));
        });
    const bool nested = std::any_of(document.tables.begin(), document.tables.end(),
                                    [](const Table &table) { return table.parent.has_value(); });
    // WFG30 only for tracked formatting changes, so other files stay readable by 0.6.30.
    const bool reformatted =
        std::any_of(document.paragraphs.begin(), document.paragraphs.end(), [](const Paragraph &p) {
            return p.formatChange || std::any_of(p.runs.begin(), p.runs.end(), [](const Run &r) {
                       return r.formatChange.has_value();
                   });
        });
    const bool semantic = tabledBands || reformatted || nested || formattedBands || fixedLines || fontThemed || controlled || equations || floating || styled || banded || preserving || noted || reviewed || decorated ||
                          themed || sectioned || tabbed || kept || widowed || baseline || spaced ||
                          paired || titled || margined || tableGeometry || rowPagination;
    // WFG29 only for tables inside tables, so other files stay readable by 0.6.29, and WFG31
    // only for tables in headers and footers.
    root.append_attribute("version") = tabledBands ? "31" : reformatted ? "30" : nested ? "29" : formattedBands ? "28" : fixedLines ? "27" : fontThemed ? "26" : controlled ? "25" : equations ? "24" : floating || rowPagination ? "23" : tableGeometry ? "22" : margined ? "21" : titled ? "20" : paired ? "19" : spaced ? "18" : baseline ? "17" : widowed ? "16" : kept                         ? "15"
                                       : tabbed                     ? "14"
                                       : sectioned                  ? "13"
                                       : themed                     ? "12"
                                       : decorated                  ? "11"
                                       : reviewed                   ? "10"
                                       : preserving || noted        ? "9"
                                       : banded                     ? "8"
                                       : characterStyled            ? "7"
                                       : styled                     ? "6"
                                       : tables                     ? "5"
                                       : packaged                   ? "4"
                                       : document.bookmarks.empty() ? "2"
                                                                    : "3";
    opc::Parts parts;
    for (const auto id : imageIds) {
        const auto &resource = document.images.at(id);
        auto node = root.append_child("imageResource");
        const auto path = "images/" + std::to_string(id) + ".png";
        node.append_attribute("id") = static_cast<unsigned long long>(id);
        node.append_attribute("path") = path.c_str();
        node.append_attribute("pixelWidth") = resource->pixelWidth;
        node.append_attribute("pixelHeight") = resource->pixelHeight;
        parts.emplace(path, resource->png);
    }
    root.append_attribute("nextId") = static_cast<unsigned long long>(document.nextId);
    root.append_attribute("width") = document.page.width;
    root.append_attribute("height") = document.page.height;
    // `margin` is the top margin and, when all four are equal, every margin.
    root.append_attribute("margin") = document.page.marginTop;
    if (!document.page.uniformMargins()) {
        root.append_attribute("marginBottom") = document.page.marginBottom;
        root.append_attribute("marginLeft") = document.page.marginLeft;
        root.append_attribute("marginRight") = document.page.marginRight;
    }
    if (document.page.columns != 1 || document.page.columnGap != 36) {
        root.append_attribute("columns") = static_cast<unsigned long long>(document.page.columns);
        root.append_attribute("columnGap") = document.page.columnGap;
    }
    if (document.page.differentFirstPage)
        root.append_attribute("differentFirstPage") = "true";
    if (document.page.differentOddEven)
        root.append_attribute("differentOddEven") = "true";
    if (document.trackChanges)
        root.append_attribute("trackChanges") = "true";
    if (document.protection.mode != ProtectionMode::None) {
        static const char *modes[] = {"none", "readOnly", "comments", "trackedChanges", "forms"};
        root.append_attribute("protection") = modes[static_cast<unsigned>(document.protection.mode)];
    }
    if (document.protection.formatting)
        root.append_attribute("protectionFormatting") = "true";
    if (document.protection.password)
        root.append_attribute("protectionPassword") = "true";
    writePageNumbers(root, document.page, "page", document.page.anyBand(), formattedBands);
    for (const auto &revision : document.revisions) {
        auto node = root.append_child("revision");
        node.append_attribute("id") = static_cast<unsigned long long>(revision.id);
        node.append_attribute("author") = revision.author.c_str();
        if (!revision.date.empty())
            node.append_attribute("date") = revision.date.c_str();
    }
    const auto writeFormat = [&](pugi::xml_node node, const ParagraphFormat &format,
                                 const std::string &style, ParagraphMask direct) {
        node.append_attribute("align") = static_cast<int>(format.alignment);
        node.append_attribute("after") = format.spaceAfter;
        if (format.list != ListKind::None)
            node.append_attribute("list") = static_cast<int>(format.list);
        if (semantic) {
            if (style != "Normal")
                node.append_attribute("style") = style.c_str();
            if (direct)
                node.append_attribute("direct") = direct;
        } else if (const auto preset = presetFor(style);
                   preset && *preset != ParagraphPreset::Normal)
            node.append_attribute("preset") = static_cast<int>(*preset);
        if (format.indentLeft)
            node.append_attribute("indent") = format.indentLeft;
        if (format.indentFirstLine)
            node.append_attribute("firstLine") = format.indentFirstLine;
        if (!format.tabs.empty())
            node.append_attribute("tabs") = writeTabs(format.tabs).c_str();
        if (format.indentRight)
            node.append_attribute("rightIndent") = format.indentRight;
        if (format.spaceBefore)
            node.append_attribute("before") = format.spaceBefore;
        if (format.lineSpacing != 1.15)
            node.append_attribute("line") = format.lineSpacing;
        writeLineHeight(node, format.lineHeight);
        if (format.pageBreakBefore)
            node.append_attribute("break") = true;
        if (format.keepWithNext)
            node.append_attribute("keepNext") = true;
        if (format.keepLines)
            node.append_attribute("keepLines") = true;
        if (format.widowControl)
            node.append_attribute("widow") = true;
        if (format.contextualSpacing)
            node.append_attribute("contextual") = true;
        if (format.listId)
            node.append_attribute("listId") = static_cast<unsigned long long>(format.listId);
        if (format.listLevel)
            node.append_attribute("level") = static_cast<unsigned>(format.listLevel);
    };
    const auto writeCharacter = [&](pugi::xml_node node, const CharacterStyle &style,
                                    CharacterMask direct, const std::string &characterStyle) {
        node.append_attribute("family") = style.family.c_str();
        writeThemeFont(node, style.themeFont, style.family);
        node.append_attribute("size") = style.size;
        node.append_attribute("bold") = style.bold;
        node.append_attribute("italic") = style.italic;
        node.append_attribute("underline") = style.underline;
        if (style.underline && style.underlineStyle != UnderlineStyle::Single)
            node.append_attribute("underlineStyle") =
                underlineStyleNames[static_cast<int>(style.underlineStyle)];
        node.append_attribute("color") = static_cast<unsigned long long>(style.color);
        if (activeTheme(style.theme, style.color))
            node.append_attribute("theme") = themeColorText(style.theme).c_str();
        if (style.strike)
            node.append_attribute("strike") = true;
        if (style.caps)
            node.append_attribute("caps") = true;
        if (style.smallCaps)
            node.append_attribute("smallCaps") = true;
        if (style.baseline != TextBaseline::Normal)
            node.append_attribute("baseline") = static_cast<unsigned>(style.baseline);
        if (style.spacing)
            node.append_attribute("spacing") = style.spacing;
        if (style.highlight)
            node.append_attribute("highlight") =
                static_cast<unsigned long long>(style.highlight);
        if (semantic && direct)
            node.append_attribute("direct") = direct;
        if (!characterStyle.empty())
            node.append_attribute("cstyle") = characterStyle.c_str();
    };
    const ParagraphWriter writeParagraph = [&](pugi::xml_node parent, const Paragraph &p) {
        auto paragraph = parent.append_child("p");
        paragraph.append_attribute("id") = static_cast<unsigned long long>(p.id);
        if (p.cell) {
            paragraph.append_attribute("table") = static_cast<unsigned long long>(p.cell->tableId);
            paragraph.append_attribute("row") = static_cast<unsigned long long>(p.cell->row);
            paragraph.append_attribute("column") = static_cast<unsigned long long>(p.cell->column);
        }
        writeFormat(paragraph, p, p.style, p.direct);
        if (const auto &end = p.sectionBreak) {
            paragraph.append_attribute("section") = end->continuous ? "continuous" : "page";
            paragraph.append_attribute("sectionWidth") = end->page.width;
            paragraph.append_attribute("sectionHeight") = end->page.height;
            paragraph.append_attribute("sectionMargin") = end->page.marginTop;
            if (!end->page.uniformMargins()) {
                paragraph.append_attribute("sectionMarginBottom") = end->page.marginBottom;
                paragraph.append_attribute("sectionMarginLeft") = end->page.marginLeft;
                paragraph.append_attribute("sectionMarginRight") = end->page.marginRight;
            }
            paragraph.append_attribute("sectionColumns") =
                static_cast<unsigned long long>(end->page.columns);
            paragraph.append_attribute("sectionGap") = end->page.columnGap;
            writePageNumbers(paragraph, end->page, "section", showsBands(document, *end), formattedBands);
        }
        // The formatting before a tracked change: the paragraph's first, and each run's
        // right before the run.
        if (const auto &was = p.formatChange) {
            auto node = paragraph.append_child("formatWas");
            node.append_attribute("revision") = static_cast<unsigned long long>(was->revision);
            writeFormat(node, was->format, was->style, was->direct);
        }
        for (const auto &r : p.runs) {
            if (const auto &was = r.formatChange) {
                auto node = paragraph.append_child("textWas");
                node.append_attribute("revision") = static_cast<unsigned long long>(was->revision);
                writeCharacter(node, was->style, was->direct, was->characterStyle);
            }
            const auto *image = r.image();
            auto run = paragraph.append_child(image ? "image" : r.note() ? "note" : r.equation() ? "equation" : "r");
            if (const auto *equation = r.equation()) {
                run.append_attribute("linear") = utf8(equation->linear).c_str();
                if (equation->display)
                    run.append_attribute("display") = true;
            }
            if (r.note())
                run.append_attribute("id") = static_cast<unsigned long long>(r.note()->id);
            if (r.note() && r.note()->endnote)
                run.append_attribute("endnote") = true;
            if (image) {
                run.append_attribute("resource") =
                    static_cast<unsigned long long>(image->resourceId);
                run.append_attribute("width") = image->width;
                run.append_attribute("height") = image->height;
                run.append_attribute("description") = image->description.c_str();
                if (const auto &f = image->floating) {
                    run.append_attribute("floatH") = static_cast<unsigned>(f->horizontal);
                    run.append_attribute("floatV") = static_cast<unsigned>(f->vertical);
                    run.append_attribute("floatX") = f->x;
                    run.append_attribute("floatY") = f->y;
                    run.append_attribute("wrap") = static_cast<unsigned>(f->wrap);
                    run.append_attribute("behindText") = f->behindText;
                    run.append_attribute("distT") = f->distanceTop;
                    run.append_attribute("distB") = f->distanceBottom;
                    run.append_attribute("distL") = f->distanceLeft;
                    run.append_attribute("distR") = f->distanceRight;
                    run.append_attribute("zOrder") = f->relativeHeight;
                    run.append_attribute("overlap") = f->allowOverlap;
                    run.append_attribute("inCell") = f->layoutInCell;
                    run.append_attribute("locked") = f->locked;
                }
            }
            writeCharacter(run, r.style, r.direct, r.characterStyle);
            if (!r.link.empty())
                run.append_attribute("link") = r.link.c_str();
            if (r.inserted)
                run.append_attribute("ins") = static_cast<unsigned long long>(r.inserted);
            if (r.deleted)
                run.append_attribute("del") = static_cast<unsigned long long>(r.deleted);
            if (!image && !r.note() && !r.equation())
                run.append_child(pugi::node_pcdata).set_value(utf8(r.text()).c_str());
        }
    };
    writeBands(root, document.page, writeParagraph);
    // The headers and footers of sections that have their own, by the paragraph ending them.
    for (const auto &p : document.paragraphs)
        if (p.sectionBreak && p.sectionBreak->ownBands) {
            auto node = root.append_child("sectionBands");
            node.append_attribute("paragraph") = static_cast<unsigned long long>(p.id);
            if (p.sectionBreak->page.differentFirstPage)
                node.append_attribute("differentFirstPage") = true;
            writeBands(node, p.sectionBreak->page, writeParagraph);
        }
    if (semantic) // WFG6 and later always list the paragraph styles
        for (const auto &style : document.styles.paragraphStyles)
            writeStyle(root, style);
    for (const auto &style : document.styles.characterStyles) {
        auto node = root.append_child("charStyle");
        node.append_attribute("id") = style.id.c_str();
        node.append_attribute("name") = style.name.c_str();
        if (!style.basedOn.empty())
            node.append_attribute("basedOn") = style.basedOn.c_str();
        writeCharacterProperties(node, style.character);
    }
    for (const auto &comment : document.comments) {
        auto node = root.append_child("comment");
        node.append_attribute("id") = static_cast<unsigned long long>(comment.id);
        node.append_attribute("author") = comment.author.c_str();
        if (!comment.date.empty())
            node.append_attribute("date") = comment.date.c_str();
        node.append_attribute("text") = utf8(comment.text).c_str();
        node.append_attribute("startParagraph") =
            static_cast<unsigned long long>(comment.start.paragraphId);
        node.append_attribute("startOffset") =
            static_cast<unsigned long long>(comment.start.offset);
        node.append_attribute("endParagraph") =
            static_cast<unsigned long long>(comment.end.paragraphId);
        node.append_attribute("endOffset") = static_cast<unsigned long long>(comment.end.offset);
    }
    for (const auto &field : document.fields) {
        auto node = root.append_child("field");
        node.append_attribute("id") = static_cast<unsigned long long>(field.id);
        node.append_attribute("instruction") = field.instruction.c_str();
        node.append_attribute("startParagraph") =
            static_cast<unsigned long long>(field.start.paragraphId);
        node.append_attribute("startOffset") = static_cast<unsigned long long>(field.start.offset);
        node.append_attribute("endParagraph") =
            static_cast<unsigned long long>(field.end.paragraphId);
        node.append_attribute("endOffset") = static_cast<unsigned long long>(field.end.offset);
    }
    for (const auto &control : document.controls) {
        static const char *kinds[] = {"richText", "plainText", "checkBox", "dropDownList", "comboBox", "date", "other"};
        auto node = root.append_child("contentControl");
        node.append_attribute("id") = static_cast<unsigned long long>(control.id);
        node.append_attribute("kind") = kinds[static_cast<unsigned>(control.kind)];
        auto flag = [&](const char *name, bool on) {
            if (on)
                node.append_attribute(name) = "true";
        };
        flag("block", control.block);
        if (!control.title.empty())
            node.append_attribute("title") = control.title.c_str();
        if (!control.tag.empty())
            node.append_attribute("tag") = control.tag.c_str();
        flag("lockContents", control.lockContents);
        flag("lockControl", control.lockControl);
        flag("placeholder", control.placeholder);
        flag("checked", control.checked);
        if (!control.dateFormat.empty())
            node.append_attribute("dateFormat") = control.dateFormat.c_str();
        if (!control.date.empty())
            node.append_attribute("date") = control.date.c_str();
        if (!control.wordProperties.empty())
            node.append_attribute("wordProperties") = control.wordProperties.c_str();
        node.append_attribute("startParagraph") = static_cast<unsigned long long>(control.start.paragraphId);
        node.append_attribute("startOffset") = static_cast<unsigned long long>(control.start.offset);
        node.append_attribute("endParagraph") = static_cast<unsigned long long>(control.end.paragraphId);
        node.append_attribute("endOffset") = static_cast<unsigned long long>(control.end.offset);
        for (const auto &item : control.items) {
            auto entry = node.append_child("item");
            entry.append_attribute("text") = utf8(item.text).c_str();
            entry.append_attribute("value") = item.value.c_str();
        }
    }
    for (const auto &region : document.editableRegions) {
        auto node = root.append_child("editableRegion");
        node.append_attribute("id") = static_cast<unsigned long long>(region.id);
        node.append_attribute("editor") = region.editor.c_str();
        if (!region.group)
            node.append_attribute("person") = "true";
        node.append_attribute("startParagraph") = static_cast<unsigned long long>(region.start.paragraphId);
        node.append_attribute("startOffset") = static_cast<unsigned long long>(region.start.offset);
        node.append_attribute("endParagraph") = static_cast<unsigned long long>(region.end.paragraphId);
        node.append_attribute("endOffset") = static_cast<unsigned long long>(region.end.offset);
    }
    for (const auto &note : document.footnotes) {
        auto node = root.append_child("footnote");
        node.append_attribute("id") = static_cast<unsigned long long>(note.id);
        node.append_attribute("text") = utf8(note.text).c_str();
    }
    if (preserving) {
        std::size_t number = 0;
        for (const auto &part : document.preserved->parts) {
            const auto stored = "preserved/" + std::to_string(number++);
            auto node = root.append_child("preservedPart");
            node.append_attribute("path") = part.path.c_str();
            if (!part.contentType.empty())
                node.append_attribute("contentType") = part.contentType.c_str();
            node.append_attribute("part") = stored.c_str();
            parts.emplace(stored, part.data);
        }
        for (const auto &relationship : document.preserved->relationships) {
            auto node = root.append_child("preservedRelationship");
            if (relationship.package)
                node.append_attribute("package") = "true";
            node.append_attribute("type") = relationship.type.c_str();
            node.append_attribute("target") = relationship.target.c_str();
        }
    }
    for (const auto &definition : document.lists) {
        auto node = root.append_child("list");
        node.append_attribute("id") = static_cast<unsigned long long>(definition.id);
        for (const auto &level : definition.levels) {
            auto item = node.append_child("level");
            item.append_attribute("format") = static_cast<unsigned>(level.format);
            item.append_attribute("text") = utf8(level.text).c_str();
            item.append_attribute("start") = static_cast<unsigned long long>(level.start);
        }
    }
    for (const auto &table : document.tables)
        writeTable(root, table);
    for (const auto &p : document.paragraphs) {
        writeParagraph(root, p);
    }
    for (const auto &bookmark : document.bookmarks) {
        auto node = root.append_child("bookmark");
        node.append_attribute("id") = static_cast<unsigned long long>(bookmark.id);
        node.append_attribute("name") = bookmark.name.c_str();
        node.append_attribute("paragraph") =
            static_cast<unsigned long long>(bookmark.anchor.paragraphId);
        node.append_attribute("offset") = static_cast<unsigned long long>(bookmark.anchor.offset);
        node.append_attribute("affinity") =
            bookmark.anchor.affinity == Affinity::Before ? "before" : "after";
        if (const auto &end = bookmark.end) {
            node.append_attribute("endParagraph") = static_cast<unsigned long long>(end->paragraphId);
            node.append_attribute("endOffset") = static_cast<unsigned long long>(end->offset);
            node.append_attribute("endAffinity") =
                end->affinity == Affinity::Before ? "before" : "after";
        }
    }
    std::ostringstream output;
    xml.save(output, "  ", pugi::format_default, pugi::encoding_utf8);
    auto result = output.str();
    if (packaged || result.size() > maxPlainBytes) {
        parts.emplace("document.xml", std::move(result));
        result = opc::write(parts, nativePackage);
    }
    // Validate both directions at the persistence boundary.
    parseNative(result);
    return result;
}
Document parseNative(const std::string &input) {
    const bool packaged = input.starts_with("PK");
    opc::Parts parts;
    if (packaged) {
        parts = opc::read(input, nativePackage);
        if (!parts.contains("document.xml"))
            throw std::runtime_error("Native package has no document.xml");
    }
    const auto &bytes = packaged ? parts.at("document.xml") : input;
    std::set<std::string> consumed{"document.xml"};
    if (bytes.size() > (packaged ? maxBytes : maxPlainBytes))
        throw std::runtime_error(packaged ? "Native document exceeds 256 MiB limit"
                                          : "Native document exceeds 16 MiB limit");
    utf16(bytes);
    if (bytes.find("<!DOCTYPE") != std::string::npos || bytes.find("<!ENTITY") != std::string::npos)
        throw std::runtime_error("DTD and entity declarations are not accepted");
    pugi::xml_document xml;
    auto parsed = xml.load_buffer(bytes.data(), bytes.size(),
                                  pugi::parse_default | pugi::parse_ws_pcdata, pugi::encoding_utf8);
    if (!parsed)
        throw std::runtime_error(std::string("Invalid native document: ") + parsed.description());
    auto root = xml.document_element();
    for (auto child : xml.children())
        if (child != root && !indentation(child))
            throw std::runtime_error("Expected exactly one document root");
    const std::string_view version = root.attribute("version").value();
    if (std::string_view(root.name()) != "wordforge" ||
        (version != "1" && version != "2" && version != "3" && version != "4" && version != "5" &&
         version != "6" && version != "7" && version != "8" && version != "9" && version != "10" &&
         version != "11" && version != "12" && version != "13" && version != "14" &&
         version != "15" && version != "16" && version != "17" && version != "18" &&
         version != "19" && version != "20" && version != "21" && version != "22" && version != "23" &&
         version != "24" && version != "25" && version != "26" && version != "27" && version != "28" && version != "29" &&
         version != "30" && version != "31"))
        throw std::runtime_error("Unsupported native document version");
    // WFG7 is WFG6 plus character styles; WFG8 adds headers and footers.
    // WFG9 adds DOCX package parts kept from an imported file.
    // WFG20 adds first-page headers and footers.
    // WFG21 adds unequal page margins.
    // WFG26 adds theme font references.
    // WFG27 adds exact and minimum line heights.
    // WFG28 adds formatted headers and footers.
    // WFG29 adds tables inside table cells.
    // WFG30 adds tracked formatting changes.
    // WFG31 adds tables in headers and footers.
    const bool v31 = version == "31";
    const bool v30 = version == "30" || v31;
    const bool v29 = version == "29" || v30;
    const bool v28 = version == "28" || v29;
    const bool v27 = version == "27" || v28;
    const bool v26 = version == "26" || v27;
    const bool v25 = version == "25" || v26;
    const bool v24 = version == "24" || v25;
    const bool v23 = version == "23" || v24;
    const bool v22 = version == "22" || v23;
    const bool v21 = version == "21" || v22;
    const bool v20 = version == "20" || v21;
    const bool v19 = version == "19" || v20;
    const bool v18 = version == "18" || v19;
    const bool v17 = version == "17" || v18;
    const bool v16 = version == "16" || v17;
    const bool v15 = version == "15" || v16;
    const bool v14 = version == "14" || v15;
    const bool v13 = version == "13" || v14;
    const bool v12 = version == "12" || v13;
    const bool v11 = version == "11" || v12;
    const bool v10 = version == "10" || v11;
    const bool v9 = version == "9" || v10;
    const bool v8 = version == "8" || v9;
    const bool v7 = version == "7" || v8;
    const bool v6 = version == "6" || v7;
    // Legacy versions are plain XML unless their XML is too long for that, which only
    // writers since 0.6.24 produce.
    if (!v6 && packaged != (version == "4" || version == "5") &&
        !(packaged && bytes.size() > maxPlainBytes))
        throw std::runtime_error("WFG4/5 require ZIP transport; legacy versions require XML");
    if (version == "1")
        attributes(root, {"version", "width", "height", "margin"});
    else if (v25)
        attributes(root, {"version", "width", "height", "margin", "nextId", "differentFirstPage",
                          "trackChanges", "columns", "columnGap", "differentOddEven",
                          "marginBottom", "marginLeft", "marginRight", "protection",
                          "protectionFormatting", "protectionPassword",
                          v27 ? "pageFirstNumber" : "version", v27 ? "pageNumberFormat" : "version",
                          v27 ? "pageHeaderDistance" : "version",
                          v27 ? "pageFooterDistance" : "version",
                          v28 ? "pageFixedTop" : "version", v28 ? "pageFixedBottom" : "version"});
    else if (v21)
        attributes(root, {"version", "width", "height", "margin", "nextId", "differentFirstPage",
                          "trackChanges", "columns", "columnGap", "differentOddEven",
                          "marginBottom", "marginLeft", "marginRight"});
    else if (v19)
        attributes(root, {"version", "width", "height", "margin", "nextId", "differentFirstPage",
                          "trackChanges", "columns", "columnGap", "differentOddEven"});
    else if (v13)
        attributes(root, {"version", "width", "height", "margin", "nextId", "differentFirstPage",
                          "trackChanges", "columns", "columnGap"});
    else if (v10)
        attributes(root, {"version", "width", "height", "margin", "nextId", "differentFirstPage",
                          "trackChanges"});
    else if (v8)
        attributes(root, {"version", "width", "height", "margin", "nextId", "differentFirstPage"});
    else
        attributes(root, {"version", "width", "height", "margin", "nextId"});
    Document document;
    document.paragraphs.clear();
    std::map<std::uint64_t, PageStyle> sectionBands; // by the paragraph ending the section
    document.nextId = 1;
    std::shared_ptr<PreservedPackage> preserved;
    if (v6)
        document.styles.paragraphStyles.clear();
    document.page = {number(root, "width", 595.28, 72, 2880),
                     number(root, "height", 841.89, 72, 2880)};
    document.page.setMargins(number(root, "margin", 56.7, 0, 1400));
    if (v21) {
        const auto top = document.page.marginTop;
        document.page.marginBottom = number(root, "marginBottom", top, 0, 1400);
        document.page.marginLeft = number(root, "marginLeft", top, 0, 1400);
        document.page.marginRight = number(root, "marginRight", top, 0, 1400);
    }
    readPageNumbers(root, document.page, "page");
    pageGeometry(document.page);
    if (v8)
        document.page.differentFirstPage = boolean(root, "differentFirstPage");
    if (v19)
        document.page.differentOddEven = boolean(root, "differentOddEven");
    if (v10)
        document.trackChanges = boolean(root, "trackChanges");
    if (v25) {
        const std::string_view mode = root.attribute("protection").value();
        static const char *modes[] = {"none", "readOnly", "comments", "trackedChanges", "forms"};
        if (!mode.empty()) {
            const auto found = std::find(std::begin(modes), std::end(modes), mode);
            if (found == std::end(modes) || found == std::begin(modes))
                throw std::runtime_error("Invalid native protection mode");
            document.protection.mode = static_cast<ProtectionMode>(found - std::begin(modes));
        }
        document.protection.formatting = boolean(root, "protectionFormatting");
        document.protection.password = boolean(root, "protectionPassword");
    }
    if (v13) {
        const auto columns = number(root, "columns", 1, 1, 6);
        if (std::floor(columns) != columns)
            throw std::runtime_error("Invalid column count");
        document.page.columns = static_cast<std::size_t>(columns);
        document.page.columnGap = number(root, "columnGap", 36, 0, 144);
    }
    const auto readFormat = [&](pugi::xml_node p, Paragraph &paragraph) {
        auto alignment = number(p, "align", 0, 0, v11 ? 3 : 2);
        if (std::floor(alignment) != alignment)
            throw std::runtime_error("Invalid alignment");
        paragraph.alignment = static_cast<Alignment>(static_cast<int>(alignment));
        paragraph.spaceAfter = number(p, "after", 8, 0, 200);
        const auto list = number(p, "list", 0, 0, 2), preset = number(p, "preset", 0, 0, 3);
        if (std::floor(list) != list || std::floor(preset) != preset)
            throw std::runtime_error("Invalid paragraph enum");
        paragraph.list = static_cast<ListKind>(static_cast<int>(list));
        if (v6) {
            if (p.attribute("style"))
                paragraph.style = p.attribute("style").value();
            if (p.attribute("direct"))
                paragraph.direct = mask(p, v18 ? AllParagraphFields : v16 ? 0x3ff : v15 ? 0x1ff : v14 ? 0x7f : 0x3f);
        } else
            paragraph.style = presetStyleId(static_cast<ParagraphPreset>(static_cast<int>(preset)));
        if (p.attribute("tabs"))
            paragraph.tabs = readTabs(p);
        paragraph.indentLeft = number(p, "indent", 0, 0, 360);
        paragraph.indentFirstLine = number(p, "firstLine", 0, -360, 360);
        paragraph.indentRight = number(p, "rightIndent", 0, 0, 360);
        paragraph.spaceBefore = number(p, "before", 0, 0, 200);
        paragraph.lineSpacing = number(p, "line", 1.15, 1, 3);
        paragraph.lineHeight = readLineHeight(p).value_or(LineHeight{});
        paragraph.pageBreakBefore = boolean(p, "break");
        paragraph.keepWithNext = boolean(p, "keepNext");
        paragraph.keepLines = boolean(p, "keepLines");
        paragraph.widowControl = boolean(p, "widow");
        paragraph.contextualSpacing = boolean(p, "contextual");
        if (p.attribute("listId"))
            paragraph.listId = identifier(p, "listId");
        const auto level = number(p, "level", 0, 0, listLevels - 1);
        if (std::floor(level) != level)
            throw std::runtime_error("Invalid list level");
        paragraph.listLevel = static_cast<std::uint8_t>(level);
    };
    const auto readCharacter = [&](pugi::xml_node r, CharacterStyle &style) {
        style.family = r.attribute("family").as_string("Arial");
        if (style.family.size() > 256)
            throw std::runtime_error("Font family too long");
        style.themeFont = readThemeFont(r, style.family);
        style.size = number(r, "size", 12, 1, 200);
        if (auto baseline = whole<unsigned>(r, "baseline", 2))
            style.baseline = static_cast<TextBaseline>(*baseline);
        style.spacing = number(r, "spacing", 0, -1584, 1584);
        style.bold = boolean(r, "bold");
        style.italic = boolean(r, "italic");
        style.underline = boolean(r, "underline");
        if (const auto drawn = underlineStyleAttribute(r)) {
            if (!style.underline)
                throw std::runtime_error("An underline style needs an underline");
            style.underlineStyle = *drawn;
        }
        style.strike = boolean(r, "strike");
        style.caps = boolean(r, "caps");
        style.smallCaps = boolean(r, "smallCaps");
        style.highlight =
            static_cast<std::uint32_t>(number(r, "highlight", 0, 0, 4294967295.0));
        style.color =
            static_cast<std::uint32_t>(number(r, "color", 0xff202631, 0, 4294967295.0));
        if (r.attribute("theme"))
            style.theme =
                parseThemeColorText(r.attribute("theme").value(), style.color);
    };
    const auto readTable = [&](pugi::xml_node p) {
        if (v23)
            attributes(p, {"id", "rows", "columns", "borderWidth", "borderColor", "borderStyle",
                           "paddingTop", "paddingRight", "paddingBottom", "paddingLeft",
                           "minimumRowHeight", "headerRows", v29 ? "inTable" : "id",
                           v29 ? "inRow" : "id", v29 ? "inColumn" : "id"});
        else if (v22)
            attributes(p, {"id", "rows", "columns", "borderWidth", "borderColor", "borderStyle",
                           "paddingTop", "paddingRight", "paddingBottom", "paddingLeft",
                           "minimumRowHeight"});
        else if (v20)
            attributes(p, {"id", "rows", "columns", "borderWidth", "borderColor", "borderStyle"});
        else if (v11)
            attributes(p, {"id", "rows", "columns", "borderWidth", "borderColor"});
        else
            attributes(p, {"id", "rows", "columns"});
        Table table{identifier(p, "id"), index(p, "rows"), index(p, "columns")};
        if (p.attribute("inTable") || p.attribute("inRow") || p.attribute("inColumn"))
            table.parent = TableCell{identifier(p, "inTable"), index(p, "inRow", true),
                                     index(p, "inColumn", true)};
        if (p.attribute("borderWidth") || p.attribute("borderColor")) {
            table.border.width = number(p, "borderWidth", 0.5, 0, 6);
            table.border.color = static_cast<std::uint32_t>(
                number(p, "borderColor", 0xff805a3b, 0, 4294967295.0));
            table.border.style = borderStyle(p, "borderStyle");
        }
        if (v22) {
            table.padding = readPadding(p, table.padding);
            table.minimumRowHeight = number(p, "minimumRowHeight", 24, 0, 2880);
        }
        if (v23 && p.attribute("headerRows"))
            table.headerRows = index(p, "headerRows", true);
        std::set<std::pair<std::size_t, std::size_t>> formattedCells;
        for (auto nested : p.children()) {
            if (indentation(nested))
                continue;
            const std::string_view name = nested.name();
            if (v23 && name == "rowPagination") {
                attributes(nested, {"cantSplit"});
                if (nested.first_child() || !nested.attribute("cantSplit") ||
                    table.rowCantSplit.size() >= table.rows || table.rowCantSplit.size() >= 1000)
                    throw std::runtime_error("Invalid native row pagination");
                table.rowCantSplit.push_back(boolean(nested, "cantSplit"));
            } else if (v22 && name == "cellFormat") {
                attributes(nested, {"row", "column", "paddingTop", "paddingRight",
                                    "paddingBottom", "paddingLeft", "alignment"});
                const auto row = index(nested, "row", true);
                const auto column = index(nested, "column", true);
                if (nested.first_child() || row >= table.rows || column >= table.columns ||
                    table.cellFormats.size() >= 10000 ||
                    !formattedCells.emplace(row, column).second)
                    throw std::runtime_error("Invalid native cell format");
                const std::string_view alignment = nested.attribute("alignment").value();
                const auto which = !nested.attribute("alignment") || alignment == "top"
                    ? CellVerticalAlignment::Top
                    : alignment == "center" ? CellVerticalAlignment::Center
                    : alignment == "bottom" ? CellVerticalAlignment::Bottom
                    : throw std::runtime_error("Invalid native cell alignment");
                table.cellFormats.push_back({row, column, readPadding(nested, table.padding), which});
            } else if (v22 && name == "rowHeight") {
                attributes(nested, {"rule", "points"});
                if (nested.first_child() || !nested.attribute("points") ||
                    table.rowHeights.size() >= table.rows || table.rowHeights.size() >= 1000)
                    throw std::runtime_error("Invalid native row height");
                const std::string_view rule = nested.attribute("rule").value();
                const auto which = rule == "auto" ? RowHeightRule::Auto
                    : rule == "atLeast" ? RowHeightRule::AtLeast
                    : rule == "exact" ? RowHeightRule::Exact
                    : throw std::runtime_error("Invalid native row height rule");
                table.rowHeights.push_back({which, number(nested, "points", 0, 0, 2880)});
            } else if (v19 && name == "cellBorder") {
                if (v20)
                    attributes(nested, {"row", "column", "side", "width", "color", "style"});
                else
                    attributes(nested, {"row", "column", "side", "width", "color"});
                if (nested.first_child() || table.cellBorders.size() >= 40000 ||
                    !nested.attribute("width") || !nested.attribute("color"))
                    throw std::runtime_error("Invalid native table cell border");
                const std::string_view side = nested.attribute("side").value();
                const auto which = side == "top"      ? CellSide::Top
                                   : side == "right"  ? CellSide::Right
                                   : side == "bottom" ? CellSide::Bottom
                                   : side == "left"     ? CellSide::Left
                                   : v20 && side == "diagonalDown" ? CellSide::DiagonalDown
                                   : v20 && side == "diagonalUp"
                                       ? CellSide::DiagonalUp
                                       : throw std::runtime_error("Invalid cell border side");
                table.cellBorders.push_back(
                    {index(nested, "row", true), index(nested, "column", true), which,
                     {number(nested, "width", 0, 0, 6),
                      static_cast<std::uint32_t>(number(nested, "color", 0, 0, 4294967295.0)),
                      borderStyle(nested, "style")}});
            } else if (v11 && name == "shade") {
                attributes(nested, {"row", "column", "color"});
                if (nested.first_child() || table.shading.size() >= 10000)
                    throw std::runtime_error("Invalid native table shading");
                table.shading.push_back(
                    {index(nested, "row", true), index(nested, "column", true),
                     static_cast<std::uint32_t>(number(nested, "color", 0, 0, 4294967295.0))});
            } else if (v8 && name == "column" && table.merges.empty() &&
                       table.shading.empty()) {
                attributes(nested, {"width"});
                if (!nested.attribute("width") || nested.first_child())
                    throw std::runtime_error("Invalid native table column");
                table.widths.push_back(number(nested, "width", 0, 0.01, 2880));
            } else if (v8 && name == "merge") {
                attributes(nested, {"row", "column", "rows", "columns"});
                if (nested.first_child() || table.merges.size() >= 10000)
                    throw std::runtime_error("Invalid native table merge");
                table.merges.push_back({index(nested, "row", true),
                                        index(nested, "column", true), index(nested, "rows"),
                                        index(nested, "columns")});
            } else
                throw std::runtime_error("Unexpected native table metadata content");
        }
        if (!table.rowHeights.empty() && table.rowHeights.size() != table.rows)
            throw std::runtime_error("Incomplete native row heights");
        return table;
    };
    const auto readParagraph = [&](pugi::xml_node p) {
        if (version == "1")
            attributes(p,
                       {"align", "after", "list", "preset", "indent", "before", "line", "break"});
        else if (v11)
            attributes(p, {"align",
                           "after",
                           "list",
                           "style",
                           "direct",
                           "indent",
                           "firstLine",
                           "rightIndent",
                           "before",
                           "line",
                           "break",
                           "id",
                           "table",
                           "row",
                           "column",
                           v13 ? "section" : "id",
                           v13 ? "sectionWidth" : "id",
                           v13 ? "sectionHeight" : "id",
                           v13 ? "sectionMargin" : "id",
                           v13 ? "sectionColumns" : "id",
                           v13 ? "sectionGap" : "id",
                           v14 ? "tabs" : "id", v15 ? "keepNext" : "id",
                           v15 ? "keepLines" : "id", v16 ? "widow" : "id",
                           v18 ? "contextual" : "id", v18 ? "listId" : "id",
                           v18 ? "level" : "id", v21 ? "sectionMarginBottom" : "id",
                           v21 ? "sectionMarginLeft" : "id", v21 ? "sectionMarginRight" : "id",
                           v27 ? "lineRule" : "id", v27 ? "lineHeight" : "id",
                           v27 ? "sectionFirstNumber" : "id", v27 ? "sectionNumberFormat" : "id",
                           v27 ? "sectionHeaderDistance" : "id",
                           v27 ? "sectionFooterDistance" : "id", v28 ? "sectionFixedTop" : "id",
                           v28 ? "sectionFixedBottom" : "id"});
        else if (v6)
            attributes(p, {"align", "after", "list", "style", "direct", "indent", "before", "line",
                           "break", "id", "table", "row", "column"});
        else if (version == "5")
            attributes(p, {"align", "after", "list", "preset", "indent", "before", "line", "break",
                           "id", "table", "row", "column"});
        else
            attributes(
                p, {"align", "after", "list", "preset", "indent", "before", "line", "break", "id"});
        Paragraph paragraph;
        paragraph.id = version == "1" ? document.allocateId() : identifier(p, "id");
        if (p.attribute("table") || p.attribute("row") || p.attribute("column"))
            paragraph.cell =
                TableCell{identifier(p, "table"), index(p, "row", true), index(p, "column", true)};
        readFormat(p, paragraph);
        if (p.attribute("section")) {
            const std::string_view kind = p.attribute("section").value();
            if (kind != "page" && kind != "continuous")
                throw std::runtime_error("Invalid section break");
            SectionBreak end;
            end.continuous = kind == "continuous";
            end.page.width = number(p, "sectionWidth", 595.28, 72, 2880);
            end.page.height = number(p, "sectionHeight", 841.89, 72, 2880);
            end.page.setMargins(number(p, "sectionMargin", 56.7, 0, 1400));
            if (v21) {
                const auto top = end.page.marginTop;
                end.page.marginBottom = number(p, "sectionMarginBottom", top, 0, 1400);
                end.page.marginLeft = number(p, "sectionMarginLeft", top, 0, 1400);
                end.page.marginRight = number(p, "sectionMarginRight", top, 0, 1400);
            }
            const auto columns = number(p, "sectionColumns", 1, 1, 6);
            if (std::floor(columns) != columns)
                throw std::runtime_error("Invalid column count");
            end.page.columns = static_cast<std::size_t>(columns);
            end.page.columnGap = number(p, "sectionGap", 36, 0, 144);
            readPageNumbers(p, end.page, "section");
            if (const auto bands = sectionBands.find(paragraph.id); bands != sectionBands.end()) {
                end.ownBands = true;
                end.page.setBands(bands->second);
                sectionBands.erase(bands);
            }
            paragraph.sectionBreak = end;
        }
        paragraph.runs.clear();
        std::optional<CharacterChange> textWas; // of the next run
        for (auto r : p.children()) {
            if (indentation(r))
                continue;
            if (v30 && std::string_view(r.name()) == "formatWas") {
                attributes(r, {"revision", "align", "after", "list", "style", "direct", "indent",
                               "firstLine", "rightIndent", "before", "line", "break", "tabs",
                               "keepNext", "keepLines", "widow", "contextual", "listId", "level",
                               "lineRule", "lineHeight"});
                if (r.first_child() || paragraph.formatChange || !paragraph.runs.empty() || textWas)
                    throw std::runtime_error("Misplaced earlier paragraph format");
                Paragraph was;
                readFormat(r, was);
                paragraph.formatChange =
                    ParagraphChange{identifier(r, "revision"), static_cast<const ParagraphFormat &>(was),
                                    was.style, was.direct};
                continue;
            }
            if (v30 && std::string_view(r.name()) == "textWas") {
                attributes(r, {"revision", "family", "size", "bold", "italic", "underline", "color",
                               "strike", "highlight", "direct", "cstyle", "theme", "baseline",
                               "spacing", "underlineStyle", "caps", "smallCaps", "themeFont"});
                if (r.first_child() || textWas)
                    throw std::runtime_error("Misplaced earlier text formatting");
                textWas.emplace();
                textWas->revision = identifier(r, "revision");
                readCharacter(r, textWas->style);
                if (r.attribute("direct"))
                    textWas->direct = mask(r, AllCharacterFields);
                textWas->characterStyle = r.attribute("cstyle").value();
                continue;
            }
            const bool image =
                (version == "4" || version == "5" || v6) && std::string_view(r.name()) == "image";
            const bool note = v9 && std::string_view(r.name()) == "note";
            const bool equation = v24 && std::string_view(r.name()) == "equation";
            if (std::string_view(r.name()) != "r" && !image && !note && !equation)
                throw std::runtime_error("Unknown inline content; refusing lossy import");
            if (note)
                attributes(r, {"id", "family", "size", "bold", "italic", "underline", "color",
                               "strike", "highlight", "direct", "cstyle", v10 ? "ins" : "id",
                               v10 ? "del" : "id", v12 ? "theme" : "id", v12 ? "endnote" : "id", v17 ? "baseline" : "id",
                               v18 ? "spacing" : "id", v21 ? "underlineStyle" : "id",
                               v21 ? "caps" : "id", v21 ? "smallCaps" : "id",
                               v26 ? "themeFont" : "id"});
            else if (image)
                attributes(r, {"resource", "width", "height", "description", "family", "size",
                               "bold", "italic", "underline", "color", "strike", "highlight",
                               v6 ? "direct" : "resource", v7 ? "cstyle" : "resource",
                               v10 ? "ins" : "resource", v10 ? "del" : "resource",
                               v12 ? "theme" : "resource", v12 ? "link" : "resource", v17 ? "baseline" : "resource",
                               v18 ? "spacing" : "resource", v21 ? "underlineStyle" : "resource",
                               v21 ? "caps" : "resource", v21 ? "smallCaps" : "resource",
                               v26 ? "themeFont" : "resource",
                               v23 ? "floatH" : "resource",
                               v23 ? "floatV" : "resource",
                               v23 ? "floatX" : "resource",
                               v23 ? "floatY" : "resource",
                               v23 ? "wrap" : "resource",
                               v23 ? "behindText" : "resource",
                               v23 ? "distT" : "resource",
                               v23 ? "distB" : "resource",
                               v23 ? "distL" : "resource",
                               v23 ? "distR" : "resource",
                               v23 ? "zOrder" : "resource",
                               v23 ? "overlap" : "resource",
                               v23 ? "inCell" : "resource",
                               v23 ? "locked" : "resource"});
            else if (equation)
                attributes(r, {"linear", "display", "family", "size", "bold", "italic", "underline", "color",
                               "strike", "highlight", "direct", "cstyle", "ins", "del", "theme", "link",
                               "baseline", "spacing", "underlineStyle", "caps", "smallCaps",
                               v26 ? "themeFont" : "family"});
            else
                attributes(r, {"family", "size", "bold", "italic", "underline", "color", "strike",
                               "highlight", v6 ? "direct" : "family", v7 ? "cstyle" : "family",
                               v10 ? "ins" : "family", v10 ? "del" : "family",
                               v12 ? "theme" : "family", v12 ? "link" : "family", v17 ? "baseline" : "family",
                               v18 ? "spacing" : "family", v21 ? "underlineStyle" : "family",
                               v21 ? "caps" : "family", v21 ? "smallCaps" : "family",
                               v26 ? "themeFont" : "family"});
            for (auto child : r.children())
                if (image || note || equation
                        ? !indentation(child)
                          : child.type() != pugi::node_pcdata && child.type() != pugi::node_cdata)
                    throw std::runtime_error("Unexpected nested inline content");
            Run run;
            if (!image && !note && !equation)
                for (auto child : r.children())
                    run.appendText(utf16(child.value()));
            for (auto ch : run.text())
                if (ch < 32 && ch != u'\t')
                    throw std::runtime_error("Invalid character in paragraph");
            readCharacter(r, run.style);
            if (note)
                run = Run::fromNote({identifier(r, "id"), boolean(r, "endnote")}, run.style);
            if (equation) {
                try {
                    run = Run::fromEquation({utf16(r.attribute("linear").value()), boolean(r, "display")}, run.style);
                } catch (const std::invalid_argument &error) {
                    throw std::runtime_error(std::string("Invalid equation: ") + error.what());
                }
            }
            if (image) {
                InlineImage value{identifier(r, "resource"), number(r, "width", 0, 0, 2880),
                                  number(r, "height", 0, 0, 2880), r.attribute("description").value()};
                const char *placement[] = {"floatH", "floatV", "floatX", "floatY", "wrap", "behindText",
                    "distT", "distB", "distL", "distR", "zOrder", "overlap", "inCell", "locked"};
                bool any = false, all = true;
                for (auto key : placement) {
                    any = any || bool(r.attribute(key));
                    all = all && bool(r.attribute(key));
                }
                if (any && (!v23 || !all))
                    throw std::runtime_error("Incomplete floating image placement");
                if (any) {
                    FloatingImage f;
                    f.horizontal = static_cast<ImageHorizontalOrigin>(*whole<unsigned>(r, "floatH", 2));
                    f.vertical = static_cast<ImageVerticalOrigin>(*whole<unsigned>(r, "floatV", 2));
                    f.x = number(r, "floatX", 0, -2880, 2880);
                    f.y = number(r, "floatY", 0, -2880, 2880);
                    f.wrap = static_cast<ImageWrap>(*whole<unsigned>(r, "wrap", 2));
                    f.behindText = boolean(r, "behindText");
                    f.distanceTop = number(r, "distT", 0, 0, 2880);
                    f.distanceBottom = number(r, "distB", 0, 0, 2880);
                    f.distanceLeft = number(r, "distL", 0, 0, 2880);
                    f.distanceRight = number(r, "distR", 0, 0, 2880);
                    f.relativeHeight = *whole<std::uint32_t>(r, "zOrder", UINT32_MAX);
                    f.allowOverlap = boolean(r, "overlap");
                    f.layoutInCell = boolean(r, "inCell");
                    f.locked = boolean(r, "locked");
                    value.floating = f;
                }
                run = Run::fromImage(std::move(value), run.style);
            }
            if (v6 && r.attribute("direct"))
                run.direct = mask(r, v21 ? AllCharacterFields : v18 ? 0x3ff : v17 ? 0x1ff : 0xff);
            if (r.attribute("link")) {
                run.link = r.attribute("link").value();
                validateLink(run.link);
            }
            if (r.attribute("ins"))
                run.inserted = identifier(r, "ins");
            if (r.attribute("del"))
                run.deleted = identifier(r, "del");
            if (v7 && r.attribute("cstyle")) {
                run.characterStyle = r.attribute("cstyle").value();
                if (run.characterStyle.empty())
                    throw std::runtime_error("Empty character style reference");
            }
            run.formatChange = std::exchange(textWas, std::nullopt);
            paragraph.runs.push_back(std::move(run));
        }
        if (textWas)
            throw std::runtime_error("Misplaced earlier text formatting");
        if (paragraph.runs.empty())
            paragraph.runs.push_back({u"", {}});
        return paragraph;
    };
    for (auto p : root.children()) {
        if (indentation(p))
            continue;
        if (v10 && std::string_view(p.name()) == "revision") {
            attributes(p, {"id", "author", "date"});
            if (p.first_child())
                throw std::runtime_error("Unexpected revision content");
            document.revisions.push_back(
                {identifier(p, "id"), p.attribute("author").value(), p.attribute("date").value()});
            continue;
        }
        if (v9 && std::string_view(p.name()) == "comment") {
            attributes(p, {"id", "author", "date", "text", "startParagraph", "startOffset",
                           "endParagraph", "endOffset"});
            if (p.first_child())
                throw std::runtime_error("Unexpected comment content");
            Comment comment{
                identifier(p, "id"),
                            p.attribute("author").value(),
                            p.attribute("date").value(),
                            utf16(p.attribute("text").value()),
                {identifier(p, "startParagraph"), index(p, "startOffset", true), Affinity::Before},
                {identifier(p, "endParagraph"), index(p, "endOffset", true), Affinity::After}};
            try {
                validateCommentText(comment.text);
                validateCommentAuthor(comment.author);
            } catch (const std::invalid_argument &error) {
                throw std::runtime_error(error.what());
            }
            document.comments.push_back(std::move(comment));
            continue;
        }
        if (v12 && std::string_view(p.name()) == "field") {
            attributes(p, {"id", "instruction", "startParagraph", "startOffset", "endParagraph",
                           "endOffset"});
            if (p.first_child())
                throw std::runtime_error("Unexpected field content");
            Field field{
                identifier(p, "id"),
                        p.attribute("instruction").value(),
                {identifier(p, "startParagraph"), index(p, "startOffset", true), Affinity::Before},
                {identifier(p, "endParagraph"), index(p, "endOffset", true), Affinity::After}};
            try {
                validateFieldInstruction(field.instruction);
            } catch (const std::invalid_argument &error) {
                throw std::runtime_error(error.what());
            }
            document.fields.push_back(std::move(field));
            continue;
        }
        if (v25 && std::string_view(p.name()) == "contentControl") {
            attributes(p, {"id", "kind", "block", "title", "tag", "lockContents", "lockControl", "placeholder",
                           "checked", "dateFormat", "date", "wordProperties", "startParagraph", "startOffset",
                           "endParagraph", "endOffset"});
            static const char *kinds[] = {"richText", "plainText", "checkBox", "dropDownList", "comboBox", "date", "other"};
            const std::string_view kind = p.attribute("kind").value();
            const auto found = std::find(std::begin(kinds), std::end(kinds), kind);
            if (found == std::end(kinds))
                throw std::runtime_error("Invalid content control kind");
            ContentControl control;
            control.id = identifier(p, "id");
            control.kind = static_cast<ContentControlKind>(found - std::begin(kinds));
            control.block = boolean(p, "block");
            control.title = p.attribute("title").value();
            control.tag = p.attribute("tag").value();
            control.lockContents = boolean(p, "lockContents");
            control.lockControl = boolean(p, "lockControl");
            control.placeholder = boolean(p, "placeholder");
            control.checked = boolean(p, "checked");
            control.dateFormat = p.attribute("dateFormat").value();
            control.date = p.attribute("date").value();
            control.wordProperties = p.attribute("wordProperties").value();
            control.start = {identifier(p, "startParagraph"), index(p, "startOffset", true), Affinity::Before};
            control.end = {identifier(p, "endParagraph"), index(p, "endOffset", true), Affinity::After};
            for (auto item : p.children()) {
                if (indentation(item))
                    continue;
                if (std::string_view(item.name()) != "item" || item.first_child())
                    throw std::runtime_error("Unexpected content control content");
                attributes(item, {"text", "value"});
                control.items.push_back({utf16(item.attribute("text").value()), item.attribute("value").value()});
            }
            try {
                validateContentControl(control);
            } catch (const std::invalid_argument &error) {
                throw std::runtime_error(error.what());
            }
            document.controls.push_back(std::move(control));
            continue;
        }
        if (v25 && std::string_view(p.name()) == "editableRegion") {
            attributes(p, {"id", "editor", "person", "startParagraph", "startOffset", "endParagraph", "endOffset"});
            if (p.first_child())
                throw std::runtime_error("Unexpected editable region content");
            EditableRegion region;
            region.id = identifier(p, "id");
            region.editor = p.attribute("editor").value();
            region.group = !boolean(p, "person");
            region.start = {identifier(p, "startParagraph"), index(p, "startOffset", true), Affinity::Before};
            region.end = {identifier(p, "endParagraph"), index(p, "endOffset", true), Affinity::After};
            document.editableRegions.push_back(std::move(region));
            continue;
        }
        if (v9 && std::string_view(p.name()) == "footnote") {
            attributes(p, {"id", "text"});
            if (p.first_child())
                throw std::runtime_error("Unexpected footnote content");
            const auto text = utf16(p.attribute("text").value());
            try {
                validateFootnoteText(text);
            } catch (const std::invalid_argument &error) {
                throw std::runtime_error(error.what());
            }
            document.footnotes.push_back({identifier(p, "id"), text});
            continue;
        }
        if (v9 && std::string_view(p.name()) == "preservedPart") {
            attributes(p, {"path", "contentType", "part"});
            if (p.first_child() || !packaged)
                throw std::runtime_error("Invalid preserved document part");
            const std::string stored = p.attribute("part").value();
            if (!stored.starts_with("preserved/") || !parts.contains(stored) ||
                !consumed.insert(stored).second)
                throw std::runtime_error("Invalid or duplicate preserved document part");
            if (!preserved)
                preserved = std::make_shared<PreservedPackage>();
            preserved->parts.push_back({p.attribute("path").value(),
                                        p.attribute("contentType").value(), parts.at(stored)});
            continue;
        }
        if (v9 && std::string_view(p.name()) == "preservedRelationship") {
            attributes(p, {"package", "type", "target"});
            if (p.first_child())
                throw std::runtime_error("Invalid preserved document relationship");
            if (!preserved)
                preserved = std::make_shared<PreservedPackage>();
            preserved->relationships.push_back({boolean(p, "package"), p.attribute("type").value(),
                                                p.attribute("target").value()});
            continue;
        }
        const auto readBand = [&](pugi::xml_node node, PageStyle &page) {
            const std::string_view name = node.name();
            const auto kind = std::find_if(std::begin(bandNames), std::end(bandNames),
                                           [&](const auto &known) { return name == known.first; });
            const auto index = kind - std::begin(bandNames);
            if (kind == std::end(bandNames) || !(index < 2 ? v8 : index < 4 ? v19 : v20))
                return false;
            attributes(node, {"left", "center", "right"});
            BandContent content;
            auto &paragraphs = content.paragraphs;
            for (auto nested : node.children()) {
                if (indentation(nested))
                    continue;
                if (v31 && paragraphs.empty() && std::string_view(nested.name()) == "table") {
                    content.tables.push_back(readTable(nested));
                    continue;
                }
                if (!v28 || std::string_view(nested.name()) != "p" || nested.attribute("section") ||
                    (nested.attribute("table") && !v31))
                    throw std::runtime_error("Unexpected header or footer content");
                paragraphs.push_back(readParagraph(nested));
                paragraphs.back().id = 0;
            }
            if (paragraphs.empty() && !content.tables.empty())
                throw std::runtime_error("Unexpected header or footer content");
            auto &band = page.*(kind->second);
            if (!band.empty())
                throw std::runtime_error("Duplicate native header or footer");
            band = {utf16(node.attribute("left").value()), utf16(node.attribute("center").value()),
                    utf16(node.attribute("right").value())};
            if (!paragraphs.empty())
                band.content = std::make_shared<const BandContent>(std::move(content));
            if (band.empty())
                throw std::runtime_error("Empty native header or footer");
            return true;
        };
        if (readBand(p, document.page))
            continue;
        if (v27 && std::string_view(p.name()) == "sectionBands") {
            attributes(p, {"paragraph", "differentFirstPage"});
            const auto [bands, first] = sectionBands.try_emplace(identifier(p, "paragraph"));
            if (!first)
                throw std::runtime_error("Duplicate section headers and footers");
            bands->second.differentFirstPage = boolean(p, "differentFirstPage");
            for (auto nested : p.children())
                if (!indentation(nested) && !readBand(nested, bands->second))
                    throw std::runtime_error("Unexpected section header content");
            continue;
        }
        if (v6 && std::string_view(p.name()) == "style") {
            document.styles.paragraphStyles.push_back(readStyle(p, v11, v12, v14, v15, v16, v17, v18, v21, v26, v27));
            continue;
        }
        if (v18 && std::string_view(p.name()) == "list") {
            attributes(p, {"id"});
            ListDefinition definition{identifier(p, "id"), {}};
            std::size_t levels = 0;
            for (auto item : p.children()) {
                if (indentation(item))
                    continue;
                if (std::string_view(item.name()) != "level" || levels == listLevels ||
                    item.first_child())
                    throw std::runtime_error("Invalid native list level");
                attributes(item, {"format", "text", "start"});
                auto &level = definition.levels[levels++];
                const auto format = number(item, "format", 0, 0, 6);
                const auto start = number(item, "start", 1, 0, 32767);
                if (std::floor(format) != format || std::floor(start) != start)
                    throw std::runtime_error("Invalid native list level");
                level.format = static_cast<NumberFormat>(static_cast<int>(format));
                level.text = utf16(item.attribute("text").value());
                level.start = static_cast<std::uint32_t>(start);
            }
            if (levels != listLevels)
                throw std::runtime_error("A native list needs nine levels");
            try {
                validateListDefinition(definition);
            } catch (const std::invalid_argument &error) {
                throw std::runtime_error(error.what());
            }
            document.lists.push_back(std::move(definition));
            continue;
        }
        if (v7 && std::string_view(p.name()) == "charStyle") {
            document.styles.characterStyles.push_back(readCharacterStyle(p, v12, v17, v18, v21, v26));
            continue;
        }
        if ((version == "5" || v6) && std::string_view(p.name()) == "table") {
            document.tables.push_back(readTable(p));
            continue;
        }
        if ((version == "4" || version == "5" || v6) &&
            std::string_view(p.name()) == "imageResource") {
            attributes(p, {"id", "path", "pixelWidth", "pixelHeight"});
            for (auto nested : p.children())
                if (!indentation(nested))
                    throw std::runtime_error("Unexpected image resource content");
            const auto id = identifier(p, "id");
            const auto path = "images/" + std::to_string(id) + ".png";
            if (p.attribute("path").value() != path || !parts.contains(path) ||
                !consumed.insert(path).second)
                throw std::runtime_error("Invalid or duplicate native image part");
            const auto width = identifier(p, "pixelWidth"), height = identifier(p, "pixelHeight");
            if (width > std::numeric_limits<std::uint32_t>::max() ||
                height > std::numeric_limits<std::uint32_t>::max())
                throw std::runtime_error("Invalid native image pixel dimensions");
            auto resource = std::make_shared<const ImageResource>(
                ImageResource{static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height),
                              parts.at(path)});
            validateImageResource(*resource);
            document.images.emplace(id, std::move(resource));
            continue;
        }
        if ((version == "3" || version == "4" || version == "5" || v6) &&
            std::string_view(p.name()) == "bookmark") {
            if (v19)
                attributes(p, {"id", "name", "paragraph", "offset", "affinity", "endParagraph",
                               "endOffset", "endAffinity"});
            else
                attributes(p, {"id", "name", "paragraph", "offset", "affinity"});
            for (auto nested : p.children())
                if (!indentation(nested))
                    throw std::runtime_error("Unexpected bookmark content");
            const auto offset = identifier(p, "offset", true);
            if (offset > std::numeric_limits<std::size_t>::max())
                throw std::runtime_error("Bookmark offset exceeds native index size");
            const std::string_view affinity = p.attribute("affinity").value();
            if (affinity != "before" && affinity != "after")
                throw std::runtime_error("Invalid bookmark affinity");
            document.bookmarks.push_back(
                {identifier(p, "id"),
                 p.attribute("name").value(),
                 {identifier(p, "paragraph"), static_cast<std::size_t>(offset),
                  affinity == "before" ? Affinity::Before : Affinity::After}});
            if (p.attribute("endParagraph") || p.attribute("endOffset") ||
                p.attribute("endAffinity")) {
                const auto endOffset = identifier(p, "endOffset", true);
                if (endOffset > std::numeric_limits<std::size_t>::max())
                    throw std::runtime_error("Bookmark offset exceeds native index size");
                const std::string_view endAffinity = p.attribute("endAffinity").value();
                if (endAffinity != "before" && endAffinity != "after")
                    throw std::runtime_error("Invalid bookmark affinity");
                document.bookmarks.back().end =
                    Anchor{identifier(p, "endParagraph"), static_cast<std::size_t>(endOffset),
                           endAffinity == "before" ? Affinity::Before : Affinity::After};
            }
            continue;
        }
        if (std::string_view(p.name()) != "p")
            throw std::runtime_error("Unknown native block; refusing lossy import");
        document.paragraphs.push_back(readParagraph(p));
    }
    if (!sectionBands.empty())
        throw std::runtime_error("Section headers without their section");
    if (document.paragraphs.empty())
        throw std::runtime_error("Native document has no paragraphs");
    pageGeometry(document.page); // header and footer text
    if (version == "5" && document.tables.empty())
        throw std::runtime_error("WFG5 requires table metadata");
    try {
        // Older versions stored resolved values only; WFG6 must already agree with its styles.
        if (!v6)
            adoptStyles(document);
    } catch (const std::invalid_argument &error) {
        throw std::runtime_error(error.what());
    }
    if (version != "1")
        document.nextId = identifier(root, "nextId");
    if (preserved) {
        if (preserved->parts.empty())
            throw std::runtime_error("Preserved relationships without parts");
        try {
            validatePreserved(*preserved);
        } catch (const std::invalid_argument &error) {
            throw std::runtime_error(error.what());
        }
        document.preserved = std::move(preserved);
    }
    if (packaged && consumed.size() != parts.size())
        throw std::runtime_error("Unknown native package part; refusing lossy import");
    validateDocument(document);
    return document;
}
} // namespace wf
