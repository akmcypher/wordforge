#include "core/formats/rtf.hpp"
#include <algorithm>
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

enum class Destination { Body, Skip, FontTable, ColorTable, Field };

struct State {
    Destination destination = Destination::Body;
    bool first = true;
    bool starred = false;
    bool hidden = false, deleted = false;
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
    explicit Reader(std::string_view bytes) : lexer_(bytes) {}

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
        } else if (oneOf(word, {"pict", "shp", "shpinst", "shppict", "nonshppict", "object", "objdata",
                                "objattph", "do", "background"})) {
            s.destination = Destination::Skip;
            warn("RTF pictures, drawings and embedded objects were omitted.");
        } else if (oneOf(word, {"footnote", "annotation", "atnid", "atnauthor", "atnref",
                                "atnparent", "atndate"})) {
            s.destination = Destination::Skip;
            warn("RTF notes and comments were omitted.");
        } else if (oneOf(word, {"stylesheet", "listtable", "listoverridetable", "listtext", "pn",
                                "pntext", "revtbl", "info", "filetbl", "datastore", "themedata",
                                "colorschememapping", "xmlnstbl", "defchp", "defpap", "datafield",
                                "bkmkstart", "bkmkend", "fldinst", "xe", "tc", "txe", "rxe",
                                "htmltag", "mhtmltag", "private", "latentstyles", "nesttableprops"})) {
            s.destination = Destination::Skip;
            warn("RTF styles, lists or other unsupported document structures were omitted.");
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

    void finishParagraph() {
        auto &paragraphs = result_.document.paragraphs;
        if (paragraphs.size() == maxParagraphs)
            badRtf("document exceeds 100,000 paragraphs");
        finishRun();
        if (runs_.empty())
            finishRun(true);

        Paragraph paragraph(paragraphs.empty() ? 1 : result_.document.allocateId());
        auto format = state().paragraph;
        if (format.indentFirstLine < -format.indentLeft) {
            format.indentFirstLine = -format.indentLeft;
            warn("An RTF hanging indent was limited to the left margin.");
        }
        if (state().line != 0) {
            if (state().lineMultiple && state().line >= 240 && state().line <= 720)
                format.lineSpacing = state().line / 240.0;
            else
                warn("Unsupported RTF line spacing was replaced with single spacing.");
        }
        static_cast<ParagraphFormat &>(paragraph) = std::move(format);
        paragraph.runs = std::move(runs_);
        runs_.clear();
        paragraphs.push_back(std::move(paragraph));
        afterBreak_ = true;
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
        } else if (oneOf(w, {"line", "page", "column", "sect", "cell", "nestcell", "row", "nestrow"})) {
            if (oneOf(w, {"cell", "nestcell", "row", "nestrow"})) {
                warn("RTF tables were flattened into paragraphs.");
            } else {
                warn("An RTF line break, page break or section break was converted to a paragraph.");
            }
            if (!s.hidden && !s.deleted &&
                (!oneOf(w, {"row", "nestrow"}) || !afterBreak_))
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
        } else if (!characterControl(w, n) && !paragraphControl(w, n)) {
            if (oneOf(w, {"trowd", "intbl", "itap", "cellx"}) || w.starts_with("tr") ||
                w.starts_with("cl"))
                warn("RTF tables were flattened into paragraphs.");
            else if (!oneOf(w, {"viewkind", "viewscale", "fet", "widowctrl", "nouicompat"}))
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
        checkDocument(document);
        validateDocument(document);
        for (const auto &paragraph : document.paragraphs)
            collectFormatting(paragraph);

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
        for (const auto &paragraph : document.paragraphs)
            writeParagraph(paragraph);
        add("}\n");
        return std::move(output_);
    }

private:
    static void checkDocument(const Document &document) {
        if (!document.tables.empty())
            cannotExport("tables are unsupported");
        if (!document.images.empty())
            cannotExport("images are unsupported");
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
        if (!document.lists.empty())
            cannotExport("lists are unsupported");
        if (document.paragraphs.size() > maxParagraphs)
            cannotExport("document exceeds 100,000 paragraphs");

        std::size_t textCount = 0, runCount = 0;
        for (const auto &paragraph : document.paragraphs) {
            if (paragraph.cell || paragraph.sectionBreak)
                cannotExport("table cells and section breaks are unsupported");
            if (paragraph.list != ListKind::None || paragraph.listId || paragraph.listLevel)
                cannotExport("lists are unsupported");
            if (!paragraph.tabs.empty() || paragraph.contextualSpacing)
                cannotExport("custom tab stops and contextual spacing are unsupported");
            if (paragraph.runs.size() > maxRuns - runCount)
                cannotExport("document exceeds 200,000 runs");
            runCount += paragraph.runs.size();
            for (const auto &run : paragraph.runs) {
                if (run.atom() || run.tracked())
                    cannotExport("inline objects and tracked runs are unsupported");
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

    void writeParagraph(const Paragraph &p) {
        add("\\pard\\plain");
        control(alignmentControls[static_cast<unsigned>(p.alignment)]);
        control("li", exactUnits(p.indentLeft, 20, "left indent is not an exact twip value"));
        control("fi", exactUnits(p.indentFirstLine, 20, "first-line indent is not an exact twip value"));
        control("ri", exactUnits(p.indentRight, 20, "right indent is not an exact twip value"));
        control("sb", exactUnits(p.spaceBefore, 20, "spacing before is not an exact twip value"));
        control("sa", exactUnits(p.spaceAfter, 20, "spacing after is not an exact twip value"));
        control("sl", exactUnits(p.lineSpacing, 240, "line spacing is not an exact multiple of 1/240"));
        add("\\slmult1");
        if (p.pageBreakBefore)
            control("pagebb");
        if (p.keepWithNext)
            control("keepn");
        if (p.keepLines)
            control("keep");
        control(p.widowControl ? "widctlpar" : "nowidctlpar");

        for (const auto &run : p.runs) {
            if (!run.text().empty())
                add("{");
            writeStyle(run.style);
            if (!run.text().empty()) {
                add(" ");
                text(run.text());
                add("}");
            }
        }
        add("\\par\n");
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
};
} // namespace

RtfImport parseRtf(std::string_view bytes) {
    if (bytes.size() > maxBytes)
        badRtf("input exceeds 16 MiB");
    if (bytes.starts_with("\xef\xbb\xbf"))
        bytes.remove_prefix(3);
    while (!bytes.empty() && whitespace(bytes.front()))
        bytes.remove_prefix(1);
    return Reader(bytes).read();
}

std::string serializeRtf(const Document &document) {
    return Writer().write(document);
}
} // namespace wf
