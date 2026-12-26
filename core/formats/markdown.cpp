#include "core/formats/markdown.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <set>
#include <string_view>
#include <unicode/uchar.h>

namespace wf {
namespace {
using View = std::string_view;
constexpr std::size_t maxBytes = 4 * 1024 * 1024;
constexpr std::size_t maxLine = 64 * 1024;
constexpr std::size_t maxParagraphs = 20000;
constexpr std::size_t maxTableRows = 1000;
constexpr std::size_t maxTableColumns = 10;

bool punctuation(unsigned char c) {
    return (c >= '!' && c <= '/') || (c >= ':' && c <= '@') ||
           (c >= '[' && c <= 0x60) || (c >= '{' && c <= '~');
}

View trim(View text) {
    const auto first = text.find_first_not_of(" \t");
    if (first == View::npos)
        return {};
    return text.substr(first, text.find_last_not_of(" \t") - first + 1);
}

// Code (inline code and code blocks) is text in this monospaced font.
constexpr auto codeFamily = "Courier New";
CharacterStyle codeStyle(CharacterStyle style) {
    style.family = codeFamily;
    return style;
}

// Columns of leading indentation (a tab counts as 4).
std::size_t indentation(View line) {
    std::size_t columns = 0;
    for (const char c : line) {
        if (c == ' ')
            ++columns;
        else if (c == '\t')
            columns += 4 - columns % 4;
        else
            break;
    }
    return columns;
}

// The line without its first `columns` columns of indentation.
View unindent(View line, std::size_t columns) {
    std::size_t at = 0, removed = 0;
    while (at < line.size() && removed < columns && (line[at] == ' ' || line[at] == '\t')) {
        removed += line[at] == '\t' ? 4 - removed % 4 : 1;
        ++at;
    }
    return line.substr(at);
}

CharacterStyle linkStyle(CharacterStyle style) {
    // The presentation used by Editor::setLink.
    style.color = 0xff0563c1;
    style.theme = {};
    style.underline = true;
    style.underlineStyle = UnderlineStyle::Single;
    return style;
}

bool usableLink(const std::string &target) {
    if (!externalLink(target) || target.find_first_of("\\<>\"") != std::string::npos)
        return false;
    if (target.size() > 2048)
        return false;
    const View url(target);
    const auto authority = url.find("://");
    if (authority != View::npos &&
        (url.size() == authority + 3 || View("/?#").find(url[authority + 3]) != View::npos))
        return false;
    for (std::size_t i = 0; i + 2 < target.size(); ++i) {
        if (target[i] != '%')
            continue;
        unsigned byte = 0;
        const auto end = target.data() + i + 3;
        const auto parsed = std::from_chars(target.data() + i + 1, end, byte, 16);
        if (parsed.ec == std::errc{} && parsed.ptr == end &&
            (byte < 32 || byte == 127 || byte == '\\'))
            return false;
    }
    try {
        validateLink(target);
        for (const auto ch : utf16(target))
            if (u_isUWhiteSpace(ch) || u_iscntrl(ch))
                return false;
    } catch (const std::invalid_argument &) {
        return false;
    } catch (const std::runtime_error &) {
        return false;
    }
    return true;
}

bool decodeEntity(View text, std::string &out) {
    constexpr std::pair<View, char> named[] = {
        {"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}
    };
    for (const auto &[name, value] : named) {
        if (text == name) {
            out += value;
            return true;
        }
    }
    if (!text.starts_with('#'))
        return false;
    text.remove_prefix(1);
    int base = 10;
    if (text.starts_with('x') || text.starts_with('X')) {
        text.remove_prefix(1);
        base = 16;
    }
    unsigned scalar = 0;
    const auto end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), end, scalar, base);
    if (parsed.ec != std::errc{} || parsed.ptr != end || scalar > 0x10ffff ||
        (scalar >= 0xd800 && scalar <= 0xdfff))
        return false;
    if (scalar <= 0xffff) {
        out += utf8(std::u16string(1, static_cast<char16_t>(scalar)));
    } else {
        scalar -= 0x10000;
        out += utf8({static_cast<char16_t>(0xd800 + (scalar >> 10)),
                     static_cast<char16_t>(0xdc00 + (scalar & 0x3ff))});
    }
    return true;
}

// Consume one supported backslash escape or entity, or leave the caller at the literal byte.
bool unescape(View text, std::size_t &pos, std::string &out, bool destination = false) {
    if (text[pos] == '\\' && pos + 1 < text.size() && punctuation(text[pos + 1])) {
        out += text[pos + 1];
        pos += 2;
        return true;
    }
    if (text[pos] == '&') {
        const auto end = text.substr(pos, 33).find(';');
        if (end != View::npos) {
            std::string decoded;
            if (decodeEntity(text.substr(pos + 1, end - 1), decoded) &&
                (destination || std::none_of(decoded.begin(), decoded.end(), [](unsigned char c) {
                     return c < 32 && c != '\t';
                 }))) {
                out += decoded;
                pos += end + 1;
                return true;
            }
        }
    }
    return false;
}

std::string decodedDestination(View source) {
    std::string result;
    for (std::size_t i = 0; i < source.size();)
        if (!unescape(source, i, result, true))
            result += source[i++];
    return result;
}

struct Link {
    std::string label;
    View destination;
    std::size_t length;
    bool unsupportedLabel = false;
};

std::optional<Link> inlineLink(View text) {
    std::string label;
    std::size_t at = 1;
    bool unsupportedLabel = false;
    while (at < text.size() && text[at] != '[' && text[at] != ']') {
        if (!unescape(text, at, label)) {
            unsupportedLabel = unsupportedLabel || View("*_~<").find(text[at]) != View::npos ||
                               text[at] == '`';
            label += text[at++];
        }
    }
    if (!text.substr(at).starts_with("]("))
        return {};
    at += 2;
    const bool angle = text.substr(at).starts_with('<');
    at += angle;
    const auto start = at;
    int depth = 0;
    while (at < text.size()) {
        const auto c = text[at];
        if (c == '\\' && at + 1 < text.size() && punctuation(text[at + 1])) {
            at += 2;
            continue;
        }
        if (c == '[' || c == '<' || c == ' ' || c == '\t')
            return {};
        if (angle && c == '>')
            break;
        if (!angle && c == ')' && depth == 0)
            break;
        if (!angle && c == '(' && ++depth > 16)
            return {};
        if (!angle && c == ')')
            --depth;
        ++at;
    }
    if (!text.substr(at).starts_with(angle ? ">)" : ")"))
        return {};
    return Link{std::move(label), text.substr(start, at - start), at + (angle ? 2 : 1), unsupportedLabel};
}

std::string headingId(unsigned level) {
    return "Heading" + std::to_string(level);
}

ParagraphStyle extraHeading(unsigned level) {
    ParagraphStyle style{headingId(level), "Heading " + std::to_string(level),
                         "Heading2", "Normal", {}, {}};
    style.character.size = 18 - level;
    return style;
}

struct Marker {
    ListKind kind = ListKind::None;
    char delimiter = 0;
    unsigned start = 1;
    View body;
};

Marker listMarker(View line) {
    const auto end = line.find_first_of(" \t");
    const auto token = line.substr(0, end);
    const auto body = end == View::npos ? View{} : trim(line.substr(end));
    if (token.size() == 1 && View("-+*").find(token.front()) != View::npos)
        return {ListKind::Bullet, token.front(), 1, body};
    if (token.size() >= 2 && token.size() <= 10 &&
        (token.back() == '.' || token.back() == ')')) {
        unsigned start = 0;
        const auto last = token.data() + token.size() - 1;
        const auto parsed = std::from_chars(token.data(), last, start);
        if (parsed.ec == std::errc{} && parsed.ptr == last)
            return {ListKind::Decimal, token.back(), start, body};
    }
    return {};
}

bool pipeCells(View line, std::vector<View> &cells) {
    cells.clear();
    line = trim(line);
    const bool leading = line.starts_with('|');
    if (leading)
        line.remove_prefix(1);
    bool hasPipe = leading;
    std::size_t start = 0;
    for (std::size_t i = 0; i < line.size(); ++i) {
        if (line[i] == '\\' && i + 1 < line.size() && punctuation(line[i + 1]))
            ++i;
        else if (line[i] == '|') {
            hasPipe = true;
            cells.push_back(trim(line.substr(start, i - start)));
            start = i + 1;
        }
    }
    if (start < line.size() || !hasPipe || cells.empty())
        cells.push_back(trim(line.substr(start)));
    return hasPipe;
}

bool only(View text, char marker) {
    return !text.empty() && text.find_first_not_of(marker) == View::npos;
}

bool rule(View line) {
    if (line.empty() || View("-*_").find(line.front()) == View::npos)
        return false;
    std::size_t count = 0;
    for (const char c : line) {
        if (c == line.front())
            ++count;
        else if (c != ' ' && c != '\t')
            return false;
    }
    return count >= 3;
}

class Importer {
  public:
    explicit Importer(View source);
    MarkdownImport read();

  private:
    void warn(const char *message) { warnings_.insert(message); }
    void append(View line, unsigned heading = 0, bool literal = false);
    void appendCode(View line);
    bool table(std::size_t &line);
    bool unsupported(std::size_t &line, bool inList);
    std::vector<View> lines_;
    MarkdownImport result_;
    std::set<std::string> warnings_;
};

Importer::Importer(View source) {
    result_.document.paragraphs.clear();
    while (!source.empty()) {
        const auto end = source.find_first_of("\r\n");
        const auto line = source.substr(0, end);
        if (line.size() > maxLine || lines_.size() == maxParagraphs)
            throw std::invalid_argument("Markdown input exceeds the line limits");
        lines_.push_back(line);
        if (end == View::npos)
            break;
        source.remove_prefix(end + (source.substr(end).starts_with("\r\n") ? 2 : 1));
    }
}

void Importer::append(View line, unsigned heading, bool literal) {
    auto &doc = result_.document;
    if (doc.paragraphs.size() == maxParagraphs || line.size() > maxLine)
        throw std::invalid_argument("Markdown input exceeds the paragraph limits");
    const auto style = heading ? headingId(heading) : "Normal";
    if (heading > 2 && !doc.styles.find(style))
        doc.styles.paragraphStyles.push_back(extraHeading(heading));
    auto paragraph = styledParagraph(doc, doc.allocateId(), style);
    const auto character = paragraph.runs.front().style;
    paragraph.runs.clear();
    std::string plain;
    auto run = [&](const std::string &text, const std::string &link = {}, bool code = false) {
        if (text.empty())
            return;
        const auto style = !link.empty() ? linkStyle(character) : code ? codeStyle(character) : character;
        if (!paragraph.runs.empty() && paragraph.runs.back().link == link &&
            paragraph.runs.back().style == style) {
            paragraph.runs.back().appendText(utf16(text));
        } else {
            paragraph.runs.emplace_back(utf16(text), style);
            auto &inserted = paragraph.runs.back();
            inserted.link = link;
            inserted.direct = differingFields(style, character);
        }
    };
    auto addLink = [&](const std::string &label, View destination) {
        auto target = decodedDestination(destination);
        if (!usableLink(target) || label.empty()) {
            warn("Unsupported or unsafe Markdown link omitted; its label was kept.");
            plain += label;
        } else {
            run(plain);
            plain.clear();
            run(label, target);
        }
    };
    if (literal)
        plain = line;
    for (std::size_t i = 0; !literal && i < line.size();) {
        if (unescape(line, i, plain))
            continue;
        const auto rest = line.substr(i);
        const bool image = rest.starts_with("![");
        if (image || rest.starts_with('[')) {
            if (const auto link = inlineLink(rest.substr(image ? 1 : 0))) {
                const auto bytes = link->length + (image ? 1 : 0);
                if (image) {
                    warn("Markdown image syntax kept as text.");
                    plain += rest.substr(0, bytes);
                } else {
                    if (link->unsupportedLabel)
                        warn("Unsupported formatting in a Markdown link label kept as text.");
                    addLink(link->label, link->destination);
                }
                i += bytes;
                continue;
            }
            if (image) {
                warn("Markdown image syntax kept as text.");
                // Do not retry its alt text as a link.
                plain += rest.substr(0, 2);
                i += 2;
                continue;
            }
        }
        if (rest.starts_with('<')) {
            const auto end = rest.find_first_of("<>", 1);
            if (end != View::npos && rest[end] == '>') {
                const auto target = rest.substr(1, end - 1);
                if (target.find("://") != View::npos || target.starts_with("mailto:")) {
                    addLink(std::string(target), target);
                } else {
                    warn("Unsupported Markdown HTML or angle syntax kept as text.");
                    plain += rest.substr(0, end + 1);
                }
                i += end + 1;
                continue;
            }
        }
        if (rest.starts_with(char(0x60))) {
            // Inline code: the text between matching backtick strings, in the code font and
            // taken literally. One space just inside both ends is padding.
            const auto width = std::min(rest.find_first_not_of(char(0x60)), rest.size());
            std::size_t close = View::npos;
            for (auto at = width; at < rest.size();) {
                const auto start = rest.find(char(0x60), at);
                if (start == View::npos)
                    break;
                const auto stop = std::min(rest.find_first_not_of(char(0x60), start), rest.size());
                if (stop - start == width) {
                    close = start;
                    break;
                }
                at = stop;
            }
            if (close == View::npos) {
                plain += rest.substr(0, width);
                i += width;
                continue;
            }
            auto code = rest.substr(width, close - width);
            if (code.size() >= 2 && code.front() == ' ' && code.back() == ' ' &&
                code.find_first_not_of(' ') != View::npos)
                code = code.substr(1, code.size() - 2);
            run(plain);
            plain.clear();
            run(std::string(code), {}, true);
            i += close + width;
            continue;
        }
        if (View("*_~[").find(line[i]) != View::npos ||
            (line[i] == '&' && rest.substr(0, 33).find(';') != View::npos))
            warn("Possible unsupported Markdown inline syntax kept as text.");
        plain += line[i++];
    }
    run(plain);
    if (paragraph.runs.empty())
        paragraph.runs.emplace_back(u"", character);
    doc.paragraphs.push_back(std::move(paragraph));
}

bool Importer::table(std::size_t &line) {
    if (line + 1 >= lines_.size())
        return false;
    std::vector<View> cells, delimiter;
    if (!pipeCells(lines_[line], cells))
        return false;
    pipeCells(lines_[line + 1], delimiter);
    bool aligned = false;
    for (auto marker : delimiter) {
        if (marker.starts_with(':')) {
            marker.remove_prefix(1);
            aligned = true;
        }
        if (marker.ends_with(':')) {
            marker.remove_suffix(1);
            aligned = true;
        }
        if (!only(marker, '-'))
            return false;
    }
    const auto columns = cells.size();
    const auto first = line;
    line += 2;
    std::vector<View> body;
    bool rectangular = delimiter.size() == columns;
    while (line < lines_.size() && pipeCells(lines_[line], body)) {
        rectangular = rectangular && body.size() == columns;
        ++line;
    }
    const auto rows = line - first - 1;
    if (columns > maxTableColumns || rows > maxTableRows)
        throw std::invalid_argument("Markdown table exceeds 1000 rows or 10 columns");
    if (!rectangular) {
        warn("Nonrectangular Markdown table kept as text.");
        for (auto i = first; i < line; ++i)
            append(lines_[i], 0, true);
        return true;
    }
    if (aligned)
        warn("Markdown table column alignment omitted.");
    auto &doc = result_.document;
    if (!doc.paragraphs.empty() && doc.paragraphs.back().cell)
        append({});
    Table grid;
    grid.id = doc.allocateId();
    grid.rows = rows;
    grid.columns = columns;
    grid.headerRows = 1;
    for (std::size_t row = 0; row < rows; ++row) {
        if (row)
            pipeCells(lines_[first + row + 1], cells);
        for (std::size_t col = 0; col < columns; ++col) {
            append(cells[col]);
            doc.paragraphs.edit(doc.paragraphs.size() - 1).cell = {grid.id, row, col};
        }
    }
    doc.tables.push_back(std::move(grid));
    return true;
}

// One code line: a Normal paragraph without space after, its text in the code font.
void Importer::appendCode(View line) {
    auto &doc = result_.document;
    if (doc.paragraphs.size() == maxParagraphs || line.size() > maxLine)
        throw std::invalid_argument("Markdown input exceeds the paragraph limits");
    auto paragraph = styledParagraph(doc, doc.allocateId(), "Normal");
    const auto character = paragraph.runs.front().style;
    paragraph.runs = {Run(utf16(std::string(line)), codeStyle(character))};
    paragraph.runs.front().direct = FamilyField;
    paragraph.spaceAfter = 0;
    paragraph.direct |= SpaceAfterField;
    doc.paragraphs.push_back(std::move(paragraph));
}

bool Importer::unsupported(std::size_t &line, bool inList) {
    const auto raw = lines_[line];
    const auto text = trim(raw);
    const char fence = text.empty() ? 0 : text.front();
    if ((fence == 0x60 || fence == '~') && text.size() >= 3 &&
        text[1] == fence && text[2] == fence && indentation(raw) < 4) {
        // A fenced code block: each line a code paragraph, indented as far as its fence less.
        const auto firstOther = text.find_first_not_of(fence);
        const auto width = firstOther == View::npos ? text.size() : firstOther;
        if (!trim(text.substr(width)).empty())
            warn("Markdown code block languages were omitted.");
        const auto indent = indentation(raw);
        ++line;
        while (line < lines_.size()) {
            const auto closing = trim(lines_[line]);
            if (closing.size() >= width && only(closing, fence) && indentation(lines_[line]) < 4) {
                ++line;
                break;
            }
            appendCode(unindent(lines_[line++], indent));
        }
        return true;
    }
    if (!inList && indentation(raw) >= 4) {
        // An indented code block: indented lines, with blank lines between them.
        auto end = line;
        for (auto next = line; next < lines_.size(); ++next) {
            if (trim(lines_[next]).empty())
                continue;
            if (indentation(lines_[next]) < 4)
                break;
            end = next + 1;
        }
        while (line < end)
            appendCode(unindent(lines_[line++], 4));
        return true;
    }
    if (raw.starts_with(' ') || raw.starts_with('\t')) {
        if (indentation(raw) >= 4 || listMarker(text).kind != ListKind::None) {
            warn("Indented Markdown list continuation kept as text.");
            append(raw, 0, true);
            ++line;
            return true;
        }
    }
    if (text.starts_with('>') || rule(text) || text.starts_with("[^")) {
        warn("Unsupported Markdown quote, thematic break, or footnote kept as text.");
        append(raw, 0, true);
        ++line;
        return true;
    }
    return false;
}

MarkdownImport Importer::read() {
    auto &doc = result_.document;
    std::string paragraph;
    auto flush = [&] {
        if (!paragraph.empty()) {
            append(paragraph);
            paragraph.clear();
        }
    };
    Marker active;
    std::uint64_t listId = 0;
    // The indentation of each open list level's markers, and which levels of the current
    // list definition have been given their kind.
    std::vector<std::size_t> levels;
    std::array<bool, listLevels> levelSet{};
    for (std::size_t line = 0; line < lines_.size();) {
        auto text = trim(lines_[line]);
        if (text.empty()) {
            flush();
            ++line;
            continue;
        }
        const auto marker = listMarker(text);
        const bool block = marker.kind != ListKind::None || text.starts_with('#') ||
                           text.starts_with('>') || text.starts_with('~') ||
                           text.starts_with(char(0x60)) || lines_[line].starts_with("    ") ||
                           lines_[line].starts_with('\t') || rule(text);
        if (!paragraph.empty() && (only(text, '=') || only(text, '-'))) {
            append(paragraph, text.front() == '=' ? 1 : 2);
            paragraph.clear();
            ++line;
            continue;
        }
        if (block)
            flush();
        const auto indent = indentation(lines_[line]);
        // A list item: at the top level, or indented under an open list (a nested item).
        const bool item = marker.kind != ListKind::None &&
                          (active.kind != ListKind::None ? indent < 4 * listLevels : indent < 4);
        if ((!item && unsupported(line, active.kind != ListKind::None)) ||
            (!item && paragraph.empty() && table(line))) {
            active = {};
            levels.clear();
            continue;
        }
        if (marker.kind != ListKind::None) {
            if (marker.start > 32767)
                throw std::invalid_argument("Markdown ordered list start exceeds 32767");
            while (!levels.empty() && indent < levels.back())
                levels.pop_back();
            if (levels.empty() || (indent >= levels.back() + 2 && levels.size() < listLevels))
                levels.push_back(indent);
            const auto level = levels.size() - 1;
            if (!level && (active.kind != marker.kind || active.delimiter != marker.delimiter)) {
                ListDefinition definition;
                definition.id = doc.allocateId();
                doc.lists.push_back(definition);
                listId = definition.id;
                levelSet = {};
            }
            auto &definition = *std::ranges::find(doc.lists, listId, &ListDefinition::id);
            if (!levelSet[level]) {
                levelSet[level] = true;
                definition.levels[level] = builtinListLevel(marker.kind, level);
                definition.levels[level].start = marker.start;
            }
            if (!level)
                active = marker;
            if (marker.body.starts_with("[ ] ") || marker.body.starts_with("[x] ") ||
                marker.body.starts_with("[X] ")) {
                warn("Markdown task marker kept as text.");
                append(marker.body, 0, true);
            } else {
                append(marker.body);
            }
            auto &entry = doc.paragraphs.edit(doc.paragraphs.size() - 1);
            entry.list = marker.kind;
            entry.listId = listId;
            entry.listLevel = static_cast<std::uint8_t>(levels.size() - 1);
            entry.direct |= ListField;
            if (entry.listLevel) {
                // As Increase indent does: 18 pt a level.
                entry.indentLeft = 18.0 * entry.listLevel;
                entry.direct |= IndentField;
            }
        } else {
            if (active.kind != ListKind::None && line && !trim(lines_[line - 1]).empty())
                warn("Possible Markdown list continuation kept as a separate paragraph.");
            active = {};
            levels.clear();
            unsigned hashes = 0;
            while (hashes < text.size() && hashes < 7 && text[hashes] == '#')
                ++hashes;
            if (hashes && hashes <= 6 &&
                (hashes == text.size() || text[hashes] == ' ' || text[hashes] == '\t')) {
                auto title = trim(text.substr(hashes));
                const auto tail = title.find_last_not_of('#');
                if (tail == View::npos)
                    title = {};
                else if (tail + 1 < title.size() && trim(title.substr(tail, 1)).empty())
                    title = trim(title.substr(0, tail));
                append(title, hashes);
            } else {
                const auto raw = lines_[line];
                if (raw.ends_with("  ") || raw.ends_with('\\'))
                    warn("Markdown hard line break flattened.");
                if (!paragraph.empty())
                    paragraph += ' ';
                if (paragraph.size() + text.size() > maxLine)
                    throw std::invalid_argument("Markdown paragraph exceeds 64 KiB");
                if (text.ends_with('\\') && !text.ends_with("\\\\"))
                    text.remove_suffix(1);
                paragraph += text;
            }
        }
        ++line;
    }
    flush();
    if (doc.paragraphs.empty())
        doc.paragraphs.push_back(Paragraph{1});
    else if (doc.paragraphs.back().cell)
        append({});
    validateDocument(doc);
    result_.warnings.assign(warnings_.begin(), warnings_.end());
    return std::move(result_);
}

[[noreturn]] void unsupportedExport(const char *feature) {
    throw std::invalid_argument(std::string("Markdown export cannot represent ") + feature);
}

unsigned headingLevel(const std::string &style) {
    if (style.size() == 8 && style.starts_with("Heading") &&
        style.back() >= '1' && style.back() <= '6')
        return style.back() - '0';
    return 0;
}

// Spaces are escaped only where Markdown would drop them: at the paragraph's ends.
std::string escapeText(const std::u16string &text, bool atStart = true, bool atEnd = true) {
    const auto bytes = utf8(text);
    std::string result;
    const auto first = atStart ? bytes.find_first_not_of(' ') : 0;
    const auto last = atEnd ? bytes.find_last_not_of(' ') : bytes.size();
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        const auto ch = bytes[i];
        if (ch == '\t') {
            result += "&#9;";
        } else if (ch == ' ' && (first == std::string::npos || i < first || i > last)) {
            result += "&#32;";
        } else if (View(bytes).substr(i).starts_with("\xef\xbb\xbf")) {
            result += "&#65279;";
            i += 2;
        } else {
            if (punctuation(ch))
                result += '\\';
            result += ch;
        }
    }
    return result;
}

std::string escapeDestination(View target) {
    std::string result;
    for (const auto ch : target) {
        switch (ch) {
        case '&': result += "&amp;"; break;
        case '|': result += "&#124;"; break;
        case '[': result += "&#91;"; break;
        default: result += ch; break;
        }
    }
    return result;
}

// A code paragraph: Normal, without space after, all its text in the code font.
bool codeParagraph(const Document &doc, const Paragraph &paragraph) {
    if (paragraph.style != "Normal" || paragraph.list != ListKind::None || paragraph.cell)
        return false;
    auto inherited = resolveStyle(doc.styles, paragraph.style);
    inherited.paragraph.spaceAfter = 0;
    return static_cast<const ParagraphFormat &>(paragraph) == inherited.paragraph && !paragraph.sectionBreak &&
           std::ranges::all_of(paragraph.runs, [&](const Run &run) {
               return !run.atom() && !run.tracked() && run.link.empty() && run.characterStyle.empty() &&
                      run.style == codeStyle(inherited.character);
           });
}

// Inline code between backtick strings longer than any inside it.
std::string inlineCode(const std::u16string &text) {
    const auto bytes = utf8(text);
    std::size_t longest = 0, current = 0;
    for (const char c : bytes) {
        current = c == char(0x60) ? current + 1 : 0;
        longest = std::max(longest, current);
    }
    const std::string fence(longest + 1, char(0x60));
    const bool pad = bytes.front() == char(0x60) || bytes.back() == char(0x60) ||
                     (bytes.front() == ' ' && bytes.back() == ' ');
    if (bytes.find_first_of("\t") != std::string::npos)
        unsupportedExport("a tab in inline code");
    return pad ? fence + " " + bytes + " " + fence : fence + bytes + fence;
}

std::string exportText(const Document &doc, const Paragraph &paragraph) {
    auto inherited = resolveStyle(doc.styles, paragraph.style);
    inherited.paragraph.list = paragraph.list;
    inherited.paragraph.listId = paragraph.listId;
    inherited.paragraph.listLevel = paragraph.listLevel;
    if (paragraph.list != ListKind::None)
        inherited.paragraph.indentLeft = 18.0 * paragraph.listLevel; // as Increase indent
    if (paragraph.sectionBreak ||
        static_cast<const ParagraphFormat &>(paragraph) != inherited.paragraph)
        unsupportedExport("paragraph formatting, section breaks, or nested list indents");
    std::string result;
    std::u16string text;
    std::string target;
    auto flush = [&](bool end = false) {
        if (target.empty())
            result += escapeText(text, result.empty(), end);
        else if (text.empty())
            unsupportedExport("an empty hyperlink");
        else
            result += "[" + escapeText(text) + "](<" + escapeDestination(target) + ">)";
        text.clear();
        if (result.size() > maxLine)
            throw std::invalid_argument("Markdown output exceeds the line limit");
    };
    for (const auto &run : paragraph.runs) {
        if (run.link.empty() && !run.atom() && !run.tracked() && run.characterStyle.empty() &&
            run.style == codeStyle(inherited.character) && !run.text().empty()) {
            flush();
            target.clear();
            result += inlineCode(run.text());
            continue;
        }
        if (run.atom() || run.tracked() || !run.characterStyle.empty() ||
            (run.style != inherited.character &&
             (run.link.empty() || run.style != linkStyle(inherited.character))))
            unsupportedExport("inline objects, tracked changes, or character formatting");
        if (run.link != target) {
            flush();
            target = run.link;
            if (!target.empty() && !usableLink(target))
                unsupportedExport("a link outside HTTP, HTTPS, or mailto");
        }
        if (run.text().size() > maxLine - text.size())
            throw std::invalid_argument("Markdown output exceeds the line limit");
        text += run.text();
    }
    flush(true);
    return result;
}

class Exporter {
  public:
    explicit Exporter(const Document &document) : doc_(document) {}
    std::string write();

  private:
    void line(const std::string &text);
    void table(std::size_t &paragraph);
    const Document &doc_;
    std::map<std::uint64_t, const Table *> tables_;
    std::string output_;
    std::size_t lines_ = 0;
};

void Exporter::line(const std::string &text) {
    if (text.size() > maxLine || ++lines_ > maxParagraphs ||
        output_.size() + text.size() + 1 > maxBytes)
        throw std::invalid_argument("Markdown output exceeds the byte or line limits");
    output_ += text;
    output_ += '\n';
}

void Exporter::table(std::size_t &paragraph) {
    const auto &grid = *tables_.at(doc_.paragraphs[paragraph].cell->tableId);
    Table expected;
    expected.id = grid.id;
    expected.rows = grid.rows;
    expected.columns = grid.columns;
    expected.headerRows = 1;
    if (grid != expected)
        unsupportedExport("table geometry, merges, custom formatting, or a table without one header row");
    for (std::size_t row = 0; row < grid.rows; ++row) {
        std::string cells = "|";
        std::string delimiter = "|";
        for (std::size_t col = 0; col < grid.columns; ++col) {
            if (paragraph >= doc_.paragraphs.size())
                unsupportedExport("an incomplete table");
            const auto &p = doc_.paragraphs[paragraph++];
            if (p.cell != TableCell{grid.id, row, col} || p.style != "Normal" || p.list != ListKind::None)
                unsupportedExport("table cells with multiple paragraphs, lists, or headings");
            cells += " " + exportText(doc_, p) + " |";
            delimiter += " --- |";
        }
        line(cells);
        if (!row)
            line(delimiter);
    }
}

std::string Exporter::write() {
    if (doc_.paragraphs.size() > maxParagraphs)
        throw std::invalid_argument("Markdown output exceeds the paragraph limit");
    if (doc_.page != PageStyle{} || !doc_.bookmarks.empty() || !doc_.images.empty() ||
        !doc_.footnotes.empty() || !doc_.fields.empty() || !doc_.comments.empty() ||
        !doc_.controls.empty() || !doc_.editableRegions.empty() || doc_.protection != Protection{} ||
        !doc_.revisions.empty() || doc_.trackChanges || doc_.docxSource || doc_.preserved)
        unsupportedExport("page settings, annotations, images, revisions, or preserved DOCX content");
    auto styles = builtinStyles();
    for (const auto &style : doc_.styles.paragraphStyles) {
        const auto level = headingLevel(style.id);
        if (level > 2)
            styles.paragraphStyles.push_back(extraHeading(level));
    }
    if (!doc_.styles.characterStyles.empty() ||
        styles.paragraphStyles.size() != doc_.styles.paragraphStyles.size())
        unsupportedExport("custom styles");
    for (const auto &style : doc_.styles.paragraphStyles) {
        if (const auto *expected = styles.find(style.id); !expected || style != *expected)
            unsupportedExport("custom styles");
    }
    validateDocument(doc_);
    for (const auto &grid : doc_.tables) {
        if (grid.parent)
            unsupportedExport("tables inside table cells");
        tables_.emplace(grid.id, &grid);
    }

    std::set<std::uint64_t> usedLists;
    ListKind previous = ListKind::None;
    std::uint64_t previousId = 0;
    char bullet = '-';
    char ordered = '.';
    // Per list level: the next number (-1 before the level's first item) and the width of
    // the item's marker, which the levels below are indented by.
    std::array<std::int64_t, listLevels> numbers{};
    std::array<std::size_t, listLevels> widths{};
    for (std::size_t i = 0; i < doc_.paragraphs.size();) {
        const auto &p = doc_.paragraphs[i];
        if (codeParagraph(doc_, p)) {
            // Consecutive code paragraphs are one fenced code block.
            auto end = i;
            std::size_t longest = 0;
            for (; end < doc_.paragraphs.size() && codeParagraph(doc_, doc_.paragraphs[end]); ++end) {
                std::size_t current = 0;
                for (const char c : utf8(doc_.paragraphs[end].text())) {
                    current = c == char(0x60) ? current + 1 : 0;
                    longest = std::max(longest, current);
                }
            }
            if (i)
                line("");
            const std::string fence(std::max<std::size_t>(3, longest + 1), char(0x60));
            line(fence);
            for (; i < end; ++i)
                line(utf8(doc_.paragraphs[i].text()));
            line(fence);
            previous = ListKind::None;
            previousId = 0;
            continue;
        }
        // The model needs a normal body paragraph after each table, even at EOF
        // or between adjacent tables. Markdown needs only the block boundary.
        if (i && !p.cell && doc_.paragraphs[i - 1].cell &&
            (i + 1 == doc_.paragraphs.size() || doc_.paragraphs[i + 1].cell) &&
            p.style == "Normal" && p.list == ListKind::None && exportText(doc_, p).empty()) {
            ++i;
            continue;
        }
        // Items of one list definition, at any level, are one Markdown list.
        const bool sameList = p.list != ListKind::None && previous != ListKind::None && !p.cell &&
                              p.listId == previousId && (p.listId || p.list == previous);
        if (p.list != ListKind::None && !sameList && p.listLevel)
            unsupportedExport("a nested list item without a list item above it");
        if (i && !sameList)
            line("");
        if (p.cell) {
            table(i);
            previous = ListKind::None;
            continue;
        }
        const auto level = headingLevel(p.style);
        if (p.style != "Normal" && !level)
            unsupportedExport("a paragraph style other than Normal or Heading 1–6");
        auto body = exportText(doc_, p);
        if (p.list != ListKind::None) {
            if (level)
                unsupportedExport("a list item that is also a heading");
            const auto *definition = p.listId ? doc_.list(p.listId) : nullptr;
            if (!sameList) {
                if (definition) {
                    // Each level Wordforge's own bullets or numbers (any start), or unused.
                    for (std::size_t n = 0; n < listLevels; ++n) {
                        auto level = definition->levels[n];
                        const auto start = level.start;
                        level.start = 1;
                        if (level != ListLevel{} && level != builtinListLevel(ListKind::Bullet, n) &&
                            level != builtinListLevel(ListKind::Decimal, n))
                            unsupportedExport("custom numbering");
                        if (level == builtinListLevel(ListKind::Bullet, n) && start != 1)
                            unsupportedExport("custom numbering");
                    }
                    if (!usedLists.insert(p.listId).second)
                        unsupportedExport("custom numbering or a list that resumes after another block");
                }
                numbers.fill(-1);
                bullet = previous == ListKind::Bullet && bullet == '-' ? '+' : '-';
                ordered = previous == ListKind::Decimal && ordered == '.' ? ')' : '.';
            }
            const std::size_t level = p.listLevel;
            if (definition && (definition->levels[level].format == NumberFormat::Bullet) != (p.list == ListKind::Bullet))
                unsupportedExport("a list item whose kind differs from its list level");
            const auto start = definition ? definition->levels[level].start : 1u;
            numbers[level] = numbers[level] < 0 ? start : numbers[level] + 1;
            for (auto deeper = level + 1; deeper < listLevels; ++deeper)
                numbers[deeper] = -1;
            const auto marker = p.list == ListKind::Bullet ? std::string(1, level ? '-' : bullet)
                                                           : std::to_string(numbers[level]) + (level ? '.' : ordered);
            std::size_t indent = 0;
            for (std::size_t above = 0; above < level; ++above)
                indent += widths[above];
            widths[level] = marker.size() + 1;
            line(std::string(indent, ' ') + (body.empty() ? marker : marker + " " + body));
        } else if (level) {
            const std::string marker(level, '#');
            line(body.empty() ? marker : marker + " " + body);
        } else if (!body.empty()) {
            line(body);
        } else if (doc_.paragraphs.size() != 1) {
            unsupportedExport("an empty body paragraph");
        }
        previous = p.list;
        previousId = p.listId;
        ++i;
    }
    if (usedLists.size() != doc_.lists.size())
        unsupportedExport("an unused list definition");
    return std::move(output_);
}
} // namespace

MarkdownImport parseMarkdown(const std::string &bytes) {
    if (bytes.size() > maxBytes)
        throw std::invalid_argument("Markdown input exceeds 4 MiB");
    if (std::any_of(bytes.begin(), bytes.end(), [](unsigned char c) {
            return c < 32 && c != '\r' && c != '\n' && c != '\t';
        }))
        throw std::invalid_argument("Markdown input contains an invalid control character");
    try {
        (void)utf16(bytes);
    } catch (const std::runtime_error &) {
        throw std::invalid_argument("Markdown input must be valid UTF-8");
    }
    View source(bytes);
    if (source.starts_with("\xef\xbb\xbf"))
        source.remove_prefix(3);
    return Importer(source).read();
}

std::string serializeMarkdown(const Document &document) {
    return Exporter(document).write();
}
} // namespace wf
