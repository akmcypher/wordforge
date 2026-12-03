#include "tools/fuzz/format_fuzzer.hpp"

#include "core/formats/document_file.hpp"

#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>

namespace wf::fuzz {
namespace {
// 0: text only, 1: with direct formatting, 2: with structure as well.
Document sample(int detail) {
    const bool rich = detail > 1;
    Editor editor;
    editor.replace(u"Heading\nBody text with a link, a note and a comment.\nItem one\nItem two");
    if (!detail)
        return editor.document;
    editor.selection = {{1, 0}, {1, 4}};
    editor.format([](CharacterStyle &style) { style.bold = true; });
    if (!rich)
        return editor.document;
    editor.selection = {{0, 0}, {0, 7}};
    editor.applyPreset(ParagraphPreset::Heading1);
    editor.selection = {{1, 17}, {1, 21}};
    editor.setLink("https://example.com/");
    if (rich) {
        editor.selection = {{1, 30}, {1, 30}};
        editor.insertFootnote(u"A footnote.");
        editor.selection = {{1, 0}, {1, 4}};
        editor.addComment(u"A comment.", "Reviewer", "2026-12-03T00:00:00Z");
        editor.addBookmark("start");
    }
    editor.selection = {{2, 0}, {3, 3}};
    editor.formatParagraph([](ParagraphFormat &format) { format.list = ListKind::Bullet; });
    editor.selection = {{3, 8}, {3, 8}};
    if (rich) {
        editor.insertParagraphBreak();
        editor.insertTable(2, 2);
        editor.replace(u"cell");
    }
    if (rich) {
        editor.selection = {{0, 7}, {0, 7}};
        editor.insertSectionBreak(false);
    }
    return editor.document;
}
} // namespace

std::vector<std::string> seeds() {
    // Each writer gets the most detailed sample it can express (RTF has no styles, notes or
    // tables; Markdown has no direct character formatting).
    const Document samples[]{sample(2), sample(1), sample(0)};
    // Writers per selector (see format_fuzzer.cpp); templates take their document's bytes.
    constexpr DocumentFormat writers[]{
        DocumentFormat::Native,   DocumentFormat::Docx, DocumentFormat::Docx,
        DocumentFormat::Docx,     DocumentFormat::Docx, DocumentFormat::PlainText,
        DocumentFormat::Rtf,      DocumentFormat::Markdown, DocumentFormat::Odt,
        DocumentFormat::Odt,      DocumentFormat::Html, DocumentFormat::Mhtml,
    };
    std::vector<std::string> result;
    for (std::size_t selector = 0; selector < std::size(writers); ++selector)
        for (const auto &document : samples)
            try {
                result.push_back(seedInput(selector, writeDocumentFile(writers[selector], document)));
                break;
            } catch (const std::exception &) {
                if (&document == &samples[2])
                    throw;
            }
    // DOC has no writer: the Word-saved test fixtures, when the source tree is at hand.
#ifdef WORDFORGE_FIXTURES
    std::error_code error;
    for (const auto &entry :
         std::filesystem::directory_iterator(std::filesystem::path(WORDFORGE_FIXTURES) / "doc", error))
        if (entry.path().extension() == ".doc") {
            std::ifstream in(entry.path(), std::ios::binary);
            result.push_back(seedInput(std::size(writers),
                                       {std::istreambuf_iterator<char>(in), {}}));
        }
#endif
    result.push_back(seedInput(std::size(writers) + 1,
                               "Name,City,Note\r\nAda,London,\"Quoted, with comma\"\r\n"
                               "Grace,\"New\nYork\",\"Say \"\"hi\"\"\"\r\n"));
    return result;
}
} // namespace wf::fuzz
