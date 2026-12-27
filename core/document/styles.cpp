#include "core/document/styles.hpp"
#include "core/document/document.hpp"
#include <algorithm>
#include <cctype>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace wf {
namespace {
constexpr std::size_t maxStyles = 1024, maxStyleIdBytes = 128, maxStyleNameBytes = 256;

void apply(CharacterStyle &target, const CharacterProperties &properties) {
    if (properties.family) {
        target.family = *properties.family;
        target.themeFont = properties.themeFont.value_or(ThemeFont{});
    }
    if (properties.size)
        target.size = *properties.size;
    if (properties.bold)
        target.bold = *properties.bold;
    if (properties.italic)
        target.italic = *properties.italic;
    if (properties.underline) {
        target.underline = *properties.underline;
        target.underlineStyle = target.underline
                                    ? properties.underlineStyle.value_or(UnderlineStyle::Single)
                                    : UnderlineStyle::Single;
    }
    if (properties.strike)
        target.strike = *properties.strike;
    if (properties.caps)
        target.caps = *properties.caps;
    if (properties.smallCaps)
        target.smallCaps = *properties.smallCaps;
    if (properties.color) {
        target.color = *properties.color;
        target.theme = properties.theme.value_or(ThemeColor{});
    }
    if (properties.highlight)
        target.highlight = *properties.highlight;
    if (properties.baseline)
        target.baseline = *properties.baseline;
    if (properties.spacing)
        target.spacing = *properties.spacing;
}

void apply(ParagraphFormat &target, const ParagraphProperties &properties) {
    if (properties.tabs)
        target.tabs = *properties.tabs;
    if (properties.alignment)
        target.alignment = *properties.alignment;
    if (properties.list)
        target.list = *properties.list;
    if (properties.indentLeft)
        target.indentLeft = *properties.indentLeft;
    if (properties.indentFirstLine)
        target.indentFirstLine = *properties.indentFirstLine;
    if (properties.indentRight)
        target.indentRight = *properties.indentRight;
    if (properties.spaceBefore)
        target.spaceBefore = *properties.spaceBefore;
    if (properties.spaceAfter)
        target.spaceAfter = *properties.spaceAfter;
    if (properties.lineSpacing) {
        target.lineSpacing = *properties.lineSpacing;
        target.lineHeight = properties.lineHeight.value_or(LineHeight{});
    }
    if (properties.keepWithNext)
        target.keepWithNext = *properties.keepWithNext;
    if (properties.keepLines)
        target.keepLines = *properties.keepLines;
    if (properties.widowControl)
        target.widowControl = *properties.widowControl;
    if (properties.contextualSpacing)
        target.contextualSpacing = *properties.contextualSpacing;
}

void checkText(const std::string &value, std::size_t limit, bool allowEmpty, const char *what) {
    if ((!allowEmpty && value.empty()) || value.size() > limit)
        throw std::invalid_argument(std::string("Invalid style ") + what);
    for (auto ch : utf16(value))
        if (ch < 32)
            throw std::invalid_argument(std::string("Invalid style ") + what);
}
constexpr const char *themeNames[] = {"dark1",       "light1",  "dark2",       "light2",
                                      "accent1",     "accent2", "accent3",     "accent4",
                                      "accent5",     "accent6", "hyperlink",   "followedHyperlink",
                                      "background1", "text1",   "background2", "text2"};
} // namespace

const char *themeColorName(std::uint8_t index) {
    return index >= 1 && index <= 16 ? themeNames[index - 1] : nullptr;
}
std::uint8_t themeColorIndex(const std::string &name) {
    for (std::uint8_t i = 0; i < 16; ++i)
        if (name == themeNames[i])
            return static_cast<std::uint8_t>(i + 1);
    return 0;
}
std::optional<ThemeColor> activeTheme(const ThemeColor &theme, std::uint32_t color) {
    if (!theme.index || theme.color != color)
        return std::nullopt;
    return theme;
}
namespace {
std::uint32_t familyHash(const std::string &family) { // FNV-1a, folded to 30 bits
    std::uint32_t hash = 2166136261u;
    for (const unsigned char ch : family)
        hash = (hash ^ ch) * 16777619u;
    return (hash >> 30) ^ (hash & 0x3fffffffu);
}
// Whether two styles name their font differently: another font, or the same one once from
// the theme and once not.
bool fontsDiffer(const CharacterStyle &a, const CharacterStyle &b) {
    return a.family != b.family ||
           (a.themeFont != b.themeFont && activeThemeFont(a.themeFont, a.family) !=
                                              activeThemeFont(b.themeFont, b.family));
}
} // namespace
ThemeFont makeThemeFont(ThemeFontSlot slot, const std::string &family) {
    ThemeFont font;
    if (slot != ThemeFontSlot::None) {
        font.slot = static_cast<std::uint32_t>(slot) & 3u;
        font.family = familyHash(family) & 0x3fffffffu;
    }
    return font;
}
ThemeFontSlot activeThemeFont(const ThemeFont &font, const std::string &family) {
    return font.slot && font.family == familyHash(family) ? static_cast<ThemeFontSlot>(font.slot)
                                                           : ThemeFontSlot::None;
}
std::string themeColorText(const ThemeColor &theme) {
    static const char *digits = "0123456789ABCDEF";
    std::string text = themeColorName(theme.index) ? themeColorName(theme.index) : "";
    auto add = [&](const char *key, std::int16_t value) {
        if (value >= 0)
            text += std::string(" ") + key + digits[value >> 4] + digits[value & 15];
    };
    add("s:", theme.shade);
    add("t:", theme.tint);
    return text;
}
ThemeColor parseThemeColorText(const std::string &text, std::uint32_t color) {
    ThemeColor theme;
    theme.color = color;
    std::size_t at = text.find(' ');
    theme.index = themeColorIndex(text.substr(0, at));
    if (!theme.index)
        throw std::invalid_argument("Invalid theme colour");
    auto hex = [](char c) {
        return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
    };
    // Then " s:XX" and/or " t:XX", each at most once, nothing else.
    while (at != std::string::npos) {
        const auto part = text.substr(at + 1, 4);
        if (part.size() != 4 || part[1] != ':' || hex(part[2]) < 0 || hex(part[3]) < 0 ||
            (part[0] != 's' && part[0] != 't') || (at + 5 < text.size() && text[at + 5] != ' '))
            throw std::invalid_argument("Invalid theme colour");
        auto &slot = part[0] == 's' ? theme.shade : theme.tint;
        if (slot >= 0)
            throw std::invalid_argument("Invalid theme colour");
        slot = static_cast<std::int16_t>(hex(part[2]) * 16 + hex(part[3]));
        at = at + 5 < text.size() ? at + 5 : std::string::npos;
    }
    return theme;
}

const ParagraphStyle *StyleSheet::find(const std::string &id) const {
    const auto found = std::find_if(paragraphStyles.begin(), paragraphStyles.end(),
                                    [&](const auto &style) { return style.id == id; });
    return found == paragraphStyles.end() ? nullptr : &*found;
}
ParagraphStyle *StyleSheet::find(const std::string &id) {
    return const_cast<ParagraphStyle *>(std::as_const(*this).find(id));
}
const NamedCharacterStyle *StyleSheet::findCharacter(const std::string &id) const {
    const auto found = std::find_if(characterStyles.begin(), characterStyles.end(),
                                    [&](const auto &style) { return style.id == id; });
    return found == characterStyles.end() ? nullptr : &*found;
}
NamedCharacterStyle *StyleSheet::findCharacter(const std::string &id) {
    return const_cast<NamedCharacterStyle *>(std::as_const(*this).findCharacter(id));
}

CharacterProperties resolveCharacterStyle(const StyleSheet &sheet, const std::string &id) {
    CharacterProperties result;
    std::unordered_set<std::string> seen;
    for (auto current = id; !current.empty();) {
        const auto *style = sheet.findCharacter(current);
        if (!style)
            throw std::invalid_argument("Unknown character style: " + current);
        if (!seen.insert(current).second)
            throw std::invalid_argument("Character styles are based on each other in a cycle");
        fillUnset(result, style->character); // the derived style's own values win
        current = style->basedOn;
    }
    return result;
}

CharacterStyle inheritedCharacter(const StyleSheet &sheet, CharacterStyle paragraphCharacter,
                                  const std::string &characterStyle) {
    if (!characterStyle.empty())
        apply(paragraphCharacter, resolveCharacterStyle(sheet, characterStyle));
    return paragraphCharacter;
}

StyleSheet builtinStyles() {
    // Same values as the 0.6 presets, so documents look identical after migration.
    ParagraphStyle normal{"Normal", "Normal", "", "", {}, {}};
    ParagraphStyle title{"Title", "Title", "Normal", "Normal", {}, {}};
    title.paragraph.spaceBefore = 0;
    title.paragraph.spaceAfter = 6;
    title.paragraph.lineSpacing = 1;
    title.character.size = 28;
    ParagraphStyle heading1{"Heading1", "Heading 1", "Normal", "Normal", {}, {}};
    heading1.paragraph.spaceBefore = 12;
    heading1.paragraph.spaceAfter = 6;
    heading1.paragraph.lineSpacing = 1;
    heading1.character.size = 20;
    heading1.character.bold = true;
    heading1.character.color = 0xff185abd;
    ParagraphStyle heading2{"Heading2", "Heading 2", "Heading1", "Normal", {}, {}};
    heading2.character.size = 16;
    return {{normal, title, heading1, heading2}};
}

void fillUnset(CharacterProperties &target, const CharacterProperties &fallback) {
    auto fill = [](auto &value, const auto &other) {
        if (!value)
            value = other;
    };
    if (!target.family) {
        target.family = fallback.family;
        target.themeFont = fallback.themeFont;
    }
    fill(target.size, fallback.size);
    fill(target.bold, fallback.bold);
    fill(target.italic, fallback.italic);
    if (!target.underline) {
        target.underline = fallback.underline;
        target.underlineStyle = fallback.underlineStyle;
    }
    fill(target.strike, fallback.strike);
    fill(target.caps, fallback.caps);
    fill(target.smallCaps, fallback.smallCaps);
    if (!target.color) {
        target.color = fallback.color;
        target.theme = fallback.theme;
    }
    fill(target.highlight, fallback.highlight);
    fill(target.baseline, fallback.baseline);
    fill(target.spacing, fallback.spacing);
}

void fillUnset(ParagraphProperties &target, const ParagraphProperties &fallback) {
    auto fill = [](auto &value, const auto &other) {
        if (!value)
            value = other;
    };
    fill(target.alignment, fallback.alignment);
    fill(target.list, fallback.list);
    fill(target.indentLeft, fallback.indentLeft);
    fill(target.indentFirstLine, fallback.indentFirstLine);
    fill(target.indentRight, fallback.indentRight);
    fill(target.spaceBefore, fallback.spaceBefore);
    fill(target.spaceAfter, fallback.spaceAfter);
    if (!target.lineSpacing) {
        target.lineSpacing = fallback.lineSpacing;
        target.lineHeight = fallback.lineHeight;
    }
    fill(target.tabs, fallback.tabs);
    fill(target.keepWithNext, fallback.keepWithNext);
    fill(target.keepLines, fallback.keepLines);
    fill(target.widowControl, fallback.widowControl);
    fill(target.contextualSpacing, fallback.contextualSpacing);
}

std::string uniqueStyleId(const StyleSheet &sheet, const std::string &name) {
    std::string base;
    for (unsigned char ch : name)
        if (ch < 128 && std::isalnum(ch) && base.size() < 64)
            base += static_cast<char>(ch);
    if (base.empty() || std::isdigit(static_cast<unsigned char>(base.front())))
        base = "Style" + base;
    auto id = base;
    for (std::size_t n = 2; sheet.find(id) || sheet.findCharacter(id) || isBuiltinStyle(id); ++n)
        id = base + std::to_string(n);
    return id;
}

bool isBuiltinStyle(const std::string &id) {
    return id == "Normal" || id == "Title" || id == "Heading1" || id == "Heading2";
}

std::string presetStyleId(ParagraphPreset preset) {
    switch (preset) {
    case ParagraphPreset::Normal:
        return "Normal";
    case ParagraphPreset::Title:
        return "Title";
    case ParagraphPreset::Heading1:
        return "Heading1";
    case ParagraphPreset::Heading2:
        return "Heading2";
    }
    throw std::invalid_argument("Unknown paragraph preset");
}

std::optional<ParagraphPreset> presetFor(const std::string &id) {
    for (auto preset : {ParagraphPreset::Normal, ParagraphPreset::Title, ParagraphPreset::Heading1,
                        ParagraphPreset::Heading2})
        if (presetStyleId(preset) == id)
            return preset;
    return std::nullopt;
}

ResolvedStyle resolveStyle(const StyleSheet &sheet, const std::string &id) {
    std::vector<const ParagraphStyle *> chain;
    std::unordered_set<std::string> seen;
    for (auto current = id; !current.empty();) {
        const auto *style = sheet.find(current);
        if (!style)
            throw std::invalid_argument("Unknown paragraph style: " + current);
        if (!seen.insert(current).second)
            throw std::invalid_argument("Paragraph styles are based on each other in a cycle");
        chain.push_back(style);
        current = style->basedOn;
    }
    ResolvedStyle result;
    for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
        apply(result.paragraph, (*it)->paragraph);
        apply(result.character, (*it)->character);
    }
    return result;
}

void validateStyles(const StyleSheet &sheet) {
    if (sheet.paragraphStyles.size() > maxStyles)
        throw std::invalid_argument("Too many paragraph styles");
    std::unordered_set<std::string> ids, names;
    for (const auto &style : sheet.paragraphStyles) {
        checkText(style.id, maxStyleIdBytes, false, "identifier");
        checkText(style.name, maxStyleNameBytes, false, "name");
        checkText(style.basedOn, maxStyleIdBytes, true, "base");
        checkText(style.next, maxStyleIdBytes, true, "next style");
        if (!ids.insert(style.id).second || !names.insert(style.name).second)
            throw std::invalid_argument("Duplicate paragraph style");
    }
    if (sheet.paragraphStyles.size() + sheet.characterStyles.size() > maxStyles)
        throw std::invalid_argument("Too many styles");
    for (const auto &style : sheet.characterStyles) {
        checkText(style.id, maxStyleIdBytes, false, "identifier");
        checkText(style.name, maxStyleNameBytes, false, "name");
        checkText(style.basedOn, maxStyleIdBytes, true, "base");
        if (!ids.insert(style.id).second || !names.insert(style.name).second)
            throw std::invalid_argument("Duplicate style identifier or name");
    }
    for (const auto &style : sheet.characterStyles)
        validateCharacterStyle(inheritedCharacter(sheet, {}, style.id)); // cycles, dangling bases
    for (const auto *id : {"Normal", "Title", "Heading1", "Heading2"})
        if (!ids.contains(id))
            throw std::invalid_argument(std::string("Missing built-in style ") + id);
    if (!sheet.find("Normal")->basedOn.empty())
        throw std::invalid_argument("Normal cannot be based on another style");
    for (const auto &style : sheet.paragraphStyles) {
        if (!style.next.empty() && !sheet.find(style.next))
            throw std::invalid_argument("Unknown next style: " + style.next);
        const auto resolved = resolveStyle(sheet, style.id); // detects cycles and dangling bases
        validateParagraphFormat(resolved.paragraph);
        validateCharacterStyle(resolved.character);
    }
}

CharacterMask differingFields(const CharacterStyle &a, const CharacterStyle &b) {
    CharacterMask mask = 0;
    if (fontsDiffer(a, b))
        mask |= FamilyField;
    if (a.size != b.size)
        mask |= SizeField;
    if (a.bold != b.bold)
        mask |= BoldField;
    if (a.italic != b.italic)
        mask |= ItalicField;
    if (a.underline != b.underline || a.underlineStyle != b.underlineStyle)
        mask |= UnderlineField;
    if (a.strike != b.strike)
        mask |= StrikeField;
    if (a.caps != b.caps || a.smallCaps != b.smallCaps)
        mask |= CapsField;
    if (a.color != b.color || activeTheme(a.theme, a.color) != activeTheme(b.theme, b.color))
        mask |= ColorField;
    if (a.highlight != b.highlight)
        mask |= HighlightField;
    if (a.baseline != b.baseline)
        mask |= BaselineField;
    if (a.spacing != b.spacing)
        mask |= SpacingField;
    return mask;
}

ParagraphMask differingFields(const ParagraphFormat &a, const ParagraphFormat &b) {
    ParagraphMask mask = 0;
    if (a.alignment != b.alignment)
        mask |= AlignmentField;
    if (a.list != b.list)
        mask |= ListField;
    if (a.indentLeft != b.indentLeft || a.indentFirstLine != b.indentFirstLine ||
        a.indentRight != b.indentRight)
        mask |= IndentField;
    if (a.spaceBefore != b.spaceBefore)
        mask |= SpaceBeforeField;
    if (a.spaceAfter != b.spaceAfter)
        mask |= SpaceAfterField;
    if (a.lineSpacing != b.lineSpacing || a.lineHeight != b.lineHeight)
        mask |= LineSpacingField;
    if (a.tabs != b.tabs)
        mask |= TabsField;
    if (a.keepWithNext != b.keepWithNext)
        mask |= KeepWithNextField;
    if (a.keepLines != b.keepLines)
        mask |= KeepLinesField;
    if (a.widowControl != b.widowControl)
        mask |= WidowControlField;
    if (a.contextualSpacing != b.contextualSpacing)
        mask |= ContextualSpacingField;
    return mask;
}

void inheritFields(CharacterStyle &target, const CharacterStyle &source, CharacterMask keep) {
    if (!(keep & FamilyField)) {
        target.family = source.family;
        target.themeFont = source.themeFont;
    }
    if (!(keep & SizeField))
        target.size = source.size;
    if (!(keep & BoldField))
        target.bold = source.bold;
    if (!(keep & ItalicField))
        target.italic = source.italic;
    if (!(keep & UnderlineField)) {
        target.underline = source.underline;
        target.underlineStyle = source.underlineStyle;
    }
    if (!(keep & StrikeField))
        target.strike = source.strike;
    if (!(keep & CapsField)) {
        target.caps = source.caps;
        target.smallCaps = source.smallCaps;
    }
    if (!(keep & ColorField)) {
        target.color = source.color;
        target.theme = source.theme;
    }
    if (!(keep & HighlightField))
        target.highlight = source.highlight;
    if (!(keep & BaselineField))
        target.baseline = source.baseline;
    if (!(keep & SpacingField))
        target.spacing = source.spacing;
}

void inheritFields(ParagraphFormat &target, const ParagraphFormat &source, ParagraphMask keep) {
    if (!(keep & TabsField))
        target.tabs = source.tabs;
    if (!(keep & AlignmentField))
        target.alignment = source.alignment;
    if (!(keep & ListField))
        target.list = source.list;
    if (!(keep & IndentField)) {
        target.indentLeft = source.indentLeft;
        target.indentFirstLine = source.indentFirstLine;
        target.indentRight = source.indentRight;
    }
    if (!(keep & SpaceBeforeField))
        target.spaceBefore = source.spaceBefore;
    if (!(keep & SpaceAfterField))
        target.spaceAfter = source.spaceAfter;
    if (!(keep & LineSpacingField)) {
        target.lineSpacing = source.lineSpacing;
        target.lineHeight = source.lineHeight;
    }
    if (!(keep & KeepWithNextField))
        target.keepWithNext = source.keepWithNext;
    if (!(keep & KeepLinesField))
        target.keepLines = source.keepLines;
    if (!(keep & WidowControlField))
        target.widowControl = source.widowControl;
    if (!(keep & ContextualSpacingField))
        target.contextualSpacing = source.contextualSpacing;
}

CharacterProperties propertiesFor(const CharacterStyle &base, const CharacterStyle &value) {
    CharacterProperties result;
    if (fontsDiffer(base, value)) {
        result.family = value.family;
        if (activeThemeFont(value.themeFont, value.family) != ThemeFontSlot::None)
            result.themeFont = value.themeFont;
    }
    if (base.size != value.size)
        result.size = value.size;
    if (base.bold != value.bold)
        result.bold = value.bold;
    if (base.italic != value.italic)
        result.italic = value.italic;
    if (base.underline != value.underline || base.underlineStyle != value.underlineStyle) {
        result.underline = value.underline;
        if (value.underline && value.underlineStyle != UnderlineStyle::Single)
            result.underlineStyle = value.underlineStyle;
    }
    if (base.strike != value.strike)
        result.strike = value.strike;
    if (base.caps != value.caps)
        result.caps = value.caps;
    if (base.smallCaps != value.smallCaps)
        result.smallCaps = value.smallCaps;
    if (base.color != value.color ||
        activeTheme(base.theme, base.color) != activeTheme(value.theme, value.color)) {
        result.color = value.color;
        result.theme = activeTheme(value.theme, value.color);
    }
    if (base.highlight != value.highlight)
        result.highlight = value.highlight;
    if (base.baseline != value.baseline)
        result.baseline = value.baseline;
    if (base.spacing != value.spacing)
        result.spacing = value.spacing;
    return result;
}

ParagraphProperties propertiesFor(const ParagraphFormat &base, const ParagraphFormat &value) {
    ParagraphProperties result;
    if (base.tabs != value.tabs)
        result.tabs = value.tabs;
    if (base.alignment != value.alignment)
        result.alignment = value.alignment;
    if (base.list != value.list)
        result.list = value.list;
    if (base.indentLeft != value.indentLeft)
        result.indentLeft = value.indentLeft;
    if (base.indentFirstLine != value.indentFirstLine)
        result.indentFirstLine = value.indentFirstLine;
    if (base.indentRight != value.indentRight)
        result.indentRight = value.indentRight;
    if (base.spaceBefore != value.spaceBefore)
        result.spaceBefore = value.spaceBefore;
    if (base.spaceAfter != value.spaceAfter)
        result.spaceAfter = value.spaceAfter;
    if (base.lineSpacing != value.lineSpacing || base.lineHeight != value.lineHeight) {
        result.lineSpacing = value.lineSpacing;
        if (value.lineHeight.rule != LineRule::Multiple)
            result.lineHeight = value.lineHeight;
    }
    if (base.keepWithNext != value.keepWithNext)
        result.keepWithNext = value.keepWithNext;
    if (base.keepLines != value.keepLines)
        result.keepLines = value.keepLines;
    if (base.widowControl != value.widowControl)
        result.widowControl = value.widowControl;
    if (base.contextualSpacing != value.contextualSpacing)
        result.contextualSpacing = value.contextualSpacing;
    return result;
}

void adoptStyles(Document &document) {
    validateStyles(document.styles);
    std::unordered_map<std::string, ResolvedStyle> resolved;
    document.paragraphs.editEach([&](Paragraph &paragraph) {
        if (!document.styles.find(paragraph.style))
            paragraph.style = "Normal";
        auto found = resolved.find(paragraph.style);
        if (found == resolved.end())
            found =
                resolved.emplace(paragraph.style, resolveStyle(document.styles, paragraph.style))
                    .first;
        paragraph.direct |= differingFields(static_cast<const ParagraphFormat &>(paragraph),
                                            found->second.paragraph);
        if (auto &was = paragraph.formatChange) {
            if (!document.styles.find(was->style))
                was->style = "Normal";
            was->direct |=
                differingFields(was->format, resolveStyle(document.styles, was->style).paragraph);
        }
        for (auto &run : paragraph.runs) {
            if (auto &was = run.formatChange) {
                if (!was->characterStyle.empty() &&
                    !document.styles.findCharacter(was->characterStyle))
                    was->characterStyle.clear();
                was->direct |= differingFields(
                    was->style, inheritedCharacter(document.styles, found->second.character,
                                                   was->characterStyle));
            }
            if (!run.characterStyle.empty() && !document.styles.findCharacter(run.characterStyle))
                run.characterStyle.clear();
            run.direct |= differingFields(
                run.style,
                inheritedCharacter(document.styles, found->second.character, run.characterStyle));
        }
    });
}

Paragraph styledParagraph(const Document &document, std::uint64_t id, const std::string &style) {
    const auto resolved = resolveStyle(document.styles, style);
    Paragraph paragraph(id);
    static_cast<ParagraphFormat &>(paragraph) = resolved.paragraph;
    paragraph.style = style;
    paragraph.runs = {{u"", resolved.character}};
    return paragraph;
}
} // namespace wf
