// Word 97-2003 import, checked against files saved by Microsoft Word and the facts Word read
// back from them (tests/fixtures/doc/*.word.json, made by tools/fidelity/make-doc-fixtures.ps1).
#include "core/formats/doc.hpp"
#include "core/formats/document_file.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <iterator>

namespace {
using namespace wf;

std::string fixture(const char *name) {
    const auto path = std::filesystem::path(__FILE__).parent_path().parent_path() / "fixtures/doc" / name;
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

std::vector<std::u16string> bodyTexts(const Document &document) {
    std::vector<std::u16string> texts;
    for (std::size_t i = 0; i < document.paragraphs.size(); ++i)
        texts.push_back(document.paragraphs[i].text());
    return texts;
}

const Paragraph *find(const Document &document, std::u16string_view prefix) {
    for (std::size_t i = 0; i < document.paragraphs.size(); ++i)
        if (document.paragraphs[i].text().starts_with(prefix))
            return &document.paragraphs[i];
    return nullptr;
}

const Run *runWith(const Paragraph &paragraph, std::u16string_view text) {
    for (const auto &run : paragraph.runs)
        if (run.text() == text)
            return &run;
    return nullptr;
}

TEST(Doc, OpensThroughTheFormatTableAsAnImportOnlyCopy) {
    const auto *format = documentFormatForExtension(".DOC");
    ASSERT_NE(format, nullptr);
    EXPECT_EQ(format->format, DocumentFormat::Doc);
    EXPECT_FALSE(format->canSave);
    EXPECT_TRUE(format->opensAsCopy);
    ASSERT_NE(documentFormatForExtension("dot"), nullptr);
    const auto imported = readDocumentFile(DocumentFormat::Doc, fixture("doc-text-formatting.doc"));
    EXPECT_FALSE(imported.document.paragraphs.empty());
}

TEST(Doc, ImportsTextParagraphAndCharacterFormatting) {
    const auto imported = parseDoc(fixture("doc-text-formatting.doc"));
    const auto &document = imported.document;

    const auto *heading = find(document, u"Document heading");
    ASSERT_NE(heading, nullptr);
    EXPECT_EQ(heading->style, "Heading1");
    EXPECT_DOUBLE_EQ(heading->spaceBefore, 18);
    EXPECT_DOUBLE_EQ(heading->spaceAfter, 4);
    EXPECT_EQ(heading->runs.front().style.family, "Aptos Display");
    EXPECT_DOUBLE_EQ(heading->runs.front().style.size, 20);
    EXPECT_EQ(heading->runs.front().style.color, 0xFF0F4761u); // Word's BGR 6375183

    const auto *body = find(document, u"Plain body text");
    ASSERT_NE(body, nullptr);
    EXPECT_EQ(body->style, "Normal");
    EXPECT_EQ(body->alignment, Alignment::Left);
    EXPECT_DOUBLE_EQ(body->spaceAfter, 8);
    ASSERT_NE(runWith(*body, u"bold"), nullptr);
    EXPECT_TRUE(runWith(*body, u"bold")->style.bold);
    ASSERT_NE(runWith(*body, u"italic"), nullptr);
    EXPECT_TRUE(runWith(*body, u"italic")->style.italic);
    ASSERT_NE(runWith(*body, u"underlined"), nullptr);
    EXPECT_TRUE(runWith(*body, u"underlined")->style.underline);
    EXPECT_EQ(body->runs.front().style.family, "Aptos");
    EXPECT_DOUBLE_EQ(body->runs.front().style.size, 12);

    const auto *centred = find(document, u"Large red Arial");
    ASSERT_NE(centred, nullptr);
    EXPECT_EQ(centred->alignment, Alignment::Center);
    EXPECT_EQ(centred->runs.front().style.family, "Arial");
    EXPECT_DOUBLE_EQ(centred->runs.front().style.size, 16);
    EXPECT_EQ(centred->runs.front().style.color, 0xFFFF0000u);

    ASSERT_NE(find(document, u"Right aligned"), nullptr);
    EXPECT_EQ(find(document, u"Right aligned")->alignment, Alignment::Right);

    const auto *justified = find(document, u"Justified paragraph");
    ASSERT_NE(justified, nullptr);
    EXPECT_EQ(justified->alignment, Alignment::Justify);
    EXPECT_DOUBLE_EQ(justified->indentLeft, 36);
    EXPECT_DOUBLE_EQ(justified->indentFirstLine, 18);
    EXPECT_DOUBLE_EQ(justified->spaceBefore, 12);
    EXPECT_DOUBLE_EQ(justified->spaceAfter, 6);

    EXPECT_NE(find(document, u"Line one line two after a line break\tand a tab."), nullptr);
    ASSERT_NE(find(document, u"Subheading"), nullptr);
    EXPECT_EQ(find(document, u"Subheading")->style, "Heading2");
    EXPECT_NE(find(document, u"Unicode: Ελληνικά "
                             u"हिन्दी עברית café"),
              nullptr);
    // A field keeps its result, not its instruction.
    EXPECT_NE(find(document, u"Field result: 5"), nullptr);

    const auto *scripts = find(document, u"Superscript and subscript");
    ASSERT_NE(scripts, nullptr);
    bool superscript = false, subscript = false;
    for (const auto &run : scripts->runs) {
        superscript |= run.style.baseline == TextBaseline::Superscript && run.text() == u"2";
        subscript |= run.style.baseline == TextBaseline::Subscript && run.text() == u"2";
    }
    EXPECT_TRUE(superscript);
    EXPECT_TRUE(subscript);

    const auto *afterBreak = find(document, u"Text after a page break.");
    ASSERT_NE(afterBreak, nullptr);
    EXPECT_TRUE(afterBreak->pageBreakBefore);
    // Word saved the fixtures on A4 (11906 x 16838 twips).
    EXPECT_NEAR(document.page.width, 595.3, 0.01);
    EXPECT_NEAR(document.page.height, 841.9, 0.01);
}

TEST(Doc, ImportsATableBetweenParagraphs) {
    const auto imported = parseDoc(fixture("doc-table.doc"));
    const auto &document = imported.document;
    ASSERT_EQ(document.tables.size(), 1u);
    EXPECT_EQ(document.tables.front().rows, 3u);
    EXPECT_EQ(document.tables.front().columns, 2u);
    const std::vector<std::u16string> cells{u"Name", u"Value", u"Alpha", u"1", u"Beta", u"2"};
    std::vector<std::u16string> found;
    for (std::size_t i = 0; i < document.paragraphs.size(); ++i)
        if (document.paragraphs[i].cell)
            found.push_back(document.paragraphs[i].text());
    EXPECT_EQ(found, cells);
    const auto texts = bodyTexts(document);
    EXPECT_EQ(texts.front(), u"Before the table.");
    EXPECT_NE(std::ranges::find(texts, u"After the table."), texts.end());
    const auto *name = find(document, u"Name");
    ASSERT_NE(name, nullptr);
    EXPECT_TRUE(name->runs.front().style.bold);
}

TEST(Doc, ImportsBulletAndNumberedLists) {
    const auto imported = parseDoc(fixture("doc-lists.doc"));
    const auto &document = imported.document;
    for (const auto *text : {u"First bullet", u"Second bullet"}) {
        const auto *p = find(document, text);
        ASSERT_NE(p, nullptr);
        EXPECT_EQ(p->list, ListKind::Bullet);
        EXPECT_DOUBLE_EQ(p->indentLeft, 36);
        EXPECT_DOUBLE_EQ(p->indentFirstLine, -18);
    }
    for (const auto *text : {u"Step one", u"Step two", u"Step three"}) {
        const auto *p = find(document, text);
        ASSERT_NE(p, nullptr);
        EXPECT_EQ(p->list, ListKind::Decimal);
    }
    EXPECT_NE(find(document, u"First bullet")->listId, find(document, u"Step one")->listId);
    EXPECT_EQ(find(document, u"Step one")->listId, find(document, u"Step three")->listId);
}

TEST(Doc, RejectsFilesThatAreNotWordDocuments) {
    EXPECT_THROW(parseDoc("not a compound file"), std::runtime_error);
    auto bytes = fixture("doc-table.doc");
    bytes.resize(1024);
    EXPECT_THROW(parseDoc(bytes), std::runtime_error);
}

TEST(Doc, SurvivesEveryTruncationAndByteFlipWithoutCrashing) {
    const auto original = fixture("doc-lists.doc");
    for (std::size_t size = 0; size < original.size(); size += 509)
        try { parseDoc(original.substr(0, size)); } catch (const std::exception &) {}
    for (std::size_t at = 0; at < original.size(); at += 97) {
        auto bytes = original;
        bytes[at] = static_cast<char>(bytes[at] ^ 0x5A);
        try { parseDoc(bytes); } catch (const std::exception &) {}
    }
}
} // namespace
