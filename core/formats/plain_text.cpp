#include "core/formats/plain_text.hpp"
#include <array>
#include <memory>
#include <stdexcept>
#include <unicode/ucnv.h>
#include <unicode/ucsdet.h>

namespace wf {
namespace {
constexpr std::size_t maxTextBytes = 16 * 1024 * 1024;
struct ByteOrderMark {
    std::string_view encoding;
    std::string_view bytes;
};
constexpr ByteOrderMark byteOrderMarks[]{
    {"UTF-8", "\xef\xbb\xbf"}, {"UTF-32LE", {"\xff\xfe\0\0", 4}},
    {"UTF-32BE", {"\0\0\xfe\xff", 4}}, {"UTF-16LE", "\xff\xfe"}, {"UTF-16BE", "\xfe\xff"}
};
constexpr std::array<std::u16string_view, 8> lineEndingText{
    u"\n", u"\r\n", u"\r", u"\v", u"\f", u"\u0085", u"\u2028", u"\u2029"
};
bool validUtf8(const std::string &bytes) {
    for (std::size_t i = 0; i < bytes.size();) {
        const auto c = static_cast<unsigned char>(bytes[i]);
        if (c < 0x80) {
            ++i;
            continue;
        }
        const std::size_t length = c >= 0xc2 && c <= 0xdf   ? 2
                                   : c >= 0xe0 && c <= 0xef ? 3
                                   : c >= 0xf0 && c <= 0xf4 ? 4
                                                            : 0;
        if (!length || i + length > bytes.size())
            return false;
        const auto second = static_cast<unsigned char>(bytes[i + 1]);
        if ((c == 0xe0 && second < 0xa0) || (c == 0xed && second >= 0xa0) ||
            (c == 0xf0 && second < 0x90) || (c == 0xf4 && second >= 0x90))
            return false;
        for (std::size_t k = 1; k < length; ++k)
            if ((static_cast<unsigned char>(bytes[i + k]) & 0xc0) != 0x80)
                return false;
        i += length;
    }
    return true;
}
std::u16string convert(std::string_view bytes, const char *encoding) {
    UErrorCode error = U_ZERO_ERROR;
    std::unique_ptr<UConverter, decltype(&ucnv_close)> converter(ucnv_open(encoding, &error),
                                                                 ucnv_close);
    if (U_FAILURE(error))
        throw std::runtime_error(std::string("Unknown text encoding: ") + encoding);
    ucnv_setToUCallBack(converter.get(), UCNV_TO_U_CALLBACK_STOP, nullptr, nullptr, nullptr, &error);
    std::u16string out(bytes.size() + 1, u'\0');
    const auto decode = [&] {
        return ucnv_toUChars(converter.get(), reinterpret_cast<UChar *>(out.data()),
                             static_cast<int32_t>(out.size()), bytes.data(),
                             static_cast<int32_t>(bytes.size()), &error);
    };
    auto length = decode();
    if (error == U_BUFFER_OVERFLOW_ERROR && length <= static_cast<int32_t>(maxTextBytes)) {
        out.resize(length);
        error = U_ZERO_ERROR;
        length = decode();
    }
    if (U_FAILURE(error))
        throw std::runtime_error(std::string("Cannot decode the text as ") + encoding);
    out.resize(static_cast<std::size_t>(length));
    return out;
}
// UTF-16 without a byte-order mark: mostly zero high bytes in one byte position.
const char *unmarkedUtf16(const std::string &bytes) {
    if (bytes.size() < 4 || bytes.size() % 2)
        return nullptr;
    std::size_t evenZero = 0, oddZero = 0;
    for (std::size_t i = 0; i + 1 < bytes.size(); i += 2) {
        evenZero += bytes[i] == '\0';
        oddZero += bytes[i + 1] == '\0';
    }
    const auto pairs = bytes.size() / 2;
    if (oddZero * 10 >= pairs * 4 && evenZero * 10 < pairs)
        return "UTF-16LE";
    if (evenZero * 10 >= pairs * 4 && oddZero * 10 < pairs)
        return "UTF-16BE";
    return nullptr;
}
// Thai in windows-874 (TIS-620 plus Windows punctuation), which ICU's detector does not know.
// Thai spelling is regular: vowel and tone marks follow a consonant (or stack on another
// mark), leading vowels precede one, and some byte values are never used. Chinese, Japanese
// and Korean double-byte text breaks these rules within a sentence.
bool looksThai(const std::string &bytes) {
    auto at = [&](std::size_t i) { return static_cast<unsigned char>(bytes[i]); };
    auto consonant = [](unsigned char c) { return c >= 0xa1 && c <= 0xce; };
    auto mark = [](unsigned char c) {
        return c == 0xd1 || (c >= 0xd4 && c <= 0xda) || (c >= 0xe7 && c <= 0xee);
    };
    std::size_t high = 0, consonants = 0, broken = 0;
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        const auto c = at(i);
        if (c < 0x80)
            continue;
        ++high;
        // Big5 and Shift_JIS put ASCII letters after a lead byte; Thai letters run into
        // English words practically never.
        if (i + 1 < bytes.size() && at(i + 1) >= 0x40 && at(i + 1) <= 0x7e)
            ++broken;
        if ((c >= 0xdb && c <= 0xde) || c >= 0xfc ||
            (c >= 0x81 && c <= 0x9f && c != 0x85 && (c < 0x91 || c > 0x97)))
            return false; // unassigned in windows-874
        if (consonant(c))
            ++consonants;
        else if (mark(c) && (i == 0 || !(consonant(at(i - 1)) || mark(at(i - 1)))))
            ++broken;
        else if (c >= 0xe0 && c <= 0xe4 && (i + 1 == bytes.size() || !consonant(at(i + 1))))
            ++broken;
    }
    return high >= 6 && consonants * 4 >= high && broken * 50 <= high;
}
std::string detect(const std::string &bytes) {
    if (looksThai(bytes))
        return "windows-874";
    UErrorCode error = U_ZERO_ERROR;
    std::unique_ptr<UCharsetDetector, decltype(&ucsdet_close)> detector(ucsdet_open(&error),
                                                                        ucsdet_close);
    if (U_FAILURE(error))
        return "windows-1252";
    ucsdet_setText(detector.get(), bytes.data(), static_cast<int32_t>(bytes.size()), &error);
    const auto *match = ucsdet_detect(detector.get(), &error);
    if (U_FAILURE(error) || !match)
        return "windows-1252";
    const char *name = ucsdet_getName(match, &error);
    if (U_FAILURE(error) || !name)
        return "windows-1252";
    std::string encoding = name;
    // ISO-8859-1 is reported for Windows text too; windows-1252 is its superset.
    if (encoding == "ISO-8859-1")
        return "windows-1252";
    if (encoding == "GB2312" || encoding == "GBK")
        return "GB18030";
    return encoding;
}
} // namespace

DecodedText decodePlainText(const std::string &bytes, std::string_view encoding) {
    if (bytes.size() > maxTextBytes)
        throw std::runtime_error("Text exceeds the current 16 MiB file limit");
    DecodedText result;
    auto &format = result.format;
    std::string_view body = bytes;
    for (const auto &mark : byteOrderMarks)
        if (body.starts_with(mark.bytes)) {
            const std::string selected(encoding);
            const bool matches =
                ucnv_compareNames(selected.c_str(), mark.encoding.data()) == 0 ||
                (mark.encoding.starts_with("UTF-16") && ucnv_compareNames(selected.c_str(), "UTF-16") == 0) ||
                (mark.encoding.starts_with("UTF-32") && ucnv_compareNames(selected.c_str(), "UTF-32") == 0);
            if (!selected.empty() && !matches)
                throw std::runtime_error("The selected encoding conflicts with the file's byte-order mark");
            format.encoding = mark.encoding;
            format.byteOrderMark = true;
            body.remove_prefix(mark.bytes.size());
            break;
        }
    if (!format.byteOrderMark) {
        if (!encoding.empty())
            format.encoding = encoding;
        else if (const auto *utf16 = unmarkedUtf16(bytes)) // NULs are also valid UTF-8
            format.encoding = utf16;
        else if (!validUtf8(bytes))
            format.encoding = detect(bytes);
    }
    const auto decoded = convert(body, format.encoding.c_str());
    auto addBreak = [&](TextLineEnding ending) {
        result.text += u'\n';
        format.lineEndings.push_back(ending);
    };
    result.text.reserve(decoded.size());
    for (std::size_t i = 0; i < decoded.size(); ++i) {
        const char16_t c = decoded[i];
        if (c == u'\r') {
            if (i + 1 < decoded.size() && decoded[i + 1] == u'\n') {
                ++i;
                addBreak(TextLineEnding::CRLF);
            } else
                addBreak(TextLineEnding::CR);
        } else if (c == u'\n')
            addBreak(TextLineEnding::LF);
        else if (c == u'\f')
            addBreak(TextLineEnding::FormFeed);
        else if (c == u'\v')
            addBreak(TextLineEnding::VerticalTab);
        else if (c == u'\u0085')
            addBreak(TextLineEnding::NextLine);
        else if (c == u'\u2028')
            addBreak(TextLineEnding::LineSeparator);
        else if (c == u'\u2029')
            addBreak(TextLineEnding::ParagraphSeparator);
        else if (c == u'\t' || (c >= 0x20 && c != 0x7f && c != 0xfeff && (c < 0x80 || c > 0x9f)))
            result.text += c;
        else
            result.discardedControls = true;
    }
    if (!format.lineEndings.empty())
        format.newLineEnding = format.lineEndings.front();
    return result;
}

std::string encodePlainText(std::u16string_view text, const PlainTextFormat &format) {
    if (text.size() > maxTextBytes)
        throw std::runtime_error("Text exceeds the current 16 MiB file limit");
    std::u16string normalized;
    normalized.reserve(text.size());
    std::size_t line = 0;
    for (const auto ch : text)
        if (ch == u'\n') {
            const auto ending = line < format.lineEndings.size() ? format.lineEndings[line] : format.newLineEnding;
            normalized += lineEndingText.at(static_cast<std::size_t>(ending));
            ++line;
        } else
            normalized += ch;
    std::string result;
    if (format.byteOrderMark) {
        for (const auto &mark : byteOrderMarks)
            if (ucnv_compareNames(format.encoding.c_str(), mark.encoding.data()) == 0) {
                result = mark.bytes;
                break;
            }
        if (result.empty())
            throw std::runtime_error("This encoding does not support a byte-order mark");
    }
    UErrorCode error = U_ZERO_ERROR;
    std::unique_ptr<UConverter, decltype(&ucnv_close)> converter(ucnv_open(format.encoding.c_str(), &error),
                                                                 ucnv_close);
    if (U_FAILURE(error))
        throw std::runtime_error("Unknown text encoding: " + format.encoding);
    ucnv_setFromUCallBack(converter.get(), UCNV_FROM_U_CALLBACK_STOP, nullptr, nullptr, nullptr, &error);
    const auto *source = reinterpret_cast<const UChar *>(normalized.data());
    const auto size = static_cast<int32_t>(normalized.size());
    const auto length = ucnv_fromUChars(converter.get(), nullptr, 0, source, size, &error);
    const auto failed = "Some characters cannot be represented in " + format.encoding;
    if (U_FAILURE(error) && error != U_BUFFER_OVERFLOW_ERROR)
        throw std::runtime_error(failed);
    const auto offset = result.size();
    if (static_cast<std::size_t>(length) + offset > maxTextBytes)
        throw std::runtime_error("Encoded text exceeds the current 16 MiB file limit");
    result.resize(offset + static_cast<std::size_t>(length));
    error = U_ZERO_ERROR;
    ucnv_fromUChars(converter.get(), result.data() + offset, length, source, size, &error);
    if (U_FAILURE(error))
        throw std::runtime_error(failed);
    return result;
}
} // namespace wf
