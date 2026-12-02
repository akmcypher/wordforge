#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace wf {
enum class TextLineEnding { LF, CRLF, CR, VerticalTab, FormFeed, NextLine, LineSeparator, ParagraphSeparator };
struct PlainTextFormat {
    std::string encoding = "UTF-8";
    bool byteOrderMark = false;
    std::vector<TextLineEnding> lineEndings; // in source order, one per paragraph break
    TextLineEnding newLineEnding = TextLineEnding::LF;
};
struct DecodedText {
    std::u16string text;  // paragraphs separated by '\n'; other control characters removed
    PlainTextFormat format;
    bool discardedControls = false;
};
// Decodes a plain-text file from any common encoding: a byte-order mark (UTF-8, UTF-16,
// UTF-32) wins; then UTF-16 without a mark; then valid UTF-8; then ICU's charset detection
// (Shift_JIS, GB18030, Big5, EUC-KR, ISO-8859-x, windows-125x, KOI8-R...), falling back to
// windows-1252. Line endings (CRLF, CR, U+2028/9, form feeds) become paragraph breaks.
DecodedText decodePlainText(const std::string &bytes, std::string_view encoding = {});
// Text uses LF paragraph breaks. The selected encoding must represent every
// character. Recorded endings take precedence over the default for new breaks.
std::string encodePlainText(std::u16string_view text, const PlainTextFormat &format = {});
} // namespace wf
