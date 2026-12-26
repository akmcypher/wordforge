#include "core/formats/rtf.hpp"
#include "core/document/lists.hpp"
#include <algorithm>
#include <array>
#include <optional>
#include <cctype>
#include <charconv>
#include <cmath>
#include <initializer_list>
#include <map>
#include <memory>
#include <unicode/ucnv.h>

namespace wf {
namespace {
constexpr std::size_t maxBytes = 16 * 1024 * 1024;
constexpr std::size_t maxText = 4 * 1024 * 1024; // UTF-16 code units
constexpr std::size_t maxParagraphs = 100'000;
constexpr std::size_t maxRuns = 200'000;
constexpr std::size_t maxPicture = 64 * 1024 * 1024; // all pictures together
constexpr std::size_t maxTableEntries = 512;
constexpr std::size_t maxDepth = 128;

[[noreturn]] void badRtf(const char *reason) {
    throw std::runtime_error(std::string("Invalid RTF: ") + reason);
}

bool oneOf(std::string_view value, std::initializer_list<std::string_view> options) {
    return std::find(options.begin(), options.end(), value) != options.end();
}

bool letter(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}
bool digit(char c) { return c >= '0' && c <= '9'; }
bool whitespace(char c) { return c == ' ' || c == '\r' || c == '\n' || c == '\t'; }

int hex(char c) {
    if (digit(c))
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    badRtf("invalid hexadecimal character escape");
}

enum class TokenKind { End, Open, Close, Literal, EscapedByte, Symbol, Word, Binary };
struct Token {
    TokenKind kind;
    char byte = 0;
    std::string_view word{};
    std::optional<int> parameter{};
};

class Lexer {
public:
    explicit Lexer(std::string_view bytes) : bytes_(bytes) {}

    Token next() {
        while (!bytes_.empty() && (bytes_.front() == '\r' || bytes_.front() == '\n'))
            bytes_.remove_prefix(1);
        if (bytes_.empty())
            return {TokenKind::End};
        const char c = take();
        if (c == '{')
            return {TokenKind::Open};
        if (c == '}')
            return {TokenKind::Close};
        if (c != '\\')
            return {TokenKind::Literal, c};
        if (bytes_.empty())
            badRtf("incomplete control");
        const char lead = bytes_.front();
        if (!letter(lead)) {
            take();
            if (lead == '\'') {
                if (bytes_.size() < 2)
                    badRtf("incomplete hexadecimal character escape");
                const int high = hex(take());
                return {TokenKind::EscapedByte, static_cast<char>(16 * high + hex(take()))};
            }
            if (lead == '\\' || lead == '{' || lead == '}')
                return {TokenKind::EscapedByte, lead};
            if (lead == '\r' && !bytes_.empty() && bytes_.front() == '\n')
                take();
            return {TokenKind::Symbol, lead};
        }

        const auto wordStart = bytes_;
        while (!bytes_.empty() && letter(bytes_.front())) {
            take();
            if (wordStart.size() - bytes_.size() > 32)
                badRtf("control word exceeds 32 letters");
        }
        const auto word = wordStart.substr(0, wordStart.size() - bytes_.size());
        const auto numberStart = bytes_;
        if (bytes_.size() >= 2 && bytes_.front() == '-' && digit(bytes_[1]))
            take();
        std::size_t digits = 0;
        while (!bytes_.empty() && digit(bytes_.front())) {
            take();
            if (++digits > 10)
                badRtf("control parameter is too large");
        }
        std::optional<int> parameter;
        if (digits) {
            const auto *end = numberStart.data() + (numberStart.size() - bytes_.size());
            int value = 0;
            if (std::from_chars(numberStart.data(), end, value).ec != std::errc{})
                badRtf("control parameter is outside integer range");
            parameter = value;
        }
        if (!bytes_.empty() && bytes_.front() == ' ')
            take();
        if (word == "bin") {
            if (!parameter || *parameter < 0 || static_cast<std::size_t>(*parameter) > bytes_.size())
                badRtf("invalid binary data length");
            bytes_.remove_prefix(static_cast<std::size_t>(*parameter));
            return {TokenKind::Binary};
        }
        return {TokenKind::Word, 0, word, parameter};
    }

private:
    char take() {
        const char c = bytes_.front();
        bytes_.remove_prefix(1);
        return c;
    }

    std::string_view bytes_;
};

const char *encodingName(int page) {
    switch (page) {
    case 437: return "ibm-437";
    case 850: return "ibm-850";
    case 874: return "windows-874";
    case 932: return "windows-932";
    case 936: return "windows-936";
    case 949: return "windows-949";
    case 950: return "windows-950";
    case 1250: return "windows-1250";
    case 1251: return "windows-1251";
    case 1252: return "windows-1252";
    case 1253: return "windows-1253";
    case 1254: return "windows-1254";
    case 1255: return "windows-1255";
    case 1256: return "windows-1256";
    case 1257: return "windows-1257";
    case 1258: return "windows-1258";
    case 10000: return "macintosh";
    case 65001: return "UTF-8";
    default: return nullptr;
    }
}

int charsetCodePage(int charset) {
    switch (charset) {
    case 0: return 1252;
    case 1: return 0; // document encoding
    case 77: return 10000;
    case 128: return 932;
    case 129: return 949;
    case 134: return 936;
    case 136: return 950;
    case 161: return 1253;
    case 162: return 1254;
    case 163: return 1258;
    case 177: return 1255;
    case 178: return 1256;
    case 186: return 1257;
    case 204: return 1251;
    case 222: return 874;
    case 238: return 1250;
    default: return -1;
    }
}

ParagraphFormat defaultRtfParagraph() {
    ParagraphFormat format;
    format.spaceAfter = 0;
    format.lineSpacing = 1;
    return format;
}

CharacterStyle defaultRtfCharacter() {
    CharacterStyle style;
    style.color = 0xff000000;
    return style;
}

constexpr std::string_view alignmentControls[] = {"ql", "qc", "qr", "qj"};
constexpr std::string_view underlineControls[] = {"ul", "uldb", "ulth", "uld", "uldash", "ulwave"};

// ListText: a list paragraph's label as written (\listtext, or \pntext from older writers).
// Picture: a \pict group's settings and hexadecimal data.
enum class Destination { Body, Skip, FontTable, ColorTable, Field, ListText, Picture };

struct State {
    Destination destination = Destination::Body;
    bool first = true;
    bool starred = false;
    bool hidden = false, deleted = false;
    bool inTable = false; // \intbl: the paragraph is in a table cell
    int list = 0;         // \ls: the paragraph's list (0 for none)
    int font = -1;
    int uc = 1;
    int line = 0;
    bool lineMultiple = false;
    ParagraphFormat paragraph = defaultRtfParagraph();
    CharacterStyle character = defaultRtfCharacter();
};

struct Font {
    std::string name;
    int codePage = 0;
};

struct FontEntry {
    std::u16string name;
    int number = -1;
    int charset = 1;
    std::optional<int> codePage;
};

bool highSurrogate(char16_t ch) { return ch >= 0xd800 && ch <= 0xdbff; }
bool lowSurrogate(char16_t ch) { return ch >= 0xdc00 && ch <= 0xdfff; }

class Reader {
public:
    Reader(std::string_view bytes, const PictureConverter &convertPicture)
        : lexer_(bytes), convertPicture_(convertPicture) {}

    RtfImport read() {
        if (lexer_.next().kind != TokenKind::Open)
            badRtf("missing root group");
        const auto header = lexer_.next();
        if (header.word != "rtf" || header.parameter != 1)
            badRtf("expected RTF version 1");
        result_.document.paragraphs.clear();
        frames_.emplace_back();
        state().first = false;
        while (!frames_.empty())
            consume(lexer_.next());
        flushTable();
        // A table is followed by an ordinary paragraph.
        if (!result_.document.paragraphs.empty() && result_.document.paragraphs.back().cell)
            result_.document.paragraphs.push_back(emptyParagraph());
        for (auto token = lexer_.next(); token.kind != TokenKind::End; token = lexer_.next())
            if (token.kind != TokenKind::Literal || !whitespace(token.byte))
                badRtf("unexpected data after root group");

        adoptStyles(result_.document);
        validateDocument(result_.document);
        return std::move(result_);
    }

private:
    State &state() { return frames_.back(); }

    void warn(const char *message) {
        auto &warnings = result_.warnings;
        if (std::find(warnings.begin(), warnings.end(), message) == warnings.end())
            warnings.emplace_back(message);
    }

    void consume(Token token) {
        switch (token.kind) {
        case TokenKind::End:
            badRtf("unclosed group");
        case TokenKind::Open: {
            flushBytes();
            fallback_ = 0;
            if (frames_.size() == maxDepth)
                badRtf("group nesting exceeds 128");
            state().first = false;
            State child = state();
            child.first = true;
            child.starred = false;
            frames_.push_back(std::move(child));
            return;
        }
        case TokenKind::Close:
            flushBytes();
            fallback_ = 0;
            if (state().destination == Destination::FontTable &&
                frames_[frames_.size() - 2].destination != Destination::FontTable)
                finishFontTable();
            if (state().destination == Destination::ColorTable &&
                frames_[frames_.size() - 2].destination != Destination::ColorTable && rgbSet_)
                badRtf("unterminated color table entry");
            if (state().destination == Destination::Picture &&
                frames_[frames_.size() - 2].destination != Destination::Picture) {
                const bool shown = !state().hidden && !state().deleted;
                frames_.pop_back();
                if (shown)
                    finishPicture();
                return;
            }
            if (frames_.size() == 1 && (!afterBreak_ || result_.document.paragraphs.empty()))
                finishParagraph();
            frames_.pop_back();
            return;
        default:
            break;
        }
        if (state().first && token.kind == TokenKind::Symbol && token.byte == '*') {
            state().starred = true;
            return;
        }
        if (state().first) {
            state().first = false;
            const auto previous = state().destination;
            startDestination(token.word);
            if (state().destination != previous)
                return;
        }
        if (state().destination == Destination::Skip || state().destination == Destination::Field)
            return;
        if (fallback_) {
            --fallback_;
            return;
        }

        if (token.kind == TokenKind::Literal || token.kind == TokenKind::EscapedByte) {
            const bool separator = token.kind == TokenKind::Literal && token.byte == ';';
            if (separator && state().destination == Destination::FontTable) {
                flushBytes();
                finishFont();
            } else if (state().destination == Destination::Picture) {
                if (std::isxdigit(static_cast<unsigned char>(token.byte)) && picture_.hex.size() < 2 * maxPicture)
                    picture_.hex += token.byte;
            } else if (state().destination == Destination::ColorTable) {
                if (separator)
                    finishColor();
                else if (!whitespace(token.byte))
                    warn("Unsupported RTF color table content was ignored.");
            } else if (state().destination != Destination::FontTable ||
                       fontEntry_.number >= 0 || token.kind != TokenKind::Literal ||
                       !whitespace(token.byte)) {
                bytes_ += token.byte;
            }
            return;
        }
        flushBytes();
        if (token.kind == TokenKind::Word)
            control(token);
        else if (token.kind == TokenKind::Symbol)
            symbol(token.byte);
        else
            warn("RTF binary content was omitted.");
    }

    void startDestination(std::string_view word) {
        auto &s = state();
        switch (s.destination) {
        case Destination::Skip:
        case Destination::ColorTable:
        case Destination::ListText:
            return;
        case Destination::Picture:
            s.destination = Destination::Skip; // \picprop, \blipuid
            return;
        case Destination::Field:
            s.destination = word == "fldrslt" ? Destination::Body : Destination::Skip;
            return;
        case Destination::FontTable:
            if (s.starred || oneOf(word, {"falt", "fname", "panose", "fontemb", "fontfile"})) {
                if (oneOf(word, {"fontemb", "fontfile"}))
                    warn("RTF embedded font data was omitted.");
                s.destination = Destination::Skip;
            }
            return;
        case Destination::Body:
            break;
        }
        if (word == "fonttbl" || word == "colortbl") {
            if (frames_.size() != 2)
                badRtf("misplaced font or color table");
            s.destination = word == "fonttbl" ? Destination::FontTable : Destination::ColorTable;
        } else if (word == "field") {
            s.destination = Destination::Field;
            warn("RTF field instructions and hyperlink targets were omitted; displayed text was kept.");
        } else if (word.starts_with("header") || word.starts_with("footer")) {
            s.destination = Destination::Skip;
            warn("RTF headers and footers were omitted.");
        } else if (word == "pict") {
            s.destination = Destination::Picture;
            picture_ = {};
        } else if (word == "shppict") {
            // Word's picture, read as an inline picture; \nonshppict is its copy for older readers.
            return;
        } else if (word == "nonshppict") {
            s.destination = Destination::Skip;
        } else if (oneOf(word, {"shp", "shpinst", "object", "objdata", "objattph", "do", "background"})) {
            s.destination = Destination::Skip;
            warn("RTF pictures, drawings and embedded objects were omitted.");
        } else if (oneOf(word, {"footnote", "annotation", "atnid", "atnauthor", "atnref",
                                "atnparent", "atndate"})) {
            s.destination = Destination::Skip;
            warn("RTF notes and comments were omitted.");
        } else if (word == "listtext" || word == "pntext") {
            s.destination = Destination::ListText;
            listText_.clear();
        } else if (oneOf(word, {"listtable", "listoverridetable", "pn", "pnseclvl"})) {
            // List paragraphs take their kind from their labels (\listtext) instead.
            s.destination = Destination::Skip;
        } else if (oneOf(word, {"stylesheet", "revtbl", "info", "filetbl", "datastore", "themedata",
                                "colorschememapping", "xmlnstbl", "defchp", "defpap", "datafield",
                                "bkmkstart", "bkmkend", "fldinst", "xe", "tc", "txe", "rxe",
                                "htmltag", "mhtmltag", "private", "latentstyles", "nesttableprops"})) {
            s.destination = Destination::Skip;
            warn("RTF styles or other unsupported document structures were omitted.");
        } else if (word == "generator") {
            s.destination = Destination::Skip;
        } else if (s.starred) {
            s.destination = Destination::Skip;
            warn("An unsupported RTF destination was omitted.");
        }
    }

    void flushBytes() {
        if (bytes_.empty())
            return;
        if (state().destination == Destination::Body && (state().hidden || state().deleted)) {
            bytes_.clear();
            return;
        }
        const bool ascii = std::ranges::all_of(bytes_, [](unsigned char c) { return c < 128; });
        if (ascii) {
            const std::u16string text(bytes_.begin(), bytes_.end());
            append(text);
        } else {
            append(decodeBytes());
        }
        bytes_.clear();
    }

    int textCodePage() {
        int page = 0;
        if (state().destination == Destination::FontTable) {
            // Font names use the file encoding. The font's own charset applies to body text.
            page = codePage_;
        } else {
            const auto font = fonts_.find(state().font < 0 ? defaultFont_ : state().font);
            if (font != fonts_.end())
                page = font->second.codePage;
        }
        if (!page)
            page = codePage_;
        if (encodingName(page))
            return page;
        warn("An unsupported RTF font code page used the document code page instead.");
        return codePage_;
    }

    std::u16string decodeBytes() {
        const int page = textCodePage();
        auto &converter = converters_[page];
        UErrorCode error = U_ZERO_ERROR;
        if (!converter)
            converter.reset(ucnv_open(encodingName(page), &error));
        if (U_FAILURE(error))
            badRtf("code page converter is unavailable");

        std::u16string text(bytes_.size() + 1, u'\0');
        auto convert = [&](UConverterToUCallback callback) {
            error = U_ZERO_ERROR;
            ucnv_setToUCallBack(converter.get(), callback, nullptr, nullptr, nullptr, &error);
            if (U_FAILURE(error))
                badRtf("cannot configure code page converter");
            return ucnv_toUChars(converter.get(), text.data(), static_cast<int32_t>(text.size()),
                                 bytes_.data(), static_cast<int32_t>(bytes_.size()), &error);
        };
        auto length = convert(UCNV_TO_U_CALLBACK_STOP);
        if (U_FAILURE(error)) {
            warn("Invalid RTF code page sequences were replaced.");
            length = convert(UCNV_TO_U_CALLBACK_SUBSTITUTE);
        }
        if (U_FAILURE(error))
            badRtf("cannot decode text");
        text.resize(static_cast<std::size_t>(length));
        return text;
    }

    void repairUnicode(std::u16string &text) {
        for (std::size_t i = 0; i < text.size(); ++i) {
            auto &ch = text[i];
            if (highSurrogate(ch) && i + 1 < text.size() && lowSurrogate(text[i + 1])) {
                ++i;
            } else if (highSurrogate(ch) || lowSurrogate(ch) || (ch < 32 && ch != u'\t')) {
                ch = u'\ufffd';
                warn("Invalid RTF Unicode text was replaced.");
            }
        }
    }

    CharacterStyle effectiveStyle() {
        auto style = state().character;
        const int number = state().font < 0 ? defaultFont_ : state().font;
        if (const auto it = fonts_.find(number); it != fonts_.end()) {
            style.family = it->second.name;
            if (it->second.codePage == -1)
                warn("An unsupported RTF font character set was approximated.");
        } else if (number >= 0) {
            warn("An undefined RTF font was replaced with the default font.");
            if (const auto fallback = fonts_.find(defaultFont_); fallback != fonts_.end())
                style.family = fallback->second.name;
        }
        return style;
    }

    void append(std::u16string_view text) {
        if (text.empty())
            return;
        if (state().destination == Destination::FontTable) {
            if (fontEntry_.name.size() + text.size() > 256)
                badRtf("font name exceeds 256 UTF-16 units");
            fontEntry_.name += text;
        } else if (state().destination == Destination::ListText) {
            if (listText_.size() < 64)
                listText_ += text.substr(0, 64 - listText_.size());
        } else if (state().destination == Destination::Body && !state().hidden && !state().deleted) {
            if (text.size() > maxText - textCount_)
                badRtf("text exceeds 4 Mi UTF-16 units");
            textCount_ += text.size();
            auto style = effectiveStyle();
            if (!runText_.empty() && runStyle_ != style)
                finishRun();
            runStyle_ = std::move(style);
            runText_ += text;
            afterBreak_ = false;
        }
    }

    void append(char16_t ch) { append(std::u16string_view(&ch, 1)); }

    void finishFont() {
        if (fontEntry_.number < 0)
            badRtf("font table entry has no number");
        repairUnicode(fontEntry_.name);
        const auto name = utf8(fontEntry_.name);
        if (name.empty() || name.size() > 256 || name.find('\t') != std::string::npos)
            warn("An invalid RTF font name was ignored.");
        else {
            if (fonts_.size() == maxTableEntries)
                badRtf("font table exceeds 512 entries");
            const int page = fontEntry_.codePage.value_or(charsetCodePage(fontEntry_.charset));
            if (!fonts_.emplace(fontEntry_.number, Font{name, page}).second)
                badRtf("duplicate font table number");
        }
        fontEntry_ = {};
    }

    void finishFontTable() {
        if (fontEntry_.number >= 0 || !fontEntry_.name.empty())
            badRtf("unterminated font table entry");
    }

    void finishColor() {
        if (colors_.size() == maxTableEntries)
            badRtf("color table exceeds 512 entries");
        colors_.push_back(rgbSet_ ? 0xff000000u | rgb_ : 0u);
        rgb_ = 0;
        rgbSet_ = false;
    }

    void finishRun(bool empty = false) {
        if (runText_.empty() && !empty)
            return;
        if (runCount_ == maxRuns)
            badRtf("document exceeds 200,000 runs");
        ++runCount_;
        repairUnicode(runText_);
        runs_.emplace_back(std::move(runText_), empty ? effectiveStyle() : std::move(runStyle_));
        runText_.clear();
    }

    void finishParagraph(bool forceCell = false) {
        const bool inCell = forceCell || state().inTable;
        if (!inCell)
            flushTable();
        auto &paragraphs = result_.document.paragraphs;
        if (paragraphs.size() == maxParagraphs)
            badRtf("document exceeds 100,000 paragraphs");
        finishRun();
        if (runs_.empty())
            finishRun(true);

        Paragraph paragraph(paragraphs.empty() ? 1 : result_.document.allocateId());
        auto format = state().paragraph;
        if (state().list > 0 || !listText_.empty()) {
            format.list = listKind(state().list);
            // Word puts the label at \li + \fi and the text at \li; Wordforge puts the label
            // at indentLeft + indentFirstLine and the text 18 pt after indentLeft (as DOCX).
            const double labelAt = format.indentLeft + format.indentFirstLine;
            format.indentLeft = std::max(0.0, format.indentLeft - 18);
            format.indentFirstLine = labelAt - format.indentLeft;
        } else {
            format.listLevel = 0;
        }
        listText_.clear();
        if (format.indentFirstLine < -format.indentLeft) {
            format.indentFirstLine = -format.indentLeft;
            warn("An RTF hanging indent was limited to the left margin.");
        }
        if (state().line != 0) {
            if (state().lineMultiple && state().line >= 240 && state().line <= 720)
                format.setLineMultiple(state().line / 240.0);
            else if (!state().lineMultiple && state().line >= -31680 && state().line <= 31680)
                format.setLineHeight(state().line < 0 ? LineRule::Exactly : LineRule::AtLeast,
                                     std::abs(state().line) / 20.0);
            else
                warn("Unsupported RTF line spacing was replaced with single spacing.");
        }
        static_cast<ParagraphFormat &>(paragraph) = std::move(format);
        paragraph.runs = std::move(runs_);
        runs_.clear();
        paragraphs.push_back(std::move(paragraph));
        afterBreak_ = true;
        if (inCell) {
            if (!tableStart_)
                tableStart_ = paragraphs.size() - 1;
            cell_.push_back(paragraphs.size() - 1);
        }
    }

    double points(int value, int minimum, int maximum) {
        if (value < minimum || value > maximum)
            warn("RTF formatting outside Wordforge's supported range was clamped.");
        return std::clamp(value, minimum, maximum) / 20.0;
    }

    std::uint32_t color(int index, std::uint32_t automatic) {
        if (index == 0 && colors_.empty())
            return automatic;
        if (index < 0 || static_cast<std::size_t>(index) >= colors_.size()) {
            warn("An undefined RTF color was replaced with the default color.");
            return automatic;
        }
        return colors_[index] ? colors_[index] : automatic;
    }

    void control(const Token &token) {
        const auto w = token.word;
        if (!token.parameter && oneOf(w, {"uc", "u", "f", "fs", "deff", "ansicpg", "cf", "highlight",
                                         "fcharset", "cpg", "red", "green", "blue", "li", "ri", "fi",
                                         "sb", "sa", "sl", "slmult", "expndtw", "expnd"}))
            badRtf("a required control parameter is missing");
        const int n = token.parameter.value_or(1);
        auto &s = state();
        if (w == "uc") {
            if (n < 0 || n > 32)
                badRtf("Unicode fallback count is outside 0–32");
            s.uc = n;
        } else if (w == "u") {
            if (n < -32768 || n > 65535)
                badRtf("invalid UTF-16 code unit");
            append(static_cast<char16_t>(n));
            fallback_ = s.uc;
        } else if (s.destination == Destination::Picture) {
            pictureControl(w, n);
        } else if (s.destination == Destination::FontTable) {
            fontControl(w, n);
        } else if (s.destination == Destination::ColorTable) {
            colorControl(w, n);
        } else if (oneOf(w, {"ansi", "mac", "pc", "pca", "ansicpg", "deff"})) {
            if (frames_.size() != 1) {
                warn("A misplaced RTF document encoding or default font was ignored.");
            } else if (w == "deff") {
                if (n < 0)
                    badRtf("invalid default font number");
                defaultFont_ = n;
            } else {
                codePage_ = w == "ansi" ? 1252 : w == "mac" ? 10000 : w == "pc" ? 437 :
                            w == "pca" ? 850 : n;
                if (!encodingName(codePage_)) {
                    codePage_ = 1252;
                    warn("An unsupported RTF code page was decoded as Windows-1252.");
                }
            }
        } else if (w == "par") {
            if (!s.hidden && !s.deleted)
                finishParagraph();
        } else if (oneOf(w, {"line", "page", "column", "sect"})) {
            warn("An RTF line break, page break or section break was converted to a paragraph.");
            if (!s.hidden && !s.deleted)
                finishParagraph();
        } else if (w == "tab") {
            append(u'\t');
        } else if (w == "emdash") {
            append(u'\u2014');
        } else if (w == "endash") {
            append(u'\u2013');
        } else if (w == "bullet") {
            append(u'\u2022');
        } else if (w == "lquote") {
            append(u'\u2018');
        } else if (w == "rquote") {
            append(u'\u2019');
        } else if (w == "ldblquote") {
            append(u'\u201c');
        } else if (w == "rdblquote") {
            append(u'\u201d');
        } else if (w == "emspace") {
            append(u'\u2003');
        } else if (w == "enspace") {
            append(u'\u2002');
        } else if (w == "qmspace") {
            append(u'\u2005');
        } else if (w == "zwj" || w == "zwnbo") {
            append(u'\u200d');
        } else if (w == "zwnj" || w == "zwbo") {
            // Word uses the no-width optional break for a zero-width non-joiner.
            append(u'\u200c');
        } else if (!characterControl(w, n) && !paragraphControl(w, n) && !tableControl(w, n)) {
            if (!oneOf(w, {"viewkind", "viewscale", "fet", "widowctrl", "nouicompat", "shppict"}))
                warn("Unsupported RTF formatting or document settings were ignored.");
        }
    }

    void fontControl(std::string_view word, int value) {
        if (word == "f") {
            if (value < 0 || fontEntry_.number >= 0)
                badRtf("invalid font table entry");
            fontEntry_.number = value;
        } else if (word == "fcharset") {
            fontEntry_.charset = value;
        } else if (word == "cpg") {
            fontEntry_.codePage = value;
        } else if (!oneOf(word, {"fnil", "froman", "fswiss", "fmodern", "fscript", "fdecor",
                                 "ftech", "fbidi", "fprq", "fbias"})) {
            warn("Unsupported RTF font metadata was ignored.");
        }
    }

    void colorControl(std::string_view word, int value) {
        const int shift = word == "red" ? 16 : word == "green" ? 8 : word == "blue" ? 0 : -1;
        if (shift < 0) {
            warn("Unsupported RTF color metadata was ignored.");
            return;
        }
        if (value < 0 || value > 255)
            badRtf("invalid color component");
        rgb_ = (rgb_ & ~(0xffu << shift)) | (static_cast<std::uint32_t>(value) << shift);
        rgbSet_ = true;
    }

    bool characterControl(std::string_view w, int n) {
        auto &s = state();
        auto &style = s.character;
        const auto underline = std::ranges::find(underlineControls, w);
        if (underline != std::end(underlineControls) || w == "ulnone") {
            style.underline = n != 0 && w != "ulnone";
            style.underlineStyle = style.underline
                ? static_cast<UnderlineStyle>(underline - std::begin(underlineControls))
                : UnderlineStyle::Single;
        } else if (w == "plain") {
            style = defaultRtfCharacter();
            s.font = -1;
            s.hidden = s.deleted = false;
        } else if (w == "f") {
            if (n < 0)
                badRtf("invalid font number");
            s.font = n;
        } else if (w == "fs") {
            if (n < 2 || n > 400)
                warn("An RTF font size outside 1–200 points was clamped.");
            style.size = std::clamp(n, 2, 400) / 2.0;
        } else if (w == "b") {
            style.bold = n != 0;
        } else if (w == "i") {
            style.italic = n != 0;
        } else if (w == "strike") {
            style.strike = n != 0;
        } else if (w == "caps") {
            style.caps = n != 0;
        } else if (w == "scaps") {
            style.smallCaps = n != 0;
        } else if (w == "expndtw") {
            style.spacing = points(n, -31680, 31680);
        } else if (w == "expnd") {
            style.spacing = points(std::clamp(n, -6337, 6337) * 5, -31680, 31680);
        } else if (w == "cf") {
            style.color = color(n, defaultRtfCharacter().color);
        } else if (w == "highlight") {
            style.highlight = n == 0 ? 0 : color(n, 0);
        } else if (oneOf(w, {"super", "sub", "nosupersub"})) {
            style.baseline = w == "nosupersub" || !n ? TextBaseline::Normal :
                             w == "super" ? TextBaseline::Superscript : TextBaseline::Subscript;
        } else if (w == "v" || w == "deleted") {
            (w == "v" ? s.hidden : s.deleted) = n != 0;
            if (n)
                warn("RTF hidden or deleted text was omitted.");
        } else if (oneOf(w, {"lang", "langfe", "deflang", "deflangfe", "noproof"})) {
            warn("RTF language and proofing settings were omitted.");
        } else {
            return false;
        }
        return true;
    }

    bool paragraphControl(std::string_view w, int n) {
        auto &s = state();
        auto &format = s.paragraph;
        const auto alignment = std::ranges::find(alignmentControls, w);
        if (alignment != std::end(alignmentControls)) {
            format.alignment = static_cast<Alignment>(alignment - std::begin(alignmentControls));
        } else if (w == "pard") {
            format = defaultRtfParagraph();
            s.inTable = false;
            s.list = 0;
            s.line = 0;
            s.lineMultiple = false;
        } else if (w == "li") {
            format.indentLeft = points(n, 0, 7200);
        } else if (w == "ri") {
            format.indentRight = points(n, 0, 7200);
        } else if (w == "fi") {
            format.indentFirstLine = points(n, -7200, 7200);
        } else if (w == "sb") {
            format.spaceBefore = points(n, 0, 4000);
        } else if (w == "sa") {
            format.spaceAfter = points(n, 0, 4000);
        } else if (w == "sl") {
            s.line = n;
        } else if (w == "slmult") {
            s.lineMultiple = n != 0;
        } else if (w == "ls") {
            s.list = std::max(n, 0);
        } else if (w == "ilvl") {
            format.listLevel = static_cast<std::uint8_t>(std::clamp(n, 0, 8));
        } else if (w == "pagebb") {
            format.pageBreakBefore = n != 0;
        } else if (w == "keep") {
            format.keepLines = n != 0;
        } else if (w == "keepn") {
            format.keepWithNext = n != 0;
        } else if (w == "widctlpar" || w == "nowidctlpar") {
            format.widowControl = w == "widctlpar" && n != 0;
        } else {
            return false;
        }
        return true;
    }

    void symbol(char c) {
        if (state().destination == Destination::Body && (c == '\n' || c == '\r')) {
            if (!state().hidden && !state().deleted)
                finishParagraph();
        } else if (c == '~') {
            append(u'\u00a0');
        } else if (c == '_') {
            append(u'\u2011');
        } else if (c == '-') {
            append(u'\u00ad');
        } else {
            warn("An unsupported RTF control symbol was ignored.");
        }
    }

    struct CloseConverter {
        void operator()(UConverter *converter) const { ucnv_close(converter); }
    };
    Lexer lexer_;
    RtfImport result_;
    std::vector<State> frames_;
    std::map<int, std::unique_ptr<UConverter, CloseConverter>> converters_;
    std::map<int, Font> fonts_;
    std::vector<std::uint32_t> colors_;
    FontEntry fontEntry_;
    std::uint32_t rgb_ = 0;
    bool rgbSet_ = false;
    int codePage_ = 1252;
    int defaultFont_ = -1;
    int fallback_ = 0;
    std::string bytes_;
    CharacterStyle runStyle_;
    std::u16string runText_;
    std::vector<Run> runs_;
    std::size_t textCount_ = 0;
    std::size_t runCount_ = 0;
    bool afterBreak_ = false;

    // ---- Tables ------------------------------------------------------------------------
    // Word writes each row as a definition (\trowd ... \cellx per cell) followed by the
    // cells' paragraphs, each cell ended by \cell and the row by \row. Cell paragraphs are
    // added to the document as they are read; when the table ends they are tagged with
    // their cells (missing cells filled with empty paragraphs).
    struct CellDefinition {
        int edge = 0;
        bool mergeFirst = false, merged = false, verticalFirst = false, verticalMerged = false;
        int shading = -1;
        CellVerticalAlignment alignment = CellVerticalAlignment::Top;
        std::array<std::optional<TableBorder>, 4> borders; // top, right, bottom, left
    };
    struct RowDefinition {
        std::vector<CellDefinition> cells;
        int left = 0;
        bool header = false, keep = false;
        RowHeight height;
    };
    struct TableRow {
        RowDefinition definition;
        std::vector<std::vector<std::size_t>> cells; // paragraph indices
    };

    bool tableControl(std::string_view w, int n) {
        auto &s = state();
        if (w == "intbl") {
            s.inTable = true;
        } else if (w == "itap") {
            s.inTable = n > 0;
            if (n > 1)
                warn("Nested RTF tables were flattened into their outer cell.");
        } else if (w == "cell") {
            if (!s.hidden && !s.deleted) {
                finishParagraph(true);
                rowCells_.push_back(std::move(cell_));
                cell_.clear();
            }
        } else if (w == "nestcell") {
            if (!s.hidden && !s.deleted)
                finishParagraph(true);
            warn("Nested RTF tables were flattened into their outer cell.");
        } else if (w == "row") {
            if (!rowCells_.empty()) {
                tableRows_.push_back({row_, std::move(rowCells_)});
                rowCells_.clear();
            }
            afterBreak_ = true;
        } else if (w == "nestrow") {
            // The nested row's paragraphs already belong to the outer cell.
        } else if (w == "trowd") {
            row_ = {};
            cellDefinition_ = {};
            borderSide_ = -1;
        } else if (w == "cellx") {
            if (row_.cells.size() < 64) {
                cellDefinition_.edge = n;
                row_.cells.push_back(cellDefinition_);
            }
            cellDefinition_ = {};
            borderSide_ = -1;
        } else if (w == "trleft") {
            row_.left = n;
        } else if (w == "trhdr") {
            row_.header = n != 0;
        } else if (w == "trkeep") {
            row_.keep = n != 0;
        } else if (w == "trrh") {
            if (n)
                row_.height = {n > 0 ? RowHeightRule::AtLeast : RowHeightRule::Exact,
                               std::min(std::abs(n), 28800) / 20.0};
        } else if (w == "clmgf") {
            cellDefinition_.mergeFirst = true;
        } else if (w == "clmrg") {
            cellDefinition_.merged = true;
        } else if (w == "clvmgf") {
            cellDefinition_.verticalFirst = true;
        } else if (w == "clvmrg") {
            cellDefinition_.verticalMerged = true;
        } else if (w == "clcbpat") {
            cellDefinition_.shading = n;
        } else if (w == "clvertalt" || w == "clvertalc" || w == "clvertalb") {
            cellDefinition_.alignment = w == "clvertalc" ? CellVerticalAlignment::Center
                                        : w == "clvertalb" ? CellVerticalAlignment::Bottom
                                                           : CellVerticalAlignment::Top;
        } else if (w == "clbrdrt" || w == "clbrdrr" || w == "clbrdrb" || w == "clbrdrl") {
            borderSide_ = w == "clbrdrt" ? 0 : w == "clbrdrr" ? 1 : w == "clbrdrb" ? 2 : 3;
            cellDefinition_.borders[borderSide_] = TableBorder{0.5, 0xff000000, BorderStyle::Single};
        } else if (w.starts_with("brdr") && borderSide_ >= 0) {
            auto &border = *cellDefinition_.borders[borderSide_];
            if (w == "brdrw")
                border.width = std::clamp(n, 0, 120) / 20.0;
            else if (w == "brdrcf")
                border.color = color(n, 0xff000000);
            else if (w == "brdrnone" || w == "brdrnil")
                border.width = 0;
            else if (w == "brdrdb")
                border.style = BorderStyle::Double;
            else if (w == "brdrdash" || w == "brdrdashsm")
                border.style = BorderStyle::Dashed;
            else if (w == "brdrdot")
                border.style = BorderStyle::Dotted;
            else if (w != "brdrs" && w != "brdrth")
                warn("Some RTF table borders were drawn as single lines.");
        } else if (w.starts_with("trbrdr")) {
            borderSide_ = -1; // row borders: the cells carry their own
        } else if (w.starts_with("brdr")) {
            warn("Unsupported RTF formatting or document settings were ignored.");
        } else if ((w.starts_with("tr") && !w.starts_with("track")) || w.starts_with("cl")) {
            // Row and cell layout details Wordforge resolves itself (gaps, padding, widths
            // types, autofit, cell text flow).
            if (!oneOf(w, {"trgaph", "trql", "trqc", "trqr", "trpaddl", "trpaddr", "trpaddt", "trpaddb",
                           "trpaddfl", "trpaddfr", "trpaddft", "trpaddfb", "trftsWidth", "trwWidth",
                           "trautofit", "clftsWidth", "clwWidth", "clpadl", "clpadr", "clpadt", "clpadb",
                           "clpadfl", "clpadfr", "clpadft", "clpadfb", "cltxlrtb", "clshdrawnil",
                           "trspdl", "trspdr", "trspdt", "trspdb", "trspdfl", "trspdfr", "trspdft",
                           "trspdfb", "tblind", "tblindtype", "trbrdrt", "tblrsid", "trleft", "trftsWidthB",
                           "trftsWidthA", "trwWidthB", "trwWidthA"}))
                warn("Some RTF table formatting was ignored.");
        } else {
            return false;
        }
        return true;
    }

    // A list paragraph's kind from its label: numbers and letters followed by "." or ")" are
    // numbered, anything else a bullet. A list's paragraphs without a label take the kind of
    // its earlier paragraphs. Each level is then numbered as Wordforge numbers its own lists.
    ListKind listKind(int list) {
        std::u16string label;
        for (const auto ch : listText_)
            if (ch != u'\t' && ch != u' ' && ch != u' ')
                label += ch;
        if (label.starts_with(u'('))
            label.erase(0, 1); // "(a)"
        auto kind = ListKind::Bullet;
        if (label.empty() && list > 0) {
            if (const auto known = listKinds_.find(list); known != listKinds_.end())
                kind = known->second;
        } else if (!label.empty()) {
            const auto ascii = [](char16_t ch) {
                return (ch >= u'0' && ch <= u'9') || (ch >= u'a' && ch <= u'z') || (ch >= u'A' && ch <= u'Z');
            };
            const auto last = label.back();
            if ((last == u'.' || last == u')') && label.size() > 1 &&
                std::all_of(label.begin(), label.end() - 1, [&](char16_t ch) { return ascii(ch) || ch == u'.'; }))
                kind = ListKind::Decimal;
            else if (std::ranges::all_of(label, [](char16_t ch) { return ch >= u'0' && ch <= u'9'; }))
                kind = ListKind::Decimal;
        }
        if (list > 0 && listKinds_.size() < maxTableEntries)
            listKinds_.try_emplace(list, kind);
        return kind;
    }

    void pictureControl(std::string_view w, int n) {
        auto &p = picture_;
        if (oneOf(w, {"pngblip", "jpegblip", "emfblip", "wmetafile", "macpict", "pmmetafile", "dibitmap",
                      "wbitmap"}))
            p.format = w;
        else if (w == "picw")
            p.width = n;
        else if (w == "pich")
            p.height = n;
        else if (w == "picwgoal")
            p.goalWidth = n;
        else if (w == "pichgoal")
            p.goalHeight = n;
        else if (w == "picscalex")
            p.scaleX = n;
        else if (w == "picscaley")
            p.scaleY = n;
        // Cropping, bit depths and identifiers are not kept.
    }

    // An inline picture from the \pict just read: PNG as it is, JPEG through the converter.
    void finishPicture() {
        auto &p = picture_;
        std::string bytes;
        bytes.reserve(p.hex.size() / 2);
        const auto digit = [](char c) { return std::isdigit(static_cast<unsigned char>(c)) ? c - '0' : (c | 0x20) - 'a' + 10; };
        for (std::size_t i = 0; i + 1 < p.hex.size(); i += 2)
            bytes += static_cast<char>(digit(p.hex[i]) * 16 + digit(p.hex[i + 1]));
        p.hex.clear();
        if (p.format != "pngblip") {
            std::optional<std::string> converted;
            if (p.format == "jpegblip" && convertPicture_)
                converted = convertPicture_(bytes);
            if (!converted) {
                warn("RTF pictures other than PNG and JPEG were omitted.");
                return;
            }
            bytes = std::move(*converted);
        }
        if (bytes.size() < 24 || bytes.compare(0, 8, std::string("\x89PNG\r\n\x1a\n", 8)) != 0) {
            warn("An unreadable RTF picture was omitted.");
            return;
        }
        const auto dimension = [&](std::size_t offset) {
            std::uint32_t value = 0;
            for (auto index = offset; index < offset + 4; ++index)
                value = (value << 8) | static_cast<unsigned char>(bytes[index]);
            return value;
        };
        auto resource = std::make_shared<ImageResource>(ImageResource{dimension(16), dimension(20), std::move(bytes)});
        try {
            validateImageResource(*resource);
        } catch (const std::exception &) {
            warn("An RTF picture larger than the preview limits was omitted.");
            return;
        }
        if (resource->png.size() > maxPicture - pictureBytes_) {
            warn("RTF pictures beyond the 64 MiB document limit were omitted.");
            return;
        }
        pictureBytes_ += resource->png.size();
        // The size shown: \picwgoal and \pichgoal (twips) scaled by \picscalex/y percent.
        double width = p.goalWidth > 0 ? p.goalWidth / 20.0 : resource->pixelWidth * 0.75;
        double height = p.goalHeight > 0 ? p.goalHeight / 20.0 : resource->pixelHeight * 0.75;
        if (p.scaleX > 0 && p.scaleX <= 1000)
            width *= p.scaleX / 100.0;
        if (p.scaleY > 0 && p.scaleY <= 1000)
            height *= p.scaleY / 100.0;
        const auto fit = std::min({1.0, result_.document.page.contentWidth() / width, 2880 / height});
        if (fit < 1)
            warn("An RTF picture larger than the page was shown smaller.");
        width = std::max(1.0, width * fit);
        height = std::max(1.0, height * fit);
        if (runCount_ == maxRuns)
            badRtf("document exceeds 200,000 runs");
        finishRun();
        ++runCount_;
        const auto id = result_.document.allocateId();
        result_.document.images[id] = std::move(resource);
        runs_.push_back(Run::fromImage({id, width, height, {}, std::nullopt}, effectiveStyle()));
        afterBreak_ = false;
    }

    Paragraph emptyParagraph() {
        Paragraph paragraph(result_.document.allocateId());
        static_cast<ParagraphFormat &>(paragraph) = defaultRtfParagraph();
        paragraph.runs = {Run(std::u16string{}, defaultRtfCharacter())};
        return paragraph;
    }

    // Ends the table being read: its paragraphs become cells, and anything that never reached
    // the end of a cell or row follows it as ordinary paragraphs.
    void flushTable() {
        if (!tableStart_)
            return;
        auto &document = result_.document;
        auto &paragraphs = document.paragraphs;
        const auto start = *tableStart_;
        tableStart_.reset();
        std::vector<Paragraph> read;
        for (auto i = start; i < paragraphs.size(); ++i)
            read.push_back(paragraphs[i]);
        while (paragraphs.size() > start)
            paragraphs.pop_back();
        auto rows = std::move(tableRows_);
        tableRows_.clear();
        rowCells_.clear();
        cell_.clear();
        // Cells sit on a column grid made of every row's cell edges, so a cell that is wider
        // than the cells above or below it spans several columns.
        struct Placed {
            std::size_t column = 0, span = 1;
            const CellDefinition *definition = nullptr;
            std::vector<std::size_t> paragraphs;
            bool absorbed = false;
        };
        const auto defined = [](const TableRow &row) {
            return !row.definition.cells.empty() && row.definition.cells.size() == row.cells.size();
        };
        std::vector<bool> used(read.size(), false);
        // A merged cell's own paragraphs join the first cell unless they are empty.
        const auto absorb = [&](Placed &first, const std::vector<std::size_t> &merged) {
            for (const auto index : merged) {
                const auto &runs = read[index - start].runs;
                if (std::ranges::any_of(runs, [](const auto &run) { return !run.text().empty() || run.image() || run.note(); }))
                    first.paragraphs.push_back(index);
                else
                    used[index - start] = true;
            }
        };
        std::vector<int> edges;
        std::size_t columns = 0;
        for (const auto &row : rows) {
            columns = std::max(columns, row.cells.size());
            if (defined(row)) {
                edges.push_back(row.definition.left);
                for (const auto &cell : row.definition.cells)
                    edges.push_back(cell.edge);
            }
        }
        std::ranges::sort(edges);
        std::vector<int> grid;
        for (const auto edge : edges)
            if (grid.empty() || edge - grid.back() > 10)
                grid.push_back(edge);
        if (grid.size() > 1)
            columns = std::max(columns, grid.size() - 1);
        std::vector<std::vector<Placed>> placed(rows.size());
        if (columns <= 10 && rows.size() <= 1000) {
            const auto nearest = [&](int x) {
                std::size_t best = 0;
                for (std::size_t i = 1; i < grid.size(); ++i)
                    if (std::abs(grid[i] - x) < std::abs(grid[best] - x))
                        best = i;
                return best;
            };
            for (std::size_t r = 0; r < rows.size(); ++r) {
                const auto &row = rows[r];
                const bool onGrid = defined(row) && grid.size() > 1;
                std::size_t next = 0;
                for (std::size_t i = 0; i < row.cells.size(); ++i) {
                    Placed cell;
                    cell.paragraphs = row.cells[i];
                    cell.column = next;
                    if (onGrid) {
                        const auto &cells = row.definition.cells;
                        cell.definition = &cells[i];
                        cell.column = std::max(next, nearest(i ? cells[i - 1].edge : row.definition.left));
                        const auto to = nearest(cells[i].edge);
                        cell.span = to > cell.column ? to - cell.column : 1;
                    }
                    next = cell.column + cell.span;
                    // Older writers merge across with clmgf/clmrg instead of one wide cell.
                    if (cell.definition && cell.definition->merged && !placed[r].empty() &&
                        placed[r].back().definition && placed[r].back().definition->mergeFirst) {
                        auto &first = placed[r].back();
                        first.span = next - first.column;
                        absorb(first, cell.paragraphs);
                        continue;
                    }
                    placed[r].push_back(std::move(cell));
                }
                columns = std::max(columns, next);
            }
        }
        if (!rows.empty() && (columns > 10 || rows.size() > 1000)) {
            warn("RTF tables with more than 10 columns or 1000 rows were flattened into paragraphs.");
            rows.clear();
        }
        if (!rows.empty()) {
            Table table;
            table.id = document.allocateId();
            table.rows = rows.size();
            table.columns = columns;
            bool ragged = false;
            for (const auto &row : placed)
                ragged |= row.empty() || row.back().column + row.back().span != columns;
            if (ragged)
                warn("RTF table rows with fewer cells were filled out with empty cells.");
            if (grid.size() == columns + 1)
                for (std::size_t c = 0; c < columns; ++c)
                    table.widths.push_back(std::clamp((grid[c + 1] - grid[c]) / 20.0, 1.0, 2880.0));
            // Merges: wide cells, and first cells with the cells merged into them below.
            std::vector<bool> covered(table.rows * table.columns, false);
            bool overlapping = false;
            for (std::size_t r = 0; r < table.rows; ++r)
                for (auto &cell : placed[r]) {
                    if (cell.absorbed)
                        continue;
                    std::size_t down = 1;
                    if (cell.definition && cell.definition->verticalFirst)
                        for (; r + down < table.rows; ++down) {
                            const auto below = std::ranges::find_if(placed[r + down], [&](const Placed &other) {
                                return other.column == cell.column && !other.absorbed && other.definition &&
                                       other.definition->verticalMerged;
                            });
                            if (below == placed[r + down].end())
                                break;
                            below->absorbed = true;
                            absorb(cell, below->paragraphs);
                        }
                    if (cell.span * down < 2)
                        continue;
                    bool free = true;
                    for (auto y = r; y < r + down; ++y)
                        for (auto x = cell.column; x < cell.column + cell.span; ++x)
                            free = free && !covered[y * table.columns + x];
                    if (!free) {
                        overlapping = true;
                        continue;
                    }
                    for (auto y = r; y < r + down; ++y)
                        for (auto x = cell.column; x < cell.column + cell.span; ++x)
                            covered[y * table.columns + x] = true;
                    table.merges.push_back({r, cell.column, down, cell.span});
                }
            if (overlapping)
                warn("Overlapping RTF merged cells were kept separate.");
            // Shading, vertical alignment and borders, kept on each cell's first column.
            bool anyBorder = false, uniform = true;
            std::optional<TableBorder> common;
            for (std::size_t r = 0; r < table.rows; ++r)
                for (const auto &placedCell : placed[r]) {
                    if (placedCell.absorbed)
                        continue;
                    const auto *cell = placedCell.definition;
                    const auto c = placedCell.column;
                    if (!cell) {
                        uniform = false;
                        continue;
                    }
                    if (cell->shading > 0)
                        if (const auto fill = color(cell->shading, 0))
                            table.shading.push_back({r, c, fill});
                    if (cell->alignment != CellVerticalAlignment::Top)
                        table.cellFormats.push_back({r, c, table.padding, cell->alignment});
                    for (const auto &border : cell->borders) {
                        anyBorder |= border.has_value() && border->width > 0;
                        const auto value = border.value_or(TableBorder{0, 0xff000000, BorderStyle::Single});
                        if (!common)
                            common = value;
                        uniform = uniform && *common == value;
                    }
                }
            if (!anyBorder) {
                table.border.width = 0;
            } else if (uniform && common) {
                table.border = *common;
            } else {
                table.border.width = 0;
                constexpr CellSide sides[]{CellSide::Top, CellSide::Right, CellSide::Bottom, CellSide::Left};
                for (std::size_t r = 0; r < table.rows; ++r)
                    for (const auto &placedCell : placed[r])
                        if (const auto *cell = placedCell.definition; cell && !placedCell.absorbed)
                            for (std::size_t side = 0; side < 4; ++side)
                                if (cell->borders[side] && cell->borders[side]->width > 0)
                                    table.cellBorders.push_back(
                                        {r, placedCell.column, sides[side], *cell->borders[side]});
            }
            for (std::size_t r = 0; r < table.rows && rows[r].definition.header; ++r)
                table.headerRows = r + 1;
            if (std::ranges::any_of(rows, [](const auto &row) { return row.definition.height.rule != RowHeightRule::Auto; }))
                for (const auto &row : rows)
                    table.rowHeights.push_back(row.definition.height);
            if (std::ranges::any_of(rows, [](const auto &row) { return row.definition.keep; }))
                for (const auto &row : rows)
                    table.rowCantSplit.push_back(row.definition.keep);
            for (std::size_t r = 0; r < table.rows; ++r) {
                auto cell = placed[r].begin();
                for (std::size_t c = 0; c < table.columns; ++c) {
                    const TableCell where{table.id, r, c};
                    bool filled = false;
                    while (cell != placed[r].end() && cell->absorbed)
                        ++cell;
                    if (cell != placed[r].end() && cell->column == c) {
                        for (const auto index : cell->paragraphs) {
                            auto paragraph = std::move(read[index - start]);
                            used[index - start] = true;
                            paragraph.cell = where;
                            paragraph.pageBreakBefore = false;
                            paragraph.sectionBreak.reset();
                            paragraphs.push_back(std::move(paragraph));
                            filled = true;
                        }
                        ++cell;
                    }
                    if (!filled) {
                        auto paragraph = emptyParagraph();
                        paragraph.cell = where;
                        paragraphs.push_back(std::move(paragraph));
                    }
                }
            }
            document.tables.push_back(std::move(table));
        }
        bool unfinished = false;
        for (std::size_t i = 0; i < read.size(); ++i)
            if (!used[i]) {
                unfinished |= !rows.empty();
                paragraphs.push_back(std::move(read[i]));
            }
        if (unfinished)
            warn("Text after the last complete RTF table row was kept as ordinary paragraphs.");
    }

    std::u16string listText_;
    std::map<int, ListKind> listKinds_;
    struct Picture {
        std::string hex, format;
        int width = 0, height = 0, goalWidth = 0, goalHeight = 0, scaleX = 100, scaleY = 100;
    } picture_;
    std::size_t pictureBytes_ = 0;
    const PictureConverter &convertPicture_;
    RowDefinition row_;
    CellDefinition cellDefinition_;
    int borderSide_ = -1;
    std::vector<TableRow> tableRows_;
    std::vector<std::vector<std::size_t>> rowCells_;
    std::vector<std::size_t> cell_;
    std::optional<std::size_t> tableStart_;
};


[[noreturn]] void cannotExport(const char *reason) {
    throw std::invalid_argument(std::string("Cannot export RTF: ") + reason);
}

int exactUnits(double value, int scale, const char *reason) {
    const double scaled = value * scale; // validateDocument has checked the range
    const auto units = static_cast<int>(std::round(scaled));
    if (std::abs(scaled - units) > 1e-9)
        cannotExport(reason);
    return units;
}

class Writer {
public:
    std::string write(const Document &document) {
        document_ = &document;
        checkDocument(document);
        validateDocument(document);
        for (const auto &paragraph : document.paragraphs)
            collectFormatting(paragraph);
        for (const auto &table : document.tables)
            for (std::size_t r = 0; r < table.rows; ++r)
                for (std::size_t c = 0; c < table.columns; ++c) {
                    for (const auto side : {CellSide::Top, CellSide::Right, CellSide::Bottom, CellSide::Left})
                        if (const auto border = table.borderAt(r, c, side); border.width > 0)
                            registerColor(border.color);
                    if (const auto fill = table.fillAt(r, c))
                        registerColor(fill);
                }

        add("{\\rtf1\\ansi\\ansicpg1252\\uc1\\deff0\n{\\fonttbl");
        for (const auto &[family, index] : fonts_) {
            add("{");
            control("f", index);
            add("\\fnil ");
            text(utf16(family));
            add(";}");
        }
        add("}\n{\\colortbl;");
        // The automatic entry is zero; explicit colors occupy consecutive slots.
        for (const auto color : palette_) {
            control("red", (color >> 16) & 255);
            control("green", (color >> 8) & 255);
            control("blue", color & 255);
            add(";");
        }
        add("}\n");
        writeLists(document);
        const auto &paragraphs = document.paragraphs;
        for (std::size_t i = 0; i < paragraphs.size();) {
            if (const auto &cell = paragraphs[i].cell) {
                const auto *table = &*std::ranges::find(document.tables, cell->tableId, &Table::id);
                i = writeTable(document, *table, i);
            } else {
                writeParagraph(paragraphs[i], i);
                ++i;
            }
        }
        add("}\n");
        return std::move(output_);
    }

    // Word's list table: \ls1 is Wordforge's bullets, \ls2 its numbers, then one list per
    // document list definition. Each paragraph's label is computed here for \listtext.
    void writeLists(const Document &document) {
        const auto &paragraphs = document.paragraphs;
        if (std::ranges::none_of(paragraphs, [](const auto &p) { return p.list != ListKind::None; }))
            return;
        ListNumbering numbering(document.lists);
        labels_.assign(paragraphs.size(), {});
        for (std::size_t i = 0; i < paragraphs.size(); ++i) {
            const auto &p = paragraphs[i];
            const std::uint64_t container =
                p.cell ? ((p.cell->tableId * 1009 + p.cell->row) * 16 + p.cell->column) + 1 : 0;
            labels_[i] = numbering.next(p.list, p.listId, p.listLevel, container);
        }
        static constexpr int formats[]{0, 4, 3, 2, 1, 23, 255}; // NumberFormat -> \levelnfc
        const auto writeList = [&](int id, auto levelAt) {
            add("{\\list");
            control("listtemplateid", id);
            add("\\listhybrid\n");
            for (std::size_t n = 0; n < listLevels; ++n) {
                const ListLevel level = levelAt(n);
                const int format = formats[static_cast<int>(level.format)];
                add("{\\listlevel");
                control("levelnfc", format);
                control("levelnfcn", format);
                add("\\leveljc0\\leveljcn0\\levelfollow0");
                control("levelstartat", static_cast<int>(level.start));
                add("\\levelspace0\\levelindent0{\\leveltext");
                // The label's length, then its text with level n's number as the code n.
                std::u16string label;
                std::vector<int> numbers;
                for (std::size_t k = 0; k < level.text.size(); ++k) {
                    const auto ch = level.text[k];
                    if (ch == u'%' && k + 1 < level.text.size() && level.text[k + 1] >= u'1' &&
                        level.text[k + 1] <= u'9') {
                        numbers.push_back(static_cast<int>(label.size()) + 1);
                        label += static_cast<char16_t>(level.text[++k] - u'1');
                    } else {
                        label += ch;
                    }
                }
                hexByte(static_cast<int>(label.size()));
                for (const auto ch : label)
                    if (ch < 9)
                        hexByte(ch);
                    else
                        text(std::u16string_view(&ch, 1));
                add(";}{\\levelnumbers");
                for (const auto position : numbers)
                    hexByte(position);
                add(";}");
                control("fi", -360);
                control("li", 720 * static_cast<int>(n + 1));
                control("lin", 720 * static_cast<int>(n + 1));
                add("}\n");
            }
            control("listid", id);
            add("}\n");
        };
        add("{\\*\\listtable\n");
        writeList(1, [](std::size_t n) { return builtinListLevel(ListKind::Bullet, n); });
        writeList(2, [](std::size_t n) { return builtinListLevel(ListKind::Decimal, n); });
        for (std::size_t k = 0; k < document.lists.size(); ++k)
            writeList(static_cast<int>(k + 3), [&](std::size_t n) { return document.lists[k].levels[n]; });
        add("}\n{\\*\\listoverridetable");
        for (std::size_t k = 0; k < document.lists.size() + 2; ++k) {
            add("{\\listoverride");
            control("listid", static_cast<int>(k + 1));
            add("\\listoverridecount0");
            control("ls", static_cast<int>(k + 1));
            add("}");
        }
        add("}\n");
        for (std::size_t k = 0; k < document.lists.size(); ++k)
            listNumbers_[document.lists[k].id] = static_cast<int>(k + 3);
    }

    // An inline picture as Word writes one: PNG data in hexadecimal with its pixel size and
    // its shown size in twips.
    void writePicture(const InlineImage &image) {
        const auto &resource = *document_->images.at(image.resourceId);
        add("{\\*\\shppict{\\pict\\pngblip");
        control("picw", static_cast<int>(resource.pixelWidth));
        control("pich", static_cast<int>(resource.pixelHeight));
        control("picwgoal", static_cast<int>(std::lround(image.width * 20)));
        control("pichgoal", static_cast<int>(std::lround(image.height * 20)));
        add("\n");
        static constexpr char digits[] = "0123456789abcdef";
        if (resource.png.size() > (maxBytes - output_.size()) / 2)
            cannotExport("output exceeds 16 MiB");
        std::string hex;
        hex.reserve(resource.png.size() * 2 + resource.png.size() / 64);
        for (std::size_t i = 0; i < resource.png.size(); ++i) {
            const auto byte = static_cast<unsigned char>(resource.png[i]);
            hex += digits[byte >> 4];
            hex += digits[byte & 15];
            if (i % 64 == 63)
                hex += '\n';
        }
        add(hex);
        add("}}");
    }

    void hexByte(int value) {
        static constexpr char digits[] = "0123456789abcdef";
        const char escaped[]{'\\', '\'', digits[(value >> 4) & 15], digits[value & 15]};
        add(std::string_view(escaped, 4));
    }

    // A table as Word writes one: per row a definition (\trowd ... \cellx), then each cell's
    // paragraphs, the last ended by \cell, and \row. Returns the index after its paragraphs.
    std::size_t writeTable(const Document &document, const Table &table, std::size_t first) {
        const auto &paragraphs = document.paragraphs;
        std::vector<std::vector<std::size_t>> cells(table.rows * table.columns);
        auto end = first;
        for (; end < paragraphs.size() && paragraphs[end].cell && paragraphs[end].cell->tableId == table.id; ++end)
            cells[paragraphs[end].cell->row * table.columns + paragraphs[end].cell->column].push_back(end);
        const auto edges = columnEdges(table, document.page.contentWidth());
        const auto twips = [](double points) { return static_cast<int>(std::lround(points * 20)); };
        const auto &padding = table.padding;
        for (std::size_t r = 0; r < table.rows; ++r) {
            add("\\trowd");
            control("trgaph", twips((padding.left + padding.right) / 2));
            add("\\trleft0");
            control("trpaddl", twips(padding.left));
            control("trpaddr", twips(padding.right));
            control("trpaddt", twips(padding.top));
            control("trpaddb", twips(padding.bottom));
            add("\\trpaddfl3\\trpaddfr3\\trpaddft3\\trpaddfb3");
            if (r < table.headerRows)
                control("trhdr");
            if (!table.rowCantSplit.empty() && table.rowCantSplit[r])
                control("trkeep");
            if (!table.rowHeights.empty() && table.rowHeights[r].rule != RowHeightRule::Auto) {
                const auto height = twips(table.rowHeights[r].points);
                control("trrh", table.rowHeights[r].rule == RowHeightRule::Exact ? -height : height);
            }
            // A merge across is one wide cell, as Word writes it; Word misreads \clmgf/\clmrg.
            const auto spanAt = [&](std::size_t c) -> std::size_t {
                const auto *merge = table.mergeAt(r, c);
                return !merge ? 1 : c == merge->column ? merge->columns : 0;
            };
            for (std::size_t c = 0; c < table.columns; ++c) {
                const auto span = spanAt(c);
                if (!span)
                    continue;
                if (const auto *merge = table.mergeAt(r, c); merge && merge->rows > 1)
                    control(r == merge->row ? "clvmgf" : "clvmrg");
                const auto alignment = table.alignmentAt(r, c);
                if (alignment != CellVerticalAlignment::Top)
                    control(alignment == CellVerticalAlignment::Center ? "clvertalc" : "clvertalb");
                const auto cellPadding = table.paddingAt(r, c);
                if (cellPadding != padding) {
                    control("clpadl", twips(cellPadding.left));
                    control("clpadr", twips(cellPadding.right));
                    control("clpadt", twips(cellPadding.top));
                    control("clpadb", twips(cellPadding.bottom));
                    add("\\clpadfl3\\clpadfr3\\clpadft3\\clpadfb3");
                }
                for (const auto [side, name] : {std::pair{CellSide::Top, "clbrdrt"}, std::pair{CellSide::Left, "clbrdrl"},
                                                std::pair{CellSide::Bottom, "clbrdrb"}, std::pair{CellSide::Right, "clbrdrr"}}) {
                    const auto border = table.borderAt(r, c, side);
                    if (border.width <= 0)
                        continue;
                    control(name);
                    add(border.style == BorderStyle::Double   ? "\\brdrdb"
                        : border.style == BorderStyle::Dashed ? "\\brdrdash"
                        : border.style == BorderStyle::Dotted ? "\\brdrdot"
                                                              : "\\brdrs");
                    control("brdrw", std::clamp(twips(border.width), 1, 75));
                    control("brdrcf", colorIndices_.at(border.color));
                }
                if (const auto fill = table.fillAt(r, c))
                    control("clcbpat", colorIndices_.at(fill));
                control("cellx", twips(edges[c + span] - edges[0]));
            }
            add("\n");
            for (std::size_t c = 0; c < table.columns; ++c) {
                const auto span = spanAt(c);
                if (!span)
                    continue;
                // Text left in the cells a merge covers joins the wide cell.
                auto members = cells[r * table.columns + c];
                for (auto x = c + 1; x < c + span; ++x)
                    for (const auto index : cells[r * table.columns + x])
                        if (!paragraphs[index].text().empty())
                            members.push_back(index);
                for (std::size_t k = 0; k < members.size(); ++k)
                    writeParagraph(paragraphs[members[k]], members[k], true, k + 1 == members.size());
            }
            add("\\row\n");
        }
        return end;
    }

private:
    static void checkDocument(const Document &document) {
        if (std::ranges::any_of(document.tables, [](const Table &t) { return t.parent.has_value(); }))
            cannotExport("tables inside table cells are unsupported");
        for (const auto &table : document.tables)
            if (std::ranges::any_of(table.cellBorders, [](const CellBorder &border) {
                    return border.side == CellSide::DiagonalDown || border.side == CellSide::DiagonalUp;
                }))
                cannotExport("diagonal cell borders are unsupported");
        if (!document.footnotes.empty())
            cannotExport("notes are unsupported");
        if (!document.fields.empty() || !document.bookmarks.empty() || !document.comments.empty())
            cannotExport("fields, bookmarks and comments are unsupported");
        if (!document.controls.empty() || !document.editableRegions.empty() || document.protection != Protection{})
            cannotExport("content controls and editing restrictions are unsupported");
        if (document.trackChanges || !document.revisions.empty())
            cannotExport("tracked changes are unsupported");
        if (document.preserved || document.docxSource)
            cannotExport("preserved DOCX data is unsupported");
        if (document.page != PageStyle{})
            cannotExport("custom page setup, headers and footers are unsupported");
        if (document.styles != builtinStyles() ||
            std::ranges::any_of(document.paragraphs, [](const auto &p) { return p.style != "Normal"; }))
            cannotExport("named styles are unsupported");
        if (document.paragraphs.size() > maxParagraphs)
            cannotExport("document exceeds 100,000 paragraphs");

        std::size_t textCount = 0, runCount = 0;
        for (const auto &paragraph : document.paragraphs) {
            if (paragraph.sectionBreak)
                cannotExport("section breaks are unsupported");
            if (!paragraph.tabs.empty() || paragraph.contextualSpacing)
                cannotExport("custom tab stops and contextual spacing are unsupported");
            if (paragraph.runs.size() > maxRuns - runCount)
                cannotExport("document exceeds 200,000 runs");
            runCount += paragraph.runs.size();
            for (const auto &run : paragraph.runs) {
                if (const auto *image = run.image(); image && image->floating)
                    cannotExport("floating pictures are unsupported");
                if ((run.atom() && !run.image()) || run.tracked())
                    cannotExport("notes, equations and tracked runs are unsupported");
                if (!run.link.empty())
                    cannotExport("hyperlinks are unsupported");
                if (!run.characterStyle.empty())
                    cannotExport("named character styles are unsupported");
                if (run.text().empty() && paragraph.runs.size() != 1)
                    cannotExport("a formatted empty run inside a paragraph is unsupported");
                if (run.text().size() > maxText - textCount)
                    cannotExport("text exceeds 4 Mi UTF-16 units");
                textCount += run.text().size();
            }
        }
    }

    void collectFormatting(const Paragraph &paragraph) {
        for (const auto &run : paragraph.runs) {
            const auto &style = run.style;
            if (style.family.empty() || style.family.find(';') != std::string::npos)
                cannotExport("a font family name is empty or contains a semicolon");
            if (!fonts_.contains(style.family)) {
                if (fonts_.size() == maxTableEntries)
                    cannotExport("font table exceeds 512 entries");
                fonts_.emplace(style.family, static_cast<int>(fonts_.size()));
            }
            if (style.theme != ThemeColor{})
                cannotExport("theme-linked character colors are unsupported");
            registerColor(style.color);
            if (style.highlight)
                registerColor(style.highlight);
        }
    }

    void registerColor(std::uint32_t color) {
        if ((color >> 24) != 255)
            cannotExport("non-opaque colors are unsupported");
        if (colorIndices_.contains(color))
            return;
        if (palette_.size() == maxTableEntries - 1)
            cannotExport("color table exceeds 511 explicit colors");
        palette_.push_back(color);
        colorIndices_.emplace(color, static_cast<int>(palette_.size()));
    }

    void add(std::string_view value) {
        if (value.size() > maxBytes - output_.size())
            cannotExport("output exceeds 16 MiB");
        output_ += value;
    }

    void control(std::string_view name) {
        add("\\");
        add(name);
    }

    void control(std::string_view name, int value) {
        control(name);
        char digits[16];
        const auto converted = std::to_chars(std::begin(digits), std::end(digits), value);
        add(std::string_view(digits, static_cast<std::size_t>(converted.ptr - digits)));
    }

    void text(std::u16string_view value) {
        for (const auto ch : value) {
            if (ch == u'\t') {
                add("\\tab ");
            } else if (ch >= 0x20 && ch < 0x7f) {
                if (ch == u'{' || ch == u'}' || ch == u'\\')
                    add("\\");
                const auto ascii = static_cast<char>(ch);
                add(std::string_view(&ascii, 1));
            } else {
                // RTF's \u argument is a signed UTF-16 unit, including for surrogate pairs.
                control("u", ch < 0x8000 ? ch : static_cast<int>(ch) - 0x10000);
                add("?");
            }
        }
    }

    void writeParagraph(const Paragraph &p, std::size_t index, bool inTable = false, bool endsCell = false) {
        add("\\pard\\plain");
        if (inTable)
            add("\\intbl");
        control(alignmentControls[static_cast<unsigned>(p.alignment)]);
        // A list paragraph's indents in Word's terms (see the import).
        const bool listed = p.list != ListKind::None;
        control("li", exactUnits(p.indentLeft + (listed ? 18 : 0), 20, "left indent is not an exact twip value"));
        control("fi", exactUnits(p.indentFirstLine - (listed ? 18 : 0), 20,
                                 "first-line indent is not an exact twip value"));
        control("ri", exactUnits(p.indentRight, 20, "right indent is not an exact twip value"));
        control("sb", exactUnits(p.spaceBefore, 20, "spacing before is not an exact twip value"));
        control("sa", exactUnits(p.spaceAfter, 20, "spacing after is not an exact twip value"));
        if (p.lineHeight.rule == LineRule::Multiple) {
            control("sl", exactUnits(p.lineSpacing, 240, "line spacing is not an exact multiple of 1/240"));
            add("\\slmult1");
        } else {
            control("sl", p.lineHeight.rule == LineRule::Exactly ? -int(p.lineHeight.twips)
                                                                 : int(p.lineHeight.twips));
            add("\\slmult0");
        }
        if (p.pageBreakBefore)
            control("pagebb");
        if (p.keepWithNext)
            control("keepn");
        if (p.keepLines)
            control("keep");
        control(p.widowControl ? "widctlpar" : "nowidctlpar");
        if (listed) {
            control("ls", p.listId ? listNumbers_.at(p.listId) : p.list == ListKind::Bullet ? 1 : 2);
            control("ilvl", p.listLevel);
            add("{\\listtext");
            if (!p.runs.empty())
                writeStyle(p.runs.front().style);
            add(" ");
            text(labels_[index]);
            add("\\tab}");
        }

        for (const auto &run : p.runs) {
            if (const auto *image = run.image()) {
                writePicture(*image);
                continue;
            }
            if (!run.text().empty())
                add("{");
            writeStyle(run.style);
            if (!run.text().empty()) {
                add(" ");
                text(run.text());
                add("}");
            }
        }
        add(endsCell ? "\\cell\n" : "\\par\n");
    }

    void writeStyle(const CharacterStyle &style) {
        control("f", fonts_.at(style.family));
        control("fs", exactUnits(style.size, 2, "font size is not an exact half-point value"));
        control("cf", colorIndices_.at(style.color));
        if (style.highlight)
            control("highlight", colorIndices_.at(style.highlight));
        if (style.bold)
            control("b");
        if (style.italic)
            control("i");
        if (style.underline)
            control(underlineControls[static_cast<unsigned>(style.underlineStyle)]);
        if (style.strike)
            control("strike");
        if (style.caps)
            control("caps");
        if (style.smallCaps)
            control("scaps");
        if (style.spacing)
            control("expndtw", exactUnits(style.spacing, 20, "character spacing is not an exact twip value"));
        if (style.baseline != TextBaseline::Normal)
            control(style.baseline == TextBaseline::Superscript ? "super" : "sub");
    }

    std::string output_;
    std::map<std::string, int> fonts_;
    std::map<std::uint32_t, int> colorIndices_;
    std::vector<std::uint32_t> palette_;
    const Document *document_ = nullptr;
    std::vector<std::u16string> labels_;  // list paragraphs' labels by paragraph index
    std::map<std::uint64_t, int> listNumbers_; // ListDefinition id -> \ls
};
} // namespace

RtfImport parseRtf(std::string_view bytes, const PictureConverter &convertPicture) {
    if (bytes.size() > maxBytes)
        badRtf("input exceeds 16 MiB");
    if (bytes.starts_with("\xef\xbb\xbf"))
        bytes.remove_prefix(3);
    while (!bytes.empty() && whitespace(bytes.front()))
        bytes.remove_prefix(1);
    return Reader(bytes, convertPicture).read();
}

std::string serializeRtf(const Document &document) {
    return Writer().write(document);
}
} // namespace wf
