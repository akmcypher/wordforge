#include "core/formats/docx.hpp"
#include "core/formats/omml.hpp"
#include "core/formats/content_controls.hpp"
#include "core/formats/zip_package.hpp"
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdlib>
#include <cmath>
#include <filesystem>
#include <functional>
#include <limits>
#include <map>
#include <pugixml.hpp>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <zip.h>
namespace wf {
// Baseline has no source pointer, avoiding a cycle. Shared by editor snapshots.
struct DocxSource {
    std::string bytes;
    Document baseline;
    bool safeToExport = true;
    std::optional<WordMacroPackage> macroPackage;
};
namespace {
bool unchangedDocxModel(const Document &document, const Document &baseline) {
    if (document.page != baseline.page || document.styles != baseline.styles ||
        document.bookmarks != baseline.bookmarks || document.tables != baseline.tables ||
        document.footnotes != baseline.footnotes || document.fields != baseline.fields ||
        document.controls != baseline.controls || document.editableRegions != baseline.editableRegions ||
        document.protection != baseline.protection ||
        document.comments != baseline.comments || document.revisions != baseline.revisions ||
        document.lists != baseline.lists || document.trackChanges != baseline.trackChanges ||
        document.paragraphs.size() != baseline.paragraphs.size() ||
        document.images.size() != baseline.images.size() ||
        bool(document.preserved) != bool(baseline.preserved) ||
        (document.preserved && *document.preserved != *baseline.preserved))
        return false;
    // Revision/cache counters and allocator high-water marks are not content.
    for (std::size_t i = 0; i < document.paragraphs.size(); ++i) {
        auto paragraph = document.paragraphs[i];
        paragraph.revision = baseline.paragraphs[i].revision;
        if (paragraph != baseline.paragraphs[i]) return false;
    }
    for (const auto &[id, image] : document.images) {
        const auto found = baseline.images.find(id);
        if (found == baseline.images.end() || *image != *found->second) return false;
    }
    return true;
}
constexpr auto wordNs = "http://schemas.openxmlformats.org/wordprocessingml/2006/main";
constexpr auto relNs = "http://schemas.openxmlformats.org/package/2006/relationships";
std::string local(std::string name) {
    auto colon = name.find(':');
    return colon == std::string::npos ? name : name.substr(colon + 1);
}
std::string ns(pugi::xml_node node, const std::string &prefix) {
    const auto key = prefix.empty() ? "xmlns" : "xmlns:" + prefix;
    for (; node; node = node.parent())
        if (auto attr = node.attribute(key.c_str()))
            return attr.value();
    return {};
}
std::string namespaceOf(pugi::xml_node node, std::string name, bool attribute = false) {
    const auto colon = name.find(':');
    if (colon == std::string::npos)
        return attribute ? "" : ns(node, "");
    return ns(node, name.substr(0, colon));
}
bool wordNamespace(const std::string &uri) {
    return uri == wordNs || uri == "http://purl.oclc.org/ooxml/wordprocessingml/main";
}
bool is(pugi::xml_node node, const char *name) {
    return node.type() == pugi::node_element && local(node.name()) == name &&
           wordNamespace(namespaceOf(node, node.name()));
}
pugi::xml_node child(pugi::xml_node node, const char *name) {
    for (auto item : node.children())
        if (is(item, name))
            return item;
    return {};
}
std::string attr(pugi::xml_node node, const char *name) {
    for (auto item : node.attributes())
        if (local(item.name()) == name && wordNamespace(namespaceOf(node, item.name(), true)))
            return item.value();
    return {};
}
std::string val(pugi::xml_node node) {
    return attr(node, "val");
}
bool enabled(pugi::xml_node node) {
    const auto value = val(node);
    if (value.empty() || value == "true" || value == "1" || value == "on")
        return true;
    if (value == "false" || value == "0" || value == "off")
        return false;
    throw std::runtime_error("Invalid OOXML boolean");
}
double number(const std::string &text) {
    double value;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() ||
        !std::isfinite(value))
        throw std::runtime_error("Invalid OOXML numeric value");
    return value;
}
// A length in `perPoint` units per point (twips: 20, half-points: 2), or a Strict OOXML
// universal measure with its own unit ("36pt", "0.5in", "2.54cm", "12mm", "3pc").
double measure(const std::string &text, double perPoint) {
    static const std::pair<std::string_view, double> units[] = {
        {"pt", 1}, {"in", 72}, {"cm", 72 / 2.54}, {"mm", 72 / 25.4}, {"pc", 12}, {"pi", 12}};
    for (const auto &[suffix, points] : units)
        if (text.size() > suffix.size() && text.ends_with(suffix))
            return number(text.substr(0, text.size() - suffix.size())) * points * perPoint;
    return number(text);
}
double twips(const std::string &text) {
    return measure(text, 20);
}
double halfPoints(const std::string &text) {
    return measure(text, 2);
}
std::uint32_t color(const std::string &text) {
    if (text.size() != 6)
        throw std::runtime_error("Invalid OOXML color");
    std::uint32_t value;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value, 16);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size())
        throw std::runtime_error("Invalid OOXML color");
    return 0xff000000 | value;
}
std::string hex(std::uint32_t value) {
    constexpr char digits[] = "0123456789ABCDEF";
    std::string text(6, '0');
    for (int index = 5; index >= 0; --index, value >>= 4)
        text[static_cast<std::size_t>(index)] = digits[value & 15];
    return text;
}
void warn(std::vector<std::string> &warnings, const std::string &message) {
    if (std::find(warnings.begin(), warnings.end(), message) == warnings.end())
        warnings.push_back(message);
}
pugi::xml_document xml(const std::string &bytes) {
    pugi::xml_document document;
    if (bytes.find('\0') != std::string::npos ||
        !document.load_buffer(bytes.data(), bytes.size(),
                              pugi::parse_default | pugi::parse_ws_pcdata | pugi::parse_doctype))
        throw std::runtime_error("Invalid DOCX XML");
    int roots = 0;
    for (auto node : document.children()) {
        if (node.type() == pugi::node_doctype)
            throw std::runtime_error("DOCX XML DTDs are not supported");
        roots += node.type() == pugi::node_element;
    }
    if (roots != 1)
        throw std::runtime_error("DOCX XML must have one root element");
    return document;
}
std::string saved(const pugi::xml_document &document) {
    std::ostringstream output;
    document.save(output, "", pugi::format_raw, pugi::encoding_utf8);
    return output.str();
}
pugi::xml_node element(pugi::xml_node parent, const char *name) {
    return parent.append_child(("w:" + std::string(name)).c_str());
}
void set(pugi::xml_node node, const char *name, const std::string &value) {
    node.append_attribute(("w:" + std::string(name)).c_str()) = value.c_str();
}
void set(pugi::xml_node node, const char *name, double value) {
    node.append_attribute(("w:" + std::string(name)).c_str()) =
        static_cast<long long>(std::llround(value));
}
void property(pugi::xml_node parent, const char *name, const std::string &value) {
    set(element(parent, name), "val", value);
}
void property(pugi::xml_node parent, const char *name, double value) {
    set(element(parent, name), "val", value);
}
// A header or footer part: one paragraph with centre and right tab stops at the text
// edge, "{PAGE}" and "{NUMPAGES}" written as Word fields.
std::string bandPart(bool header, const PageBand &band, double width) {
    pugi::xml_document part;
    auto root = part.append_child(header ? "w:hdr" : "w:ftr");
    root.append_attribute("xmlns:w") = wordNs;
    auto p = element(root, "p");
    auto ppr = element(p, "pPr");
    auto tabs = element(ppr, "tabs");
    for (auto [kind, position] : {std::pair{"center", width / 2}, std::pair{"right", width}}) {
        auto tab = element(tabs, "tab");
        set(tab, "val", std::string(kind));
        set(tab, "pos", position * 20);
    }
    set(element(ppr, "spacing"), "after", 0.0);
    auto run = [&](pugi::xml_node parent) {
        auto r = element(parent, "r");
        auto rpr = element(r, "rPr");
        property(rpr, "color", std::string("5F6673"));
        property(rpr, "sz", 20.0);
        return r;
    };
    auto text = [&](const std::u16string &value) {
        if (value.empty())
            return;
        auto t = element(run(p), "t");
        t.append_attribute("xml:space") = "preserve";
        t.text().set(utf8(value).c_str());
    };
    auto segment = [&](const std::u16string &value) {
        std::size_t start = 0;
        for (std::size_t i = 0; i < value.size();) {
            const bool page = value.compare(i, 6, u"{PAGE}") == 0;
            const bool count = value.compare(i, 10, u"{NUMPAGES}") == 0;
            if (!page && !count) {
                ++i;
                continue;
            }
            text(value.substr(start, i - start));
            auto field = element(p, "fldSimple");
            set(field, "instr", std::string(page ? " PAGE " : " NUMPAGES "));
            element(run(field), "t").text().set("1");
            i += page ? 6 : 10;
            start = i;
        }
        text(value.substr(start));
    };
    segment(band.left);
    if (!band.center.empty() || !band.right.empty()) {
        element(run(p), "tab");
        segment(band.center);
    }
    if (!band.right.empty()) {
        element(run(p), "tab");
        segment(band.right);
    }
    return saved(part);
}
// The document theme's heading (major) and body (minor) Latin fonts, when it names them.
struct ThemeFonts {
    std::string major, minor;
};
thread_local ThemeFonts themeFonts; // set at the start of each parseDocx and serializeDocx
ThemeFonts readThemeFonts(const std::string &themeXml) {
    ThemeFonts result;
    pugi::xml_document theme;
    if (theme.load_buffer(themeXml.data(), themeXml.size()))
        for (auto scheme : theme.select_nodes("//*[local-name()='fontScheme']")) {
            auto font = [&](const char *which) {
                auto latin = scheme.node().select_node(
                    (std::string("*[local-name()='") + which + "']/*[local-name()='latin']")
                        .c_str());
                std::string name = latin.node().attribute("typeface").value();
                return name.size() <= 256 ? name : std::string();
            };
            result = {font("majorFont"), font("minorFont")};
        }
    return result;
}
// Writes w:rFonts: the font's name for every script and, for text that takes its font from
// the theme, the theme references Word itself writes. Those are written only while the
// document's theme names this font, as Word follows them rather than the name.
void writeFonts(pugi::xml_node rpr, const std::string &family, const ThemeFont &from) {
    auto fonts = element(rpr, "rFonts");
    for (auto script : {"ascii", "hAnsi", "cs", "eastAsia"})
        set(fonts, script, family);
    const auto slot = activeThemeFont(from, family);
    const bool major = slot == ThemeFontSlot::Major;
    if (slot == ThemeFontSlot::None || (major ? themeFonts.major : themeFonts.minor) != family)
        return;
    const std::string prefix = major ? "major" : "minor";
    set(fonts, "asciiTheme", prefix + "HAnsi");
    set(fonts, "hAnsiTheme", prefix + "HAnsi");
    set(fonts, "eastAsiaTheme", prefix + "EastAsia");
    set(fonts, "cstheme", prefix + "Bidi");
}
std::optional<TextBaseline> readBaseline(pugi::xml_node properties, std::vector<std::string> &warnings) {
    const auto node = child(properties, "vertAlign");
    if (!node) return std::nullopt;
    const auto value = val(node);
    if (value == "baseline") return TextBaseline::Normal;
    if (value == "superscript") return TextBaseline::Superscript;
    if (value == "subscript") return TextBaseline::Subscript;
    warn(warnings, "An unsupported text baseline was omitted.");
    return std::nullopt;
}
// Word's name for an underline, "none" when off.
std::string underlineName(bool underline, UnderlineStyle style) {
    if (!underline)
        return "none";
    static constexpr const char *names[] = {"single", "double", "thick", "dotted", "dash", "wave"};
    return names[static_cast<int>(style)];
}
// Word's underline values: those Wordforge draws, then near ones (heavier dots and dashes,
// long dashes, double waves); `words` and dot-dash patterns are approximated with a warning.
std::optional<UnderlineStyle> underlineStyle(const std::string &name, bool &approximated) {
    approximated = false;
    if (name.empty() || name == "single")
        return UnderlineStyle::Single;
    if (name == "none")
        return std::nullopt;
    if (name == "double")
        return UnderlineStyle::Double;
    if (name == "thick")
        return UnderlineStyle::Thick;
    if (name == "dotted" || name == "dottedHeavy")
        return UnderlineStyle::Dotted;
    if (name == "dash" || name == "dashedHeavy" || name == "dashLong" || name == "dashLongHeavy")
        return UnderlineStyle::Dashed;
    if (name == "wave" || name == "wavyHeavy" || name == "wavyDouble")
        return UnderlineStyle::Wavy;
    approximated = true;
    return name.starts_with("dot") || name.starts_with("dash") ? UnderlineStyle::Dashed
                                                                : UnderlineStyle::Single;
}
std::string baselineName(TextBaseline value) {
    return value == TextBaseline::Superscript ? "superscript" :
           value == TextBaseline::Subscript ? "subscript" : "baseline";
}
// Style and document-default properties Wordforge does not read, kept for saving (merged
// back into the same style), in their schema order. The "shown" ones look the same here
// as in Word, so they need no warning: Wordforge always kerns and uses standard
// ligatures, and outline levels only affect Word's navigation.
const std::set<std::string_view> keptRun{
    "dstrike",   "outline",         "shadow",     "emboss",
    "imprint",   "snapToGrid",      "vanish",     "webHidden", "w",
    "kern",      "position",        "effect",     "bdr",       "fitText", "rtl",
    "cs",        "em",              "eastAsianLayout", "specVanish", "ligatures",
    "numForm",   "numSpacing",      "stylisticSets", "cntxtAlts"};
const std::set<std::string_view> keptParagraph{
    "suppressLineNumbers", "pBdr",        "shd",          "suppressAutoHyphens",
    "kinsoku",             "wordWrap",    "overflowPunct", "topLinePunct",
    "autoSpaceDE",         "autoSpaceDN", "bidi",         "adjustRightInd",
    "snapToGrid",          "mirrorIndents", "suppressOverlap",
    "textDirection",       "textAlignment", "outlineLvl"};
// The schema order of run and paragraph properties (local names; Word 2010 run
// extensions such as ligatures come last).
const std::vector<std::string_view> runOrder{
    "rStyle",  "rFonts",  "b",        "bCs",       "i",          "iCs",       "caps",
    "smallCaps", "strike", "dstrike", "outline",   "shadow",     "emboss",    "imprint",
    "noProof", "snapToGrid", "vanish", "webHidden", "color",     "spacing",   "w",
    "kern",    "position", "sz",      "szCs",      "highlight",  "u",         "effect",
    "bdr",     "shd",     "fitText",  "vertAlign", "rtl",        "cs",        "em",
    "lang",    "eastAsianLayout", "specVanish", "oMath", "ligatures", "numForm",
    "numSpacing", "stylisticSets", "cntxtAlts"};
const std::vector<std::string_view> paragraphOrder{
    "pStyle",  "keepNext", "keepLines", "pageBreakBefore", "framePr", "widowControl",
    "numPr",   "suppressLineNumbers", "pBdr", "shd", "tabs", "suppressAutoHyphens",
    "kinsoku", "wordWrap", "overflowPunct", "topLinePunct", "autoSpaceDE", "autoSpaceDN",
    "bidi",    "adjustRightInd", "snapToGrid", "spacing", "ind", "contextualSpacing",
    "mirrorIndents", "suppressOverlap", "jc", "textDirection", "textAlignment",
    "textboxTightWrap", "outlineLvl", "divId", "cnfStyle", "rPr", "sectPr", "pPrChange"};
// The preserved part that holds them; it is read back when saving, never written as is.
constexpr const char *keptStylesPath = "wordforge/style-properties.xml";
// Inserts copies of `from`'s children into `into` at their schema positions, skipping
// properties `into` already has.
void mergeProperties(pugi::xml_node from, pugi::xml_node into, bool run) {
    const auto &order = run ? runOrder : paragraphOrder;
    auto rank = [&](pugi::xml_node node) {
        const auto found = std::find(order.begin(), order.end(), local(node.name()));
        return found == order.end() ? std::ptrdiff_t{-1} : found - order.begin();
    };
    for (auto node : from.children()) {
        if (node.type() != pugi::node_element || into.child(node.name()))
            continue;
        const auto mine = rank(node);
        pugi::xml_node before;
        for (auto existing : into.children())
            if (rank(existing) > mine) {
                before = existing;
                break;
            }
        if (before)
            into.insert_copy_before(node, before);
        else
            into.append_copy(node);
    }
}
// Adds w:<name> w:val=<value> to run or paragraph properties at its schema position.
void orderedProperty(pugi::xml_node properties, const char *name, double value, bool run) {
    pugi::xml_document scratch;
    auto holder = scratch.append_child("w:holder");
    set(element(holder, name), "val", value);
    mergeProperties(holder, properties, run);
}
bool keptProperty(pugi::xml_node node, bool run) {
    return (run ? keptRun : keptParagraph).contains(local(node.name()));
}
bool shownAlike(pugi::xml_node node, bool run) {
    const auto name = local(node.name());
    if (!run)
        return name == "outlineLvl";
    if (name == "kern")
        return true;
    if (name == "ligatures") {
        std::string value;
        for (auto attribute : node.attributes())
            if (local(attribute.name()) == "val")
                value = attribute.value();
        return value == "standard" || value == "standardContextual";
    }
    return false;
}
void runProperties(pugi::xml_node properties, CharacterStyle &style,
                   std::vector<std::string> &warnings, bool styleDefinition = false,
                   bool kept = false) {
    auto toggle = [styleDefinition](bool previous, pugi::xml_node node) {
        return styleDefinition ? (previous != enabled(node)) : enabled(node);
    };
    for (auto node : properties.children()) {
        if (node.type() != pugi::node_element)
            continue;
        if (is(node, "rFonts")) {
            auto family = attr(node, "ascii");
            if (family.empty())
                family = attr(node, "hAnsi");
            if (!family.empty()) {
                style.family = family;
                style.themeFont = {};
            }
            if (const auto theme = attr(node, "asciiTheme"); !theme.empty()) {
                // majorHAnsi / minorHAnsi... name the theme's heading or body font.
                const bool major = theme.starts_with("major");
                const auto &named = major ? themeFonts.major : themeFonts.minor;
                if (!named.empty()) {
                    style.family = named;
                    style.themeFont = makeThemeFont(
                        major ? ThemeFontSlot::Major : ThemeFontSlot::Minor, named);
                } else
                    warn(warnings, "Theme fonts use a local fallback.");
            }
        } else if (is(node, "b"))
            style.bold = toggle(style.bold, node);
        else if (is(node, "i"))
            style.italic = toggle(style.italic, node);
        else if (is(node, "strike"))
            style.strike = toggle(style.strike, node);
        else if (is(node, "caps"))
            style.caps = toggle(style.caps, node);
        else if (is(node, "smallCaps"))
            style.smallCaps = toggle(style.smallCaps, node);
        else if (is(node, "spacing")) {
            const double points = twips(val(node)) / 20;
            style.spacing = std::clamp(points, -1584.0, 1584.0);
            if (points != style.spacing)
                warn(warnings, "Character spacing beyond 1584 points is limited.");
        } else if (is(node, "vertAlign"))
            style.baseline = readBaseline(properties, warnings).value_or(style.baseline);
        else if (is(node, "sz"))
            style.size = halfPoints(val(node)) / 2;
        else if (is(node, "u")) {
            bool approximated = false;
            const auto drawn = underlineStyle(val(node), approximated);
            style.underline = drawn.has_value();
            style.underlineStyle = drawn.value_or(UnderlineStyle::Single);
            if (approximated)
                warn(warnings, "Some underline patterns are approximated.");
        } else if (is(node, "color")) {
            // "auto" (Word's automatic colour) is Wordforge's default ink.
            style.color = val(node) == "auto" ? CharacterStyle{}.color : color(val(node));
            // A theme colour is shown as the value Word saved with it and kept for saving.
            style.theme = {};
            if (const auto theme = attr(node, "themeColor"); !theme.empty()) {
                auto level = [](const std::string &text) -> std::int16_t {
                    if (text.size() != 2 || !std::isxdigit(static_cast<unsigned char>(text[0])) ||
                        !std::isxdigit(static_cast<unsigned char>(text[1])))
                        return -1;
                    return static_cast<std::int16_t>(std::stoi(text, nullptr, 16));
                };
                style.theme = {themeColorIndex(theme), level(attr(node, "themeShade")),
                               level(attr(node, "themeTint")), style.color};
                if (!style.theme.index) {
                    style.theme = {};
                    warn(warnings, "Theme colors use their saved fallback values.");
                }
            }
        } else if (is(node, "shd")) {
            const auto fill = attr(node, "fill");
            if (!fill.empty() && fill != "auto")
                style.highlight = color(fill);
        } else if (is(node, "highlight")) {
            static const std::map<std::string, std::uint32_t> colors{{"yellow", 0xffffff00},
                                                                     {"green", 0xff00ff00},
                                                                     {"cyan", 0xff00ffff},
                                                                     {"magenta", 0xffff00ff},
                                                                     {"blue", 0xff0000ff},
                                                                     {"red", 0xffff0000},
                                                                     {"darkBlue", 0xff000080},
                                                                     {"darkCyan", 0xff008080},
                                                                     {"darkGreen", 0xff008000},
                                                                     {"darkMagenta", 0xff800080},
                                                                     {"darkRed", 0xff800000},
                                                                     {"darkYellow", 0xff808000},
                                                                     {"darkGray", 0xff808080},
                                                                     {"lightGray", 0xffc0c0c0},
                                                                     {"black", 0xff000000},
                                                                     {"white", 0xffffffff},
                                                                     {"none", 0}};
            if (auto found = colors.find(val(node)); found != colors.end())
                style.highlight = found->second;
            else
                warn(warnings, "An unknown highlight color was omitted.");
        } else if (kept && keptProperty(node, true)) {
            if (!shownAlike(node, true))
                warn(warnings, "Some character options are kept but not shown: " +
                                   local(node.name()));
        } else if (!is(node, "rStyle") && !is(node, "szCs") && !is(node, "bCs") &&
                   !is(node, "iCs") && !is(node, "lang") && !is(node, "noProof") &&
                   (kept || !is(node, "rPrChange"))) // read with the run
            warn(warnings, "Some character options are not supported: " + local(node.name()));
    }
    for (auto [simple, complex] : {std::pair{"b", "bCs"}, std::pair{"i", "iCs"}}) {
        const auto cs = child(properties, complex);
        if (!cs)
            continue;
        if (!child(properties, simple)) {
            auto &value = std::string_view(simple) == "b" ? style.bold : style.italic;
            value = toggle(value, cs);
            warn(warnings, "Complex-script-only emphasis is applied to the entire run.");
        } else if (enabled(cs) != enabled(child(properties, simple)))
            warn(warnings, "Different Latin and complex-script emphasis is approximated.");
    }
    if (auto cs = child(properties, "szCs")) {
        if (!child(properties, "sz")) {
            style.size = halfPoints(val(cs)) / 2;
            warn(warnings, "Complex-script-only font size is applied to the entire run.");
        } else if (val(cs) != val(child(properties, "sz")))
            warn(warnings, "Different Latin and complex-script font sizes are approximated.");
    }
}
// A Word list level's format, label and start into `level`; `note` is told about each
// option that is only approximated.
void readListLevel(pugi::xml_node lvl, ListLevel &level,
                   const std::function<void(const std::string &)> &note) {
    static const std::map<std::string, NumberFormat> formats{
        {"decimal", NumberFormat::Decimal},         {"lowerLetter", NumberFormat::LowerLetter},
        {"upperLetter", NumberFormat::UpperLetter}, {"lowerRoman", NumberFormat::LowerRoman},
        {"upperRoman", NumberFormat::UpperRoman},   {"bullet", NumberFormat::Bullet},
        {"none", NumberFormat::None}};
    std::string font;
    if (auto fonts = child(child(lvl, "rPr"), "rFonts"))
        font = attr(fonts, "ascii").empty() ? attr(fonts, "hAnsi") : attr(fonts, "ascii");
    for (auto option : lvl.children()) {
        if (option.type() != pugi::node_element)
            continue;
        const auto name = local(option.name());
        if (name == "start")
            level.start =
                static_cast<std::uint32_t>(std::clamp(std::atoi(val(option).c_str()), 0, 32767));
        else if (name == "numFmt") {
            const auto found = formats.find(val(option));
            level.format = found == formats.end() ? NumberFormat::Decimal : found->second;
            if (found == formats.end())
                note("number style " + val(option));
        } else if (name == "lvlText") {
            auto text = utf16(val(option));
            if (text.size() > 32) {
                text.resize(32);
                note("long label");
            }
            for (auto &ch : text)
                if (ch < 32)
                    ch = u' ';
            level.text = text;
        } else if (name == "lvlJc") {
            if (val(option) != "left" && val(option) != "start")
                note("number alignment");
        } else if (name == "suff") {
            if (val(option) != "tab")
                note("number spacing");
        } else if (name == "pPr") {
            for (auto item : option.children())
                if (item.type() == pugi::node_element && !is(item, "ind") && !is(item, "tabs"))
                    note(local(item.name()));
        } else if (name == "rPr") {
            for (auto item : option.children())
                if (item.type() == pugi::node_element && !is(item, "rFonts"))
                    note("number " + local(item.name()));
        } else if (name != "pStyle")
            note(name);
    }
    if (level.format != NumberFormat::Bullet)
        return;
    // Symbol and Wingdings bullets are private-use characters; show their Unicode look.
    static const std::map<char16_t, char16_t> symbols{
        {0xf0b7, 0x2022}, {0x00b7, 0x2022}, {0xf0a7, 0x25aa}, {0xf0d8, 0x27a2},
        {0xf076, 0x2756}, {0xf0fc, 0x2713}, {0xf0a8, 0x25a1}, {0xf06e, 0x25a0},
        {0xf071, 0x2751}, {0xf0e0, 0x27a2}};
    for (auto &ch : level.text) {
        if (const auto found = symbols.find(ch);
            found != symbols.end() && (ch >= 0xf000 || font == "Symbol"))
            ch = found->second;
        else if (ch >= 0xf000 && ch <= 0xf0ff) {
            ch = 0x2022;
            note("bullet symbol");
        }
    }
    if (level.text.empty())
        level.text = u"•";
}
// Word's w:ind in Word's terms (left edge, first-line offset, right edge; points). List
// paragraphs are converted to Wordforge's list geometry once the paragraph is complete.
void readIndent(pugi::xml_node node, ParagraphFormat &paragraph,
                std::vector<std::string> &warnings) {
    auto either = [&](const char *a, const char *b) {
        return attr(node, a).empty() ? attr(node, b) : attr(node, a);
    };
    if (const auto left = either("left", "start"); !left.empty())
        paragraph.indentLeft = twips(left) / 20;
    if (const auto right = either("right", "end"); !right.empty())
        paragraph.indentRight = twips(right) / 20;
    if (!attr(node, "hanging").empty())
        paragraph.indentFirstLine = -twips(attr(node, "hanging")) / 20;
    else if (!attr(node, "firstLine").empty())
        paragraph.indentFirstLine = twips(attr(node, "firstLine")) / 20;
    for (const char *chars :
         {"leftChars", "startChars", "rightChars", "endChars", "hangingChars", "firstLineChars"})
        if (!attr(node, chars).empty() && attr(node, chars) != "0") {
            warn(warnings, "Indents measured in characters are approximated in points.");
            break;
        }
}
void paragraphProperties(pugi::xml_node properties, Paragraph &paragraph,
                         std::vector<std::string> &warnings, bool kept = false) {
    for (auto node : properties.children()) {
        if (node.type() != pugi::node_element)
            continue;
        if (is(node, "jc")) {
            const auto alignment = val(node);
            if (alignment == "center")
                paragraph.alignment = Alignment::Center;
            else if (alignment == "right" || alignment == "end")
                paragraph.alignment = Alignment::Right;
            else if (alignment == "left" || alignment == "start")
                paragraph.alignment = Alignment::Left;
            else if (alignment == "both")
                paragraph.alignment = Alignment::Justify;
            else if (alignment == "distribute" || alignment == "thaiDistribute" ||
                     alignment.ends_with("Kashida")) {
                paragraph.alignment = Alignment::Justify;
                warn(warnings, "Distributed and kashida justification are shown as justified.");
            } else
                warn(warnings, "Some paragraph alignments are not supported: " + alignment);
        } else if (is(node, "pageBreakBefore"))
            paragraph.pageBreakBefore = enabled(node);
        else if (is(node, "keepNext"))
            paragraph.keepWithNext = enabled(node);
        else if (is(node, "keepLines"))
            paragraph.keepLines = enabled(node);
        else if (is(node, "widowControl"))
            paragraph.widowControl = enabled(node);
        else if (is(node, "contextualSpacing"))
            paragraph.contextualSpacing = enabled(node);
        else if (is(node, "spacing")) {
            if (!attr(node, "before").empty())
                paragraph.spaceBefore = twips(attr(node, "before")) / 20;
            if (!attr(node, "after").empty())
                paragraph.spaceAfter = twips(attr(node, "after")) / 20;
            if (!attr(node, "line").empty()) {
                const auto rule = attr(node, "lineRule");
                const double line = twips(attr(node, "line"));
                if (rule.empty() || rule == "auto")
                    paragraph.setLineMultiple(line / 240);
                else if (line == 0)
                    paragraph.setLineMultiple(1);
                else
                    paragraph.setLineHeight(
                        rule == "atLeast" && line > 0 ? LineRule::AtLeast : LineRule::Exactly,
                        std::abs(line) / 20);
            }
        } else if (is(node, "ind"))
            readIndent(node, paragraph, warnings);
        else if (is(node, "tabs")) {
            for (auto item : node.children()) {
                if (!is(item, "tab"))
                    continue;
                const double pos = twips(attr(item, "pos")) / 20;
                const auto kind = attr(item, "val"), leader = attr(item, "leader");
                if (kind == "start" || kind == "end") warn(warnings, "Directional tabs are approximated as physical left/right stops.");
                std::erase_if(paragraph.tabs,
                              [&](const auto &t) { return std::abs(t.position - pos) < 0.001; });
                if (kind == "clear")
                    continue;
                if (pos < 0 || pos > 2880 || paragraph.tabs.size() >= 64 ||
                    (kind != "left" && kind != "right" && kind != "center" && kind != "start" &&
                     kind != "end")) {
                    warn(warnings, "Unsupported tab stops are omitted.");
                    continue;
                }
                if (!leader.empty() && leader != "none" && leader != "dot")
                    warn(warnings, "Unsupported tab leaders are shown without leaders.");
                paragraph.tabs.push_back({pos,
                                          kind == "right" || kind == "end" ? TabAlignment::Right
                                          : kind == "center"               ? TabAlignment::Center
                                                                           : TabAlignment::Left,
                                          leader == "dot" ? TabLeader::Dots : TabLeader::None});
            }
            std::sort(paragraph.tabs.begin(), paragraph.tabs.end(),
                      [](const auto &a, const auto &b) { return a.position < b.position; });
        } else if (kept && keptProperty(node, false)) {
            if (!shownAlike(node, false))
                warn(warnings, "Some paragraph options are kept but not shown: " +
                                   local(node.name()));
        } else if (!is(node, "pStyle") && !is(node, "numPr") && !is(node, "rPr") &&
                   !is(node, "sectPr") && (kept || !is(node, "pPrChange"))) // read with the paragraph
            warn(warnings, "Some paragraph options are not supported: " + local(node.name()));
    }
}
// Keep properties retain XML presence as well as their resolved value, so an explicit
// true/false equal to the base continues to override later changes to that base.
void readKeeps(pugi::xml_node ppr, ParagraphProperties &properties) {
    if (auto node = child(ppr, "keepNext"))
        properties.keepWithNext = enabled(node);
    if (auto node = child(ppr, "keepLines"))
        properties.keepLines = enabled(node);
    if (auto node = child(ppr, "widowControl"))
        properties.widowControl = enabled(node);
    if (auto node = child(ppr, "contextualSpacing"))
        properties.contextualSpacing = enabled(node);
}
std::string relationship(const opc::Parts &parts, const std::string &owner, const char *type,
                         const std::string &id = {}) {
    const auto path = std::filesystem::path(owner);
    const auto rel = owner.empty()
                         ? std::string("_rels/.rels")
                         : (path.parent_path() / "_rels" / (path.filename().string() + ".rels"))
                               .generic_string();
    auto found = parts.find(rel);
    if (found == parts.end())
        return {};
    auto relationships = xml(found->second);
    for (auto node : relationships.document_element().children()) {
        if (local(node.name()) != "Relationship" || namespaceOf(node, node.name()) != relNs)
            continue;
        auto relation = std::string(node.attribute("Type").value());
        if (!relation.ends_with("/" + std::string(type)) ||
            (!id.empty() && id != node.attribute("Id").value()))
            continue;
        if (std::string_view(node.attribute("TargetMode").value()) == "External")
            throw std::runtime_error("External DOCX document parts are not loaded");
        auto target = std::string(node.attribute("Target").value());
        if (target.find('\\') != std::string::npos || target.find(':') != std::string::npos ||
            target.find('%') != std::string::npos || target.empty())
            throw std::runtime_error("Unsupported OPC relationship target");
        auto resolved = (target.front() == '/' ? std::filesystem::path(target.substr(1))
                                               : path.parent_path() / target)
                            .lexically_normal()
                            .generic_string();
        if (resolved.starts_with("../") || resolved == "..")
            throw std::runtime_error("OPC relationship escapes package");
        return resolved;
    }
    return {};
}
std::string relationshipsPath(const std::string &owner) {
    if (owner.empty())
        return "_rels/.rels";
    const auto path = std::filesystem::path(owner);
    return (path.parent_path() / "_rels" / (path.filename().string() + ".rels")).generic_string();
}
struct OwnedRelationship {
    std::string type, target; // target: a resolved part path, or empty when external
};
// Every relationship of `owner`; internal targets resolved to part paths.
std::vector<OwnedRelationship> relationshipsOf(const opc::Parts &parts, const std::string &owner) {
    std::vector<OwnedRelationship> result;
    const auto found = parts.find(relationshipsPath(owner));
    if (found == parts.end())
        return result;
    auto relationships = xml(found->second);
    const auto directory = std::filesystem::path(owner).parent_path();
    for (auto node : relationships.document_element().children()) {
        if (local(node.name()) != "Relationship" || namespaceOf(node, node.name()) != relNs)
            continue;
        OwnedRelationship relation{node.attribute("Type").value(), {}};
        if (std::string_view(node.attribute("TargetMode").value()) != "External") {
            const std::string target = node.attribute("Target").value();
            if (target.empty() || target.find('\\') != std::string::npos ||
                target.find(':') != std::string::npos || target.find('%') != std::string::npos)
                continue;
            relation.target = (target.front() == '/' ? std::filesystem::path(target.substr(1))
                                                     : directory / target)
                                  .lexically_normal()
                                  .generic_string();
            if (relation.target.starts_with("../") || relation.target == "..")
                continue;
        }
        result.push_back(std::move(relation));
    }
    return result;
}
std::string relationshipKind(const std::string &type) {
    return type.substr(type.rfind('/') + 1);
}
// Keeps the package parts Wordforge does not edit: document properties, theme, settings,
// font table, web settings and custom XML, with the parts they reference.
// Word settings XML with the switch `name` (trackRevisions, evenAndOddHeaders) set to
// `on`; unchanged bytes when it already is. The switch goes before the settings that
// follow it in the schema.
std::string withSetting(const std::string &data, const std::string &name, bool on) {
    pugi::xml_document settings;
    if (!settings.load_buffer(data.data(), data.size()))
        return data;
    auto root = settings.document_element();
    std::vector<pugi::xml_node> existing;
    for (auto node : root.children())
        if (is(node, name.c_str()))
            existing.push_back(node);
    if (on == !existing.empty())
        return data;
    for (auto node : existing)
        root.remove_child(node);
    if (on) {
        static const std::vector<std::string> order{"trackRevisions", "doNotTrackMoves",
                                                 "doNotTrackFormatting",
                                                 "documentProtection",
                                                 "autoFormatOverride",
                                                 "styleLockTheme",
                                                 "styleLockQFSet",
                                                 "defaultTabStop",
                                                 "autoHyphenation",
                                                 "consecutiveHyphenLimit",
                                                 "hyphenationZone",
                                                 "doNotHyphenateCaps",
                                                 "showEnvelope",
                                                 "summaryLength",
                                                 "clickAndTypeStyle",
                                                 "defaultTableStyle",
                                                 "evenAndOddHeaders",
                                                 "bookFoldRevPrinting",
                                                 "bookFoldPrinting",
                                                 "bookFoldPrintingSheets",
                                                 "drawingGridHorizontalSpacing",
                                                 "drawingGridVerticalSpacing",
                                                 "displayHorizontalDrawingGridEvery",
                                                 "displayVerticalDrawingGridEvery",
                                                 "doNotUseMarginsForDrawingGridOrigin",
                                                 "drawingGridHorizontalOrigin",
                                                 "drawingGridVerticalOrigin",
                                                 "doNotShadeFormData",
                                                 "noPunctuationKerning",
                                                 "characterSpacingControl",
                                                 "printTwoOnOne",
                                                 "strictFirstAndLastChars",
                                                 "noLineBreaksAfter",
                                                 "noLineBreaksBefore",
                                                 "savePreviewPicture",
                                                 "doNotValidateAgainstSchema",
                                                 "saveInvalidXml",
                                                 "ignoreMixedContent",
                                                 "alwaysShowPlaceholderText",
                                                 "doNotDemarcateInvalidXml",
                                                 "saveXmlDataOnly",
                                                 "useXSLTWhenSaving",
                                                 "saveThroughXslt",
                                                 "showXMLTags",
                                                 "alwaysMergeEmptyNamespace",
                                                 "updateFields",
                                                 "hdrShapeDefaults",
                                                 "footnotePr",
                                                 "endnotePr",
                                                 "compat",
                                                 "docVars",
                                                 "rsids",
                                                 "mathPr",
                                                 "attachedSchema",
                                                 "themeFontLang",
                                                 "clrSchemeMapping",
                                                 "doNotIncludeSubdocsInStats",
                                                 "doNotAutoCompressPictures",
                                                 "forceUpgrade",
                                                 "captions",
                                                 "readModeInkLockDown",
                                                 "smartTagType",
                                                 "schemaLibrary",
                                                 "shapeDefaults",
                                                 "doNotEmbedSmartTags",
                                                 "decimalSymbol",
                                                 "listSeparator"};
        const auto at = std::find(order.begin(), order.end(), name);
        const std::set<std::string> later(at == order.end() ? order.end() : at + 1, order.end());
        const std::string rootName = root.name();
        const auto colon = rootName.find(':');
        const auto prefix =
            colon == std::string::npos ? std::string() : rootName.substr(0, colon + 1);
        pugi::xml_node before;
        for (auto node : root.children()) {
            if (node.type() != pugi::node_element)
                continue;
            const std::string name = node.name();
            if (!name.starts_with(prefix) || later.contains(name.substr(prefix.size()))) {
                before = node;
                break;
            }
        }
        const auto element = prefix + name;
        if (before)
            root.insert_child_before(element.c_str(), before);
        else
            root.append_child(element.c_str());
    }
    std::ostringstream output;
    settings.save(output, "", pugi::format_raw, pugi::encoding_utf8);
    return output.str();
}
// Word's enforced editing restrictions in its settings.
Protection protectionOf(pugi::xml_node settings) {
    Protection protection;
    for (auto node : settings.children()) {
        if (!is(node, "documentProtection"))
            continue;
        const auto enforcement = attr(node, "enforcement");
        // Word treats omitted enforcement as enabled when a restriction is present.
        if (enforcement == "0" || enforcement == "false" || enforcement == "off")
            continue;
        const auto edit = attr(node, "edit");
        protection.mode = edit == "readOnly"         ? ProtectionMode::ReadOnly
                          : edit == "comments"       ? ProtectionMode::Comments
                          : edit == "trackedChanges" ? ProtectionMode::TrackedChanges
                          : edit == "forms"          ? ProtectionMode::Forms
                                                     : ProtectionMode::None;
        const auto formatting = attr(node, "formatting");
        protection.formatting = formatting == "1" || formatting == "true" || formatting == "on";
        protection.password = !attr(node, "hashValue").empty() || !attr(node, "hash").empty();
    }
    return protection;
}
const char *protectionName(ProtectionMode mode) {
    switch (mode) {
    case ProtectionMode::ReadOnly: return "readOnly";
    case ProtectionMode::Comments: return "comments";
    case ProtectionMode::TrackedChanges: return "trackedChanges";
    case ProtectionMode::Forms: return "forms";
    default: return "none";
    }
}
// Settings XML with `protection` enforced; the kept bytes (with any password hash) when they
// already say so.
std::string withProtection(const std::string &data, const Protection &protection) {
    pugi::xml_document settings;
    if (!settings.load_buffer(data.data(), data.size()) || protectionOf(settings.document_element()) == protection)
        return data;
    auto cleared = withSetting(data, "documentProtection", false);
    if (protection.mode == ProtectionMode::None && !protection.formatting)
        return cleared;
    auto added = withSetting(cleared, "documentProtection", true);
    pugi::xml_document result;
    if (!result.load_buffer(added.data(), added.size()))
        return added;
    for (auto node : result.document_element().children())
        if (is(node, "documentProtection")) {
            const std::string name = node.name();
            const auto prefix = name.substr(0, name.find(':') + 1);
            node.append_attribute((prefix + "edit").c_str()) = protectionName(protection.mode);
            if (protection.formatting)
                node.append_attribute((prefix + "formatting").c_str()) = "1";
            node.append_attribute((prefix + "enforcement").c_str()) = "1";
        }
    std::ostringstream output;
    result.save(output, "", pugi::format_raw, pugi::encoding_utf8);
    return output.str();
}
std::shared_ptr<const PreservedPackage> preservePackage(const opc::Parts &parts,
                                                        const std::string &main,
                                                        std::vector<std::string> &warnings,
                                                        bool &opaqueContent,
                                                        bool retainsMacroPackage) {
    std::map<std::string, std::string> overrides, defaults;
    auto types = xml(parts.at("[Content_Types].xml"));
    for (auto node : types.document_element().children()) {
        if (local(node.name()) == "Override")
            overrides[node.attribute("PartName").value()] = node.attribute("ContentType").value();
        else if (local(node.name()) == "Default") {
            std::string extension = node.attribute("Extension").value();
            std::transform(extension.begin(), extension.end(), extension.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            defaults[extension] = node.attribute("ContentType").value();
        }
    }
    auto contentType = [&](const std::string &path) -> std::string {
        if (const auto found = overrides.find("/" + path); found != overrides.end())
            return found->second;
        auto extension = std::filesystem::path(path).extension().string();
        if (extension.empty())
            return {};
        extension.erase(0, 1);
        std::transform(extension.begin(), extension.end(), extension.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        const auto found = defaults.find(extension);
        return found == defaults.end() ? std::string{} : found->second;
    };
    auto package = std::make_shared<PreservedPackage>();
    std::set<std::string> included, visiting;
    std::size_t total = 0;
    bool tooLarge = false;
    auto acceptable = [&](const PreservedPart &part) {
        PreservedPackage single{{part}, {}};
        try {
            validatePreserved(single);
            return true;
        } catch (const std::invalid_argument &) {
            return false;
        }
    };
    std::function<bool(const std::string &)> include = [&](const std::string &path) -> bool {
        if (included.contains(path) || visiting.contains(path))
            return true;
        const auto found = parts.find(path);
        PreservedPart part{path, contentType(path), {}};
        if (found == parts.end() || part.contentType.empty() || !acceptable(part))
            return false;
        visiting.insert(path);
        // The parts it references come along; a part whose references cannot be kept is not
        // kept either, so no dangling relationship is written.
        bool complete = true;
        for (const auto &relation : relationshipsOf(parts, path))
            if (!relation.target.empty())
                complete = include(relation.target) && complete;
        visiting.erase(path);
        if (!complete)
            return false;
        const auto rels = relationshipsPath(path);
        const auto relsFound = parts.find(rels);
        const auto size =
            found->second.size() + (relsFound == parts.end() ? 0 : relsFound->second.size());
        if (total + size > maxPreservedBytes || package->parts.size() + 2 > maxPreservedParts) {
            tooLarge = true;
            return false;
        }
        total += size;
        part.data = found->second;
        package->parts.push_back(std::move(part));
        if (relsFound != parts.end())
            package->parts.push_back({rels, {}, relsFound->second});
        included.insert(path);
        return true;
    };
    auto roots = [&](const std::string &owner, bool fromPackage,
                     std::initializer_list<std::string_view> kinds) {
        for (const auto &relation : relationshipsOf(parts, owner)) {
            const auto kind = relationshipKind(relation.type);
            if (relation.target.empty() ||
                std::find(kinds.begin(), kinds.end(), kind) == kinds.end())
                continue;
            if (include(relation.target))
                package->relationships.push_back({fromPackage, relation.type, relation.target});
        }
    };
    roots("", true, {"core-properties", "extended-properties", "custom-properties"});
    // The glossary holds the building blocks of content controls' placeholder text.
    roots(main, false, {"theme", "settings", "fontTable", "webSettings", "customXml", "glossaryDocument"});
    if (tooLarge)
        warn(warnings, "Some document parts (theme, fonts or custom data) are too large to keep.");
    // Settings name footnote separators that are not kept. (The even-page header switch is
    // rewritten on export from the document's page settings.)
    for (auto &part : package->parts) {
        if (part.contentType !=
            "application/vnd.openxmlformats-officedocument.wordprocessingml.settings+xml")
            continue;
        auto settings = xml(part.data);
        std::vector<pugi::xml_node> removed;
        for (auto node : settings.document_element().children())
            if (is(node, "footnotePr") || is(node, "endnotePr"))
                removed.push_back(node);
        if (!removed.empty()) {
            for (auto node : removed)
                settings.document_element().remove_child(node);
            std::ostringstream output;
            settings.save(output, "", pugi::format_raw, pugi::encoding_utf8);
            part.data = output.str();
        }
    }
    // Name what is still dropped, ignoring parts that hold nothing a reader would miss.
    std::set<std::string> lost;
    for (const auto &relation : relationshipsOf(parts, main)) {
        const auto kind = relationshipKind(relation.type);
        static const std::set<std::string> handled{"styles",      "numbering",
                                                   "image",       "header",
                                                   "footer",      "theme",
                                                   "settings",    "fontTable",
                                                   "webSettings", "customXml",
                                                   "hyperlink",   "stylesWithEffects",
                                                   "footnotes",   "endnotes",
                                                   "comments",    "commentsExtended",
                                                   "commentsIds", "commentsExtensible",
                                                   "people"};
        if (relation.target.empty() || handled.contains(kind) ||
            (kind == "glossaryDocument" && included.contains(relation.target)) ||
            (retainsMacroPackage && kind == "vbaProject"))
            continue;
        const auto found = parts.find(relation.target);
        if (found != parts.end() &&
            (kind == "footnotes" || kind == "endnotes" || kind == "comments")) {
            bool content = false;
            try {
                auto notes = xml(found->second);
                for (auto node : notes.document_element().children())
                    if (node.type() == pugi::node_element && attr(node, "type").empty())
                        content = true;
            } catch (const std::exception &) {
                content = true;
            }
            if (!content)
                continue;
        }
        lost.insert(kind);
    }
    if (!lost.empty()) {
        opaqueContent = true;
        std::string names;
        for (const auto &kind : lost)
            names += (names.empty() ? "" : ", ") + kind;
        warn(warnings, "These document parts are not kept when saving: " + names + ".");
    }
    if (package->parts.empty())
        return nullptr;
    return package;
}
// w:color: hex, or "auto" for Wordforge's default ink when `automatic`, plus the Word theme
// colour it stands for.
void writeColor(pugi::xml_node rpr, std::uint32_t color, const std::optional<ThemeColor> &theme,
                bool automatic) {
    auto node = element(rpr, "color");
    set(node, "val",
        automatic && color == CharacterStyle{}.color && !theme ? std::string("auto") : hex(color));
    if (!theme)
        return;
    static const char *digits = "0123456789ABCDEF";
    auto level = [](std::int16_t v) { return std::string{digits[v >> 4], digits[v & 15]}; };
    set(node, "themeColor", std::string(themeColorName(theme->index)));
    if (theme->shade >= 0)
        set(node, "themeShade", level(theme->shade));
    if (theme->tint >= 0)
        set(node, "themeTint", level(theme->tint));
}
// Writes the character formatting `value` into rPr. With `base`, only what differs from
// it, as a style definition: b/i/strike there toggle the inherited value.
void writeCharacter(pugi::xml_node rpr, const CharacterStyle &value, const CharacterStyle *base) {
    auto differs = [&](auto member) { return !base || value.*member != base->*member; };
    auto opaque = [](std::uint32_t colour) {
        if ((colour >> 24) != 255)
            throw std::runtime_error(
                "DOCX export cannot preserve transparent text colors; save as .wfg");
    };
    if (differs(&CharacterStyle::family) ||
        (base && activeThemeFont(value.themeFont, value.family) !=
                     activeThemeFont(base->themeFont, base->family)))
        writeFonts(rpr, value.family, value.themeFont);
    auto toggle = [&](bool CharacterStyle::*member, const char *name, const char *complex) {
        if (base ? value.*member != base->*member : value.*member) {
            element(rpr, name);
            if (complex)
                element(rpr, complex);
        }
    };
    toggle(&CharacterStyle::bold, "b", "bCs");
    toggle(&CharacterStyle::italic, "i", "iCs");
    toggle(&CharacterStyle::caps, "caps", nullptr);
    toggle(&CharacterStyle::smallCaps, "smallCaps", nullptr);
    toggle(&CharacterStyle::strike, "strike", nullptr);
    const auto theme = activeTheme(value.theme, value.color);
    if (differs(&CharacterStyle::color) ||
        (base && theme != activeTheme(base->theme, base->color))) {
        opaque(value.color);
        writeColor(rpr, value.color, theme, true);
    }
    if (differs(&CharacterStyle::spacing))
        property(rpr, "spacing", value.spacing * 20);
    if (differs(&CharacterStyle::baseline))
        property(rpr, "vertAlign", baselineName(value.baseline));
    if (differs(&CharacterStyle::size)) {
        property(rpr, "sz", value.size * 2);
        property(rpr, "szCs", value.size * 2);
    }
    const bool highlight = base ? value.highlight != base->highlight : value.highlight != 0;
    if (highlight && !value.highlight)
        property(rpr, "highlight", std::string("none"));
    if (differs(&CharacterStyle::underline) || differs(&CharacterStyle::underlineStyle))
        property(rpr, "u", underlineName(value.underline, value.underlineStyle));
    if (highlight && value.highlight) {
        opaque(value.highlight);
        auto shading = element(rpr, "shd");
        set(shading, "val", std::string("clear"));
        set(shading, "fill", hex(value.highlight));
    }
}
std::string jcValue(Alignment alignment) {
    return alignment == Alignment::Center    ? "center"
           : alignment == Alignment::Right   ? "right"
           : alignment == Alignment::Justify ? "both"
                                             : "left";
}
// w:ind in Word's terms. A list paragraph's number sits at indentLeft + indentFirstLine and
// its text 18 pt after indentLeft (see the import).
void writeIndent(pugi::xml_node ind, const ParagraphFormat &value) {
    const bool listed = value.list != ListKind::None;
    const double left = value.indentLeft + (listed ? 18 : 0);
    const double first = value.indentFirstLine - (listed ? 18 : 0);
    set(ind, "left", left * 20);
    if (value.indentRight)
        set(ind, "right", value.indentRight * 20);
    if (first < 0)
        set(ind, "hanging", -first * 20);
    else if (first > 0)
        set(ind, "firstLine", first * 20);
}
void writeTabs(pugi::xml_node ppr, const std::vector<TabStop> &value,
               const std::vector<TabStop> &base = {}) {
    if (value == base)
        return;
    auto tabs = element(ppr, "tabs");
    for (const auto &old : base) {
        if (std::none_of(value.begin(), value.end(),
                         [&](const auto &t) { return t.position == old.position; })) {
            auto tab = element(tabs, "tab");
            set(tab, "val", std::string("clear"));
            set(tab, "pos", old.position * 20);
        }
    }
    for (const auto &t : value) {
        auto tab = element(tabs, "tab");
        set(tab, "val",
            std::string(t.alignment == TabAlignment::Right    ? "right"
                        : t.alignment == TabAlignment::Center ? "center"
                                                              : "left"));
        set(tab, "pos", t.position * 20);
        if (t.leader == TabLeader::Dots)
            set(tab, "leader", std::string("dot"));
    }
}
void writeLine(pugi::xml_node spacing, const ParagraphFormat &value) {
    const auto fixed = value.lineHeight;
    const bool multiple = fixed.rule == LineRule::Multiple;
    set(spacing, "line", multiple ? value.lineSpacing * 240 : static_cast<double>(fixed.twips));
    set(spacing, "lineRule", std::string(multiple                          ? "auto"
                                         : fixed.rule == LineRule::Exactly ? "exact"
                                                                           : "atLeast"));
}
// Paragraph counterpart of writeCharacter (lists are written on paragraphs only).
void writeParagraph(pugi::xml_node ppr, const ParagraphFormat &value, const ParagraphFormat *base) {
    writeTabs(ppr, value.tabs, base ? base->tabs : std::vector<TabStop>{});
    auto differs = [&](auto member) { return !base || value.*member != base->*member; };
    if (differs(&ParagraphFormat::spaceBefore) || differs(&ParagraphFormat::spaceAfter) ||
        differs(&ParagraphFormat::lineSpacing) || differs(&ParagraphFormat::lineHeight)) {
        auto spacing = element(ppr, "spacing");
        if (differs(&ParagraphFormat::spaceBefore))
            set(spacing, "before", value.spaceBefore * 20);
        if (differs(&ParagraphFormat::spaceAfter))
            set(spacing, "after", value.spaceAfter * 20);
        if (differs(&ParagraphFormat::lineSpacing) || differs(&ParagraphFormat::lineHeight))
            writeLine(spacing, value);
    }
    if (differs(&ParagraphFormat::indentLeft) || differs(&ParagraphFormat::indentFirstLine) ||
        differs(&ParagraphFormat::indentRight))
        writeIndent(element(ppr, "ind"), value);
    if (base ? value.contextualSpacing != base->contextualSpacing : value.contextualSpacing)
        property(ppr, "contextualSpacing", value.contextualSpacing ? 1.0 : 0.0);
    if (differs(&ParagraphFormat::alignment))
        property(ppr, "jc", jcValue(value.alignment));
}
// Word recognises its built-in headings by these names (navigation pane, outline).
std::string wordStyleName(const ParagraphStyle &style) {
    if (style.id == "Heading1")
        return "heading 1";
    if (style.id == "Heading2")
        return "heading 2";
    return style.name;
}
constexpr const char *drawingNs = "http://schemas.openxmlformats.org/drawingml/2006/main";
constexpr const char *placementNs =
    "http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing";
constexpr const char *relationshipsNs =
    "http://schemas.openxmlformats.org/officeDocument/2006/relationships";
bool isIn(pugi::xml_node node, const char *name, const char *uri) {
    return node.type() == pugi::node_element && local(node.name()) == name &&
           namespaceOf(node, node.name()) == uri;
}
pugi::xml_node childIn(pugi::xml_node node, const char *name, const char *uri) {
    for (auto item : node.children())
        if (isIn(item, name, uri))
            return item;
    return {};
}
// First element named `name` in `uri` below `node`, at most `depth` levels down.
pugi::xml_node findIn(pugi::xml_node node, const char *name, const char *uri, int depth = 8) {
    for (auto item : node.children()) {
        if (isIn(item, name, uri))
            return item;
        if (depth > 0)
            if (auto found = findIn(item, name, uri, depth - 1))
                return found;
    }
    return {};
}
std::string attrIn(pugi::xml_node node, const char *name, const char *uri) {
    for (auto item : node.attributes())
        if (local(item.name()) == name && namespaceOf(node, item.name(), true) == uri)
            return item.value();
    return {};
}
// Bookmark names Word accepts: letters, digits and underscores, starting with a letter or
// an underscore, at most 40 characters, each unique. Names that already are pass unchanged.
std::map<std::string, std::string> wordBookmarkNames(const std::vector<Bookmark> &bookmarks) {
    std::map<std::string, std::string> result;
    std::set<std::u16string> used;
    auto valid = [](char16_t c) {
        return c == u'_' || (c >= u'0' && c <= u'9') || (c >= u'a' && c <= u'z') ||
               (c >= u'A' && c <= u'Z') || c >= 0x80;
    };
    std::vector<std::pair<std::string, std::u16string>> pending;
    for (const auto &bookmark : bookmarks) {
        auto name = utf16(bookmark.name);
        for (auto &c : name)
            if (!valid(c) || (c >= 0xd800 && c <= 0xdfff))
                c = u'_';
        if (name.empty() || (name[0] >= u'0' && name[0] <= u'9'))
            name.insert(0, u"B");
        if (name.size() > 40)
            name.resize(40);
        if (name == utf16(bookmark.name) && used.insert(name).second)
            result[bookmark.name] = bookmark.name;
        else
            pending.emplace_back(bookmark.name, name);
    }
    for (auto &[original, name] : pending) {
        auto candidate = name;
        for (int n = 2; !used.insert(candidate).second; ++n) {
            const auto suffix = utf16("_" + std::to_string(n));
            candidate = name.substr(0, 40 - suffix.size()) + suffix;
        }
        result[original] = utf8(candidate);
    }
    return result;
}
// About how much room a cell of each table has for text, if its columns were equally wide.
std::map<std::uint64_t, double> cellRooms(const Document &document, double content) {
    std::map<std::uint64_t, double> rooms;
    for (const auto &table : document.tables) { // outer tables first
        double width = content;
        if (table.parent) {
            const auto *outer = findTable(document, table.parent->tableId);
            const auto *merge = outer->mergeAt(table.parent->row, table.parent->column);
            const auto padding = outer->paddingAt(table.parent->row, table.parent->column);
            width = (rooms.at(outer->id) + 8) * static_cast<double>(merge ? merge->columns : 1) -
                    padding.left - padding.right;
        }
        rooms[table.id] = width / static_cast<double>(table.columns) - 8;
    }
    return rooms;
}
} // namespace
DocxImport parseDocx(const std::string &bytes, const PictureConverter &convertPicture) {
    auto parts = opc::read(bytes);
    if (!parts.contains("[Content_Types].xml"))
        throw std::runtime_error("Missing DOCX content types");
    const auto main = relationship(parts, "", "officeDocument");
    if (main.empty() || !parts.contains(main))
        throw std::runtime_error("DOCX main document relationship is missing");
    const auto types = xml(parts.at("[Content_Types].xml"));
    const auto mainPart = "/" + main;
    std::optional<WordMacroPackage> macroPackage;
    bool hasMacroParts = false;
    unsigned mainOverrides = 0;
    for (auto entry : types.document_element().children()) {
        std::string mime(entry.attribute("ContentType").value());
        std::transform(mime.begin(), mime.end(), mime.begin(),
                       [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        hasMacroParts |= mime.find("macroenabled") != std::string::npos ||
                         mime.find("vbaproject") != std::string::npos;
        if (local(entry.name()) != "Override" || entry.attribute("PartName").value() != mainPart)
            continue;
        ++mainOverrides;
        if (mime == "application/vnd.ms-word.document.macroenabled.main+xml")
            macroPackage = WordMacroPackage::Document;
        else if (mime == "application/vnd.ms-word.template.macroenabledtemplate.main+xml")
            macroPackage = WordMacroPackage::Template;
    }
    for (const auto &relation : relationshipsOf(parts, main))
        hasMacroParts |= relationshipKind(relation.type) == "vbaProject";
    if (hasMacroParts && mainOverrides > 1)
        throw std::runtime_error("Ambiguous macro-enabled Word main part type");
    auto content = xml(parts.at(main));
    if (!is(content.document_element(), "document"))
        throw std::runtime_error("Unsupported DOCX document namespace");
    auto body = child(content.document_element(), "body");
    // Theme fonts (Word's default body font, Aptos or Calibri, comes from the theme).
    themeFonts = {};
    if (const auto themePath = relationship(parts, main, "theme");
        !themePath.empty() && parts.contains(themePath))
        themeFonts = readThemeFonts(parts.at(themePath));
    // Footnote and endnote texts by id, as plain text (paragraphs joined by spaces).
    bool simplifiedNotes = false;
    auto loadNotes = [&](const char *kind) {
    std::map<std::string, std::u16string> footnoteTexts;
    if (const auto notesPath = relationship(parts, main, kind);
        !notesPath.empty() && parts.contains(notesPath)) {
        auto notes = xml(parts.at(notesPath));
        for (auto note : notes.document_element().children()) {
            if (note.type() != pugi::node_element || !attr(note, "type").empty())
                continue;
            std::u16string text;
            int paragraphs = 0;
            std::function<void(pugi::xml_node)> collect = [&](pugi::xml_node node) {
                for (auto item : node.children()) {
                    if (item.type() != pugi::node_element)
                        continue;
                    if (is(item, "p")) {
                        if (paragraphs++ && !text.empty())
                            text += u' ';
                        collect(item);
                    } else if (is(item, "t"))
                        text += utf16(item.text().get());
                    else if (is(item, "tab"))
                        text += u' ';
                    else if (is(item, "drawing") || is(item, "tbl") || is(item, "pict"))
                        simplifiedNotes = true;
                    else if (!is(item, "pPr") && !is(item, "rPr") && !is(item, "footnoteRef") &&
                             !is(item, "endnoteRef"))
                        collect(item);
                }
            };
            collect(note);
            if (paragraphs > 1)
                simplifiedNotes = true;
            for (auto &ch : text)
                if (ch < 32 || ch == 0x7f || ch == 0xfffc)
                    ch = u' ';
            const auto first = text.find_first_not_of(u' ');
            text = first == std::u16string::npos ? std::u16string() : text.substr(first);
            if (text.size() > 2000) {
                text.resize(2000);
                simplifiedNotes = true;
            }
            footnoteTexts[attr(note, "id")] = text;
        }
    }
    return footnoteTexts;
    };
    const auto footnoteTexts = loadNotes("footnotes");
    const auto endnoteTexts = loadNotes("endnotes");
    // Comments by id: author, date and plain text (paragraphs joined by spaces).
    struct ImportedComment {
        std::string author, date;
        std::u16string text;
    };
    std::map<std::string, ImportedComment> commentTexts;
    bool simplifiedComments = false;
    if (const auto commentsPath = relationship(parts, main, "comments");
        !commentsPath.empty() && parts.contains(commentsPath)) {
        auto comments = xml(parts.at(commentsPath));
        for (auto comment : comments.document_element().children()) {
            if (!is(comment, "comment"))
                continue;
            std::u16string text;
            int paragraphs = 0;
            std::function<void(pugi::xml_node)> collect = [&](pugi::xml_node node) {
                for (auto item : node.children()) {
                    if (item.type() != pugi::node_element)
                        continue;
                    if (is(item, "p")) {
                        if (paragraphs++ && !text.empty())
                            text += u' ';
                        collect(item);
                    } else if (is(item, "t"))
                        text += utf16(item.text().get());
                    else if (is(item, "tab"))
                        text += u' ';
                    else if (is(item, "drawing") || is(item, "tbl") || is(item, "pict"))
                        simplifiedComments = true;
                    else if (!is(item, "pPr") && !is(item, "rPr") && !is(item, "annotationRef"))
                        collect(item);
                }
            };
            collect(comment);
            if (paragraphs > 1)
                simplifiedComments = true;
            for (auto &ch : text)
                if (ch < 32 || ch == 0x7f || ch == 0xfffc)
                    ch = u' ';
            if (text.size() > 4000) {
                text.resize(4000);
                simplifiedComments = true;
            }
            auto author = utf16(attr(comment, "author"));
            for (auto &ch : author)
                if (ch < 32)
                    ch = u' ';
            if (author.size() > 80)
                author.resize(80);
            auto date = attr(comment, "date");
            if (date.size() > 64 ||
                std::any_of(date.begin(), date.end(), [](char c) { return c < 0x20 || c > 0x7e; }))
                date.clear();
            commentTexts[attr(comment, "id")] = {utf8(author), date, text};
        }
    }
    struct CommentMark {
        std::string id;
        bool start;
        std::uint64_t paragraph;
        std::size_t offset;
    };
    std::vector<CommentMark> commentMarks;
    // Fields: their range marks join commentMarks under keys that start with "\1f".
    struct OpenField {
        std::string key, instruction;
        bool separated = false;
    };
    std::vector<OpenField> openFields;
    // Bookmarks: their range marks join commentMarks under keys that start with "\1b".
    // Names by key, in the order their starts appear. Starts between paragraphs wait for
    // the next paragraph.
    std::vector<std::pair<std::string, std::string>> bookmarkNames;
    std::vector<std::string> pendingBookmarks;
    auto bookmarkKey = [](pugi::xml_node node) { return "\1b" + attr(node, "id"); };
    std::map<std::string, std::string> fieldInstructions;
    std::size_t fieldCount = 0;
    // Content controls ("c" keys) and editable regions ("p" keys) join commentMarks too.
    std::map<std::string, ContentControl> controlInfo;
    std::size_t controlCount = 0;
    std::map<std::string, EditableRegion> regionInfo;
    auto regionFrom = [](pugi::xml_node perm) {
        EditableRegion region;
        const auto group = attr(perm, "edGrp"), person = attr(perm, "ed");
        region.group = person.empty();
        region.editor = !person.empty() ? person : !group.empty() ? group : std::string("everyone");
        if (region.editor.size() > 256)
            region.editor = "everyone";
        std::replace_if(region.editor.begin(), region.editor.end(),
                        [](char c) { return static_cast<unsigned char>(c) < 0x20; }, ' ');
        return region;
    };
    if (!body)
        throw std::runtime_error("DOCX document has no body");
    DocxImport result;
    auto &warnings = result.warnings;
    bool sourceSafeToExport = true;
    bool opaqueContent = false;
    // Headers and footers are read from their own part and never make the document opaque.
    const std::string *bandPath = nullptr;
    const PageStyle *bandSheet = nullptr;
    auto opaqueWarning = [&](const std::string &message) {
        if (bandPath) {
            warn(warnings, message.starts_with("Tracked changes to tables")
                               ? "Tracked changes to tables in headers and footers are shown as accepted."
                           : message.starts_with("Unsupported table content")
                               ? message
                               : "Some pictures in headers and footers are simplified or omitted.");
            return;
        }
        opaqueContent = true;
        warn(warnings, message);
    };
    auto &document = result.document;
    // A bookmark mark between paragraphs (in the body, a table, a row or a cell): a start
    // goes to the next paragraph's start, an end to the end of the paragraph before it.
    auto blockBookmark = [&](pugi::xml_node node) {
        if (bandPath) // headers and footers keep none
            return is(node, "permStart") || is(node, "permEnd") || is(node, "bookmarkStart") ||
                   is(node, "bookmarkEnd");
        if (is(node, "permStart")) {
            const auto key = "p" + attr(node, "id");
            regionInfo[key] = regionFrom(node);
            pendingBookmarks.push_back(key);
            return true;
        }
        if (is(node, "permEnd")) {
            const auto key = "p" + attr(node, "id");
            const auto pending = std::find(pendingBookmarks.begin(), pendingBookmarks.end(), key);
            if (pending != pendingBookmarks.end()) {
                pendingBookmarks.erase(pending); // an empty region
                regionInfo.erase(key);
            } else if (!document.paragraphs.empty()) {
                const auto &last = document.paragraphs.back();
                commentMarks.push_back({key, false, last.id, last.text().size()});
            }
            return true;
        }
        if (is(node, "bookmarkStart")) {
            bookmarkNames.emplace_back(bookmarkKey(node), attr(node, "name"));
            pendingBookmarks.push_back(bookmarkKey(node));
        } else if (is(node, "bookmarkEnd")) {
            const auto key = bookmarkKey(node);
            const auto pending = std::find(pendingBookmarks.begin(), pendingBookmarks.end(), key);
            if (pending != pendingBookmarks.end()) // nothing between: a place, not a range
                return true;
            if (!document.paragraphs.empty()) {
                const auto &last = document.paragraphs.back();
                commentMarks.push_back({key, false, last.id, last.text().size()});
            }
        } else
            return false;
        return true;
    };
    // Tracked changes: one Revision per author and date; the marks of the w:ins / w:del
    // being read.
    std::map<std::pair<std::string, std::string>, std::uint64_t> revisionIds;
    std::uint64_t insertedMark = 0, deletedMark = 0;
    // External hyperlink targets by relationship id.
    std::map<std::string, std::string> linkTargets;
    if (const auto found = parts.find(relationshipsPath(main)); found != parts.end()) {
        auto relationships = xml(found->second);
        for (auto node : relationships.document_element().children())
            if (local(node.name()) == "Relationship" &&
                relationshipKind(node.attribute("Type").value()) == "hyperlink")
                linkTargets[node.attribute("Id").value()] = node.attribute("Target").value();
    }
    auto revisionFor = [&](pugi::xml_node change) {
        auto author = attr(change, "author");
        auto date = attr(change, "date");
        try {
            validateCommentAuthor(author);
        } catch (const std::invalid_argument &) {
            author = "Unknown";
        }
        if (date.size() > 64 ||
            std::any_of(date.begin(), date.end(), [](char c) { return c < 0x20 || c > 0x7e; }))
            date.clear();
        const auto found = revisionIds.find({author, date});
        if (found != revisionIds.end())
            return found->second;
        if (document.revisions.size() >= 100000)
            throw std::runtime_error("Too many tracked changes");
        const auto id = document.allocateId();
        document.revisions.push_back({id, author, date});
        revisionIds.emplace(std::pair{author, date}, id);
        return id;
    };
    document.paragraphs.clear();
    CharacterStyle defaultRun;
    Paragraph defaultParagraph;
    defaultParagraph.widowControl = true;
    document.styles.find("Normal")->paragraph.widowControl = true;
    defaultParagraph.spaceAfter = 0;
    defaultParagraph.lineSpacing = 1;
    pugi::xml_document styles;
    std::map<std::string, pugi::xml_node> styleNodes;
    std::string defaultTableStyle;
    bool keepStyleProperties = false;
    const auto stylesPart = relationship(parts, main, "styles");
    std::string defaultStyle;
    if (!stylesPart.empty()) {
        if (!parts.contains(stylesPart))
            throw std::runtime_error("Missing DOCX styles part");
        styles = xml(parts.at(stylesPart));
        auto root = styles.document_element();
        // Kept properties are written back under the transitional "w" prefix.
        keepStyleProperties = std::string(root.attribute("xmlns:w").value()) == wordNs;
        auto defaults = child(root, "docDefaults");
        runProperties(child(child(defaults, "rPrDefault"), "rPr"), defaultRun, warnings, false,
                      keepStyleProperties);
        paragraphProperties(child(child(defaults, "pPrDefault"), "pPr"), defaultParagraph,
                            warnings, keepStyleProperties);
        if (auto baseline = readBaseline(child(child(defaults, "rPrDefault"), "rPr"), warnings))
            document.styles.find("Normal")->character.baseline = *baseline;
        readKeeps(child(child(defaults, "pPrDefault"), "pPr"),
                  document.styles.find("Normal")->paragraph);
        for (auto node : root.children())
            if (is(node, "style")) {
                const auto id = attr(node, "styleId");
                if (!styleNodes.emplace(id, node).second)
                    throw std::runtime_error("Duplicate DOCX style identifier");
                const auto defaultValue = attr(node, "default");
                const bool isDefault =
                    defaultValue == "1" || defaultValue == "true" || defaultValue == "on";
                if (attr(node, "type") == "paragraph" && isDefault)
                    defaultStyle = id;
                if (attr(node, "type") == "table" && isDefault)
                    defaultTableStyle = id;
            }
    }
    std::function<void(const std::string &, Paragraph &, CharacterStyle &, std::set<std::string> &)>
        applyStyle;
    applyStyle = [&](const std::string &id, Paragraph &p, CharacterStyle &s,
                     std::set<std::string> &seen) {
        if (id.empty())
            return;
        if (seen.size() >= 64 || !seen.insert(id).second)
            throw std::runtime_error("Cyclic or excessively nested DOCX styles");
        if (auto found = styleNodes.find(id); found != styleNodes.end()) {
            auto node = found->second;
            applyStyle(val(child(node, "basedOn")), p, s, seen);
            const bool keep = keepStyleProperties && attr(node, "type") != "table";
            paragraphProperties(child(node, "pPr"), p, warnings, keep);
            runProperties(child(node, "rPr"), s, warnings, true, keep);
        } else
            warn(warnings, "A referenced document style is missing; local defaults are used.");
        seen.erase(id);
    };
    // Word's numbering instances (w:num) by numId: each level's format, label and start,
    // with the level options Wordforge only approximates. A ListDefinition is made for an
    // instance once a paragraph uses it.
    struct WordList {
        std::array<ListLevel, listLevels> levels;
        std::array<bool, listLevels> defined{};
        std::vector<std::string> approximated;
    };
    std::map<std::string, WordList> numbering;
    std::map<std::string, std::uint64_t> numberingLists; // numId -> ListDefinition id
    // Each list level's w:ind by numId then ilvl (copies kept in `levelIndentStore`).
    pugi::xml_document levelIndentStore;
    std::map<std::string, std::map<std::string, pugi::xml_node>> levelIndents;
    const auto numberingPart = relationship(parts, main, "numbering");
    if (!numberingPart.empty()) {
        if (!parts.contains(numberingPart))
            throw std::runtime_error("Missing DOCX numbering part");
        auto definitions = xml(parts.at(numberingPart));
        std::map<std::string, WordList> abstracts;
        std::map<std::string, std::map<std::string, pugi::xml_node>> abstractIndents;
        // Copies keep the numbering part's namespace declarations.
        auto indentHolder = levelIndentStore.append_child(definitions.document_element().name());
        for (auto attribute : definitions.document_element().attributes())
            if (std::string_view(attribute.name()).starts_with("xmlns"))
                indentHolder.append_attribute(attribute.name()) = attribute.value();
        auto readLevels = [](pugi::xml_node owner, WordList &list) {
            for (auto lvl : owner.children()) {
                if (!is(lvl, "lvl"))
                    continue;
                const auto at = std::atoi(attr(lvl, "ilvl").c_str());
                if (at < 0 || at >= static_cast<int>(listLevels))
                    continue;
                list.defined[at] = true;
                list.approximated.erase(
                    std::remove_if(list.approximated.begin(), list.approximated.end(),
                                   [&](const std::string &note) {
                                       return note.starts_with(std::to_string(at) + ":");
                                   }),
                    list.approximated.end());
                auto note = [&](const std::string &option) {
                    list.approximated.push_back(std::to_string(at) + ":" + option);
                };
                readListLevel(lvl, list.levels[at], note);
            }
        };
        for (auto node : definitions.document_element().children())
            if (is(node, "abstractNum")) {
                const auto id = attr(node, "abstractNumId");
                auto &list = abstracts[id];
                for (std::size_t n = 0; n < listLevels; ++n)
                    list.levels[n] = builtinListLevel(ListKind::Decimal, n);
                readLevels(node, list);
                for (auto option : node.children())
                    if (option.type() == pugi::node_element && !is(option, "lvl") &&
                        !is(option, "nsid") && !is(option, "multiLevelType") &&
                        !is(option, "tmpl") && !is(option, "name"))
                        list.approximated.push_back("-:" + local(option.name()));
                for (auto lvl : node.children())
                    if (is(lvl, "lvl"))
                        if (auto ind = child(child(lvl, "pPr"), "ind"))
                            abstractIndents[id][attr(lvl, "ilvl")] = indentHolder.append_copy(ind);
            }
        for (auto node : definitions.document_element().children())
            if (is(node, "num")) {
                const auto id = attr(node, "numId");
                const auto abstract = val(child(node, "abstractNumId"));
                auto list = abstracts[abstract];
                // Level overrides: a new start, or a whole new level.
                for (auto override : node.children()) {
                    if (!is(override, "lvlOverride"))
                        continue;
                    const auto at = std::atoi(attr(override, "ilvl").c_str());
                    if (at < 0 || at >= static_cast<int>(listLevels))
                        continue;
                    if (auto start = child(override, "startOverride"))
                        list.levels[at].start =
                            static_cast<std::uint32_t>(std::clamp(std::atoi(val(start).c_str()), 0, 32767));
                    if (auto lvl = child(override, "lvl")) {
                        pugi::xml_document holder;
                        auto wrapper = holder.append_child("w:abstractNum");
                        auto copy = wrapper.append_copy(lvl);
                        copy.attribute("w:ilvl")
                            ? copy.attribute("w:ilvl").set_value(std::to_string(at).c_str())
                            : copy.append_attribute("w:ilvl").set_value(std::to_string(at).c_str());
                        readLevels(wrapper, list);
                    }
                }
                numbering[id] = std::move(list);
                levelIndents[id] = abstractIndents[abstract];
            }
    }
    // Custom paragraph styles become Wordforge styles: each records what differs from the
    // style it is based on, so its paragraphs resolve to exactly what Word shows.
    auto styleNameTaken = [&](const std::string &candidate) {
        const auto &sheet = document.styles;
        return std::any_of(sheet.paragraphStyles.begin(), sheet.paragraphStyles.end(),
                           [&](const auto &other) { return other.name == candidate; }) ||
               std::any_of(sheet.characterStyles.begin(), sheet.characterStyles.end(),
                           [&](const auto &other) { return other.name == candidate; });
    };
    // Character styles keep only the properties their own definition sets.
    std::map<std::string, std::string> importedCharacterStyles; // DOCX id -> Wordforge id
    std::function<std::string(const std::string &, unsigned)> importCharacterStyle;
    importCharacterStyle = [&](const std::string &id, unsigned depth) -> std::string {
        if (id.empty())
            return {};
        if (auto done = importedCharacterStyles.find(id); done != importedCharacterStyles.end())
            return done->second;
        const auto found = styleNodes.find(id);
        importedCharacterStyles[id] = {}; // until defined; also ends any base cycle
        if (found == styleNodes.end() || attr(found->second, "type") != "character" || depth > 64 ||
            document.styles.paragraphStyles.size() + document.styles.characterStyles.size() >= 1024)
            return {};
        const auto node = found->second;
        NamedCharacterStyle style;
        style.basedOn = importCharacterStyle(val(child(node, "basedOn")), depth + 1);
        style.id = id;
        if (id.size() > 128 || document.styles.find(id) || document.styles.findCharacter(id) ||
            std::any_of(id.begin(), id.end(),
                        [](char ch) { return static_cast<unsigned char>(ch) < 32; }))
            style.id = uniqueStyleId(document.styles, id);
        auto name = val(child(node, "name"));
        if (name.empty() || name.size() > 200)
            name = style.id;
        style.name = name;
        for (int n = 2; styleNameTaken(style.name); ++n)
            style.name = name + " (" + std::to_string(n) + ")";
        CharacterStyle own;
        std::vector<std::string> ignored;
        runProperties(child(node, "rPr"), own, ignored);
        style.character = propertiesFor(CharacterStyle{}, own);
        if (auto baseline = readBaseline(child(node, "rPr"), ignored))
            style.character.baseline = *baseline;
        auto trial = document.styles;
        trial.characterStyles.push_back(style);
        try {
            validateStyles(trial);
        } catch (const std::exception &) {
            warn(warnings,
                 "A character style could not be kept; its formatting is applied directly.");
            return {};
        }
        document.styles = std::move(trial);
        return importedCharacterStyles[id] = style.id;
    };
    std::map<std::string, std::string> importedStyles; // DOCX id -> Wordforge id
    std::vector<std::pair<std::string, pugi::xml_node>> createdStyles;
    std::function<std::string(const std::string &)> importStyle;
    importStyle = [&](const std::string &id) -> std::string {
        if (isBuiltinStyle(id))
            return id;
        if (auto done = importedStyles.find(id); done != importedStyles.end())
            return done->second;
        const auto found = styleNodes.find(id);
        if (found == styleNodes.end() || attr(found->second, "type") != "paragraph" ||
            document.styles.paragraphStyles.size() >= 1024)
            return "Normal";
        importedStyles[id] = "Normal"; // until defined; also ends any base cycle
        const auto node = found->second;
        const auto basedOn = val(child(node, "basedOn"));
        const auto parent = basedOn.empty() ? std::string() : importStyle(basedOn);
        Paragraph format = defaultParagraph;
        auto character = defaultRun;
        std::set<std::string> seen;
        std::vector<std::string> ignored; // reported once, by the paragraphs using the style
        std::swap(ignored, warnings);
        applyStyle(id, format, character, seen);
        std::swap(ignored, warnings);
        const auto base = parent.empty() ? ResolvedStyle{} : resolveStyle(document.styles, parent);
        ParagraphStyle style;
        style.id = id;
        if (id.empty() || id.size() > 128 || std::any_of(id.begin(), id.end(), [](char ch) {
                return static_cast<unsigned char>(ch) < 32;
            }))
            style.id = uniqueStyleId(document.styles, id);
        style.basedOn = parent;
        auto name = val(child(node, "name"));
        if (name.empty() || name.size() > 200)
            name = style.id;
        auto taken = [&](const std::string &candidate) { return styleNameTaken(candidate); };
        style.name = name;
        for (int n = 2; taken(style.name); ++n)
            style.name = name + " (" + std::to_string(n) + ")";
        style.paragraph = propertiesFor(base.paragraph, format);
        readKeeps(child(node, "pPr"), style.paragraph);
        style.character = propertiesFor(base.character, character);
        if (auto baseline = readBaseline(child(node, "rPr"), ignored))
            style.character.baseline = *baseline;
        auto trial = document.styles;
        trial.paragraphStyles.push_back(style);
        try {
            validateStyles(trial);
        } catch (const std::exception &) {
            warn(warnings,
                 "A document style could not be kept; its formatting is applied directly.");
            return importedStyles[id] = parent.empty() ? std::string("Normal") : parent;
        }
        document.styles = std::move(trial);
        createdStyles.emplace_back(style.id, node);
        return importedStyles[id] = style.id;
    };
    // Word's own Normal, Title and Heading definitions replace Wordforge's, so paragraphs
    // (and their paragraph marks) keep Word's look when saved again. Normal goes first:
    // the others are defined relative to it.
    for (const auto *id : {"Normal", "Title", "Heading1", "Heading2"}) {
        const auto found = styleNodes.find(id);
        if (found == styleNodes.end() || attr(found->second, "type") != "paragraph")
            continue;
        Paragraph format = defaultParagraph;
        auto character = defaultRun;
        std::set<std::string> seen;
        std::vector<std::string> ignored; // reported once, by the paragraphs using the style
        std::swap(ignored, warnings);
        applyStyle(id, format, character, seen);
        std::swap(ignored, warnings);
        auto trial = document.styles;
        auto *style = trial.find(id);
        const auto base =
            style->basedOn.empty() ? ResolvedStyle{} : resolveStyle(trial, style->basedOn);
        style->paragraph = propertiesFor(base.paragraph, format);
        readKeeps(child(found->second, "pPr"), style->paragraph);
        style->character = propertiesFor(base.character, character);
        if (auto baseline = readBaseline(child(found->second, "rPr"), ignored))
            style->character.baseline = *baseline;
        try {
            validateStyles(trial);
            document.styles = std::move(trial);
        } catch (const std::exception &) {
            warn(warnings,
                 "A document style could not be kept; its formatting is applied directly.");
        }
    }
    // Inline and supported explicitly positioned pictures: PNG directly, other formats through
    // the converter. Sizes come from the drawing's extent and are fitted to the page later.
    std::size_t pictureBytes = 0;
    std::map<std::string, std::uint64_t> bandPictures; // by target: every section shares its logo
    auto readPicture = [&](pugi::xml_node drawing,
                           const CharacterStyle &style) -> std::optional<Run> {
        auto frame = childIn(drawing, "inline", placementNs);
        if (!frame)
            frame = childIn(drawing, "anchor", placementNs);
        std::optional<FloatingImage> placement;
        if (frame && local(frame.name()) == "anchor") {
            FloatingImage f;
            bool supported = true;
            auto offset = [&](const char *tag, const char *third, auto &origin, double &value) {
                const auto pos = childIn(frame, tag, placementNs);
                const auto relative = std::string(pos.attribute("relativeFrom").value());
                const auto node = childIn(pos, "posOffset", placementNs);
                // In headers and footers, where logos are often aligned, an alignment to the
                // page or its margins is worked out here.
                if (const auto align = std::string(childIn(pos, "align", placementNs).text().get());
                    bandSheet && !align.empty()) {
                    const bool across = tag == std::string_view("positionH");
                    const auto &sheet = *bandSheet;
                    const bool wholePage = relative == "page";
                    if (!wholePage && relative != "margin" && !(across && relative == "column")) {
                        supported = false;
                        return;
                    }
                    const auto extent = childIn(frame, "extent", placementNs);
                    const double size = extent.attribute(across ? "cx" : "cy").as_double() / 12700;
                    const double room = wholePage ? (across ? sheet.width : sheet.height)
                                                  : (across ? sheet.contentWidth() : sheet.contentHeight());
                    if (align != "left" && align != "right" && align != "center" && align != "top" &&
                        align != "bottom") {
                        supported = false;
                        return;
                    }
                    origin = static_cast<std::remove_reference_t<decltype(origin)>>(wholePage ? 0 : 1);
                    value = align == "left" || align == "top" ? 0
                            : align == "center"               ? (room - size) / 2
                                                              : room - size;
                    return;
                }
                if (!pos || !node || childIn(pos, "align", placementNs) ||
                    (relative != "page" && relative != "margin" && relative != third)) {
                    supported = false;
                    return;
                }
                origin = static_cast<std::remove_reference_t<decltype(origin)>>(
                    relative == "page" ? 0 : relative == "margin" ? 1 : 2);
                char *end = nullptr;
                const std::string text = node.text().get();
                value = std::strtod(text.c_str(), &end) / 12700;
                if (end == text.c_str() || *end || !std::isfinite(value) || std::abs(value) > 2880)
                    supported = false;
            };
            offset("positionH", "column", f.horizontal, f.x);
            offset("positionV", "paragraph", f.vertical, f.y);
            unsigned wraps = 0;
            for (auto node : frame.children()) {
                if (node.type() != pugi::node_element) continue;
                const auto name = local(node.name());
                if (name.starts_with("wrap")) {
                    ++wraps;
                    if (name == "wrapNone") f.wrap = ImageWrap::None;
                    else if (name == "wrapTopAndBottom") f.wrap = ImageWrap::TopBottom;
                    else if (name == "wrapSquare" && std::string(node.attribute("wrapText").value()) == "bothSides")
                        f.wrap = ImageWrap::Square;
                    else supported = false;
                }
            }
            if (wraps != 1) supported = false;
            auto booleanAttribute = [&](const char *key, bool fallback) {
                const auto text = std::string(frame.attribute(key).value());
                if (text.empty()) return fallback;
                if (text == "1" || text == "true" || text == "on") return true;
                if (text == "0" || text == "false" || text == "off") return false;
                supported = false;
                return fallback;
            };
            if (booleanAttribute("simplePos", false)) supported = false;
            f.behindText = booleanAttribute("behindDoc", false);
            f.allowOverlap = booleanAttribute("allowOverlap", true);
            f.layoutInCell = booleanAttribute("layoutInCell", true);
            f.locked = booleanAttribute("locked", false);
            const char *names[] = {"distT", "distB", "distL", "distR"};
            double *distances[] = {&f.distanceTop, &f.distanceBottom, &f.distanceLeft, &f.distanceRight};
            for (int i = 0; i < 4; ++i) {
                const auto text = std::string(frame.attribute(names[i]).value());
                if (text.empty()) continue;
                char *end = nullptr;
                *distances[i] = std::strtod(text.c_str(), &end) / 12700;
                if (end == text.c_str() || *end || !std::isfinite(*distances[i]) ||
                    *distances[i] < 0 || *distances[i] > 2880) supported = false;
            }
            const auto order = std::string(frame.attribute("relativeHeight").value());
            if (!order.empty()) {
                const auto result = std::from_chars(order.data(), order.data() + order.size(), f.relativeHeight);
                if (result.ec != std::errc{} || result.ptr != order.data() + order.size()) supported = false;
            }
            for (auto node : frame.children()) {
                if (node.type() != pugi::node_element) continue;
                const auto name = local(node.name());
                if (name != "simplePos" && name != "positionH" && name != "positionV" &&
                    name != "extent" && name != "effectExtent" && name != "docPr" &&
                    name != "cNvGraphicFramePr" && name != "graphic" && !name.starts_with("wrap"))
                    supported = false;
                if (name == "effectExtent")
                    for (auto a : node.attributes())
                        if (std::string_view(a.value()) != "0") supported = false;
            }
            for (auto ancestor = frame.parent(); ancestor; ancestor = ancestor.parent())
                if (is(ancestor, "tc")) {
                    supported = false;
                    break;
                }
            if (supported) placement = f;
            else opaqueWarning("Unsupported floating picture positioning or wrapping is displayed inline. The original DOCX retains the anchor.");
        }
        const auto crop = findIn(frame, "srcRect", drawingNs);
        const auto transform = findIn(frame, "xfrm", drawingNs);
        auto nonzero = [](pugi::xml_attribute attribute) {
            const std::string_view value(attribute.value());
            return attribute && value != "0" && value != "false" && value != "off";
        };
        if (std::any_of(crop.attributes_begin(), crop.attributes_end(), nonzero) ||
            nonzero(transform.attribute("rot")) || nonzero(transform.attribute("flipH")) ||
            nonzero(transform.attribute("flipV")))
            opaqueWarning("Wordforge displays pictures without their crop, rotation or reflection. The original DOCX retains these settings.");
        const auto blip = findIn(frame, "blip", drawingNs);
        const auto embed = attrIn(blip, "embed", relationshipsNs);
        if (!frame || embed.empty()) {
            opaqueWarning("A drawing that is not a picture was omitted.");
            return std::nullopt;
        }
        const auto target = relationship(parts, bandPath ? *bandPath : main, "image", embed);
        if (target.empty() || !parts.contains(target)) {
            warn(warnings, "A picture whose data is missing was omitted.");
            return std::nullopt;
        }
        std::string png = parts.at(target);
        if (png.compare(0, 8, std::string("\x89PNG\r\n\x1a\n", 8)) != 0) {
            std::optional<std::string> converted;
            if (convertPicture)
                converted = convertPicture(png);
            if (!converted) {
                opaqueWarning("A picture in an unsupported format was omitted.");
                return std::nullopt;
            }
            png = std::move(*converted);
        }
        if (png.size() < 24) {
            opaqueWarning("An unreadable picture was omitted.");
            return std::nullopt;
        }
        auto dimension = [&](std::size_t offset) {
            std::uint32_t value = 0;
            for (std::size_t index = offset; index < offset + 4; ++index)
                value = (value << 8) | static_cast<unsigned char>(png[index]);
            return value;
        };
        auto resource = std::make_shared<ImageResource>(
            ImageResource{dimension(16), dimension(20), std::move(png)});
        try {
            validateImageResource(*resource);
        } catch (const std::exception &) {
            warn(warnings, "A picture larger than the preview limits was omitted.");
            return std::nullopt;
        }
        const auto shared = bandPath ? bandPictures.find(target) : bandPictures.end();
        if (shared != bandPictures.end())
            pictureBytes -= resource->png.size(); // counted already
        if (resource->png.size() > 64 * 1024 * 1024 - pictureBytes) {
            warn(warnings, "Pictures beyond the 64 MiB document limit were omitted.");
            return std::nullopt;
        }
        pictureBytes += resource->png.size();
        const auto extent = childIn(frame, "extent", placementNs);
        double width = extent.attribute("cx").as_double() / 12700,
               height = extent.attribute("cy").as_double() / 12700;
        if (!(width >= 1 && height >= 1 && std::isfinite(width) && std::isfinite(height))) {
            width = resource->pixelWidth * 0.75;
            height = resource->pixelHeight * 0.75;
        }
        const auto scale = std::min({1.0, 2880 / width, 2880 / height});
        const auto properties = childIn(frame, "docPr", placementNs);
        std::string description = properties.attribute("descr").value();
        if (description.empty())
            description = properties.attribute("name").value();
        if (description.size() > 4096)
            description.resize(4096);
        for (auto &ch : description)
            if (static_cast<unsigned char>(ch) < 32)
                ch = ' ';
        const auto id = shared != bandPictures.end() ? shared->second : document.allocateId();
        if (shared == bandPictures.end())
            document.images[id] = std::move(resource);
        if (bandPath)
            bandPictures.emplace(target, id);
        return Run::fromImage(
            {id, std::max(1.0, width * scale), std::max(1.0, height * scale), description, placement}, style);
    };
    // A page break that ended a paragraph starts the next body paragraph on a new page.
    bool pendingBreak = false;
    // A section's size, margins and columns; other section settings are reported.
    auto readGeometry = [&](pugi::xml_node section, PageStyle &page) {
        if (auto size = child(section, "pgSz")) {
            page.width = twips(attr(size, "w")) / 20;
            page.height = twips(attr(size, "h")) / 20;
        }
        if (auto margin = child(section, "pgMar")) {
            // A negative top or bottom margin means "don't move for the header": the
            // distance is the same.
            page.marginTop = std::abs(twips(attr(margin, "top")) / 20);
            page.marginBottom = std::abs(twips(attr(margin, "bottom")) / 20);
            page.fixedTop = twips(attr(margin, "top")) < 0;
            page.fixedBottom = twips(attr(margin, "bottom")) < 0;
            page.marginLeft = twips(attr(margin, "left")) / 20;
            page.marginRight = twips(attr(margin, "right")) / 20;
            for (const auto &[name, distance] : {std::pair{"header", &page.headerDistance},
                                                 std::pair{"footer", &page.footerDistance}})
                if (!attr(margin, name).empty())
                    *distance = std::clamp(twips(attr(margin, name)) / 20, 0.0, 1584.0);
        }
        page.firstPageNumber.reset();
        page.pageNumberFormat = NumberFormat::Decimal;
        if (auto numbers = child(section, "pgNumType")) {
            const auto start = attr(numbers, "start"), format = attr(numbers, "fmt");
            if (!start.empty())
                page.firstPageNumber =
                    static_cast<std::uint32_t>(std::clamp(std::atoi(start.c_str()), 0, 1000000));
            static const std::map<std::string, NumberFormat> formats{
                {"decimal", NumberFormat::Decimal}, {"lowerLetter", NumberFormat::LowerLetter},
                {"upperLetter", NumberFormat::UpperLetter}, {"lowerRoman", NumberFormat::LowerRoman},
                {"upperRoman", NumberFormat::UpperRoman}};
            if (const auto known = formats.find(format); known != formats.end())
                page.pageNumberFormat = known->second;
            else if (!format.empty())
                warn(warnings, "Some page number formats are shown as plain numbers.");
            if (!attr(numbers, "chapStyle").empty())
                warn(warnings, "Chapter numbers in page numbers are not shown.");
        }
        page.columns = 1;
        page.columnGap = 36;
        if (auto columns = child(section, "cols")) {
            const auto number = std::atoi(attr(columns, "num").c_str());
            if (number > 1)
                page.columns = static_cast<std::size_t>(std::min(number, 6));
            if (!attr(columns, "space").empty())
                page.columnGap = std::clamp(twips(attr(columns, "space")) / 20, 0.0, 144.0);
            if (number > 6 || attr(columns, "equalWidth") == "0" || attr(columns, "sep") == "1" ||
                attr(columns, "sep") == "true")
                warn(warnings, "Unequal columns and column lines are shown as equal columns.");
        }
        for (auto propertyNode : section.children())
            if (propertyNode.type() == pugi::node_element && !is(propertyNode, "pgSz") &&
                !is(propertyNode, "pgMar") && !is(propertyNode, "headerReference") &&
                !is(propertyNode, "footerReference") && !is(propertyNode, "titlePg") &&
                !is(propertyNode, "cols") && !is(propertyNode, "type") &&
                !is(propertyNode, "pgNumType") &&
                // A document grid without a type (Word's default) changes nothing.
                !(is(propertyNode, "docGrid") &&
                  (attr(propertyNode, "type").empty() || attr(propertyNode, "type") == "default")))
                warn(warnings, "Section features are not preserved: " + local(propertyNode.name()));
        const auto type = val(child(section, "type"));
        if (type == "evenPage" || type == "oddPage" || type == "nextColumn")
            warn(warnings, "Even-page, odd-page and next-column section starts begin a new page.");
        try {
            validatePage(page);
        } catch (const std::exception &) {
            warn(warnings, "A section's page settings are invalid; the document's are used.");
            page = document.page;
        }
    };
    // Each section break's paragraph, and how each section starts (w:type), in order.
    std::vector<std::size_t> breakParagraphs;
    std::vector<std::string> sectionStarts;
    std::vector<pugi::xml_node> sectionNodes; // each section's w:sectPr, the last one's included
    // The table style parts that apply to the cell being read (wholeTable first, then
    // banding, columns, rows and corners), each holding pPr/rPr/tcPr.
    std::vector<pugi::xml_node> cellStyle;
    std::function<void(pugi::xml_node, const std::optional<TableCell> &)> readParagraph =
        [&](pugi::xml_node node, const std::optional<TableCell> &cell) {
        Paragraph paragraph = defaultParagraph;
        paragraph.id = document.allocateId();
        paragraph.runs.clear();
        auto base = defaultRun;
        auto properties = child(node, "pPr");
        const auto markProperties = child(properties, "rPr");
        if (child(markProperties, "ins") || child(markProperties, "del") ||
            child(markProperties, "moveFrom") || child(markProperties, "moveTo"))
            opaqueWarning("Paragraph-mark revisions are retained in the original DOCX.");
        // The format w:pPr gives a paragraph, and in `base` its text's.
        const auto readFormat = [&](pugi::xml_node properties, Paragraph &paragraph,
                                    CharacterStyle &base) {
            auto styleId = val(child(properties, "pStyle"));
            if (styleId.empty())
                styleId = defaultStyle;
            std::set<std::string> seen;
            // A table style's paragraph and text formatting for this cell: Word lets it override
            // the default paragraph style, while other paragraph styles override it.
            auto applyTableStyle = [&] {
                if (cell)
                    for (auto node : cellStyle) {
                        paragraphProperties(child(node, "pPr"), paragraph, warnings);
                        runProperties(child(node, "rPr"), base, warnings, true);
                    }
            };
            const bool tableStyleFirst = styleId != defaultStyle;
            if (tableStyleFirst)
                applyTableStyle();
            applyStyle(styleId, paragraph, base, seen);
            if (!tableStyleFirst)
                applyTableStyle();
            paragraph.style = styleId.empty() ? std::string("Normal") : importStyle(styleId);
            paragraphProperties(properties, paragraph, warnings);
            if (child(properties, "keepNext"))
                paragraph.direct |= KeepWithNextField;
            if (child(properties, "keepLines"))
                paragraph.direct |= KeepLinesField;
            if (child(properties, "widowControl"))
                paragraph.direct |= WidowControlField;
            if (child(properties, "contextualSpacing"))
                paragraph.direct |= ContextualSpacingField;
            if (cell) {
                paragraph.cell = cell;
                paragraph.pageBreakBefore = false; // not allowed inside a table
            }
            // Resolve numbering through the same base -> derived -> direct cascade as styles.
            std::vector<pugi::xml_node> propertyChain{properties};
            auto numberingStyle = styleId;
            std::set<std::string> numberingSeen;
            while (!numberingStyle.empty()) {
                if (numberingSeen.size() >= 64 || !numberingSeen.insert(numberingStyle).second)
                    throw std::runtime_error("Cyclic DOCX numbering style inheritance");
                auto found = styleNodes.find(numberingStyle);
                if (found == styleNodes.end())
                    break;
                propertyChain.push_back(child(found->second, "pPr"));
                numberingStyle = val(child(found->second, "basedOn"));
            }
            std::string numberId, numberLevel;
            bool hasNumbering = false;
            for (auto item = propertyChain.rbegin(); item != propertyChain.rend(); ++item)
                if (auto num = child(*item, "numPr")) {
                    hasNumbering = true;
                    if (child(num, "numId"))
                        numberId = val(child(num, "numId"));
                    if (child(num, "ilvl"))
                        numberLevel = val(child(num, "ilvl"));
                }
            if (hasNumbering) {
                const auto &id = numberId;
                const auto &level = numberLevel;
                const auto at = static_cast<std::size_t>(
                    std::clamp(level.empty() ? 0 : std::atoi(level.c_str()), 0,
                               static_cast<int>(listLevels) - 1));
                paragraph.list = ListKind::None;
                paragraph.listId = 0;
                paragraph.listLevel = 0;
                if (id != "0") {
                    const auto found = numbering.find(id);
                    if (found == numbering.end() || !found->second.defined[at])
                        warn(warnings, "An unsupported list format was omitted.");
                    else {
                        const auto &list = found->second;
                        auto &listId = numberingLists[id];
                        if (!listId) {
                            if (document.lists.size() >= 10000)
                                throw std::runtime_error("Too many DOCX lists");
                            listId = document.allocateId();
                            document.lists.push_back({listId, list.levels});
                        }
                        paragraph.listId = listId;
                        paragraph.listLevel = static_cast<std::uint8_t>(at);
                        paragraph.list = list.levels[at].format == NumberFormat::Bullet
                                             ? ListKind::Bullet
                                             : ListKind::Decimal;
                        for (const auto &note : list.approximated)
                            if (note.starts_with("-:") || note.starts_with(std::to_string(at) + ":"))
                                warn(warnings, "Some list options are approximated: " +
                                                   note.substr(note.find(':') + 1));
                    }
                }
                // Word: the paragraph's own indent, else its list level's, else its style's.
                if (paragraph.list != ListKind::None && !child(properties, "ind")) {
                    const auto &levels = levelIndents[id];
                        if (auto found = levels.find(level.empty() ? "0" : level);
                            found != levels.end())
                        readIndent(found->second, paragraph, warnings);
                }
            }
            if (paragraph.list != ListKind::None) {
                // Word puts the number at left + firstLine and the text at left; Wordforge puts
                // the number at indentLeft + indentFirstLine and the text 18 pt after indentLeft.
                const double numberAt = paragraph.indentLeft + paragraph.indentFirstLine;
                paragraph.indentLeft = std::max(0.0, paragraph.indentLeft - 18);
                paragraph.indentFirstLine = numberAt - paragraph.indentLeft;
            }
            if (paragraph.indentLeft < 0 || paragraph.indentRight < 0) {
                warn(warnings, "Indents into the page margin are shown at the margin.");
                paragraph.indentLeft = std::max(0.0, paragraph.indentLeft);
                paragraph.indentRight = std::max(0.0, paragraph.indentRight);
            }
            if (paragraph.indentFirstLine < -paragraph.indentLeft) {
                warn(warnings, "Hanging indents into the page margin are shown at the margin.");
                paragraph.indentFirstLine = -paragraph.indentLeft;
            }
            paragraph.indentLeft = std::min(paragraph.indentLeft, 360.0);
            paragraph.indentRight = std::min(paragraph.indentRight, 360.0);
                paragraph.indentFirstLine =
                    std::clamp(paragraph.indentFirstLine, -paragraph.indentLeft, 360.0);
        };
        readFormat(properties, paragraph, base);
        if (!cell && pendingBreak) {
            paragraph.pageBreakBefore = true;
            pendingBreak = false;
        }
        if (const auto change = child(properties, "pPrChange")) {
            auto was = defaultParagraph;
            auto wasBase = defaultRun;
            readFormat(child(change, "pPr"), was, wasBase);
            paragraph.formatChange = ParagraphChange{
                revisionFor(change), static_cast<const ParagraphFormat &>(was), was.style, was.direct};
        }
        // The text formatting before a tracked change of it (w:rPrChange).
        const auto readCharacterChange =
            [&](pugi::xml_node properties) -> std::optional<CharacterChange> {
            const auto change = child(properties, "rPrChange");
            if (!change)
                return {};
            const auto before = child(change, "rPr");
            const auto name = val(child(before, "rStyle"));
            CharacterChange was{revisionFor(change), base, 0, importCharacterStyle(name, 0)};
            auto ignored = paragraph; // a character style has no paragraph formatting
            std::set<std::string> known;
            applyStyle(name, ignored, was.style, known);
            runProperties(before, was.style, warnings);
            if (readBaseline(before, warnings))
                was.direct |= BaselineField;
            return was;
        };
        std::vector<CommentMark> marks; // offsets in this paragraph before line-break splits
        for (auto &key : pendingBookmarks)
            marks.push_back({std::move(key), true, 0, 0});
        pendingBookmarks.clear();
        std::function<void(pugi::xml_node, unsigned)> readRuns = [&](pugi::xml_node parent,
                                                                     unsigned depth) {
            if (depth > 64)
                throw std::runtime_error("Excessively nested DOCX inline content");
            for (auto run : parent.children()) {
                if (run.type() != pugi::node_element || is(run, "pPr"))
                    continue;
                if (is(run, "bookmarkStart") || is(run, "bookmarkEnd")) {
                    std::size_t offset = 0;
                    for (const auto &existing : paragraph.runs)
                        offset += existing.text().size();
                    if (is(run, "bookmarkStart"))
                        bookmarkNames.emplace_back(bookmarkKey(run), attr(run, "name"));
                    marks.push_back({bookmarkKey(run), is(run, "bookmarkStart"), 0, offset});
                    continue;
                }
                if (is(run, "permStart") || is(run, "permEnd")) {
                    std::size_t offset = 0;
                    for (const auto &existing : paragraph.runs)
                        offset += existing.text().size();
                    const auto key = "p" + attr(run, "id");
                    if (is(run, "permStart"))
                        regionInfo[key] = regionFrom(run);
                    marks.push_back({key, is(run, "permStart"), 0, offset});
                    continue;
                }
                if (is(run, "sdt")) {
                    auto here = [&] {
                        std::size_t offset = 0;
                        for (const auto &existing : paragraph.runs)
                            offset += existing.text().size();
                        return offset;
                    };
                    const auto key = "c" + std::to_string(++controlCount);
                    auto control = readContentControl(child(run, "sdtPr"));
                    control.block = false;
                    controlInfo[key] = std::move(control);
                    marks.push_back({key, true, 0, here()});
                    if (const auto content = child(run, "sdtContent"))
                        readRuns(content, depth + 1);
                    marks.push_back({key, false, 0, here()});
                    continue;
                }
                if (is(run, "commentRangeStart") || is(run, "commentRangeEnd")) {
                    std::size_t offset = 0;
                    for (const auto &existing : paragraph.runs)
                        offset += existing.text().size();
                    marks.push_back({attr(run, "id"), is(run, "commentRangeStart"), 0, offset});
                    continue;
                }
                if (is(run, "ins") || is(run, "del") || is(run, "moveTo") ||
                    is(run, "moveFrom")) {
                    const bool insertion = is(run, "ins") || is(run, "moveTo");
                    auto &mark = insertion ? insertedMark : deletedMark;
                    const auto saved = mark;
                    mark = revisionFor(run);
                    readRuns(run, depth + 1);
                    mark = saved;
                    continue;
                }
                if (is(run, "moveFromRangeStart") || is(run, "moveFromRangeEnd") ||
                    is(run, "moveToRangeStart") || is(run, "moveToRangeEnd"))
                    continue;
                if (is(run, "fldSimple")) {
                    const auto key = "\1f" + std::to_string(++fieldCount);
                    auto here = [&] {
                        std::size_t offset = 0;
                        for (const auto &existing : paragraph.runs)
                            offset += existing.text().size();
                        return offset;
                    };
                    marks.push_back({key, true, 0, here()});
                    readRuns(run, depth + 1);
                    marks.push_back({key, false, 0, here()});
                    fieldInstructions[key] = attr(run, "instr");
                    continue;
                }
                if (is(run, "hyperlink")) {
                    std::string target;
                    if (const auto anchor = attr(run, "anchor"); !anchor.empty())
                        target = "#" + anchor;
                        else if (const auto found =
                                     linkTargets.find(attrIn(run, "id", relationshipsNs));
                             found != linkTargets.end())
                        target = found->second;
                    try {
                        validateLink(target);
                    } catch (const std::exception &) {
                        target.clear();
                        sourceSafeToExport = false;
                        warn(warnings, "Some link targets could not be kept; their text is.");
                    }
                    const auto first = paragraph.runs.size();
                    readRuns(run, depth + 1);
                    for (auto i = first; i < paragraph.runs.size(); ++i)
                        if (!paragraph.runs[i].note())
                            paragraph.runs[i].link = target;
                } else if (is(run, "r")) {
                    const auto firstRun = paragraph.runs.size();
                    auto style = base;
                    std::set<std::string> runSeen;
                        applyStyle(val(child(child(run, "rPr"), "rStyle")), paragraph, style,
                                   runSeen);
                    // A footnote reference's own formatting (superscript, its character
                    // style) is Wordforge's to draw, so it is not reported or imported.
                    const bool noteRun =
                        child(run, "footnoteReference") || child(run, "endnoteReference");
                    const auto properties = child(run, "rPr");
                    const auto change =
                        noteRun ? std::nullopt : readCharacterChange(properties);
                    std::vector<std::string> ignored;
                    runProperties(properties, style, noteRun ? ignored : warnings);
                    std::u16string text;
                    const auto characterStyle =
                            noteRun
                                ? std::string()
                                : importCharacterStyle(val(child(child(run, "rPr"), "rStyle")), 0);
                    bool pictures = false;
                    for (auto item : run.children()) {
                        if (is(item, "commentReference") || is(item, "annotationRef")) {
                            // The comment mark; its range markers carry the position.
                            } else if (is(item, "footnoteReference") ||
                                       is(item, "endnoteReference")) {
                            pictures = true;
                            const bool endnote = is(item, "endnoteReference");
                            const auto &texts = endnote ? endnoteTexts : footnoteTexts;
                            const auto found = texts.find(attr(item, "id"));
                            if (found == texts.end()) {
                                warn(warnings, "A footnote whose text is missing was omitted.");
                                continue;
                            }
                            if (!text.empty()) {
                                paragraph.runs.push_back({std::move(text), style});
                                paragraph.runs.back().characterStyle = characterStyle;
                                text.clear();
                            }
                            const auto id = document.allocateId();
                            document.footnotes.push_back({id, found->second});
                            auto noteStyle = style;
                            // Automatic reference positioning belongs to shaping, not subsequent typing.
                            noteStyle.baseline = base.baseline;
                            paragraph.runs.push_back(Run::fromNote({id, endnote}, noteStyle));
                        } else if (is(item, "drawing")) {
                            pictures = true; // even when omitted: no empty run is left behind
                            if (auto picture = readPicture(item, style)) {
                                if (!text.empty()) {
                                    paragraph.runs.push_back({std::move(text), style});
                                    paragraph.runs.back().characterStyle = characterStyle;
                                    text.clear();
                                }
                                picture->characterStyle = characterStyle;
                                paragraph.runs.push_back(std::move(*picture));
                            }
                        } else if (is(item, "t") || is(item, "delText")) {
                            for (auto chunk : item.children())
                                if (chunk.type() == pugi::node_pcdata ||
                                    chunk.type() == pugi::node_cdata)
                                    text += utf16(chunk.value());
                        } else if (is(item, "tab"))
                            text += u'\t';
                        else if (is(item, "br") && attr(item, "type") == "page")
                            text += u'\f'; // a page break: the rest starts a new page
                        else if (is(item, "br") || is(item, "cr")) {
                            text += u'\n';
                            warn(warnings, "Inline breaks are converted to paragraph breaks; "
                                           "page/column break types are not preserved.");
                        } else if (is(item, "fldChar")) {
                            // begin, instruction text, separate, result, end; fields nest.
                            std::size_t here = text.size();
                            for (const auto &existing : paragraph.runs)
                                here += existing.text().size();
                            const auto type = attr(item, "fldCharType");
                            if (type == "begin")
                                    openFields.push_back(
                                        {"\1f" + std::to_string(++fieldCount), {}});
                            else if (type == "separate" && !openFields.empty() &&
                                     !openFields.back().separated) {
                                openFields.back().separated = true;
                                marks.push_back({openFields.back().key, true, 0, here});
                            } else if (type == "end" && !openFields.empty()) {
                                const auto field = openFields.back();
                                openFields.pop_back();
                                if (!field.separated)
                                    marks.push_back({field.key, true, 0, here});
                                marks.push_back({field.key, false, 0, here});
                                fieldInstructions[field.key] = field.instruction;
                            }
                        } else if (is(item, "instrText")) {
                            if (!openFields.empty() && !openFields.back().separated)
                                openFields.back().instruction += item.text().get();
                        } else if (item.type() == pugi::node_element &&
                                   !is(item, "rPr") && !is(item, "lastRenderedPageBreak")) {
                            opaqueWarning("Unsupported inline content was omitted: " + local(item.name()));
                        }
                    }
                    if (!text.empty() || !pictures) {
                        paragraph.runs.push_back({std::move(text), std::move(style)});
                        paragraph.runs.back().characterStyle = characterStyle;
                    }
                    for (auto i = firstRun; i < paragraph.runs.size(); ++i)
                        if (!paragraph.runs[i].text().empty()) {
                            if (!noteRun && readBaseline(child(run, "rPr"), warnings))
                                paragraph.runs[i].direct |= BaselineField;
                            paragraph.runs[i].inserted = insertedMark;
                            paragraph.runs[i].deleted = deletedMark;
                            paragraph.runs[i].formatChange = change;
                        }
                } else if (isOmml(run, "oMath") || isOmml(run, "oMathPara")) {
                    // Equations: a display equation (m:oMathPara) holds one or more m:oMath.
                    const bool display = isOmml(run, "oMathPara");
                    std::vector<pugi::xml_node> equations;
                    if (display) {
                        for (auto item : run.children())
                            if (isOmml(item, "oMath"))
                                equations.push_back(item);
                    } else {
                        equations.push_back(run);
                    }
                    for (auto item : equations) {
                        const auto linear = linearMath(readOmml(item, warnings));
                        if (linear.empty())
                            continue;
                        try {
                            auto equation = Run::fromEquation({linear, display}, base);
                            equation.inserted = insertedMark;
                            equation.deleted = deletedMark;
                            paragraph.runs.push_back(std::move(equation));
                        } catch (const std::invalid_argument &) {
                            warn(warnings, "An equation too long or too deeply nested for Wordforge was omitted.");
                        }
                    }
                } else
                    opaqueWarning(
                         "Unsupported paragraph content was omitted: " + local(run.name()));
            }
        };
        readRuns(node, 0);
        Paragraph split = paragraph;
        split.runs.clear();
        // Where each paragraph made from this one starts in its text, for comment marks.
        std::vector<std::pair<std::uint64_t, std::size_t>> segments{{split.id, 0}};
        std::size_t absolute = 0;
        for (const auto &run : paragraph.runs) {
            if (run.atom()) {
                split.runs.push_back(run);
                absolute += 1;
                continue;
            }
            std::size_t start = 0;
            for (;;) {
                const auto end = run.text().find_first_of(u"\n\f", start);
                split.runs.push_back(run.slice(start, end == std::u16string::npos ? run.text().size() : end));
                if (split.runs.back().text().empty()) {
                    split.runs.back().inserted = split.runs.back().deleted = 0;
                    split.runs.back().formatChange.reset();
                }
                if (end == std::u16string::npos)
                    break;
                const bool pageBreak = !cell && run.text()[end] == u'\f';
                start = end + 1;
                // A page break before any content: this paragraph itself starts the page.
                if (pageBreak && segments.size() == 1 &&
                    std::all_of(split.runs.begin(), split.runs.end(),
                                [](const Run &piece) { return piece.text().empty(); })) {
                    split.pageBreakBefore = true;
                    split.runs.clear();
                    segments.back().second = absolute + start;
                    continue;
                }
                document.paragraphs.push_back(split);
                split.id = document.allocateId();
                split.pageBreakBefore = pageBreak;
                split.runs.clear();
                segments.emplace_back(split.id, absolute + start);
            }
            absolute += run.text().size();
        }
        // A paragraph without text is as tall as its mark's font.
        if (markProperties && std::all_of(split.runs.begin(), split.runs.end(), [](const Run &run) {
                return !run.atom() && run.text().empty();
            }))
            try {
                auto mark = base;
                std::vector<std::string> ignored;
                runProperties(markProperties, mark, ignored);
                split.runs = {{u"", mark}};
                split.runs[0].formatChange = readCharacterChange(markProperties);
            } catch (const std::runtime_error &) { // unreadable: as if it had none
            }
        if (split.runs.empty())
            split.runs.push_back({u"", base});
        document.paragraphs.push_back(std::move(split));
        // A section ends with this paragraph: its own size, margins and columns.
        if (const auto section = child(properties, "sectPr"); section && !cell) {
            SectionBreak end;
            end.page = document.page;
            end.page.setBands({});
            readGeometry(section, end.page);
            end.page.setBands({});
            document.paragraphs.edit(document.paragraphs.size() - 1).sectionBreak = end;
            breakParagraphs.push_back(document.paragraphs.size() - 1);
            sectionStarts.push_back(val(child(section, "type")));
            sectionNodes.push_back(section);
        }
        for (auto &mark : marks) {
            auto segment = segments.begin();
            for (auto it = segments.begin(); it != segments.end(); ++it)
                if (it->second <= mark.offset)
                    segment = it;
            mark.paragraph = segment->first;
            // A mark before a leading page break lands at the paragraph's start.
            mark.offset = mark.offset > segment->second ? mark.offset - segment->second : 0;
            commentMarks.push_back(std::move(mark));
        }
        };
    auto emptyParagraph = [&](const std::optional<TableCell> &cell) {
        Paragraph paragraph = defaultParagraph;
        paragraph.id = document.allocateId();
        paragraph.style = defaultStyle.empty() ? std::string("Normal") : importStyle(defaultStyle);
        paragraph.cell = cell;
        paragraph.pageBreakBefore = false;
        paragraph.runs = {{u"", defaultRun}};
        return paragraph;
    };
    // Tables: Wordforge tables are a complete grid of 1-1000 rows and 1-10 columns whose
    // cells hold paragraphs and other tables. Larger tables become plain paragraphs.
    bool nestedWarned = false;
    // Block content controls: their paragraphs (and tables, outside cells) are read in place.
    std::function<void(pugi::xml_node, const std::optional<TableCell> &, unsigned)> readBlockSdt;
    // Rows and cells inside content controls: the controls are removed, their rows and cells kept.
    bool unwrappedWarned = false;
    std::function<void(pugi::xml_node, std::vector<pugi::xml_node> &, unsigned)> unwrapControls =
        [&](pugi::xml_node parent, std::vector<pugi::xml_node> &out, unsigned depth) {
            if (depth > 32)
                throw std::runtime_error("Excessively nested DOCX content controls");
            for (auto item : parent.children()) {
                if (is(item, "sdt")) {
                    if (!unwrappedWarned)
                        warn(warnings, "Content controls around table rows or cells are removed; "
                                       "their rows and cells are kept.");
                    unwrappedWarned = true;
                    unwrapControls(child(item, "sdtContent"), out, depth + 1);
                } else
                    out.push_back(item);
            }
        };
    auto unwrapped = [&](pugi::xml_node parent) {
        std::vector<pugi::xml_node> out;
        unwrapControls(parent, out, 0);
        return out;
    };
    // Reads a table, inside a cell of another one or in the body.
    std::function<void(pugi::xml_node, const std::optional<TableCell> &)> readTable;
    std::size_t tableDepth = 0;
    // Whether a paragraph has to be added between the last table and what comes after it in
    // `cell` (or the body).
    auto afterTable = [&](const std::optional<TableCell> &cell) {
        if (document.paragraphs.empty())
            return false;
        const auto &last = document.paragraphs.back();
        return last.cell && last.cell != cell &&
               (!cell || cellWithin(document, last, cell->tableId) == cell);
    };
    // A paragraph of a header or footer (see readBandContent).
    std::function<void(pugi::xml_node, const std::optional<TableCell> &)> readBandParagraph;
    std::function<void(pugi::xml_node, const std::optional<TableCell> &, unsigned)> readCell =
        [&](pugi::xml_node cellNode, const std::optional<TableCell> &cell, unsigned depth) {
            if (depth > 16)
                throw std::runtime_error("Excessively nested DOCX tables");
            for (auto item : cellNode.children()) {
                if (item.type() != pugi::node_element || is(item, "tcPr"))
                    continue;
                if (is(item, "p"))
                    (bandPath ? readBandParagraph : readParagraph)(item, cell);
                else if (is(item, "sdt") && bandPath)
                    readCell(child(item, "sdtContent"), cell, depth + 1);
                else if (is(item, "sdt"))
                    readBlockSdt(item, cell, 0);
                else if (is(item, "tbl") && (!cell || tableDepth < maximumTableDepth))
                    readTable(item, cell);
                else if (is(item, "tbl")) {
                    if (!nestedWarned)
                        warn(warnings, "Tables more than 8 deep are flattened into the cell that "
                                       "holds them.");
                    nestedWarned = true;
                    for (auto row : item.children())
                        if (is(row, "tr"))
                            for (auto inner : row.children())
                                if (is(inner, "tc"))
                                    readCell(inner, cell, depth + 1);
                } else if (!blockBookmark(item))
                    opaqueWarning("Unsupported table content was omitted: " + local(item.name()));
            }
        };
    // Whether tracked changes touched the table itself: its properties, rows or cells.
    const auto tableRevised = [](pugi::xml_node table) {
        const auto revised = [](pugi::xml_node properties) {
            for (auto node : properties.children())
                if (is(node, "tblPrChange") || is(node, "tblGridChange") || is(node, "ins") ||
                    is(node, "del") || is(node, "trPrChange") || is(node, "tcPrChange") ||
                    is(node, "cellIns") || is(node, "cellDel") || is(node, "cellMerge"))
                    return true;
            return false;
        };
        if (revised(child(table, "tblPr")) || revised(child(table, "tblGrid")))
            return true;
        for (auto row : table.children()) {
            if (!is(row, "tr"))
                continue;
            if (revised(child(row, "trPr")))
                return true;
            for (auto cell : row.children())
                if (is(cell, "tc") && revised(child(cell, "tcPr")))
                    return true;
        }
        return false;
    };
    readTable = [&](pugi::xml_node table, const std::optional<TableCell> &parent) {
        if (tableRevised(table))
            opaqueWarning("Tracked changes to tables are retained in the original DOCX; the "
                          "table is shown with them accepted.");
        std::vector<std::vector<pugi::xml_node>> rows; // null nodes are cells covered by a span
        std::size_t columns = 0;
        struct Fill {
            std::size_t row, column;
            std::uint32_t color;
        };
        std::vector<Fill> fills;
        // Spans: (row, column, columns, vMerge state: 0 none, 1 restart, 2 continue).
        struct Span {
            std::size_t row, column, columns;
            int vertical;
        };
        std::vector<Span> spans;
        for (auto row : unwrapped(table)) {
            if (row.type() != pugi::node_element || is(row, "tblPr") || is(row, "tblGrid"))
                continue;
            if (!is(row, "tr")) {
                if (!blockBookmark(row))
                    opaqueWarning("Unsupported table content was omitted: " + local(row.name()));
                continue;
            }
            std::vector<pugi::xml_node> cells;
            for (auto cell : unwrapped(row)) {
                if (!is(cell, "tc")) {
                    if (cell.type() == pugi::node_element && !is(cell, "trPr") &&
                        !is(cell, "tblPrEx") && !blockBookmark(cell))
                        opaqueWarning(
                             "Unsupported table content was omitted: " + local(cell.name()));
                    continue;
                }
                const auto properties = child(cell, "tcPr");
                if (const auto shading = child(properties, "shd")) {
                    const auto fill = attr(shading, "fill");
                    if (!fill.empty() && fill != "auto") {
                        try {
                            fills.push_back({rows.size(), cells.size(), color(fill)});
                        } catch (const std::runtime_error &) {
                            warn(warnings, "An unreadable cell shading colour was omitted.");
                        }
                    }
                }
                const auto span = val(child(properties, "gridSpan"));
                const auto count = span.empty() ? 1.0 : std::clamp(number(span), 1.0, 64.0);
                const auto vMerge = child(properties, "vMerge");
                const auto vMergeValue = attr(vMerge, "val");
                spans.push_back({rows.size(), cells.size(), static_cast<std::size_t>(count),
                                 !vMerge                    ? 0
                                 : vMergeValue == "restart" ? 1
                                                            : 2});
                cells.push_back(cell);
                for (int extra = 1; extra < static_cast<int>(count); ++extra)
                    cells.emplace_back();
            }
            columns = std::max(columns, cells.size());
            rows.push_back(std::move(cells));
        }
        if (rows.empty() || !columns)
            return;
        const bool narrow = bandSheet && !parent && // no room for its columns
                            static_cast<double>(columns) * minimumColumnWidth > bandSheet->contentWidth();
        if (columns > 10 || rows.size() > 1000 || narrow) {
            warn(warnings,
                 narrow ? "A table too wide for its header or footer was imported as paragraphs."
                        : "A table with more than 10 columns or 1000 rows was imported as paragraphs.");
            for (const auto &row : rows)
                for (auto cell : row)
                    if (cell)
                        readCell(cell, parent, 0);
            return;
        }
        // Two tables in a row need a body paragraph between them.
        if (afterTable(parent))
            document.paragraphs.push_back(emptyParagraph(parent));
        Table created{document.allocateId(), rows.size(), columns};
        created.parent = parent;
        // Merges: gridSpan across, vMerge continuing the cell of the same columns above.
        std::map<std::size_t, std::size_t> open; // first column -> index in merges
        std::vector<CellMerge> merges;
        for (const auto &span : spans) {
            if (span.column >= columns)
                continue;
            const auto width = std::min(span.columns, columns - span.column);
            if (span.vertical == 2) {
                const auto found = open.find(span.column);
                if (found != open.end() && merges[found->second].columns == width &&
                    merges[found->second].row + merges[found->second].rows == span.row) {
                    ++merges[found->second].rows;
                    continue;
                }
            }
            for (auto it = open.begin(); it != open.end();)
                it = it->first >= span.column && it->first < span.column + width ? open.erase(it)
                                                                                  : std::next(it);
            merges.push_back({span.row, span.column, 1, width});
            if (span.vertical)
                open[span.column] = merges.size() - 1;
        }
        std::vector<bool> covered(rows.size() * columns, false);
        bool overlapping = false;
        for (const auto &merge : merges) {
            if (merge.rows * merge.columns < 2)
                continue;
            bool free = true;
            for (auto r = merge.row; r < merge.row + merge.rows; ++r)
                for (auto c = merge.column; c < merge.column + merge.columns; ++c)
                    free = free && !covered[r * columns + c];
            if (!free) {
                overlapping = true;
                continue;
            }
            for (auto r = merge.row; r < merge.row + merge.rows; ++r)
                for (auto c = merge.column; c < merge.column + merge.columns; ++c)
                    covered[r * columns + c] = true;
            created.merges.push_back(merge);
        }
        if (overlapping)
            warn(warnings, "Overlapping merged table cells are split into separate cells.");
        // Cell fills: a merged cell takes its top-left cell's (Word repeats it below).
        for (const auto &fill : fills) {
            if (fill.row >= created.rows || fill.column >= created.columns)
                continue;
            if (const auto *merge = created.mergeAt(fill.row, fill.column);
                merge && (merge->row != fill.row || merge->column != fill.column))
                continue;
            if (!created.fillAt(fill.row, fill.column))
                created.shading.push_back({fill.row, fill.column, fill.color});
        }
        // The table style (or the document's default table style), base styles first.
        std::vector<pugi::xml_node> styleChain;
        {
            auto id = val(child(child(table, "tblPr"), "tblStyle"));
            if (id.empty())
                id = defaultTableStyle;
            std::set<std::string> seen;
            while (!id.empty() && seen.size() < 64 && seen.insert(id).second) {
                const auto found = styleNodes.find(id);
                if (found == styleNodes.end()) {
                    warn(warnings, "A referenced table style is missing; its formatting is not shown.");
                    break;
                }
                styleChain.insert(styleChain.begin(), found->second);
                id = val(child(found->second, "basedOn"));
            }
        }
        // Which conditional parts show (w:tblLook attributes, or the older hexadecimal value).
        auto look = [&](const char *name, unsigned bit) {
            const auto node = child(child(table, "tblPr"), "tblLook");
            const auto value = attr(node, name);
            if (!value.empty())
                return value == "1" || value == "true" || value == "on";
            const auto hex = attr(node, "val");
            return !hex.empty() && (std::strtoul(hex.c_str(), nullptr, 16) & bit) != 0;
        };
        const bool firstRow = look("firstRow", 0x20), lastRow = look("lastRow", 0x40),
                   firstColumn = look("firstColumn", 0x80), lastColumn = look("lastColumn", 0x100),
                   rowBands = !look("noHBand", 0x200), columnBands = !look("noVBand", 0x400);
        auto bandSize = [&](const char *name) {
            double size = 1;
            for (auto node : styleChain)
                if (const auto found = val(child(child(node, "tblPr"), name)); !found.empty())
                    size = std::clamp(number(found), 1.0, 1000.0);
            return static_cast<std::size_t>(size);
        };
        const auto rowBand = bandSize("tblStyleRowBandSize"),
                   columnBand = bandSize("tblStyleColBandSize");
        auto conditional = [&](std::vector<pugi::xml_node> &into, const char *type) {
            for (auto node : styleChain)
                for (auto part : node.children())
                    if (is(part, "tblStylePr") && attr(part, "type") == type)
                        into.push_back(part);
        };
        auto partsFor = [&](std::size_t r, std::size_t c) {
            std::vector<pugi::xml_node> parts(styleChain);
            conditional(parts, "wholeTable");
            const bool top = firstRow && r == 0, bottom = lastRow && r + 1 == rows.size(),
                       left = firstColumn && c == 0, right = lastColumn && c + 1 == columns;
            if (columnBands && !left && !right) {
                const auto index = c - (firstColumn ? 1 : 0);
                conditional(parts, (index / columnBand) % 2 ? "band2Vert" : "band1Vert");
            }
            if (rowBands && !top && !bottom) {
                const auto index = r - (firstRow ? 1 : 0);
                conditional(parts, (index / rowBand) % 2 ? "band2Horz" : "band1Horz");
            }
            if (left)
                conditional(parts, "firstCol");
            if (right)
                conditional(parts, "lastCol");
            if (top)
                conditional(parts, "firstRow");
            if (bottom)
                conditional(parts, "lastRow");
            if (top && left)
                conditional(parts, "nwCell");
            if (top && right)
                conditional(parts, "neCell");
            if (bottom && left)
                conditional(parts, "swCell");
            if (bottom && right)
                conditional(parts, "seCell");
            return parts;
        };
        // Resolve each margin independently: omitted sides inherit, including explicit zero.
        auto readMargins = [&](pugi::xml_node margins, CellPadding &padding) {
            for (auto side : margins.children()) {
                double *target = nullptr;
                if (is(side, "top")) target = &padding.top;
                else if (is(side, "bottom")) target = &padding.bottom;
                else if (is(side, "left") || is(side, "start")) target = &padding.left;
                else if (is(side, "right") || is(side, "end")) target = &padding.right;
                else {
                    if (side.type() == pugi::node_element)
                        warn(warnings, "An unsupported table cell margin was omitted.");
                    continue;
                }
                const auto type = attr(side, "type");
                if (type == "nil") {
                    *target = 0;
                    continue;
                }
                if (!type.empty() && type != "dxa") {
                    warn(warnings, "An unsupported table cell margin type was omitted.");
                    continue;
                }
                const auto value = attr(side, "w");
                if (value.empty()) {
                    warn(warnings, "A table cell margin without a width was omitted.");
                    continue;
                }
                const auto points = measure(value, 20) / 20;
                if (!std::isfinite(points) || points < 0 || points > 144) {
                    warn(warnings, "An out-of-range table cell margin was omitted.");
                    continue;
                }
                *target = points;
            }
        };
        auto readAlignment = [&](pugi::xml_node properties, CellVerticalAlignment &alignment) {
            if (const auto node = child(properties, "vAlign")) {
                const auto value = val(node);
                if (value == "top") alignment = CellVerticalAlignment::Top;
                else if (value == "center") alignment = CellVerticalAlignment::Center;
                else if (value == "bottom") alignment = CellVerticalAlignment::Bottom;
                else warn(warnings, "An unsupported table cell vertical alignment was omitted.");
            }
        };
        auto readHeight = [&](pugi::xml_node properties, RowHeight &height) {
            if (const auto node = child(properties, "trHeight")) {
                const auto rule = attr(node, "hRule");
                RowHeightRule resolved;
                if (rule == "auto") resolved = RowHeightRule::Auto;
                else if (rule.empty() || rule == "atLeast") resolved = RowHeightRule::AtLeast;
                else if (rule == "exact") resolved = RowHeightRule::Exact;
                else {
                    warn(warnings, "An unsupported table row height rule was omitted.");
                    return;
                }
                const auto value = val(node);
                const auto points = resolved == RowHeightRule::Auto ? 0 :
                    value.empty() ? 0 : measure(value, 20) / 20;
                if (!std::isfinite(points) || points < 0 || points > 2880 ||
                    (resolved != RowHeightRule::Auto && points == 0)) {
                    warn(warnings, "An out-of-range table row height was omitted.");
                    return;
                }
                height = {resolved, points};
            }
        };
        created.padding = {0, 5.4, 0, 5.4};
        created.minimumRowHeight = 0;
        for (auto part : styleChain)
            readMargins(child(child(part, "tblPr"), "tblCellMar"), created.padding);
        const auto stylePadding = created.padding;
        readMargins(child(child(table, "tblPr"), "tblCellMar"), created.padding);
        created.rowHeights.resize(rows.size());
        created.rowCantSplit.resize(rows.size(), false);
        for (std::size_t r = 0; r < rows.size(); ++r) {
            for (auto part : partsFor(r, 0))
                readHeight(child(part, "trPr"), created.rowHeights[r]);
            // The source row is available even if its first cell spans grid columns.
            if (!rows[r].empty() && rows[r][0])
                readHeight(child(rows[r][0].parent(), "trPr"), created.rowHeights[r]);
            if (!rows[r].empty() && rows[r][0]) {
                const auto properties = child(rows[r][0].parent(), "trPr");
                if (const auto flag = child(properties, "cantSplit"))
                    created.rowCantSplit[r] = enabled(flag);
                if (const auto flag = child(properties, "tblHeader");
                    flag && enabled(flag) && created.headerRows == r)
                    ++created.headerRows;
            }
            for (std::size_t c = 0; c < columns; ++c) {
                auto padding = stylePadding;
                auto alignment = CellVerticalAlignment::Top;
                for (auto part : partsFor(r, c)) {
                    readMargins(child(child(part, "tblPr"), "tblCellMar"), padding);
                    readMargins(child(child(part, "tcPr"), "tcMar"), padding);
                    readAlignment(child(part, "tcPr"), alignment);
                }
                readMargins(child(child(table, "tblPr"), "tblCellMar"), padding);
                if (c < rows[r].size() && rows[r][c]) {
                    const auto properties = child(rows[r][c], "tcPr");
                    readMargins(child(properties, "tcMar"), padding);
                    readAlignment(properties, alignment);
                }
                const auto *merge = created.mergeAt(r, c);
                if ((!merge || (merge->row == r && merge->column == c)) &&
                    (padding != created.padding || alignment != CellVerticalAlignment::Top))
                    created.cellFormats.push_back({r, c, padding, alignment});
            }
        }
        if (std::none_of(created.rowCantSplit.begin(), created.rowCantSplit.end(),
                         [](bool value) { return value; }))
            created.rowCantSplit.clear();
        // Cell fills from the style, under the cell's own.
        for (std::size_t r = 0; r < rows.size(); ++r)
            for (std::size_t c = 0; c < columns; ++c) {
                if (const auto *merge = created.mergeAt(r, c);
                    merge && (merge->row != r || merge->column != c))
                    continue;
                if (created.fillAt(r, c))
                    continue;
                bool own = false;
                if (c < rows[r].size() && rows[r][c])
                    own = static_cast<bool>(child(child(rows[r][c], "tcPr"), "shd"));
                if (own)
                    continue;
                std::uint32_t fill = 0;
                for (auto part : partsFor(r, c))
                    if (const auto shading = child(child(part, "tcPr"), "shd")) {
                        const auto value = attr(shading, "fill");
                        if (value.empty() || value == "auto")
                            fill = 0;
                        else
                            try {
                                fill = color(value);
                            } catch (const std::runtime_error &) {
                            }
                    }
                if (fill)
                    created.shading.push_back({r, c, fill});
            }
        // Borders, side by side for each cell, as Word layers them: the style's table
        // borders, the table's own, the style's parts for the cell's region (whole table,
        // bands, first and last rows and columns, corners), then the cell's own. The most
        // common line becomes the table's border; other sides are the cells' own.
        bool plain = true, anyBorder = false;
        auto readSide = [&](pugi::xml_node side) {
            const auto kind = val(side);
            TableBorder border; // default colour for "none", so that all nones compare equal
            if (kind == "nil" || kind == "none") {
                border.width = 0;
                return border;
            }
            // Word's styles Wordforge draws; others are drawn as single lines.
            if (kind == "dashed" || kind == "dashSmallGap")
                border.style = BorderStyle::Dashed;
            else if (kind == "dotted")
                border.style = BorderStyle::Dotted;
            else if (kind == "double")
                border.style = BorderStyle::Double;
            else
                plain = plain && (kind == "single" || kind == "thick");
            const auto size = attr(side, "sz");
            // A double border's size is each of its lines; Wordforge's covers both and the gap.
            const double lines = border.style == BorderStyle::Double ? 3 : 1;
            border.width =
                size.empty() ? 0.5 * lines : std::clamp(number(size) / 8 * lines, 0.25, 6.0);
            const auto shade = attr(side, "color");
            border.color = 0xff000000;
            if (!shade.empty() && shade != "auto")
                try {
                    border.color = color(shade);
                } catch (const std::runtime_error &) {
                }
            return border;
        };
        using Sides = std::array<std::optional<TableBorder>, 6>; // sides, then diagonals
        std::vector<Sides> sides(rows.size() * columns);
        // Applies a w:tblBorders or w:tcBorders to the cell box (r, c, height, width) as part
        // of a region: its outer sides take the region's, inner ones the inside lines.
        enum class Region { Table, Rows, Columns, Cell };
        auto layer = [&](pugi::xml_node borders, Region region, std::size_t r, std::size_t c,
                         std::size_t height, std::size_t width) {
            if (!borders)
                return;
            const bool first = r == 0, last = r + height == rows.size(), left = c == 0,
                       right = c + width == columns;
            const bool rowsOuter = region == Region::Rows || region == Region::Cell;
            const bool columnsOuter = region == Region::Columns || region == Region::Cell;
            const std::tuple<CellSide, bool, const char *, const char *> each[] = {
                {CellSide::Top, first || rowsOuter, "top", nullptr},
                {CellSide::Bottom, last || rowsOuter, "bottom", nullptr},
                {CellSide::Left, left || columnsOuter, "left", "start"},
                {CellSide::Right, right || columnsOuter, "right", "end"},
            };
            auto &cell = sides[r * columns + c];
            for (auto [side, outer, name, alias] : each) {
                const bool across = side == CellSide::Top || side == CellSide::Bottom;
                auto node = child(borders, outer ? name : across ? "insideH" : "insideV");
                if (!node && outer && alias)
                    node = child(borders, alias);
                if (node) {
                    cell[static_cast<int>(side)] = readSide(node);
                    anyBorder = true;
                }
            }
            // Diagonals belong to the cell (or the region's every cell), never shared.
            for (auto [side, name] : {std::pair{CellSide::DiagonalDown, "tl2br"},
                                      std::pair{CellSide::DiagonalUp, "tr2bl"}})
                if (auto node = child(borders, name))
                    cell[static_cast<int>(side)] = readSide(node);
        };
        auto regionOf = [](pugi::xml_node part) {
            const auto type = attr(part, "type");
            if (!is(part, "tblStylePr") || type == "wholeTable")
                return Region::Table;
            if (type == "firstRow" || type == "lastRow" || type == "band1Horz" ||
                type == "band2Horz")
                return Region::Rows;
            if (type == "firstCol" || type == "lastCol" || type == "band1Vert" ||
                type == "band2Vert")
                return Region::Columns;
            return Region::Cell;
        };
        for (std::size_t r = 0; r < rows.size(); ++r)
            for (std::size_t c = 0; c < columns; ++c) {
                std::size_t height = 1, width = 1;
                if (const auto *merge = created.mergeAt(r, c)) {
                    if (merge->row != r || merge->column != c)
                        continue;
                    height = merge->rows, width = merge->columns;
                }
                for (auto node : styleChain)
                    layer(child(child(node, "tblPr"), "tblBorders"), Region::Table, r, c, height,
                          width);
                layer(child(child(table, "tblPr"), "tblBorders"), Region::Table, r, c, height,
                      width);
                for (auto part : partsFor(r, c))
                    layer(child(child(part, "tcPr"), "tcBorders"), regionOf(part), r, c, height,
                          width);
                if (c < rows[r].size() && rows[r][c])
                    layer(child(child(rows[r][c], "tcPr"), "tcBorders"), Region::Cell, r, c,
                          height, width);
            }
        // A table without a style or any borders keeps Wordforge's default lines.
        if (anyBorder || !styleChain.empty()) {
            TableBorder none;
            none.width = 0;
            std::vector<std::pair<TableBorder, std::size_t>> counts;
            for (std::size_t i = 0; i < sides.size(); ++i)
                for (int s = 0; s < 4; ++s) {
                    const auto &side = sides[i][s];
                    if (const auto *merge = created.mergeAt(i / columns, i % columns);
                        merge && (merge->row != i / columns || merge->column != i % columns))
                        continue; // covered by a merged cell
                    const auto value = side.value_or(none);
                    auto found = std::find_if(counts.begin(), counts.end(),
                                              [&](const auto &item) { return item.first == value; });
                    if (found == counts.end())
                        counts.emplace_back(value, 1);
                    else
                        ++found->second;
                }
            const auto common = std::max_element(
                counts.begin(), counts.end(),
                [](const auto &a, const auto &b) { return a.second < b.second; });
            created.border = common == counts.end() ? none : common->first;
            for (std::size_t r = 0; r < rows.size(); ++r)
                for (std::size_t c = 0; c < columns; ++c) {
                    if (const auto *merge = created.mergeAt(r, c);
                        merge && (merge->row != r || merge->column != c))
                        continue;
                    for (int side = 0; side < 6; ++side) {
                        const auto value = sides[r * columns + c][side].value_or(none);
                        if (side < 4 ? value != created.border : value.width > 0)
                            created.cellBorders.push_back(
                                {r, c, static_cast<CellSide>(side), value});
                    }
                }
        }
        if (!plain)
            warn(warnings, "Some table border styles are shown as single lines.");
        // Column widths from the grid, when it matches.
        std::vector<double> widths;
        for (auto column : child(table, "tblGrid").children())
            if (is(column, "gridCol")) {
                const auto w = attr(column, "w");
                widths.push_back(w.empty() ? 0 : twips(w) / 20);
            }
        if (widths.size() == columns && std::all_of(widths.begin(), widths.end(), [](double w) {
                return std::isfinite(w) && w > 0 && w <= 2880;
            }))
            created.widths = std::move(widths);
        document.tables.push_back(created);
        const auto outerStyle = cellStyle; // the cell's that holds this table
        ++tableDepth;
        for (std::size_t r = 0; r < rows.size(); ++r)
            for (std::size_t c = 0; c < columns; ++c) {
                const TableCell cell{created.id, r, c};
                const auto before = document.paragraphs.size();
                cellStyle = partsFor(r, c);
                if (c < rows[r].size() && rows[r][c])
                    readCell(rows[r][c], cell, 0);
                cellStyle = outerStyle;
                if (document.paragraphs.size() == before || afterTable(cell))
                    document.paragraphs.push_back(emptyParagraph(cell));
            }
        --tableDepth;
    };
    // A header's or footer's paragraphs and tables with their formatting, pictures and page
    // numbers. They are read into `document`, as the body's are, whose own are put aside.
    auto readBandContent = [&](pugi::xml_node root) {
        auto bodyParagraphs = std::exchange(document.paragraphs, ParagraphList{});
        auto bodyTables = std::exchange(document.tables, {});
        document.paragraphs.clear();
        cellStyle.clear();
        bool shown = false; // more than blank lines
        bool framed = false; // the last paragraph is in a frame, beside the one after it
        std::optional<TableCell> framedIn;
        readBandParagraph = [&](pugi::xml_node block, const std::optional<TableCell> &cell) {
                Paragraph paragraph = defaultParagraph;
                paragraph.id = document.allocateId();
                paragraph.runs.clear();
                auto base = defaultRun;
                const auto properties = child(block, "pPr");
                auto styleId = val(child(properties, "pStyle"));
                if (styleId.empty())
                    styleId = defaultStyle;
                std::set<std::string> seen;
                // The table style's part for the cell, as in the body (see readParagraph).
                const auto applyTableStyle = [&] {
                    if (cell)
                        for (auto node : cellStyle) {
                            paragraphProperties(child(node, "pPr"), paragraph, warnings);
                            runProperties(child(node, "rPr"), base, warnings, true);
                        }
                };
                if (styleId != defaultStyle)
                    applyTableStyle();
                applyStyle(styleId, paragraph, base, seen);
                if (styleId == defaultStyle)
                    applyTableStyle();
                // Word's page number gallery puts the number in a frame, on the line of the
                // paragraph after it, which is usually blank.
                const auto frame = child(properties, "framePr");
                const auto frameAlign = attr(frame, "xAlign");
                const bool simpleFrame = frame && attr(frame, "dropCap").empty() &&
                                         (frameAlign == "left" || frameAlign == "center" ||
                                          frameAlign == "right");
                if (simpleFrame) // read; nothing else needs the part
                    pugi::xml_node(properties).remove_child(frame);
                paragraphProperties(properties, paragraph, warnings);
                if (simpleFrame)
                    paragraph.alignment = frameAlign == "center" ? Alignment::Center
                                          : frameAlign == "right" ? Alignment::Right
                                                                  : Alignment::Left;
                paragraph.cell = cell;
                paragraph.list = ListKind::None;
                paragraph.listId = 0;
                paragraph.listLevel = 0;
                paragraph.pageBreakBefore = paragraph.keepWithNext = paragraph.keepLines = false;
                paragraph.indentLeft = std::clamp(paragraph.indentLeft, 0.0, 360.0);
                paragraph.indentRight = std::clamp(paragraph.indentRight, 0.0, 360.0);
                paragraph.indentFirstLine =
                    std::clamp(paragraph.indentFirstLine, -paragraph.indentLeft, 360.0);
                const auto add = [&](std::u16string text, const CharacterStyle &style) {
                    for (auto &c : text)
                        if ((c < 0x20 && c != u'\t') || c == 0x7f || c == 0xfffc)
                            c = u' ';
                    shown = shown || text.find_first_not_of(u" \t") != std::u16string::npos;
                    if (text.empty())
                        return;
                    if (!paragraph.runs.empty() && !paragraph.runs.back().atom() &&
                        paragraph.runs.back().style == style)
                        paragraph.runs.back().appendText(text);
                    else
                        paragraph.runs.push_back(Run(text, style)),
                            paragraph.runs.back().direct = AllCharacterFields;
                };
                int fieldState = 0;       // 0 outside a complex field, 1 in its code, 2 in its result
                bool numberField = false; // its result is a page number, written as a token
                std::string instruction;
                CharacterStyle fieldStyle;
                const auto number = [&](const std::string &code, const CharacterStyle &style) {
                    std::istringstream words(code);
                    std::string word;
                    words >> word;
                    if (word != "PAGE" && word != "NUMPAGES")
                        return false;
                    add(word == "PAGE" ? u"{PAGE}" : u"{NUMPAGES}", style);
                    return true;
                };
                std::function<void(pugi::xml_node)> readInline = [&](pugi::xml_node node) {
                    for (auto item : node.children()) {
                        if (item.type() != pugi::node_element)
                            continue;
                        if (is(item, "hyperlink") || is(item, "smartTag") || is(item, "sdt") ||
                            is(item, "sdtContent") || is(item, "ins")) {
                            readInline(item);
                            continue;
                        }
                        const bool simple = is(item, "fldSimple");
                        if (!simple && !is(item, "r"))
                            continue;
                        auto style = base;
                        const auto run = simple ? child(item, "r") : item;
                        const auto runFormat = child(run, "rPr");
                        std::set<std::string> known;
                        auto ignored = paragraph; // a character style has no paragraph formatting
                        applyStyle(val(child(runFormat, "rStyle")), ignored, style, known);
                        runProperties(runFormat, style, warnings);
                        if (child(runFormat, "rPrChange") || child(properties, "pPrChange"))
                            warn(warnings, "Tracked formatting changes in headers and footers "
                                           "are shown as accepted.");
                        if (simple) {
                            if (!number(attr(item, "instr"), style))
                                readInline(item);
                            continue;
                        }
                        for (auto part : run.children()) {
                            if (is(part, "fldChar")) {
                                const auto type = attr(part, "fldCharType");
                                if (type == "begin") {
                                    fieldState = 1;
                                    instruction.clear();
                                    fieldStyle = style;
                                } else if (type == "separate") {
                                    fieldState = 2;
                                    numberField = number(instruction, fieldStyle);
                                } else if (type == "end") {
                                    if (fieldState == 1)
                                        number(instruction, fieldStyle);
                                    fieldState = 0;
                                    numberField = false;
                                }
                            } else if (is(part, "instrText")) {
                                if (fieldState == 1)
                                    instruction += part.text().get();
                            } else if (fieldState == 1 || (fieldState == 2 && numberField))
                                continue;
                            else if (is(part, "t"))
                                add(utf16(part.text().get()), style);
                            else if (is(part, "tab") || is(part, "ptab"))
                                add(u"\t", style);
                            else if (is(part, "noBreakHyphen"))
                                add(u"\u2011", style);
                            else if (is(part, "br") || is(part, "cr")) {
                                // The rest goes on in a paragraph of its own, without a gap.
                                auto rest = paragraph;
                                rest.runs.clear();
                                rest.spaceBefore = 0;
                                rest.indentFirstLine = 0;
                                if (paragraph.runs.empty())
                                    paragraph.runs.push_back(Run(u"", style));
                                paragraph.spaceAfter = 0;
                                document.paragraphs.push_back(std::move(paragraph));
                                paragraph = std::move(rest);
                                paragraph.id = document.allocateId();
                            } else if (is(part, "drawing")) {
                                if (auto picture = readPicture(part, style)) {
                                    picture->direct = AllCharacterFields;
                                    paragraph.runs.push_back(std::move(*picture));
                                    shown = true;
                                }
                            } else if (is(part, "pict") || is(part, "object") ||
                                       local(part.name()) == "AlternateContent")
                                opaqueWarning("");
                        }
                    }
                };
                const double spaceAfter = paragraph.spaceAfter;
                readInline(block);
                paragraph.spaceAfter = spaceAfter;
                if (paragraph.runs.empty()) {
                    runProperties(child(properties, "rPr"), base, warnings);
                    paragraph.runs.push_back(Run(u"", base));
                }
                const bool blank = paragraph.runs.size() == 1 && !paragraph.runs[0].atom() &&
                                   paragraph.runs[0].text().empty();
                if (framed && framedIn == cell && !simpleFrame && blank) {
                    framed = false;
                    return; // the frame's text is shown on this blank line
                }
                if (framed)
                    warn(warnings, "Framed text in headers and footers is shown on a line of its own.");
                framed = simpleFrame;
                framedIn = cell;
                document.paragraphs.push_back(std::move(paragraph));
        };
        std::function<void(pugi::xml_node)> readBlocks = [&](pugi::xml_node parent) {
            for (auto block : parent.children()) {
                if (is(block, "sdt") || is(block, "sdtContent"))
                    readBlocks(block);
                else if (is(block, "p") && document.paragraphs.size() < 200)
                    readBandParagraph(block, std::nullopt);
                else if (is(block, "tbl")) {
                    const auto paragraphs = document.paragraphs.size(), tables = document.tables.size();
                    readTable(block, std::nullopt);
                    if (document.paragraphs.size() > 1500 || document.tables.size() > 200) {
                        warn(warnings, "A very large table in a header or footer was omitted.");
                        while (document.paragraphs.size() > paragraphs)
                            document.paragraphs.pop_back();
                        document.tables.resize(tables);
                    }
                }
            }
        };
        readBlocks(root);
        if (afterTable(std::nullopt)) // Word ends every header with a paragraph
            document.paragraphs.push_back(emptyParagraph(std::nullopt));
        BandContent content;
        for (auto paragraph : document.paragraphs) {
            paragraph.id = paragraph.revision = 0;
            paragraph.style = "Normal";
            paragraph.direct = AllParagraphFields;
            for (auto &run : paragraph.runs) {
                run.characterStyle.clear();
                run.direct = AllCharacterFields;
            }
            content.paragraphs.push_back(std::move(paragraph));
        }
        content.tables = std::move(document.tables);
        numberBandTables(content);
        document.paragraphs = std::move(bodyParagraphs);
        document.tables = std::move(bodyTables);
        readBandParagraph = nullptr;
        return (shown || !content.tables.empty()) && !content.paragraphs.empty()
                   ? std::make_shared<const BandContent>(std::move(content))
                   : nullptr;
    };
    // Headers and footers: what they show, and beside it their text as left, centre and right
    // parts split at tabs, for editing as plain text.
    auto readBand = [&](const std::string &id, bool header, const PageStyle &sheet) {
        PageBand band;
        const auto path = relationship(parts, main, header ? "header" : "footer", id);
        if (path.empty() || !parts.contains(path)) {
            warn(warnings, "A missing header or footer part was ignored.");
            return band;
        }
        auto part = xml(parts.at(path));
        std::vector<std::u16string> segments{u""};
        std::optional<Alignment> alignment;
        bool skipResult = false;
        std::string instruction;
        int fieldState = 0; // 0 outside a complex field, 1 in its code, 2 in its result
        auto field = [&](const std::string &code) {
            std::istringstream words(code);
            std::string word;
            words >> word;
            if (word == "PAGE")
                segments.back() += u"{PAGE}";
            else if (word == "NUMPAGES")
                segments.back() += u"{NUMPAGES}";
            else
                return false;
            return true;
        };
        std::function<void(pugi::xml_node)> walk = [&](pugi::xml_node node) {
            for (auto item : node.children()) {
                if (item.type() != pugi::node_element)
                    continue;
                if (is(item, "p")) {
                    if (segments.size() > 1 || !segments.back().empty()) {
                        // A further paragraph continues the current segment.
                        const auto count = segments.size();
                        const auto size = segments.back().size();
                        segments.back() += u"  ";
                        walk(item);
                        if (segments.size() == count && segments.back().size() == size + 2)
                            segments.back().resize(size);
                    } else {
                        const auto jc = val(child(child(item, "pPr"), "jc"));
                        alignment = jc == "center"                 ? Alignment::Center
                                    : jc == "right" || jc == "end" ? Alignment::Right
                                                                   : Alignment::Left;
                        walk(item);
                    }
                } else if (is(item, "fldSimple")) {
                    if (!field(attr(item, "instr")))
                        walk(item);
                } else if (is(item, "fldChar")) {
                    const auto type = attr(item, "fldCharType");
                    if (type == "begin") {
                        fieldState = 1;
                        instruction.clear();
                    } else if (type == "separate") {
                        fieldState = 2;
                        skipResult = field(instruction);
                    } else if (type == "end") {
                        if (fieldState == 1)
                            field(instruction);
                        fieldState = 0;
                        skipResult = false;
                    }
                } else if (is(item, "instrText")) {
                    if (fieldState == 1)
                        instruction += item.text().get();
                } else if (is(item, "t")) {
                    if (!(fieldState == 2 && skipResult))
                        segments.back() += utf16(item.text().get());
                } else if (is(item, "tab")) {
                    segments.emplace_back();
                } else if (is(item, "r") || is(item, "hyperlink") || is(item, "smartTag") ||
                           is(item, "sdt") || is(item, "sdtContent") || is(item, "ins")) {
                    walk(item);
                } else if (is(item, "tbl") || is(item, "tr") || is(item, "tc")) {
                    walk(item);
                }
            }
        };
        walk(part.document_element());
        for (auto &segment : segments) {
            for (auto &c : segment)
                if (c < 0x20 || c == 0x7f || c == 0xfffc)
                    c = u' ';
            if (segment.size() > 500)
                segment.resize(500);
        }
        if (segments.size() == 1) {
            const auto where = alignment.value_or(Alignment::Left);
            (where == Alignment::Center  ? band.center
             : where == Alignment::Right ? band.right
                                         : band.left) = segments[0];
        } else {
            band.left = segments[0];
            band.center = segments[1];
            for (std::size_t i = 2; i < segments.size(); ++i)
                band.right += (i > 2 ? u" " : u"") + segments[i];
            if (band.right.size() > 500)
                band.right.resize(500);
        }
        // Whitespace-only text shows nothing.
        for (auto *text : {&band.left, &band.center, &band.right})
            if (text->find_first_not_of(u' ') == std::u16string::npos)
                text->clear();
        bandPath = &path;
        bandSheet = &sheet;
        band.content = readBandContent(part.document_element());
        bandPath = nullptr;
        bandSheet = nullptr;
        if (!band.content)
            band = {};
        return band;
    };
    // Headers and footers of every section in order: a section goes on with the ones of the
    // section before for each kind it does not name itself (Word's "Link to previous").
    auto readBands = [&] {
        PageStyle bands;
        std::vector<PageStyle> sections;
        std::map<std::string, PageBand> parts; // by relationship, as sections share them
        for (std::size_t n = 0; n < sectionNodes.size(); ++n) {
            const auto &section = sectionNodes[n];
            const auto &sheet = n < breakParagraphs.size()
                                    ? document.paragraphs[breakParagraphs[n]].sectionBreak->page
                                    : document.page;
            const auto titlePage = child(section, "titlePg");
            bands.differentFirstPage = titlePage && enabled(titlePage);
            for (auto reference : section.children()) {
                const bool header = is(reference, "headerReference");
                if (!header && !is(reference, "footerReference"))
                    continue;
                const auto type = attr(reference, "type");
                const auto id = attrIn(reference, "id", relationshipsNs);
                auto [found, first] = parts.try_emplace(id + (header ? " h" : " f"));
                if (first)
                    found->second = readBand(id, header, sheet);
                (type == "even"    ? (header ? bands.evenHeader : bands.evenFooter)
                 : type == "first" ? (header ? bands.firstHeader : bands.firstFooter)
                                   : (header ? bands.header : bands.footer)) = found->second;
            }
            sections.push_back(bands);
        }
        if (sections.empty())
            return;
        // One set for the document, with at most its first page different, needs no more.
        bool shared = true;
        for (std::size_t n = 1; n < sections.size(); ++n) {
            auto same = sections[n];
            shared = shared && !same.differentFirstPage;
            same.differentFirstPage = sections[0].differentFirstPage;
            if (!same.differentFirstPage) // text for a first page no section shows
                same.firstHeader = sections[0].firstHeader, same.firstFooter = sections[0].firstFooter;
            shared = shared && same == sections[0];
        }
        if (shared) {
            document.page.setBands(sections[0]);
        } else {
            document.page.setBands(sections.back());
            for (std::size_t n = 0; n < breakParagraphs.size() && n < sections.size(); ++n) {
                auto &end = *document.paragraphs.edit(breakParagraphs[n]).sectionBreak;
                end.ownBands = true;
                end.page.setBands(sections[n]);
            }
        }
    };
    readBlockSdt = [&](pugi::xml_node sdt, const std::optional<TableCell> &cell, unsigned depth) {
        if (depth > 32)
            throw std::runtime_error("Excessively nested DOCX content controls");
        const auto key = "c" + std::to_string(++controlCount);
        auto control = readContentControl(child(sdt, "sdtPr"));
        control.block = true;
        controlInfo[key] = std::move(control);
        pendingBookmarks.push_back(key);
        for (auto item : child(sdt, "sdtContent").children()) {
            if (item.type() != pugi::node_element)
                continue;
            if (is(item, "p"))
                readParagraph(item, cell);
            else if (is(item, "tbl") && (!cell || tableDepth < maximumTableDepth))
                readTable(item, cell);
            else if (is(item, "sdt"))
                readBlockSdt(item, cell, depth + 1);
            else if (!blockBookmark(item))
                opaqueWarning("Unsupported document content was omitted: " + local(item.name()));
        }
        const auto pending = std::find(pendingBookmarks.begin(), pendingBookmarks.end(), key);
        if (pending != pendingBookmarks.end()) {
            pendingBookmarks.erase(pending); // nothing inside
            controlInfo.erase(key);
        } else if (!document.paragraphs.empty()) {
            const auto &last = document.paragraphs.back();
            commentMarks.push_back({key, false, last.id, last.text().size()});
        }
    };
    for (auto node : body.children()) {
        if (node.type() != pugi::node_element)
            continue;
        if (is(node, "sectPr")) {
            auto page = document.page;
            readGeometry(node, page);
            document.page.width = page.width;
            document.page.height = page.height;
            document.page.marginTop = page.marginTop;
            document.page.marginBottom = page.marginBottom;
            document.page.marginLeft = page.marginLeft;
            document.page.marginRight = page.marginRight;
            document.page.columns = page.columns;
            document.page.columnGap = page.columnGap;
            document.page.firstPageNumber = page.firstPageNumber;
            document.page.pageNumberFormat = page.pageNumberFormat;
            document.page.headerDistance = page.headerDistance;
            document.page.footerDistance = page.footerDistance;
            document.page.fixedTop = page.fixedTop;
            document.page.fixedBottom = page.fixedBottom;
            sectionNodes.push_back(node);
            sectionStarts.push_back(val(child(node, "type")));
            continue;
        }
        if (is(node, "tbl")) {
            readTable(node, std::nullopt);
            continue;
        }
        if (is(node, "sdt")) {
            readBlockSdt(node, std::nullopt, 0);
            continue;
        }
        if (blockBookmark(node))
            continue;
        if (!is(node, "p")) {
            opaqueWarning("Unsupported document content was omitted: " + local(node.name()));
            continue;
        }
        readParagraph(node, std::nullopt);
    }
    // A section break is continuous when the section after it starts that way (Word records
    // how each section starts in that section's own w:type).
    readBands();
    for (std::size_t k = 0; k < breakParagraphs.size(); ++k)
        document.paragraphs.edit(breakParagraphs[k]).sectionBreak->continuous =
            k + 1 < sectionStarts.size() && sectionStarts[k + 1] == "continuous";
    // The last section has no break; a break on the last paragraph would end an empty one.
    if (!document.paragraphs.empty() && document.paragraphs.back().sectionBreak &&
        breakParagraphs.size() + 1 > sectionStarts.size())
        document.paragraphs.edit(document.paragraphs.size() - 1).sectionBreak.reset();
    // A table must be followed by a body paragraph.
    if (!document.paragraphs.empty() && document.paragraphs.back().cell)
        document.paragraphs.push_back(emptyParagraph(std::nullopt));
    if (document.paragraphs.empty())
        document.paragraphs.emplace_back(document.allocateId());
    // Bookmarks that start after the last paragraph mark the document's end.
    for (auto &key : pendingBookmarks) {
        const auto &last = document.paragraphs.back();
        commentMarks.push_back({std::move(key), true, last.id, last.text().size()});
    }
    pendingBookmarks.clear();
    // Indents that leave less than 54 pt to write in (a narrow table column, say) would not
    // lay out: shrink them in proportion.
    {
        const double content = document.page.contentWidth();
        const auto cellRoom = cellRooms(document, content);
        bool shrunk = false;
        document.paragraphs.editEach([&](Paragraph &paragraph) {
            const double available =
                paragraph.cell ? cellRoom.at(paragraph.cell->tableId) : content;
            const double marker = paragraph.list != ListKind::None ? 18 : 0;
            const double used = paragraph.indentLeft + std::max(0.0, paragraph.indentFirstLine) +
                                paragraph.indentRight + marker;
            const double room = std::max(0.0, available - 54 - marker);
            if (used - marker > room && used > marker) {
                const double scale = room / (used - marker);
                paragraph.indentLeft *= scale;
                paragraph.indentFirstLine *= scale;
                paragraph.indentRight *= scale;
                shrunk = true;
            }
        });
        if (shrunk)
            warn(warnings, "Indents too wide for their page or table column were narrowed.");
    }
    // Pictures larger than their column or the page would not lay out: scale them down.
    if (!document.images.empty()) {
        const double content = document.page.contentWidth();
        const auto cellRoom = cellRooms(document, content);
        document.paragraphs.editEach([&](Paragraph &paragraph) {
            double available =
                paragraph.cell ? cellRoom.at(paragraph.cell->tableId) : content;
            available -= paragraph.indentLeft + std::max(0.0, paragraph.indentFirstLine) +
                         paragraph.indentRight + (paragraph.list != ListKind::None ? 40 : 0) + 1;
            if (paragraph.cell && findTable(document, paragraph.cell->tableId)->parent)
                available = std::max(available, 12.0); // a very narrow cell of a nested table
            double tallest = 0;
            for (const auto &run : paragraph.runs)
                tallest = std::max(tallest, run.style.size);
            const double maxHeight = document.page.contentHeight() /
                                         std::max(1.0, paragraph.lineSpacing) -
                                     tallest - 1;
            for (auto &run : paragraph.runs)
                if (const auto *image = run.image(); image && !image->floating) {
                    const auto scale =
                        std::min({1.0, available / image->width, maxHeight / image->height});
                    if (scale >= 1)
                        continue;
                    auto fitted = *image;
                    fitted.width = std::max(1.0, image->width * scale);
                    fitted.height = std::max(1.0, image->height * scale);
                    auto characterStyle = run.characterStyle;
                    run = Run::fromImage(std::move(fitted), run.style);
                    run.characterStyle = std::move(characterStyle);
                }
        });
    }
    // Enter after an imported style continues with its DOCX "next" style when that was kept.
    for (const auto &[id, node] : createdStyles) {
        const auto next = val(child(node, "next"));
        const auto target = isBuiltinStyle(next)            ? next
                            : importedStyles.contains(next) ? importedStyles.at(next)
                                                              : std::string();
        if (!target.empty() && target != id)
            document.styles.find(id)->next = target;
    }
    adoptStyles(document); // DOCX values arrive resolved; mark those differing from styles direct
    if (simplifiedNotes)
        warn(warnings, "Footnotes are kept as one paragraph of plain text each.");
    // A mark's anchor with its offset on a grapheme boundary.
    auto snap = [&](Anchor anchor) {
        for (const auto &p : document.paragraphs)
            if (p.id == anchor.paragraphId) {
                const auto boundaries = p.boundaries();
                const auto found =
                    std::lower_bound(boundaries.begin(), boundaries.end(), anchor.offset);
                anchor.offset = found == boundaries.end() ? boundaries.back() : *found;
            }
        return anchor;
    };
    if (!commentTexts.empty()) {
        std::map<std::string, std::pair<std::optional<Anchor>, std::optional<Anchor>>> ranges;
        for (const auto &mark : commentMarks) {
            auto &range = ranges[mark.id];
            auto &slot = mark.start ? range.first : range.second;
            if (!slot)
                slot = Anchor{mark.paragraph, mark.offset,
                              mark.start ? Affinity::Before : Affinity::After};
        }
        bool unanchored = false;
        for (const auto &[id, comment] : commentTexts) {
            const auto found = ranges.find(id);
            if (found == ranges.end() || (!found->second.first && !found->second.second) ||
                document.comments.size() >= 10000) {
                unanchored = true;
                continue;
            }
            auto start = snap(found->second.first ? *found->second.first : *found->second.second);
            auto end = snap(found->second.second ? *found->second.second : start);
            start.affinity = Affinity::Before;
            end.affinity = Affinity::After;
            const auto from = document.resolve(start), to = document.resolve(end);
            if (!from || !to) {
                unanchored = true;
                continue;
            }
            if (*to < *from)
                end = {start.paragraphId, start.offset, Affinity::After};
            document.comments.push_back(
                {document.allocateId(), comment.author, comment.date, comment.text, start, end});
        }
        if (unanchored)
            warn(warnings, "Comments without a marked text range were omitted.");
        if (simplifiedComments)
            warn(warnings, "Comments are kept as one paragraph of plain text each.");
    }
    // Fields from their range marks, kept only when every one nests properly.
    if (!fieldInstructions.empty()) {
        std::map<std::string, std::pair<std::optional<Anchor>, std::optional<Anchor>>> ranges;
        for (const auto &mark : commentMarks)
            if (mark.id.starts_with("\1f")) {
                auto &range = ranges[mark.id];
                auto &slot = mark.start ? range.first : range.second;
                if (!slot)
                    slot = Anchor{mark.paragraph, mark.offset,
                                  mark.start ? Affinity::Before : Affinity::After};
            }
        bool dropped = false;
        for (std::size_t n = 1; n <= fieldCount; ++n) {
            const auto key = "\1f" + std::to_string(n);
            const auto found = ranges.find(key);
            const auto instruction = fieldInstructions.find(key);
            if (found == ranges.end() || !found->second.first || !found->second.second ||
                instruction == fieldInstructions.end())
                continue;
            auto text = instruction->second;
            text.erase(0, text.find_first_not_of(' '));
            text.erase(text.find_last_not_of(' ') + 1);
            try {
                validateFieldInstruction(text);
            } catch (const std::exception &) {
                dropped = true;
                continue;
            }
            const auto start = snap(*found->second.first), end = snap(*found->second.second);
            const auto from = document.resolve(start), to = document.resolve(end);
            if (!from || !to || *to < *from) {
                dropped = true;
                continue;
            }
            document.fields.push_back({document.allocateId(), text, start, end});
        }
        try {
            validateDocument(document);
        } catch (const std::exception &) {
            document.fields.clear();
            dropped = true;
        }
        if (dropped)
            warn(warnings, "Some fields were kept as plain text.");
    }
    // Content controls and editable regions from their marks: a control that does not nest,
    // or a range that does not resolve, is left out and its text kept.
    if (!controlInfo.empty() || !regionInfo.empty()) {
        std::map<std::string, std::pair<std::optional<Anchor>, std::optional<Anchor>>> ranges;
        for (const auto &mark : commentMarks) {
            if (!mark.id.starts_with("c") && !mark.id.starts_with("p"))
                continue;
            auto &range = ranges[mark.id];
            auto &slot = mark.start ? range.first : range.second;
            if (!slot)
                slot = Anchor{mark.paragraph, mark.offset, mark.start ? Affinity::Before : Affinity::After};
        }
        auto resolveRange = [&](const std::string &key) -> std::optional<std::pair<Anchor, Anchor>> {
            const auto found = ranges.find(key);
            if (found == ranges.end() || !found->second.first || !found->second.second)
                return {};
            auto start = snap(*found->second.first), end = snap(*found->second.second);
            start.affinity = Affinity::Before;
            end.affinity = Affinity::After;
            const auto from = document.resolve(start), to = document.resolve(end);
            if (!from || !to || *to < *from)
                return {};
            return std::pair{start, end};
        };
        bool droppedControls = false;
        struct Candidate {
            Position from, to;
            ContentControl control;
        };
        std::vector<Candidate> candidates;
        for (std::size_t n = 1; n <= controlCount; ++n) {
            const auto key = "c" + std::to_string(n);
            const auto info = controlInfo.find(key);
            if (info == controlInfo.end())
                continue;
            const auto range = resolveRange(key);
            if (!range || candidates.size() >= 100000) {
                droppedControls = true;
                continue;
            }
            auto control = info->second;
            control.start = range->first;
            control.end = range->second;
            candidates.push_back({*document.resolve(range->first), *document.resolve(range->second), std::move(control)});
        }
        // Outer controls first; one that crosses an open control is left out.
        std::stable_sort(candidates.begin(), candidates.end(), [](const Candidate &a, const Candidate &b) {
            return a.from < b.from || (a.from == b.from && b.to < a.to);
        });
        std::vector<Position> open;
        for (auto &candidate : candidates) {
            while (!open.empty() && open.back() <= candidate.from &&
                   !(open.back() == candidate.from && candidate.from == candidate.to))
                open.pop_back();
            if (!open.empty() && open.back() < candidate.to) {
                droppedControls = true;
                continue;
            }
            open.push_back(candidate.to);
            candidate.control.id = document.allocateId();
            document.controls.push_back(std::move(candidate.control));
        }
        if (droppedControls)
            warn(warnings, "Some content controls were removed; their text is kept.");
        bool droppedRegions = false;
        for (auto &[key, region] : regionInfo) {
            const auto range = resolveRange(key);
            if (!range || document.editableRegions.size() >= 100000) {
                droppedRegions = true;
                continue;
            }
            region.id = document.allocateId();
            region.start = range->first;
            region.end = range->second;
            document.editableRegions.push_back(region);
        }
        if (droppedRegions)
            warn(warnings, "Some editable regions without a marked range were omitted.");
    }
    // Bookmarks from their marks: a range, or a place where start and end meet. Word's names
    // are unique; a repeated or unusable name, or one without a start, is left out.
    if (!bookmarkNames.empty()) {
        std::map<std::string, std::pair<std::optional<Anchor>, std::optional<Anchor>>> ranges;
        for (const auto &mark : commentMarks)
            if (mark.id.starts_with("\1b")) {
                auto &range = ranges[mark.id];
                auto &slot = mark.start ? range.first : range.second;
                if (!slot)
                    slot = Anchor{mark.paragraph, mark.offset,
                                  mark.start ? Affinity::Before : Affinity::After};
            }
        std::set<std::string> names, keys;
        bool dropped = false;
        for (const auto &[key, name] : bookmarkNames) {
            const auto found = ranges.find(key);
            bool usable = keys.insert(key).second && found != ranges.end() &&
                          found->second.first && names.insert(name).second &&
                          document.bookmarks.size() < 100000;
            try {
                validateBookmarkName(name);
            } catch (const std::exception &) {
                usable = false;
            }
            if (!usable) {
                dropped = true;
                continue;
            }
            auto start = snap(*found->second.first);
            std::optional<Anchor> end;
            if (found->second.second)
                end = snap(*found->second.second);
            const auto from = document.resolve(start);
            const auto to = end ? document.resolve(*end) : from;
            if (!from || !to) {
                dropped = true;
                continue;
            }
            Bookmark bookmark{document.allocateId(), name, start, std::nullopt};
            if (*from < *to)
                bookmark.end = end; // a range; otherwise a place
            else
                bookmark.anchor.affinity = Affinity::After;
            document.bookmarks.push_back(std::move(bookmark));
        }
        if (dropped)
            warn(warnings, "Bookmarks without a name or a place in the text were left out.");
    }
    for (std::size_t i = 0; i + 1 < document.paragraphs.size(); ++i) {
        const auto &p = document.paragraphs[i], &next = document.paragraphs[i + 1];
        if (p.keepWithNext && p.cell != next.cell && (p.cell || next.cell))
            warn(warnings, "Keep with next across table boundaries is preserved, but not laid out.");
    }
    document.preserved = preservePackage(parts, main, warnings, opaqueContent, macroPackage.has_value());
    // Style and default properties Wordforge does not read, kept for saving.
    if (keepStyleProperties) {
        pugi::xml_document kept;
        auto keptRoot = kept.append_child("styleProperties");
        const auto stylesRoot = styles.document_element();
        // Sorted, so the kept bytes are the same after saving and reopening.
        std::map<std::string, std::string> declarations;
        for (auto attribute : stylesRoot.attributes())
            if (std::string_view(attribute.name()).starts_with("xmlns") ||
                local(attribute.name()) == "Ignorable")
                declarations[attribute.name()] = attribute.value();
        for (const auto &[name, value] : declarations)
            keptRoot.append_attribute(name.c_str()) = value.c_str();
        bool any = false;
        auto copy = [&](pugi::xml_node from, pugi::xml_node owner, const char *name, bool run) {
            pugi::xml_node into;
            for (auto node : from.children())
                if (node.type() == pugi::node_element && keptProperty(node, run)) {
                    if (!into)
                        into = owner.append_child(name);
                    into.append_copy(node);
                    any = true;
                }
        };
        auto addOwner = [&](const char *name, pugi::xml_node pPr, pugi::xml_node rPr,
                            const std::string &id) {
            auto owner = keptRoot.append_child(name);
            if (!id.empty())
                owner.append_attribute("id") = id.c_str();
            copy(pPr, owner, "pPr", false);
            copy(rPr, owner, "rPr", true);
            if (!owner.first_child())
                keptRoot.remove_child(owner);
        };
        const auto defaults = child(stylesRoot, "docDefaults");
        addOwner("docDefaults", child(child(defaults, "pPrDefault"), "pPr"),
                 child(child(defaults, "rPrDefault"), "rPr"), {});
        for (auto node : stylesRoot.children())
            if (is(node, "style") &&
                (attr(node, "type") == "paragraph" || attr(node, "type") == "character"))
                addOwner("style", child(node, "pPr"), child(node, "rPr"), attr(node, "styleId"));
        if (any) {
            auto package = document.preserved
                               ? std::make_shared<PreservedPackage>(*document.preserved)
                               : std::make_shared<PreservedPackage>();
            package->parts.push_back({keptStylesPath, "application/xml", saved(kept)});
            try {
                validatePreserved(*package);
                document.preserved = std::move(package);
            } catch (const std::invalid_argument &) {
                warn(warnings, "Some style options could not be kept.");
            }
        }
    }
    // Read settings that affect editing; retain the original package bytes.
    if (document.preserved)
        for (const auto &part : document.preserved->parts)
            if (part.contentType ==
                "application/vnd.openxmlformats-officedocument.wordprocessingml.settings+xml") {
                pugi::xml_document settings;
                if (settings.load_buffer(part.data.data(), part.data.size()))
                    for (auto node : settings.document_element().children())
                        if (is(node, "trackRevisions"))
                            document.trackChanges = attr(node, "val") != "false" &&
                                                    attr(node, "val") != "0" &&
                                                    attr(node, "val") != "off";
                        else if (is(node, "evenAndOddHeaders"))
                            document.page.differentOddEven = enabled(node);
                        else if (is(node, "documentProtection"))
                            document.protection = protectionOf(settings.document_element());
                        else if (is(node, "defaultTabStop") && twips(attr(node, "val")) != 720)
                            warn(warnings, "The custom default tab interval is preserved, but "
                                           "Wordforge displays automatic tabs every 36 points.");
            }
    // Changes in a document protected for tracked changes are always tracked.
    if (document.protection.mode == ProtectionMode::TrackedChanges)
        document.trackChanges = true;
    // Word ignores even-page headers unless the settings ask for them.
    if (!document.page.differentOddEven)
        document.page.evenHeader = document.page.evenFooter = {};
    // and first-page headers unless the section has a title page.
    if (!document.page.differentFirstPage)
        document.page.firstHeader = document.page.firstFooter = {};
    validateDocument(document);
    if (macroPackage)
        warn(warnings, "Wordforge keeps macros as inert data in the original file format. "
                       "Only an unchanged copy or a guarded plain-text edit can be saved.");
    else if (hasMacroParts)
        warn(warnings, "The file declares macro data without a macro-enabled main part. "
                       "The original package cannot be saved.");
    if (opaqueContent || hasMacroParts || macroPackage) {
        // opc::read verified paths, duplicates, checksums, count and package/expansion
        // limits before these bytes became eligible for exact no-edit roundtrip.
        document.pruneUnusedImages();
        document.docxSource = std::make_shared<const DocxSource>(
            DocxSource{bytes, document, sourceSafeToExport && (!hasMacroParts || macroPackage), macroPackage});
    }
    return result;
}
namespace {
// libzip rewrites only this entry; unmodified payloads, relationship parts and
// entry metadata remain in the original archive rather than being regenerated.
std::string replaceSourcePart(const std::string &bytes, const std::string &path,
                              const std::string &replacement) {
    using Source = std::unique_ptr<zip_source_t, decltype(&zip_source_free)>;
    using Archive = std::unique_ptr<zip_t, decltype(&zip_discard)>;
    Source source(zip_source_buffer_create(bytes.data(), bytes.size(), 0, nullptr), &zip_source_free);
    if (!source) throw std::runtime_error("Cannot allocate preserved DOCX package");
    Archive archive(zip_open_from_source(source.get(), 0, nullptr), &zip_discard);
    if (!archive) throw std::runtime_error("Cannot reopen preserved DOCX package");
    auto *raw = source.release(); // archive now owns it
    zip_source_keep(raw);
    Source result(raw, &zip_source_free);
    Source entry(zip_source_buffer(archive.get(), replacement.data(), replacement.size(), 0),
                 &zip_source_free);
    if (!entry || zip_file_add(archive.get(), path.c_str(), entry.get(), ZIP_FL_OVERWRITE) < 0)
        throw std::runtime_error("Cannot update preserved DOCX text");
    entry.release();
    if (zip_close(archive.get())) throw std::runtime_error("Cannot finish preserved DOCX package");
    archive.release();
    if (zip_source_open(result.get()) || zip_source_seek(result.get(), 0, SEEK_END))
        throw std::runtime_error("Cannot read preserved DOCX package");
    const auto size = zip_source_tell(result.get());
    if (size < 0 || size > static_cast<zip_int64_t>(maxPreservedBytes) ||
        zip_source_seek(result.get(), 0, SEEK_SET))
        throw std::runtime_error("Preserved DOCX exceeds package limits");
    std::string output(static_cast<std::size_t>(size), '\0');
    std::size_t offset = 0;
    while (offset < output.size()) {
        const auto count = zip_source_read(result.get(), output.data() + offset, output.size() - offset);
        if (count <= 0) throw std::runtime_error("Cannot read updated DOCX package");
        offset += static_cast<std::size_t>(count);
    }
    zip_source_close(result.get());
    return output;
}
std::optional<std::string> preservedTextEdit(const Document &document, const DocxSource &source) {
    const auto &baseline = source.baseline;
    if (document.paragraphs.size() != baseline.paragraphs.size()) return {};
    const Run *before = nullptr, *after = nullptr;
    auto restored = document;
    for (std::size_t p = 0; p < document.paragraphs.size(); ++p) {
        const auto &oldRuns = baseline.paragraphs[p].runs;
        const auto &newRuns = document.paragraphs[p].runs;
        if (oldRuns.size() != newRuns.size()) return {};
        for (std::size_t r = 0; r < newRuns.size(); ++r)
            if (oldRuns[r].text() != newRuns[r].text()) {
                if (before || oldRuns[r].atom() || newRuns[r].atom() || oldRuns[r].tracked() ||
                    newRuns[r].tracked() || !oldRuns[r].link.empty() || !newRuns[r].link.empty())
                    return {};
                before = &oldRuns[r];
                after = &newRuns[r];
                auto originalText = newRuns[r].slice(0, 0);
                originalText.appendText(before->text());
                restored.paragraphs.edit(p).runs[r] = std::move(originalText);
            }
    }
    if (!before || before->text().empty() || after->text().empty() ||
        after->text().find_first_of(u"\t\r\n") != std::u16string::npos ||
        !unchangedDocxModel(restored, baseline)) return {};
    const auto parts = opc::read(source.bytes);
    for (const auto &relation : relationshipsOf(parts, ""))
        if (relation.type.ends_with("/digital-signature/origin"))
            return {};
    const auto main = relationship(parts, "", "officeDocument");
    auto originalXml = parts.at(main);
    // Byte offsets below are only valid for an original UTF-8 XML part.
    if (originalXml.find('\0') != std::string::npos) return {};
    auto tree = xml(originalXml);
    pugi::xml_node match;
    const auto oldText = utf8(before->text());
    for (auto found : tree.select_nodes("//*[local-name()='t']")) {
        auto node = found.node();
        if (is(node, "t") && node.text().get() == oldText) {
            if (match) return {}; // includes duplicates hidden inside opaque siblings
            match = node;
        }
    }
    if (!match || !is(match.parent(), "r") || !is(match.parent().parent(), "p") ||
        !is(match.parent().parent().parent(), "body") ||
        match.first_child().type() != pugi::node_pcdata || match.first_child().next_sibling()) return {};
    for (auto child : match.parent().children())
        if (child != match && child.type() == pugi::node_element) return {};
    for (auto attribute : match.attributes())
        if (std::string_view(attribute.name()) != "xml:space" ||
            std::string_view(attribute.value()) != "preserve") return {};
    if (!match.attribute("xml:space") &&
        (after->text().front() == u' ' || after->text().back() == u' ')) return {};
    const auto nodeOffset = match.offset_debug();
    if (nodeOffset <= 0) return {};
    auto opening = static_cast<std::size_t>(nodeOffset);
    if (originalXml[opening] != '<') {
        if (originalXml[opening - 1] != '<') return {};
        --opening;
    }
    const auto start = originalXml.find('>', opening);
    const auto end = originalXml.find('<', start + 1);
    if (start == std::string::npos || end == std::string::npos ||
        originalXml.compare(end, std::string("</").size() + std::string(match.name()).size() + 1,
                            std::string("</") + match.name() + ">") != 0) return {};
    std::string escaped;
    for (char ch : utf8(after->text()))
        if (ch == '&') escaped += "&amp;";
        else if (ch == '<') escaped += "&lt;";
        else if (ch == '>') escaped += "&gt;";
        else escaped += ch;
    originalXml.replace(start + 1, end - start - 1, escaped);
    auto candidate = replaceSourcePart(source.bytes, main, originalXml);
    // Re-import with the ordinary limits/security checks. Any mapping, style,
    // anchor or resource mismatch keeps the edit guarded (including codec cases).
    const auto reparsed = parseDocx(candidate);
    if (!unchangedDocxModel(document, reparsed.document)) return {};
    return candidate;
}
} // namespace
std::optional<WordMacroPackage> wordMacroPackage(const Document &document) {
    return document.docxSource ? document.docxSource->macroPackage : std::nullopt;
}

std::string serializeDocx(const Document &document, std::optional<WordMacroPackage> macroPackage) {
    validateDocument(document);
    if (wordMacroPackage(document) != macroPackage)
        throw std::runtime_error("Macro-enabled Word packages can only be saved in their original format.");
    if (document.docxSource) {
        if (!document.docxSource->safeToExport)
            throw std::runtime_error("Cannot return original Word bytes containing undeclared macros or "
                                     "link targets rejected during import.");
        if (unchangedDocxModel(document, document.docxSource->baseline))
            return document.docxSource->bytes;
        if (auto edited = preservedTextEdit(document, *document.docxSource)) return *edited;
        throw std::runtime_error("Cannot preserve unsupported content for this DOCX edit. "
                                 "Only one uniquely mapped plain text span can be changed; "
                                 "undo other edits to save safely.");
    }
    themeFonts = {};
    if (document.preserved)
        for (const auto &link : document.preserved->relationships)
            if (!link.package && link.type.ends_with("/theme"))
                for (const auto &part : document.preserved->parts)
                    if (part.path == link.target)
                        themeFonts = readThemeFonts(part.data);
    pugi::xml_document content;
    auto root = content.append_child("w:document");
    root.append_attribute("xmlns:w") = wordNs;
    root.append_attribute("xmlns:r") =
        "http://schemas.openxmlformats.org/officeDocument/2006/relationships";
    root.append_attribute("xmlns:wp") =
        "http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing";
    root.append_attribute("xmlns:a") = "http://schemas.openxmlformats.org/drawingml/2006/main";
    root.append_attribute("xmlns:pic") = "http://schemas.openxmlformats.org/drawingml/2006/picture";
    root.append_attribute("xmlns:m") = mathNs;
    unsigned long long drawingId = 0;
    unsigned long long changeId = 0; // w:ins / w:del identifiers
    std::set<std::uint64_t> imageIds;
    std::map<std::string, std::string> linkIds; // external link target -> relationship id
    auto body = element(root, "body");
    pugi::xml_document numbers;
    auto numRoot = numbers.append_child("w:numbering");
    numRoot.append_attribute("xmlns:w") = wordNs;
    // Abstract lists 0 and 1 are Wordforge's own bullets and numbers; then one per list
    // definition, each with a single instance (numId 1, 2...) so its paragraphs are
    // numbered together as they are here.
    auto writeLevels = [&](pugi::xml_node abstract, auto levelAt) {
        static const char *names[] = {"decimal",    "lowerLetter", "upperLetter", "lowerRoman",
                                      "upperRoman", "bullet",      "none"};
        property(abstract, "multiLevelType", std::string("hybridMultilevel"));
        for (std::size_t n = 0; n < listLevels; ++n) {
            const ListLevel value = levelAt(n);
            auto level = element(abstract, "lvl");
            set(level, "ilvl", static_cast<double>(n));
            property(level, "start", value.start);
            property(level, "numFmt", std::string(names[static_cast<int>(value.format)]));
            property(level, "lvlText", utf8(value.text));
            property(level, "lvlJc", std::string("left"));
            auto indent = element(element(level, "pPr"), "ind");
            set(indent, "left", 360.0 * static_cast<double>(n + 1));
            set(indent, "hanging", 360);
        }
    };
    for (int kind = 0; kind < 2; ++kind) {
        auto abstract = element(numRoot, "abstractNum");
        set(abstract, "abstractNumId", kind);
        writeLevels(abstract, [kind](std::size_t n) {
            return builtinListLevel(kind ? ListKind::Decimal : ListKind::Bullet, n);
        });
    }
    std::map<std::uint64_t, int> listNums; // ListDefinition id -> numId
    for (std::size_t k = 0; k < document.lists.size(); ++k) {
        auto abstract = element(numRoot, "abstractNum");
        set(abstract, "abstractNumId", static_cast<double>(k + 2));
        const auto &definition = document.lists[k];
        writeLevels(abstract, [&](std::size_t n) { return definition.levels[n]; });
        listNums[definition.id] = static_cast<int>(k + 1);
    }
    std::vector<std::pair<int, int>> listInstances; // numId, abstractNumId (written last)
    for (std::size_t k = 0; k < document.lists.size(); ++k)
        listInstances.emplace_back(static_cast<int>(k + 1), static_cast<int>(k + 2));
    int numId = static_cast<int>(document.lists.size());
    // Wordforge's own lists restart outside a list and in each table cell; until then
    // each kind continues its current instance.
    std::array<int, 2> ownNum{};
    std::map<std::uint64_t, const Table *> tables;
    for (const auto &table : document.tables)
        tables.emplace(table.id, &table);
    std::vector<std::uint64_t> footnoteOrder; // footnote ids in reference order
    std::vector<std::uint64_t> endnoteOrder;
    // Comment range markers by paragraph index: (offset, end?, exported id).
    struct Marker {
        std::size_t offset;
        bool end;
        std::size_t id; // a comment's number, or a field's index in `exportedFields`
        bool field = false;
        bool empty = false; // a field with no result: written whole at its start
        bool bookmark = false; // id: the bookmark's index in document.bookmarks
        bool control = false;  // id: the control's index in exportedControls
        bool region = false;   // id: the editable region's index in document.editableRegions
    };
    // Content controls with their text (for the chosen list item).
    std::vector<std::pair<const ContentControl *, std::u16string>> exportedControls;
    // Controls around whole paragraphs (and tables), by the paragraph they start at; and
    // controls around paragraphs in one table cell.
    struct BlockOpen {
        std::size_t end, index;
        std::optional<TableCell> cell; // null for the body
    };
    std::map<std::size_t, std::vector<BlockOpen>> blockOpens; // by the paragraph they start at
    const auto bookmarkNames = wordBookmarkNames(document.bookmarks);
    // A table or cell border side: a line in its style, or nil for none.
    auto writeBorder = [](pugi::xml_node border, const TableBorder &line) {
        if (line.width <= 0) {
            set(border, "val", std::string("nil"));
            return;
        }
        static constexpr const char *styles[] = {"single", "dashed", "dotted", "double"};
        set(border, "val", std::string(styles[static_cast<int>(line.style)]));
        // Eighths of a point (each line's, for a double border); Word accepts 2 to 96.
        const double lines = line.style == BorderStyle::Double ? 3 : 1;
        set(border, "sz", std::clamp(std::round(line.width / lines * 8), 2.0, 96.0));
        set(border, "color", hex(line.color));
    };
    std::vector<const Field *> exportedFields; // in nesting order: outer before inner
    std::vector<pugi::xml_node> fieldParents;  // where each field's begin was written
    std::map<std::size_t, std::vector<Marker>> markers;
    std::vector<const Comment *> exportedComments;
    {
        // Empty covered cells of merged table cells are not written; neither are comments
        // anchored there.
        auto written = [&](std::size_t index) {
            const auto &p = document.paragraphs[index];
            if (!p.cell || !p.text().empty())
                return true;
            for (const auto &table : document.tables)
                if (table.id == p.cell->tableId)
                    if (const auto *merge = table.mergeAt(p.cell->row, p.cell->column))
                        return merge->row == p.cell->row && merge->column == p.cell->column;
            return true;
        };
        for (const auto &comment : document.comments) {
            const auto start = document.resolve(comment.start), end = document.resolve(comment.end);
            if (!start || !end || !written(start->paragraph) || !written(end->paragraph))
                continue;
            const auto id = exportedComments.size();
            exportedComments.push_back(&comment);
            markers[start->paragraph].push_back({start->offset, false, id});
            markers[end->paragraph].push_back({end->offset, true, id});
        }
        // Fields: begin, instruction and separator at the start of the result, end after it.
        std::vector<std::tuple<Position, Position, const Field *>> fields;
        for (const auto &field : document.fields) {
            const auto start = document.resolve(field.start), end = document.resolve(field.end);
            if (start && end && written(start->paragraph) && written(end->paragraph))
                fields.emplace_back(*start, *end, &field);
        }
        std::stable_sort(fields.begin(), fields.end(), [](const auto &a, const auto &b) {
            return std::get<0>(a) < std::get<0>(b) ||
                   (std::get<0>(a) == std::get<0>(b) && std::get<1>(b) < std::get<1>(a));
        });
        for (const auto &[start, end, field] : fields) {
            const auto id = exportedFields.size();
            exportedFields.push_back(field);
            fieldParents.emplace_back();
            const bool empty = start == end;
            markers[start.paragraph].push_back({start.offset, false, id, true, empty});
            if (!empty)
                markers[end.paragraph].push_back({end.offset, true, id, true});
        }
        // Content controls: inside one paragraph as inline controls; around whole paragraphs
        // (a table only whole) as block controls, in the body or in one table cell.
        {
            struct Placed {
                Position from, to;
                const ContentControl *control;
            };
            std::vector<Placed> placed;
            for (const auto &control : document.controls) {
                const auto from = document.resolve(control.start), to = document.resolve(control.end);
                if (from && to && written(from->paragraph) && written(to->paragraph))
                    placed.push_back({*from, *to, &control});
            }
            std::stable_sort(placed.begin(), placed.end(), [](const Placed &a, const Placed &b) {
                return a.from < b.from || (a.from == b.from && b.to < a.to);
            });
            // The innermost cell (or the body) holding both paragraphs.
            auto holder = [&](const Paragraph &a, const Paragraph &b) {
                auto cell = a.cell;
                while (cell && cellWithin(document, b, cell->tableId) != cell)
                    cell = tables.at(cell->tableId)->parent;
                return cell;
            };
            // Whether paragraph `index` starts (or ends) a table directly in `cell`, or is the
            // cell's own.
            auto edge = [&](std::size_t index, const std::optional<TableCell> &cell, bool start) {
                const auto &p = document.paragraphs[index];
                if (p.cell == cell)
                    return true;
                auto id = p.cell->tableId;
                while (tables.at(id)->parent != cell)
                    id = tables.at(id)->parent->tableId;
                if (start ? index == 0 : index + 1 == document.paragraphs.size())
                    return true;
                return !cellWithin(document, document.paragraphs[start ? index - 1 : index + 1], id);
            };
            for (const auto &[from, to, control] : placed) {
                const auto &first = document.paragraphs[from.paragraph], &last = document.paragraphs[to.paragraph];
                const bool whole = from.offset == 0 && to.offset == last.text().size();
                std::u16string text;
                if (from.paragraph == to.paragraph)
                    text = first.text().substr(from.offset, to.offset - from.offset);
                const auto index = exportedControls.size();
                if (from.paragraph == to.paragraph && !(control->block && whole)) {
                    exportedControls.emplace_back(control, text);
                    const bool empty = from == to;
                    markers[from.paragraph].push_back({from.offset, false, index, false, empty, false, true});
                    if (!empty)
                        markers[to.paragraph].push_back({to.offset, true, index, false, false, false, true});
                    continue;
                }
                // Around paragraphs: in one cell, or in the body around whole tables.
                const auto within = holder(first, last);
                if (!edge(from.paragraph, within, true) || !edge(to.paragraph, within, false))
                    continue; // starts or ends inside a table: not written
                exportedControls.emplace_back(control, text);
                blockOpens[from.paragraph].push_back({to.paragraph, index, within});
            }
        }
        // Editable regions: w:permStart and w:permEnd.
        for (std::size_t n = 0; n < document.editableRegions.size(); ++n) {
            const auto &region = document.editableRegions[n];
            const auto start = document.resolve(region.start), end = document.resolve(region.end);
            if (!start || !end || !written(start->paragraph) || !written(end->paragraph))
                continue;
            markers[start->paragraph].push_back({start->offset, false, n, false, false, false, false, true});
            markers[end->paragraph].push_back({end->offset, true, n, false, false, false, false, true});
        }
        // Bookmarks: a place is written as a start and an end together.
        for (std::size_t n = 0; n < document.bookmarks.size(); ++n) {
            const auto &bookmark = document.bookmarks[n];
            const auto start = document.resolve(bookmark.anchor);
            const auto end = bookmark.end ? document.resolve(*bookmark.end) : start;
            if (!start || !end || !written(start->paragraph) || !written(end->paragraph))
                continue;
            const bool place = *start == *end;
            markers[start->paragraph].push_back({start->offset, false, n, false, place, true});
            if (!place)
                markers[end->paragraph].push_back({end->offset, true, n, false, false, true});
        }
        // At one offset: field ends (inner first), bookmark ends, comment starts, bookmark
        // starts, field starts (outer first), comment ends.
        for (auto &[index, list] : markers)
            std::stable_sort(list.begin(), list.end(), [](const Marker &a, const Marker &b) {
                if (a.offset != b.offset)
                    return a.offset < b.offset;
                auto phase = [](const Marker &m) {
                    return m.control    ? (m.end ? -1 : 6)
                           : m.region   ? (m.end ? 1 : 3)
                           : m.field    ? (m.end ? 0 : 4)
                           : m.bookmark ? (m.end ? 1 : 3)
                                        : (m.end ? 5 : 2);
                };
                if (phase(a) != phase(b))
                    return phase(a) < phase(b);
                if (a.control)
                    return a.end ? a.id > b.id : a.id < b.id; // inner ends first, outer starts first
                return a.field && (a.end ? a.id > b.id : a.id < b.id);
            });
    }
    // A section's sectPr: header/footer references (paragraph sections name the parts the
    // final section creates), how it starts, size, margins, columns and first-page setting.
    bool previousContinuous = false; // how the section being written starts
    bool wroteSection = false;
    // A picture in run `r`; `ids` collects the images its part has to name.
    const auto writeDrawing = [&](pugi::xml_node r, const InlineImage &value,
                                  std::set<std::uint64_t> &ids) {
        const auto *image = &value;
        ids.insert(image->resourceId);
        const auto width =
            static_cast<unsigned long long>(std::llround(image->width * 12700));
        const auto height =
            static_cast<unsigned long long>(std::llround(image->height * 12700));
        const auto name = "Picture " + std::to_string(++drawingId);
        auto inlinePicture = element(r, "drawing").append_child(image->floating ? "wp:anchor" : "wp:inline");
        const auto emu = [](double points) { return static_cast<long long>(std::llround(points * 12700)); };
        if (const auto &f = image->floating) {
            inlinePicture.append_attribute("distT") = emu(f->distanceTop);
            inlinePicture.append_attribute("distB") = emu(f->distanceBottom);
            inlinePicture.append_attribute("distL") = emu(f->distanceLeft);
            inlinePicture.append_attribute("distR") = emu(f->distanceRight);
            inlinePicture.append_attribute("simplePos") = "0";
            inlinePicture.append_attribute("relativeHeight") = f->relativeHeight;
            inlinePicture.append_attribute("behindDoc") = f->behindText;
            inlinePicture.append_attribute("locked") = f->locked;
            inlinePicture.append_attribute("layoutInCell") = f->layoutInCell;
            inlinePicture.append_attribute("allowOverlap") = f->allowOverlap;
            auto simple = inlinePicture.append_child("wp:simplePos");
            simple.append_attribute("x") = 0;
            simple.append_attribute("y") = 0;
            const char *horizontal[] = {"page", "margin", "column"};
            const char *vertical[] = {"page", "margin", "paragraph"};
            auto h = inlinePicture.append_child("wp:positionH");
            h.append_attribute("relativeFrom") = horizontal[static_cast<unsigned>(f->horizontal)];
            h.append_child("wp:posOffset").text() = emu(f->x);
            auto v = inlinePicture.append_child("wp:positionV");
            v.append_attribute("relativeFrom") = vertical[static_cast<unsigned>(f->vertical)];
            v.append_child("wp:posOffset").text() = emu(f->y);
        } else
            for (const auto *side : {"distT", "distB", "distL", "distR"})
                inlinePicture.append_attribute(side) = 0;
        auto extent = inlinePicture.append_child("wp:extent");
        extent.append_attribute("cx") = width;
        extent.append_attribute("cy") = height;
        if (const auto &f = image->floating) {
            auto wrap = inlinePicture.append_child(f->wrap == ImageWrap::None ? "wp:wrapNone" :
                f->wrap == ImageWrap::TopBottom ? "wp:wrapTopAndBottom" : "wp:wrapSquare");
            if (f->wrap == ImageWrap::Square) wrap.append_attribute("wrapText") = "bothSides";
        }
        auto properties = inlinePicture.append_child("wp:docPr");
        properties.append_attribute("id") = drawingId;
        properties.append_attribute("name") = name.c_str();
        properties.append_attribute("descr") = image->description.c_str();
        auto locks = inlinePicture.append_child("wp:cNvGraphicFramePr")
                         .append_child("a:graphicFrameLocks");
        locks.append_attribute("noChangeAspect") = 1;
        auto data = inlinePicture.append_child("a:graphic").append_child("a:graphicData");
        data.append_attribute("uri") =
            "http://schemas.openxmlformats.org/drawingml/2006/picture";
        auto picture = data.append_child("pic:pic");
        auto nonVisual = picture.append_child("pic:nvPicPr");
        auto pictureProperties = nonVisual.append_child("pic:cNvPr");
        pictureProperties.append_attribute("id") = drawingId;
        pictureProperties.append_attribute("name") = name.c_str();
        pictureProperties.append_attribute("descr") = image->description.c_str();
        nonVisual.append_child("pic:cNvPicPr");
        auto fill = picture.append_child("pic:blipFill");
        fill.append_child("a:blip").append_attribute("r:embed") =
            ("image" + std::to_string(image->resourceId)).c_str();
        fill.append_child("a:stretch").append_child("a:fillRect");
        auto shape = picture.append_child("pic:spPr");
        auto transform = shape.append_child("a:xfrm");
        auto offset = transform.append_child("a:off");
        offset.append_attribute("x") = 0;
        offset.append_attribute("y") = 0;
        auto dimensions = transform.append_child("a:ext");
        dimensions.append_attribute("cx") = width;
        dimensions.append_attribute("cy") = height;
        auto geometry = shape.append_child("a:prstGeom");
        geometry.append_attribute("prst") = "rect";
        geometry.append_child("a:avLst");
    };
    const auto writeMargins = [&](pugi::xml_node margins, const CellPadding &padding) {
        for (const auto &[name, points] :
             {std::pair{"top", padding.top}, {"left", padding.left},
              {"bottom", padding.bottom}, {"right", padding.right}}) {
            auto margin = element(margins, name);
            set(margin, "w", points * 20);
            set(margin, "type", std::string("dxa"));
        }
    };
    // The tables being written, each in a cell of the one before it.
    struct OpenTable {
        const Table *table = nullptr;
        std::optional<TableCell> cell; // being written
        pugi::xml_node tableNode, rowNode, cellNode;
        std::vector<double> edges;
        std::map<std::pair<std::size_t, std::size_t>, pugi::xml_node> anchors;
        pugi::xml_node cellOwner, cellTarget; // the tc, and its innermost open control
        std::vector<std::size_t> cellControls;
    };
    using TableIndex = std::map<std::uint64_t, const Table *>;
    // Opens and closes tables, rows and cells up to the one paragraph `paragraphIndex` of
    // `document` (the document or a header) is in, writing outermost tables to `parent`.
    // Returns where the paragraph goes: `parent` outside tables, nothing when it is an empty
    // paragraph of a cell covered by a merged one.
    const auto enterCells = [&](const Document &document, const TableIndex &tables,
                                std::vector<OpenTable> &openTables, std::size_t paragraphIndex,
                                double contentWidth, pugi::xml_node parent, const auto &newCell,
                                const auto &openControls) {
        const auto &paragraph = document.paragraphs[paragraphIndex];
        std::vector<TableCell> cells; // the paragraph's, from the outermost table inwards
        for (auto cell = paragraph.cell; cell; cell = tables.at(cell->tableId)->parent)
            cells.insert(cells.begin(), *cell);
        while (openTables.size() > cells.size() ||
               (!openTables.empty() &&
                openTables.back().table->id != cells[openTables.size() - 1].tableId))
            openTables.pop_back();
        for (std::size_t level = 0; level < cells.size(); ++level) {
            const auto &cell = cells[level];
            if (openTables.size() == level) {
                OpenTable opened;
                opened.table = tables.at(cell.tableId);
                const auto &table = *opened.table;
                opened.tableNode = element(parent, "tbl");
                auto &tableNode = opened.tableNode;
                auto properties = element(tableNode, "tblPr");
                const auto points =
                    tableWidth(document, table.id, contentWidth);
                const auto width = points * 20;
                opened.edges = columnEdges(table, points);
                const auto &edges = opened.edges;
                auto tableWidth = element(properties, "tblW");
                set(tableWidth, "w", width);
                set(tableWidth, "type", std::string("dxa"));
                auto borders = element(properties, "tblBorders");
                for (const auto *side : {"top", "left", "bottom", "right", "insideH", "insideV"})
                    writeBorder(element(borders, side), table.border);
                set(element(properties, "tblLayout"), "type", std::string("fixed"));
                writeMargins(element(properties, "tblCellMar"), table.padding);
                auto grid = element(tableNode, "tblGrid");
                for (std::size_t column = 0; column < table.columns; ++column)
                    set(element(grid, "gridCol"), "w", (edges[column + 1] - edges[column]) * 20);
                openTables.push_back(std::move(opened));
            }
            auto &[tablePointer, openCell, tableNode, rowNode, cellNode, edges, anchors, cellOwner,
                   cellTarget, cellControls] = openTables[level];
            const auto &table = *tablePointer;
            const auto *merge = table.mergeAt(cell.row, cell.column);
            const bool anchor = !merge || (merge->row == cell.row && merge->column == cell.column);
            if (openCell != cell) {
                if (!cell.column) {
                    rowNode = element(tableNode, "tr");
                    auto rowProperties = element(rowNode, "trPr");
                    if (!table.rowCantSplit.empty() && table.rowCantSplit[cell.row])
                        element(rowProperties, "cantSplit");
                    if (cell.row < table.headerRows)
                        element(rowProperties, "tblHeader");
                    auto height = table.rowHeights.empty() ? RowHeight{} : table.rowHeights[cell.row];
                    if (height.rule != RowHeightRule::Exact && table.minimumRowHeight > 0 &&
                        (height.rule == RowHeightRule::Auto || height.points < table.minimumRowHeight))
                        height = {RowHeightRule::AtLeast, table.minimumRowHeight};
                    auto heightNode = element(rowProperties, "trHeight");
                    set(heightNode, "val", height.points * 20);
                    set(heightNode, "hRule", std::string(height.rule == RowHeightRule::Exact ? "exact" :
                        height.rule == RowHeightRule::AtLeast ? "atLeast" : "auto"));
                }
                // A tc for each anchor and for the first column of a merge's later rows
                // (a vMerge continuation); cells covered across are spanned by gridSpan.
                if (anchor || merge->column == cell.column) {
                    cellNode = element(rowNode, "tc");
                    auto properties = element(cellNode, "tcPr");
                    const auto span = merge ? merge->columns : 1;
                    auto width = element(properties, "tcW");
                    set(width, "w", (edges[cell.column + span] - edges[cell.column]) * 20);
                    set(width, "type", std::string("dxa"));
                    if (span > 1)
                        property(properties, "gridSpan", static_cast<double>(span));
                    if (merge && merge->rows > 1) {
                        auto vertical = element(properties, "vMerge");
                        if (anchor)
                            set(vertical, "val", std::string("restart"));
                    }
                    // The cell's own sides (a merged cell's, on each of its parts).
                    const auto ownRow = merge ? merge->row : cell.row,
                               ownColumn = merge ? merge->column : cell.column;
                    pugi::xml_node cellBorders;
                    static constexpr const char *sideNames[] = {"top",    "right", "bottom",
                                                                "left",   "tl2br", "tr2bl"};
                    // the schema's order: top, left, bottom, right, then the diagonals
                    for (int side : {0, 3, 2, 1, 4, 5}) {
                        const auto *own =
                            table.ownBorder(ownRow, ownColumn, static_cast<CellSide>(side));
                        if (!own)
                            continue;
                        if (!cellBorders)
                            cellBorders = element(properties, "tcBorders");
                        writeBorder(element(cellBorders, sideNames[side]), *own);
                    }
                    if (const auto fill = merge ? table.fillAt(merge->row, merge->column)
                                                : table.fillAt(cell.row, cell.column)) {
                        auto shading = element(properties, "shd");
                        set(shading, "val", std::string("clear"));
                        set(shading, "color", std::string("auto"));
                        set(shading, "fill", hex(fill));
                    }
                    const auto padding = table.paddingAt(ownRow, ownColumn);
                    if (padding != table.padding)
                        writeMargins(element(properties, "tcMar"), padding);
                    const auto alignment = table.alignmentAt(ownRow, ownColumn);
                    property(properties, "vAlign", std::string(alignment == CellVerticalAlignment::Center ?
                        "center" : alignment == CellVerticalAlignment::Bottom ? "bottom" : "top"));
                    if (anchor)
                        anchors[{cell.row, cell.column}] = cellNode;
                    else
                        element(cellNode, "p"); // Word requires a paragraph in every cell
                }
                newCell();
                openCell = cell;
            }
            if (!anchor) {
                // Content typed into a covered cell is shown in, and saved to, the merged cell.
                // An empty paragraph there is only written to follow a nested table.
                if (level + 1 == cells.size() && paragraph.text().empty() &&
                    !(paragraphIndex && document.paragraphs[paragraphIndex - 1].cell != paragraph.cell &&
                      cellWithin(document, document.paragraphs[paragraphIndex - 1], cell.tableId) == cell)) {
                    return pugi::xml_node();
                }
                parent = anchors.at({merge->row, merge->column});
            } else
                parent = cellNode;
            if (parent != cellOwner) {
                cellOwner = cellTarget = parent;
                cellControls.clear();
            }
            openControls(cell, openTables[level]);
            parent = cellTarget;
        }
        return parent;
    };
    // A header or footer as formatted paragraphs, every property written out.
    const auto contentPart = [&](bool header, const BandContent &content, double width,
                                 std::set<std::uint64_t> &ids) {
        pugi::xml_document part;
        auto root = part.append_child(header ? "w:hdr" : "w:ftr");
        for (const auto &[name, uri] :
             {std::pair{"xmlns:w", wordNs},
              {"xmlns:r", "http://schemas.openxmlformats.org/officeDocument/2006/relationships"},
              {"xmlns:wp", "http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing"},
              {"xmlns:a", "http://schemas.openxmlformats.org/drawingml/2006/main"},
              {"xmlns:pic", "http://schemas.openxmlformats.org/drawingml/2006/picture"}})
            root.append_attribute(name) = uri;
        const auto normal = resolveStyle(document.styles, "Normal");
        const auto flag = [](bool on) { return std::string(on ? "1" : "0"); };
        const auto owner = bandDocument(content);
        TableIndex index;
        for (const auto &table : owner.tables)
            index.emplace(table.id, &table);
        std::vector<OpenTable> open;
        for (std::size_t at = 0; at < owner.paragraphs.size(); ++at) {
            const auto &paragraph = owner.paragraphs[at];
            const auto parent = enterCells(owner, index, open, at, width, root, [] {},
                                           [](const TableCell &, OpenTable &) {});
            if (!parent)
                continue;
            auto p = element(parent, "p");
            auto ppr = element(p, "pPr");
            property(ppr, "keepNext", flag(false));
            property(ppr, "keepLines", flag(false));
            property(ppr, "widowControl", flag(paragraph.widowControl));
            auto spacing = pugi::xml_node();
            writeTabs(ppr, paragraph.tabs, normal.paragraph.tabs);
            spacing = element(ppr, "spacing");
            set(spacing, "before", paragraph.spaceBefore * 20);
            set(spacing, "after", paragraph.spaceAfter * 20);
            writeLine(spacing, paragraph);
            writeIndent(element(ppr, "ind"), paragraph);
            property(ppr, "contextualSpacing", flag(paragraph.contextualSpacing));
            property(ppr, "jc", jcValue(paragraph.alignment));
            const auto format = [&](pugi::xml_node rpr, const CharacterStyle &style) {
                writeFonts(rpr, style.family, style.themeFont);
                for (const auto &[name, on] :
                     {std::pair{"b", style.bold}, {"bCs", style.bold}, {"i", style.italic},
                      {"iCs", style.italic}, {"caps", style.caps}, {"smallCaps", style.smallCaps},
                      {"strike", style.strike}})
                    property(rpr, name, flag(on));
                writeColor(rpr, style.color, activeTheme(style.theme, style.color), true);
                property(rpr, "spacing", style.spacing * 20);
                property(rpr, "sz", style.size * 2);
                property(rpr, "szCs", style.size * 2);
                if (!style.highlight)
                    property(rpr, "highlight", std::string("none"));
                property(rpr, "u", underlineName(style.underline, style.underlineStyle));
                if (style.highlight) {
                    auto shading = element(rpr, "shd");
                    set(shading, "val", std::string("clear"));
                    set(shading, "fill", hex(style.highlight));
                }
                property(rpr, "vertAlign", baselineName(style.baseline));
            };
            format(element(ppr, "rPr"), paragraph.runs.back().style);
            for (const auto &run : paragraph.runs) {
                const auto newRun = [&](pugi::xml_node parent) {
                    auto r = element(parent, "r");
                    format(element(r, "rPr"), run.style);
                    return r;
                };
                if (const auto *image = run.image()) {
                    writeDrawing(newRun(p), *image, ids);
                    continue;
                }
                const auto &value = run.text();
                for (std::size_t at = 0; at < value.size();) {
                    const auto next = std::min({value.find(u'\t', at), value.find(u"{PAGE}", at),
                                                value.find(u"{NUMPAGES}", at), value.size()});
                    if (next > at) {
                        auto t = element(newRun(p), "t");
                        t.append_attribute("xml:space") = "preserve";
                        t.text().set(utf8(value.substr(at, next - at)).c_str());
                    }
                    at = next;
                    if (at == value.size())
                        break;
                    if (value[at] == u'\t') {
                        element(newRun(p), "tab");
                        ++at;
                        continue;
                    }
                    const bool page = value.compare(at, 6, u"{PAGE}") == 0;
                    // Not fldSimple: Word drops its formatting when it updates the number.
                    set(element(newRun(p), "fldChar"), "fldCharType", std::string("begin"));
                    auto code = element(newRun(p), "instrText");
                    code.append_attribute("xml:space") = "preserve";
                    code.text().set(page ? " PAGE " : " NUMPAGES ");
                    set(element(newRun(p), "fldChar"), "fldCharType", std::string("separate"));
                    element(newRun(p), "t").text().set("1");
                    set(element(newRun(p), "fldChar"), "fldCharType", std::string("end"));
                    at += page ? 6 : 10;
                }
            }
        }
        return saved(part);
    };
    std::map<std::string, std::set<std::uint64_t>> bandImages; // by part name
    std::vector<std::pair<std::string, std::string>> bandParts; // name, XML
    // Sections with their own headers and footers name a part of their own for each kind;
    // otherwise every section names the document's.
    const bool ownBands = sectionBands(document);
    const bool anyBand = document.page.anyBand() ||
        std::any_of(document.paragraphs.begin(), document.paragraphs.end(), [](const Paragraph &p) {
            return p.sectionBreak && p.sectionBreak->ownBands && p.sectionBreak->page.anyBand();
        });
    std::size_t sectionNumber = 0;
    auto writeSection = [&](pugi::xml_node section, const PageStyle &own, bool continuous) {
        auto page = own;
        if (!ownBands)
            page.setBands(document.page);
        const bool oddEven = document.page.differentOddEven;
        // Without sections of their own, only the document's first page is a title page.
        const bool title = page.differentFirstPage && (ownBands || !sectionNumber);
        ++sectionNumber;
        if (anyBand) {
            const std::string suffix = ownBands ? std::to_string(sectionNumber) : "";
            const auto reference = [&](bool header, const char *type, const char *name,
                                       const PageBand &band) {
                auto node = element(section, header ? "headerReference" : "footerReference");
                set(node, "type", std::string(type));
                const auto part = std::string(header ? "header" : "footer") + name + suffix;
                node.append_attribute("r:id") = part.c_str();
                if (ownBands || bandParts.empty() ||
                    std::none_of(bandParts.begin(), bandParts.end(),
                                 [&](const auto &written) { return written.first == part; }))
                    bandParts.emplace_back(part, band.content
                                                     ? contentPart(header, *band.content, page.contentWidth(),
                                                                   bandImages[part])
                                                     : bandPart(header, band, page.contentWidth()));
            };
            reference(true, "default", "", page.header);
            reference(false, "default", "", page.footer);
            if (oddEven) {
                reference(true, "even", "Even", page.evenHeader);
                reference(false, "even", "Even", page.evenFooter);
            }
            if (page.differentFirstPage) {
                reference(true, "first", "First", page.firstHeader);
                reference(false, "first", "First", page.firstFooter);
            }
        }
        if (continuous)
            property(section, "type", std::string("continuous"));
        auto size = element(section, "pgSz");
        set(size, "w", page.width * 20);
        set(size, "h", page.height * 20);
        if (page.width > page.height)
            set(size, "orient", std::string("landscape"));
        auto margin = element(section, "pgMar");
        set(margin, "top", page.marginTop * (page.fixedTop ? -20 : 20));
        set(margin, "bottom", page.marginBottom * (page.fixedBottom ? -20 : 20));
        set(margin, "left", page.marginLeft * 20);
        set(margin, "right", page.marginRight * 20);
        // Centred in the margin by default: half a 10 pt line above its middle.
        const auto distance = [](double value, double margin) {
            return (value < 0 ? std::max(0.0, margin / 2 - 5.75) : value) * 20;
        };
        set(margin, "header", distance(page.headerDistance, page.marginTop));
        set(margin, "footer", distance(page.footerDistance, page.marginBottom));
        if (page.firstPageNumber || page.pageNumberFormat != NumberFormat::Decimal) {
            static const char *names[] = {"decimal", "lowerLetter", "upperLetter", "lowerRoman",
                                          "upperRoman"};
            auto numbers = element(section, "pgNumType");
            set(numbers, "fmt", std::string(names[static_cast<int>(page.pageNumberFormat)]));
            if (page.firstPageNumber)
                set(numbers, "start", static_cast<double>(*page.firstPageNumber));
        }
        if (page.columns > 1) {
            auto columns = element(section, "cols");
            set(columns, "num", static_cast<double>(page.columns));
            set(columns, "space", page.columnGap * 20);
        }
        if (title)
            element(section, "titlePg");
    };
    std::optional<TableCell> previousCell;
    std::vector<OpenTable> openTables;
    // Open block content controls: where body content and cell content go, and the
    // paragraphs they end at.
    pugi::xml_node bodyTarget = body;
    std::vector<std::size_t> bodyControls;
    auto openControl = [&](pugi::xml_node &into, std::size_t index) {
        auto sdt = element(into, "sdt");
        const auto &[control, text] = exportedControls[index];
        writeContentControl(*control, text, sdt, static_cast<int>(index + 1));
        into = element(sdt, "sdtContent");
    };
    // Runs carry complete formatting, so a reader that ignores styles shows the same result.
    // With `own` only what the run sets itself: under a tracked change of the paragraph's
    // style, the rest must follow whichever style is kept.
    const auto writeRunFormat = [&](pugi::xml_node rpr, const Run &run, bool own) {
        const auto writes = [&](CharacterMask field) { return !own || (run.direct & field); };
        if (!run.characterStyle.empty())
            property(rpr, "rStyle", run.characterStyle);
        if (writes(FamilyField))
            writeFonts(rpr, run.style.family, run.style.themeFont);
        if (writes(BoldField)) {
            property(rpr, "b", std::string(run.style.bold ? "1" : "0"));
            property(rpr, "bCs", std::string(run.style.bold ? "1" : "0"));
        }
        if (writes(ItalicField)) {
            property(rpr, "i", std::string(run.style.italic ? "1" : "0"));
            property(rpr, "iCs", std::string(run.style.italic ? "1" : "0"));
        }
        if ((run.style.caps && !own) || (run.direct & CapsField))
            property(rpr, "caps", std::string(run.style.caps ? "1" : "0"));
        if ((run.style.smallCaps && !own) || (run.direct & CapsField))
            property(rpr, "smallCaps", std::string(run.style.smallCaps ? "1" : "0"));
        if (writes(StrikeField))
            property(rpr, "strike", std::string(run.style.strike ? "1" : "0"));
        if ((run.style.color >> 24) != 255 ||
            (run.style.highlight && (run.style.highlight >> 24) != 255))
            throw std::runtime_error(
                "DOCX export cannot preserve transparent text colors; save as .wfg");
        // Wordforge's default ink is Word's automatic text colour.
        if (writes(ColorField))
            writeColor(rpr, run.style.color, activeTheme(run.style.theme, run.style.color), true);
        if ((run.style.spacing && !own) || (run.direct & SpacingField))
            property(rpr, "spacing", run.style.spacing * 20);
        if (!run.note() && (run.direct & BaselineField))
            property(rpr, "vertAlign", baselineName(run.style.baseline));
        if (writes(SizeField)) {
            property(rpr, "sz", run.style.size * 2);
            property(rpr, "szCs", run.style.size * 2);
        }
        if (!run.style.highlight && writes(HighlightField)) // override a highlight the paragraph style may set
            property(rpr, "highlight", std::string("none"));
        if (writes(UnderlineField))
            property(rpr, "u", underlineName(run.style.underline, run.style.underlineStyle));
        if (run.style.highlight && writes(HighlightField)) {
            auto shading = element(rpr, "shd");
            set(shading, "val", std::string("clear"));
            set(shading, "fill", hex(run.style.highlight));
        }
    };
    // A paragraph's w:pPr, but for its mark's formatting and its section break.
    const auto writeFormat = [&](pugi::xml_node ppr, const ParagraphFormat &format,
                                 const std::string &style, ParagraphMask direct) {
        // Complete, as the runs' formatting is.
        property(ppr, "pStyle", style);
        if (direct & KeepWithNextField)
            property(ppr, "keepNext", format.keepWithNext ? 1.0 : 0.0);
        if (direct & KeepLinesField)
            property(ppr, "keepLines", format.keepLines ? 1.0 : 0.0);
        if (direct & WidowControlField)
            property(ppr, "widowControl", format.widowControl ? 1.0 : 0.0);
        if (format.pageBreakBefore)
            element(ppr, "pageBreakBefore");
        if (format.list != ListKind::None) {
            int instance = 0;
            if (const auto found = listNums.find(format.listId); found != listNums.end())
                instance = found->second;
            else {
                auto &own = ownNum[format.list == ListKind::Bullet ? 0 : 1];
                if (!own) {
                    own = ++numId;
                    listInstances.emplace_back(own, format.list == ListKind::Bullet ? 0 : 1);
                }
                instance = own;
            }
            auto num = element(ppr, "numPr");
            property(num, "ilvl", format.listLevel);
            property(num, "numId", instance);
        } else
            ownNum = {};
        auto spacing = element(ppr, "spacing");
        set(spacing, "before", format.spaceBefore * 20);
        set(spacing, "after", format.spaceAfter * 20);
        writeLine(spacing, format);
        writeTabs(ppr, format.tabs,
                  resolveStyle(document.styles, style).paragraph.tabs);
        writeIndent(element(ppr, "ind"), format);
        if (direct & ContextualSpacingField)
            property(ppr, "contextualSpacing", format.contextualSpacing ? 1.0 : 0.0);
        property(ppr, "jc", jcValue(format.alignment));
    };
    const auto writeRevision = [&](pugi::xml_node node, std::uint64_t mark) {
        set(node, "id", static_cast<double>(++changeId));
        if (const auto *revision = document.findRevision(mark)) {
            set(node, "author", revision->author);
            if (!revision->date.empty())
                set(node, "date", revision->date);
        }
    };
    // The formatting before a tracked change, last in the run's w:rPr.
    const auto writeCharacterChange = [&](pugi::xml_node rpr, const Run &run, bool own) {
        if (!run.formatChange)
            return;
        const auto &was = *run.formatChange;
        auto change = element(rpr, "rPrChange");
        writeRevision(change, was.revision);
        Run before(u"", was.style);
        before.direct = was.direct;
        before.characterStyle = was.characterStyle;
        writeRunFormat(element(change, "rPr"), before, own);
    };
    for (std::size_t paragraphIndex = 0; paragraphIndex < document.paragraphs.size();
         ++paragraphIndex) {
        const auto &paragraph = document.paragraphs[paragraphIndex];
        const auto closeControls = [&](std::vector<std::size_t> &open, pugi::xml_node &into) {
            while (!open.empty() && open.back() < paragraphIndex) {
                into = into.parent().parent();
                open.pop_back();
            }
        };
        closeControls(bodyControls, bodyTarget);
        for (auto &open : openTables)
            closeControls(open.cellControls, open.cellTarget);
        const auto opens = blockOpens.find(paragraphIndex);
        if (opens != blockOpens.end())
            for (const auto &open : opens->second)
                if (!open.cell) {
                    openControl(bodyTarget, open.index);
                    bodyControls.push_back(open.end);
                }
        auto parent = bodyTarget;
        const auto entered = enterCells(
            document, tables, openTables, paragraphIndex, document.page.contentWidth(), parent,
            [&] { ownNum = {}; },
            [&](const TableCell &cell, OpenTable &open) {
                if (opens != blockOpens.end())
                    for (const auto &opening : opens->second)
                        if (opening.cell == cell) {
                            openControl(open.cellTarget, opening.index);
                            open.cellControls.push_back(opening.end);
                        }
            });
        if (paragraph.cell != previousCell)
            ownNum = {};
        previousCell = paragraph.cell;
        if (!entered)
            continue;
        auto p = element(entered, "p");
        auto ppr = element(p, "pPr");
        const auto ownBefore = ownNum;
        const bool restyled =
            paragraph.formatChange && paragraph.formatChange->style != paragraph.style;
        writeFormat(ppr, paragraph, paragraph.style, paragraph.direct);
        // The mark gives a paragraph without text its height.
        if (paragraph.text().empty()) {
            auto rpr = element(ppr, "rPr");
            writeRunFormat(rpr, paragraph.runs.front(), restyled);
            writeCharacterChange(rpr, paragraph.runs.front(), restyled);
        }
        if (const auto &end = paragraph.sectionBreak) {
            writeSection(element(ppr, "sectPr"), end->page, previousContinuous);
            previousContinuous = end->continuous;
        }
        if (const auto &was = paragraph.formatChange) {
            auto change = element(ppr, "pPrChange");
            writeRevision(change, was->revision);
            // Its list is the one it was in, not a new one.
            const auto ownAfter = std::exchange(ownNum, ownBefore);
            writeFormat(element(change, "pPr"), was->format, was->style, was->direct);
            ownNum = ownAfter;
        }
        // Runs split where comment ranges start or end, with the markers between them.
        const auto paragraphMarkers = markers.find(paragraphIndex);
        std::vector<std::pair<std::size_t, Run>> pieces;
        {
            std::size_t offset = 0;
            for (const auto &run : paragraph.runs) {
                const auto size = run.text().size();
                std::size_t from = 0;
                if (!run.atom() && paragraphMarkers != markers.end())
                    for (const auto &marker : paragraphMarkers->second)
                        if (marker.offset > offset + from && marker.offset < offset + size) {
                            pieces.emplace_back(offset + from,
                                                run.slice(from, marker.offset - offset));
                            from = marker.offset - offset;
                        }
                pieces.emplace_back(offset + from, from ? run.slice(from, size) : run);
                offset += size;
            }
        }
        std::size_t nextMarker = 0;
        // Runs and marks go into the paragraph, or into the open inline content control.
        pugi::xml_node target = p;
        pugi::xml_node hyperlink; // the open w:hyperlink, while runs continue its target
        std::string hyperlinkTarget;
        // Field characters go inside an open link when the link continues past them.
        pugi::xml_node fieldTarget;
        auto fieldChar = [&](const char *type) {
            set(element(element(fieldTarget, "r"), "fldChar"), "fldCharType", std::string(type));
        };
        auto emitMarkers = [&](std::size_t upTo) {
            if (paragraphMarkers == markers.end())
                return;
            const auto &list = paragraphMarkers->second;
            while (nextMarker < list.size() && list[nextMarker].offset <= upTo) {
                const auto &marker = list[nextMarker++];
                if (marker.control) {
                    if (marker.end) {
                        target = target.parent().parent(); // out of w:sdtContent and w:sdt
                    } else {
                        auto sdt = element(target, "sdt");
                        const auto &[control, text] = exportedControls[marker.id];
                        writeContentControl(*control, text, sdt, static_cast<int>(marker.id + 1));
                        target = element(sdt, "sdtContent");
                        if (marker.empty)
                            target = target.parent().parent();
                    }
                    hyperlink = {};
                    continue;
                }
                if (marker.region) {
                    const auto &region = document.editableRegions[marker.id];
                    auto node = element(target, marker.end ? "permEnd" : "permStart");
                    set(node, "id", static_cast<double>(marker.id + 1));
                    if (!marker.end)
                        set(node, region.group ? "edGrp" : "ed", region.editor);
                    continue;
                }
                if (marker.field) {
                    if (marker.end) {
                        // Beside its begin: inside the link only if that one is still open.
                        const auto saved = fieldTarget;
                        fieldTarget = hyperlink && fieldParents[marker.id] == hyperlink &&
                                              target.last_child() == hyperlink
                                          ? hyperlink
                                          : target;
                        fieldChar("end");
                        fieldTarget = saved;
                        continue;
                    }
                    fieldParents[marker.id] = fieldTarget;
                    fieldChar("begin");
                    auto instruction = element(element(fieldTarget, "r"), "instrText");
                    instruction.append_attribute("xml:space") = "preserve";
                    instruction.text().set(
                        (" " + exportedFields[marker.id]->instruction + " ").c_str());
                    fieldChar("separate");
                    if (marker.empty)
                        fieldChar("end");
                    continue;
                }
                if (marker.bookmark) {
                    if (!marker.end) {
                        auto start = element(target, "bookmarkStart");
                        set(start, "id", static_cast<double>(marker.id));
                        set(start, "name",
                            bookmarkNames.at(document.bookmarks[marker.id].name));
                    }
                    if (marker.end || marker.empty)
                        set(element(target, "bookmarkEnd"), "id", static_cast<double>(marker.id));
                    continue;
                }
                set(element(target, marker.end ? "commentRangeEnd" : "commentRangeStart"), "id",
                    static_cast<double>(marker.id));
                if (marker.end)
                    set(element(element(target, "r"), "commentReference"), "id",
                        static_cast<double>(marker.id));
            }
        };
        for (const auto &[pieceOffset, run] : pieces) {
            fieldTarget = hyperlink && target.last_child() == hyperlink && run.link == hyperlinkTarget
                              ? hyperlink
                              : target;
            emitMarkers(pieceOffset);
            // Links wrap runs: w:hyperlink, then tracked changes (w:ins, then w:del inside).
            auto container = target;
            if (!run.link.empty()) {
                if (!hyperlink || target.last_child() != hyperlink || hyperlinkTarget != run.link) {
                    hyperlink = element(target, "hyperlink");
                    hyperlinkTarget = run.link;
                    if (run.link[0] == '#') {
                        const auto found = bookmarkNames.find(run.link.substr(1));
                        set(hyperlink, "anchor",
                            found == bookmarkNames.end() ? run.link.substr(1) : found->second);
                    }
                    else {
                        auto &id = linkIds[run.link];
                        if (id.empty())
                            id = "link" + std::to_string(linkIds.size());
                        hyperlink.append_attribute("r:id") = id.c_str();
                    }
                    set(hyperlink, "history", std::string("1"));
                }
                container = hyperlink;
            } else
                hyperlink = {};
            for (const auto &[mark, name] :
                 {std::pair{run.inserted, "ins"}, std::pair{run.deleted, "del"}}) {
                if (!mark)
                    continue;
                container = element(container, name);
                writeRevision(container, mark);
            }
            if (const auto *equation = run.equation()) {
                auto parent = equation->display ? container.append_child("m:oMathPara") : container;
                writeOmml(parseLinearMath(equation->linear), parent.append_child("m:oMath"));
                continue;
            }
            auto r = element(container, "r");
            auto rpr = element(r, "rPr");
            writeRunFormat(rpr, run, restyled);
            if (run.note())
                property(rpr, "vertAlign", std::string("superscript"));
            if (!run.text().empty()) // else it is the paragraph mark's
                writeCharacterChange(rpr, run, restyled);
            if (const auto *image = run.image()) {
                writeDrawing(r, *image, imageIds);
                continue;
            }
            if (const auto *note = run.note()) {
                auto &order = note->endnote ? endnoteOrder : footnoteOrder;
                order.push_back(note->id);
                set(element(r, note->endnote ? "endnoteReference" : "footnoteReference"), "id",
                    static_cast<double>(order.size()));
                continue;
            }
            std::size_t begin = 0;
            for (;;) {
                auto end = run.text().find(u'\t', begin);
                auto t = element(r, run.deleted ? "delText" : "t");
                t.append_attribute("xml:space") = "preserve";
                t.text().set(
                    utf8(run.text().substr(begin, end == std::u16string::npos ? end : end - begin))
                        .c_str());
                if (end == std::u16string::npos)
                    break;
                element(r, "tab");
                begin = end + 1;
            }
        }
        fieldTarget = p;
        emitMarkers(std::numeric_limits<std::size_t>::max());
    }
    auto section = element(body, "sectPr");
    writeSection(section, document.page, previousContinuous);
    pugi::xml_document styles;
    auto styleRoot = styles.append_child("w:styles");
    styleRoot.append_attribute("xmlns:w") = wordNs;
    // Wordforge's defaults as document defaults, so styles resolve in Word as they do here.
    const ResolvedStyle defaults;
    auto docDefaults = element(styleRoot, "docDefaults");
    writeCharacter(element(element(docDefaults, "rPrDefault"), "rPr"), defaults.character, nullptr);
    auto defaultPpr = element(element(docDefaults, "pPrDefault"), "pPr");
    writeParagraph(defaultPpr, defaults.paragraph, nullptr);
    // Word defaults this switch to on; native documents retain their explicit default.
    property(defaultPpr, "widowControl", defaults.paragraph.widowControl ? 1.0 : 0.0);
    for (const auto &definition : document.styles.paragraphStyles) {
        auto style = element(styleRoot, "style");
        set(style, "type", std::string("paragraph"));
        set(style, "styleId", definition.id);
        if (definition.id == "Normal")
            set(style, "default", std::string("1"));
        property(style, "name", wordStyleName(definition));
        if (!definition.basedOn.empty())
            property(style, "basedOn", definition.basedOn);
        if (!definition.next.empty())
            property(style, "next", definition.next);
        element(style, "qFormat");
        const auto self = resolveStyle(document.styles, definition.id);
        const auto base = definition.basedOn.empty()
                              ? defaults
                              : resolveStyle(document.styles, definition.basedOn);
        auto ppr = element(style, "pPr");
        writeParagraph(ppr, self.paragraph, &base.paragraph);
        if (definition.paragraph.keepWithNext)
            property(ppr, "keepNext", *definition.paragraph.keepWithNext ? 1.0 : 0.0);
        if (definition.paragraph.keepLines)
            property(ppr, "keepLines", *definition.paragraph.keepLines ? 1.0 : 0.0);
        if (definition.paragraph.widowControl)
            property(ppr, "widowControl", *definition.paragraph.widowControl ? 1.0 : 0.0);
        if (definition.paragraph.contextualSpacing && !child(ppr, "contextualSpacing"))
            orderedProperty(ppr, "contextualSpacing",
                            *definition.paragraph.contextualSpacing ? 1.0 : 0.0, false);
        auto rpr = element(style, "rPr");
        writeCharacter(rpr, self.character, &base.character);
        if (definition.character.baseline && !child(rpr, "vertAlign"))
            property(rpr, "vertAlign", baselineName(*definition.character.baseline));
    }
    for (const auto &definition : document.styles.characterStyles) {
        auto style = element(styleRoot, "style");
        set(style, "type", std::string("character"));
        set(style, "styleId", definition.id);
        property(style, "name", definition.name);
        if (!definition.basedOn.empty())
            property(style, "basedOn", definition.basedOn);
        element(style, "qFormat");
        // Only the properties the style sets, with explicit values.
        const auto &c = definition.character;
        auto rpr = element(style, "rPr");
        if (c.family)
            writeFonts(rpr, *c.family, c.themeFont.value_or(ThemeFont{}));
        if (c.bold)
            property(rpr, "b", std::string(*c.bold ? "1" : "0"));
        if (c.italic)
            property(rpr, "i", std::string(*c.italic ? "1" : "0"));
        if (c.caps)
            property(rpr, "caps", std::string(*c.caps ? "1" : "0"));
        if (c.smallCaps)
            property(rpr, "smallCaps", std::string(*c.smallCaps ? "1" : "0"));
        if (c.strike)
            property(rpr, "strike", std::string(*c.strike ? "1" : "0"));
        if (c.color) {
            if ((*c.color >> 24) != 255)
                throw std::runtime_error(
                    "DOCX export cannot preserve transparent text colors; save as .wfg");
            writeColor(rpr, *c.color, c.theme ? activeTheme(*c.theme, *c.color) : std::nullopt,
                       false);
        }
        if (c.spacing)
            property(rpr, "spacing", *c.spacing * 20);
        if (c.baseline)
            property(rpr, "vertAlign", baselineName(*c.baseline));
        if (c.size)
            property(rpr, "sz", *c.size * 2);
        if (c.highlight && !*c.highlight)
            property(rpr, "highlight", std::string("none"));
        if (c.underline)
            property(rpr, "u", underlineName(*c.underline,
                                             c.underlineStyle.value_or(UnderlineStyle::Single)));
        if (c.highlight && *c.highlight) {
            if ((*c.highlight >> 24) != 255)
                throw std::runtime_error(
                    "DOCX export cannot preserve transparent text colors; save as .wfg");
            auto shading = element(rpr, "shd");
            set(shading, "val", std::string("clear"));
            set(shading, "fill", hex(*c.highlight));
        }
    }
    // List instances follow every abstract list, as the schema requires.
    std::sort(listInstances.begin(), listInstances.end());
    for (const auto &[instance, abstract] : listInstances) {
        auto num = element(numRoot, "num");
        set(num, "numId", instance);
        property(num, "abstractNumId", abstract);
    }
    // Properties kept from the imported styles go back into the styles they came from.
    if (document.preserved)
        for (const auto &part : document.preserved->parts) {
            if (part.path != keptStylesPath)
                continue;
            pugi::xml_document kept;
            if (!kept.load_buffer(part.data.data(), part.data.size()))
                break;
            const auto keptRoot = kept.document_element();
            for (auto attribute : keptRoot.attributes())
                if (!styleRoot.attribute(attribute.name()))
                    styleRoot.append_attribute(attribute.name()) = attribute.value();
            auto target = [](pugi::xml_node owner, const char *name) {
                const auto qualified = "w:" + std::string(name);
                auto found = owner.child(qualified.c_str());
                return found ? found : owner.append_child(qualified.c_str());
            };
            auto mergeInto = [&](pugi::xml_node owner, pugi::xml_node pPr, pugi::xml_node rPr) {
                if (pPr)
                    mergeProperties(pPr, target(owner, "pPr"),
                                    false);
                if (rPr)
                    mergeProperties(rPr, target(owner, "rPr"), true);
            };
            for (auto owner : keptRoot.children()) {
                if (std::string_view(owner.name()) == "docDefaults") {
                    auto defaults = styleRoot.child("w:docDefaults");
                    if (auto pPr = owner.child("pPr"))
                        mergeProperties(pPr, target(target(defaults, "pPrDefault"), "pPr"), false);
                    if (auto rPr = owner.child("rPr"))
                        mergeProperties(rPr, target(target(defaults, "rPrDefault"), "rPr"), true);
                    continue;
                }
                const std::string id = owner.attribute("id").value();
                for (auto style : styleRoot.children("w:style"))
                    if (id == style.attribute("w:styleId").value())
                        mergeInto(style, owner.child("pPr"), owner.child("rPr"));
            }
        }
    opc::Parts parts{
        {"[Content_Types].xml",
         "<Types xmlns='http://schemas.openxmlformats.org/package/2006/content-types'><Default "
         "Extension='rels' "
         "ContentType='application/vnd.openxmlformats-package.relationships+xml'/><Default "
         "Extension='xml' ContentType='application/xml'/><Override PartName='/word/document.xml' "
         "ContentType='application/"
         "vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml'/><Override "
         "PartName='/word/styles.xml' "
         "ContentType='application/vnd.openxmlformats-officedocument.wordprocessingml.styles+xml'/"
         "><Override PartName='/word/numbering.xml' "
         "ContentType='application/"
         "vnd.openxmlformats-officedocument.wordprocessingml.numbering+xml'/></Types>"},
        {"_rels/.rels",
         "<Relationships "
         "xmlns='http://schemas.openxmlformats.org/package/2006/relationships'><Relationship "
         "Id='document' "
         "Type='http://schemas.openxmlformats.org/officeDocument/2006/relationships/"
         "officeDocument' Target='word/document.xml'/></Relationships>"},
        {"word/_rels/document.xml.rels",
         "<Relationships "
         "xmlns='http://schemas.openxmlformats.org/package/2006/relationships'><Relationship "
         "Id='styles' "
         "Type='http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles' "
         "Target='styles.xml'/><Relationship Id='numbering' "
         "Type='http://schemas.openxmlformats.org/officeDocument/2006/relationships/numbering' "
         "Target='numbering.xml'/></Relationships>"},
        {"word/document.xml", saved(content)},
        {"word/styles.xml", saved(styles)},
        {"word/numbering.xml", saved(numbers)}};
    if (!linkIds.empty()) {
        pugi::xml_document relationships;
        relationships.load_string(parts.at("word/_rels/document.xml.rels").c_str());
        for (const auto &[target, id] : linkIds) {
            auto relation = relationships.document_element().append_child("Relationship");
            relation.append_attribute("Id") = id.c_str();
            relation.append_attribute("Type") =
                "http://schemas.openxmlformats.org/officeDocument/2006/relationships/hyperlink";
            relation.append_attribute("Target") = target.c_str();
            relation.append_attribute("TargetMode") = "External";
        }
        parts["word/_rels/document.xml.rels"] = saved(relationships);
    }
    // Each header or footer names its own pictures; their data is stored once.
    auto storedImages = imageIds;
    for (const auto &[part, ids] : bandImages) {
        if (ids.empty())
            continue;
        storedImages.insert(ids.begin(), ids.end());
        pugi::xml_document relationships;
        auto root = relationships.append_child("Relationships");
        root.append_attribute("xmlns") = relNs;
        for (const auto id : ids) {
            auto relation = root.append_child("Relationship");
            relation.append_attribute("Id") = ("image" + std::to_string(id)).c_str();
            relation.append_attribute("Type") =
                "http://schemas.openxmlformats.org/officeDocument/2006/relationships/image";
            relation.append_attribute("Target") = ("media/image" + std::to_string(id) + ".png").c_str();
        }
        parts["word/_rels/" + part + ".xml.rels"] = saved(relationships);
    }
    if (!storedImages.empty()) {
        pugi::xml_document types, relationships;
        types.load_string(parts.at("[Content_Types].xml").c_str());
        auto png = types.document_element().append_child("Default");
        png.append_attribute("Extension") = "png";
        png.append_attribute("ContentType") = "image/png";
        relationships.load_string(parts.at("word/_rels/document.xml.rels").c_str());
        for (const auto id : storedImages) {
            const auto &resource = document.images.at(id);
            const auto filename = "image" + std::to_string(id) + ".png";
            parts.emplace("word/media/" + filename, resource->png);
            if (!imageIds.contains(id))
                continue; // only headers and footers name it
            auto relation = relationships.document_element().append_child("Relationship");
            relation.append_attribute("Id") = ("image" + std::to_string(id)).c_str();
            relation.append_attribute("Type") =
                "http://schemas.openxmlformats.org/officeDocument/2006/relationships/image";
            relation.append_attribute("Target") = ("media/" + filename).c_str();
        }
        parts["[Content_Types].xml"] = saved(types);
        parts["word/_rels/document.xml.rels"] = saved(relationships);
    }
    if (!bandParts.empty()) {
        pugi::xml_document types, relationships;
        types.load_string(parts.at("[Content_Types].xml").c_str());
        relationships.load_string(parts.at("word/_rels/document.xml.rels").c_str());
        for (auto &[name, xmlText] : bandParts) {
            const bool header = name.starts_with("header");
            auto entry = types.document_element().append_child("Override");
            entry.append_attribute("PartName") = ("/word/" + name + ".xml").c_str();
            entry.append_attribute("ContentType") =
                header
                    ? "application/vnd.openxmlformats-officedocument.wordprocessingml.header+xml"
                       : "application/vnd.openxmlformats-officedocument.wordprocessingml.footer+xml";
            auto relation = relationships.document_element().append_child("Relationship");
            relation.append_attribute("Id") = name.c_str();
            relation.append_attribute("Type") =
                header
                    ? "http://schemas.openxmlformats.org/officeDocument/2006/relationships/header"
                       : "http://schemas.openxmlformats.org/officeDocument/2006/relationships/footer";
            relation.append_attribute("Target") = (name + ".xml").c_str();
            parts.emplace("word/" + name + ".xml", std::move(xmlText));
        }
        parts["[Content_Types].xml"] = saved(types);
        parts["word/_rels/document.xml.rels"] = saved(relationships);
    }
    if (!exportedComments.empty()) {
        pugi::xml_document comments;
        auto root = comments.append_child("w:comments");
        root.append_attribute("xmlns:w") = wordNs;
        for (std::size_t index = 0; index < exportedComments.size(); ++index) {
            const auto &comment = *exportedComments[index];
            auto node = element(root, "comment");
            set(node, "id", static_cast<double>(index));
            set(node, "author", comment.author.empty() ? std::string("Author") : comment.author);
            if (!comment.date.empty())
                set(node, "date", comment.date);
            std::string initials;
            for (std::size_t i = 0; i < comment.author.size(); ++i)
                if ((i == 0 || comment.author[i - 1] == ' ') &&
                    std::isalpha(static_cast<unsigned char>(comment.author[i])))
                    initials += comment.author[i];
            if (!initials.empty())
                set(node, "initials", initials);
            auto p = element(node, "p");
            element(element(p, "r"), "annotationRef");
            auto t = element(element(p, "r"), "t");
            t.append_attribute("xml:space") = "preserve";
            t.text().set(utf8(comment.text).c_str());
        }
        pugi::xml_document types, relationships;
        types.load_string(parts.at("[Content_Types].xml").c_str());
        relationships.load_string(parts.at("word/_rels/document.xml.rels").c_str());
        auto entry = types.document_element().append_child("Override");
        entry.append_attribute("PartName") = "/word/comments.xml";
        entry.append_attribute("ContentType") =
            "application/vnd.openxmlformats-officedocument.wordprocessingml.comments+xml";
        auto relation = relationships.document_element().append_child("Relationship");
        relation.append_attribute("Id") = "comments";
        relation.append_attribute("Type") =
            "http://schemas.openxmlformats.org/officeDocument/2006/relationships/comments";
        relation.append_attribute("Target") = "comments.xml";
        parts.emplace("word/comments.xml", saved(comments));
        parts["[Content_Types].xml"] = saved(types);
        parts["word/_rels/document.xml.rels"] = saved(relationships);
    }
    // footnotes.xml or endnotes.xml: Word's separator notes, then one note per reference.
    auto writeNotes = [&](const std::vector<std::uint64_t> &order, const std::string &kind) {
        if (order.empty())
            return;
        const auto item = kind.substr(0, kind.size() - 1); // "footnote" or "endnote"
        pugi::xml_document notes;
        auto root = notes.append_child(("w:" + kind).c_str());
        root.append_attribute("xmlns:w") = wordNs;
        // The separator notes Word expects, then one note per reference.
        for (auto [id, type, mark] :
             {std::tuple{-1, "separator", "separator"},
              std::tuple{0, "continuationSeparator", "continuationSeparator"}}) {
            auto note = element(root, item.c_str());
            set(note, "type", std::string(type));
            set(note, "id", static_cast<double>(id));
            auto p = element(note, "p");
            set(element(element(p, "pPr"), "spacing"), "after", 0.0);
            element(element(p, "r"), mark);
        }
        for (std::size_t index = 0; index < order.size(); ++index) {
            auto note = element(root, item.c_str());
            set(note, "id", static_cast<double>(index + 1));
            auto p = element(note, "p");
            set(element(element(p, "pPr"), "spacing"), "after", 0.0);
            auto mark = element(p, "r");
            auto markProperties = element(mark, "rPr");
            property(markProperties, "sz", 20.0);
            property(markProperties, "vertAlign", std::string("superscript"));
            element(mark, (item + "Ref").c_str());
            auto text = element(p, "r");
            property(element(text, "rPr"), "sz", 20.0);
            auto t = element(text, "t");
            t.append_attribute("xml:space") = "preserve";
            t.text().set(utf8(u" " + document.footnote(order[index])->text).c_str());
        }
        pugi::xml_document types, relationships;
        types.load_string(parts.at("[Content_Types].xml").c_str());
        relationships.load_string(parts.at("word/_rels/document.xml.rels").c_str());
        auto entry = types.document_element().append_child("Override");
        entry.append_attribute("PartName") = ("/word/" + kind + ".xml").c_str();
        entry.append_attribute("ContentType") =
            ("application/vnd.openxmlformats-officedocument.wordprocessingml." + kind + "+xml")
                .c_str();
        auto relation = relationships.document_element().append_child("Relationship");
        relation.append_attribute("Id") = kind.c_str();
        relation.append_attribute("Type") =
            ("http://schemas.openxmlformats.org/officeDocument/2006/relationships/" + kind).c_str();
        relation.append_attribute("Target") = (kind + ".xml").c_str();
        parts.emplace("word/" + kind + ".xml", saved(notes));
        parts["[Content_Types].xml"] = saved(types);
        parts["word/_rels/document.xml.rels"] = saved(relationships);
    };
    writeNotes(footnoteOrder, "footnotes");
    writeNotes(endnoteOrder, "endnotes");
    const bool keptSettings =
        document.preserved &&
        std::any_of(document.preserved->parts.begin(), document.preserved->parts.end(),
                    [](const PreservedPart &part) {
                        return part.contentType == "application/vnd.openxmlformats-"
                                                   "officedocument.wordprocessingml.settings+xml";
                    });
    const bool protectedDocument =
        document.protection.mode != ProtectionMode::None || document.protection.formatting;
    if ((document.trackChanges || document.page.differentOddEven || protectedDocument) && !keptSettings) {
        pugi::xml_document settings, types, relationships;
        auto root = settings.append_child("w:settings");
        root.append_attribute("xmlns:w") = wordNs;
        if (document.trackChanges)
            element(root, "trackRevisions");
        if (protectedDocument) {
            auto protection = element(root, "documentProtection");
            set(protection, "edit", std::string(protectionName(document.protection.mode)));
            if (document.protection.formatting)
                set(protection, "formatting", std::string("1"));
            set(protection, "enforcement", std::string("1"));
        }
        if (document.page.differentOddEven)
            element(root, "evenAndOddHeaders");
        types.load_string(parts.at("[Content_Types].xml").c_str());
        relationships.load_string(parts.at("word/_rels/document.xml.rels").c_str());
        auto entry = types.document_element().append_child("Override");
        entry.append_attribute("PartName") = "/word/settings.xml";
        entry.append_attribute("ContentType") =
            "application/vnd.openxmlformats-officedocument.wordprocessingml.settings+xml";
        auto relation = relationships.document_element().append_child("Relationship");
        relation.append_attribute("Id") = "settings";
        relation.append_attribute("Type") =
            "http://schemas.openxmlformats.org/officeDocument/2006/relationships/settings";
        relation.append_attribute("Target") = "settings.xml";
        parts.emplace("word/settings.xml", saved(settings));
        parts["[Content_Types].xml"] = saved(types);
        parts["word/_rels/document.xml.rels"] = saved(relationships);
    }
    if (document.preserved) {
        pugi::xml_document types, packageRelationships, relationships;
        types.load_string(parts.at("[Content_Types].xml").c_str());
        packageRelationships.load_string(parts.at("_rels/.rels").c_str());
        relationships.load_string(parts.at("word/_rels/document.xml.rels").c_str());
        for (const auto &part : document.preserved->parts) {
            if (part.path == keptStylesPath)
                continue;
            const bool settings =
                part.contentType ==
                "application/vnd.openxmlformats-officedocument.wordprocessingml.settings+xml";
            if (!parts
                     .emplace(part.path, settings
                                             ? withProtection(withSetting(withSetting(part.data, "trackRevisions",
                                                                       document.trackChanges),
                                                           "evenAndOddHeaders",
                                                           document.page.differentOddEven),
                                                              document.protection)
                                                  : part.data)
                     .second)
                throw std::runtime_error("A kept document part collides with generated content");
            if (part.contentType.empty())
                continue;
            auto entry = types.document_element().append_child("Override");
            entry.append_attribute("PartName") = ("/" + part.path).c_str();
            entry.append_attribute("ContentType") = part.contentType.c_str();
        }
        int number = 0;
        for (const auto &relation : document.preserved->relationships) {
            auto node = (relation.package ? packageRelationships : relationships)
                            .document_element()
                            .append_child("Relationship");
            node.append_attribute("Id") = ("kept" + std::to_string(++number)).c_str();
            node.append_attribute("Type") = relation.type.c_str();
            const auto target = relation.package                    ? relation.target
                                : relation.target.starts_with("word/") ? relation.target.substr(5)
                                                                       : "../" + relation.target;
            node.append_attribute("Target") = target.c_str();
        }
        parts["[Content_Types].xml"] = saved(types);
        parts["_rels/.rels"] = saved(packageRelationships);
        parts["word/_rels/document.xml.rels"] = saved(relationships);
    }
    return opc::write(parts);
}
} // namespace wf
