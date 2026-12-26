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

TEST(DocExport, ExactAndMinimumLineHeightsRoundTrip) {
    Editor e;
    e.replace(u"a\nb");
    e.selection = {{0, 0}, {0, 0}};
    e.formatParagraph([](auto &p) { p.setLineHeight(LineRule::Exactly, 14.35); });
    e.selection = {{1, 0}, {1, 0}};
    e.formatParagraph([](auto &p) { p.setLineHeight(LineRule::AtLeast, 30); });
    const auto read = parseDoc(serializeDoc(e.document)).document;
    EXPECT_EQ(read.paragraphs[0].lineHeight, (LineHeight{LineRule::Exactly, 287}));
    EXPECT_EQ(read.paragraphs[1].lineHeight, (LineHeight{LineRule::AtLeast, 600}));
}
TEST(Doc, OpensThroughTheFormatTableAsACopy) {
    const auto *format = documentFormatForExtension(".DOC");
    ASSERT_NE(format, nullptr);
    EXPECT_EQ(format->format, DocumentFormat::Doc);
    EXPECT_TRUE(format->canSave);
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

// ---- Export ---------------------------------------------------------------------------

Paragraph paragraph(Document &document, const std::u16string &text, const std::string &style = "Normal") {
    auto p = styledParagraph(document, document.allocateId(), style);
    p.runs.front().appendText(text);
    return p;
}

// Marks what each paragraph and run sets directly, as the editor does.
void markDirect(Document &document) {
    for (std::size_t i = 0; i < document.paragraphs.size(); ++i) {
        auto &p = document.paragraphs.edit(i);
        const auto base = styledParagraph(document, 0, p.style);
        p.direct = differingFields(static_cast<const ParagraphFormat &>(base), static_cast<const ParagraphFormat &>(p));
        for (auto &run : p.runs)
            run.direct = differingFields(base.runs.front().style, run.style);
    }
}

Document exportSample() {
    Document document;
    document.paragraphs.clear();
    document.paragraphs.push_back(paragraph(document, u"Exported heading", "Heading1"));
    auto body = paragraph(document, u"Plain ");
    CharacterStyle bold = body.runs.front().style;
    bold.bold = true;
    bold.color = 0xFFC00000;
    Run strong(u"bold red", bold);
    body.runs.push_back(strong);
    CharacterStyle other = body.runs.front().style;
    other.family = "Courier New";
    other.size = 9;
    other.italic = true;
    other.underline = true;
    other.underlineStyle = UnderlineStyle::Double;
    other.baseline = TextBaseline::Superscript;
    other.highlight = 0xFFFFFF00;
    body.runs.push_back(Run(u" mono", other));
    Run link(u" a link", body.runs.front().style);
    link.link = "https://example.com/a?b=1";
    body.runs.push_back(link);
    document.paragraphs.push_back(body);
    auto centred = paragraph(document, u"Centred second line\twith a tab");
    centred.alignment = Alignment::Center;
    centred.indentLeft = 36;
    centred.indentFirstLine = -18;
    centred.indentRight = 12;
    centred.spaceBefore = 6;
    centred.spaceAfter = 3;
    centred.lineSpacing = 1.5;
    centred.keepWithNext = true;
    centred.tabs = {{144, TabAlignment::Right, TabLeader::Dots}, {72, TabAlignment::Center, TabLeader::None}};
    std::ranges::sort(centred.tabs, {}, &TabStop::position);
    document.paragraphs.push_back(centred);
    for (const auto *text : {u"Bullet one", u"Bullet two"}) {
        auto item = paragraph(document, text);
        item.list = ListKind::Bullet;
        item.indentLeft = 18;
        item.indentFirstLine = -18;
        document.paragraphs.push_back(item);
    }
    ListDefinition numbers;
    numbers.id = document.allocateId();
    for (std::size_t l = 0; l < listLevels; ++l)
        numbers.levels[l] = {NumberFormat::UpperRoman, u"%1.", 3};
    numbers.levels[1] = {NumberFormat::LowerLetter, u"%1.%2)", 1};
    document.lists.push_back(numbers);
    for (const auto *text : {u"Number one", u"Number two"}) {
        auto item = paragraph(document, text);
        item.list = ListKind::Decimal;
        item.listId = numbers.id;
        document.paragraphs.push_back(item);
    }
    auto sub = paragraph(document, u"Sub item");
    sub.list = ListKind::Decimal;
    sub.listId = numbers.id;
    sub.listLevel = 1;
    sub.indentLeft = 36;
    sub.indentFirstLine = -18;
    document.paragraphs.push_back(sub);
    auto sectionEnd = paragraph(document, u"Last of a landscape section");
    PageStyle landscape = PageStyle::uniform(792, 612, 36);
    landscape.columns = 2;
    landscape.columnGap = 24;
    sectionEnd.sectionBreak = SectionBreak{landscape, false};
    document.paragraphs.push_back(sectionEnd);
    auto afterBreak = paragraph(document, u"After a page break");
    afterBreak.pageBreakBefore = true;
    document.paragraphs.push_back(afterBreak);
    Table table;
    table.id = document.allocateId();
    table.rows = 2;
    table.columns = 3;
    table.widths = {100, 200, 100};
    table.merges.push_back({0, 1, 1, 2});
    for (std::size_t r = 0; r < 2; ++r)
        for (std::size_t c = 0; c < 3; ++c) {
            auto cell = paragraph(document, r == 0 && c == 2 ? u"" : u"R" + utf16(std::to_string(r)) +
                                                                       u"C" + utf16(std::to_string(c)));
            cell.cell = TableCell{table.id, r, c};
            document.paragraphs.push_back(cell);
        }
    document.tables.push_back(table);
    document.paragraphs.push_back(paragraph(document, u"Closing paragraph"));
    document.page = PageStyle::uniform(612, 792, 72);
    markDirect(document);
    return document;
}

TEST(DocExport, RoundTripsTextFormattingListsTablesSectionsAndLinks) {
    const auto original = exportSample();
    const auto bytes = serializeDoc(original);
    ASSERT_EQ(bytes.substr(0, 4), std::string("\xD0\xCF\x11\xE0", 4));
    const auto imported = parseDoc(bytes);
    const auto &document = imported.document;

    const auto *heading = find(document, u"Exported heading");
    ASSERT_NE(heading, nullptr);
    EXPECT_EQ(heading->style, "Heading1");

    const auto *body = find(document, u"Plain bold red mono a link");
    ASSERT_NE(body, nullptr) << ::testing::PrintToString(bodyTexts(document));
    const auto *strong = runWith(*body, u"bold red");
    ASSERT_NE(strong, nullptr);
    EXPECT_TRUE(strong->style.bold);
    EXPECT_EQ(strong->style.color, 0xFFC00000u);
    const auto *mono = runWith(*body, u" mono");
    ASSERT_NE(mono, nullptr);
    EXPECT_EQ(mono->style.family, "Courier New");
    EXPECT_DOUBLE_EQ(mono->style.size, 9);
    EXPECT_TRUE(mono->style.italic);
    EXPECT_EQ(mono->style.underlineStyle, UnderlineStyle::Double);
    EXPECT_EQ(mono->style.baseline, TextBaseline::Superscript);
    EXPECT_EQ(mono->style.highlight, 0xFFFFFF00u);
    const auto *link = runWith(*body, u" a link");
    ASSERT_NE(link, nullptr);
    EXPECT_EQ(link->link, "https://example.com/a?b=1");

    const auto *centred = find(document, u"Centred second line\twith a tab");
    ASSERT_NE(centred, nullptr);
    const auto &expected = original.paragraphs[2];
    EXPECT_EQ(centred->alignment, Alignment::Center);
    EXPECT_DOUBLE_EQ(centred->indentLeft, expected.indentLeft);
    EXPECT_DOUBLE_EQ(centred->indentFirstLine, expected.indentFirstLine);
    EXPECT_DOUBLE_EQ(centred->indentRight, expected.indentRight);
    EXPECT_DOUBLE_EQ(centred->spaceBefore, 6);
    EXPECT_DOUBLE_EQ(centred->spaceAfter, 3);
    EXPECT_DOUBLE_EQ(centred->lineSpacing, 1.5);
    EXPECT_TRUE(centred->keepWithNext);
    EXPECT_EQ(centred->tabs, expected.tabs);

    const auto *bullet = find(document, u"Bullet two");
    ASSERT_NE(bullet, nullptr);
    EXPECT_EQ(bullet->list, ListKind::Bullet);
    EXPECT_DOUBLE_EQ(bullet->indentLeft, 18);
    EXPECT_DOUBLE_EQ(bullet->indentFirstLine, -18);
    const auto *number = find(document, u"Number two");
    ASSERT_NE(number, nullptr);
    EXPECT_EQ(number->list, ListKind::Decimal);
    const auto *definition = document.list(number->listId);
    ASSERT_NE(definition, nullptr);
    EXPECT_EQ(definition->levels[0].format, NumberFormat::UpperRoman);
    EXPECT_EQ(definition->levels[0].text, u"%1.");
    EXPECT_EQ(definition->levels[0].start, 3u);
    EXPECT_EQ(definition->levels[1].text, u"%1.%2)");
    const auto *sub = find(document, u"Sub item");
    ASSERT_NE(sub, nullptr);
    EXPECT_EQ(sub->listLevel, 1);
    EXPECT_EQ(sub->listId, number->listId);
    // Sharing a numbering instance: the same list as "Number one".
    EXPECT_EQ(find(document, u"Number one")->listId, number->listId);
    EXPECT_NE(bullet->listId, number->listId);

    const auto *sectionEnd = find(document, u"Last of a landscape section");
    ASSERT_NE(sectionEnd, nullptr);
    ASSERT_TRUE(sectionEnd->sectionBreak);
    EXPECT_DOUBLE_EQ(sectionEnd->sectionBreak->page.width, 792);
    EXPECT_DOUBLE_EQ(sectionEnd->sectionBreak->page.height, 612);
    EXPECT_DOUBLE_EQ(sectionEnd->sectionBreak->page.marginLeft, 36);
    EXPECT_EQ(sectionEnd->sectionBreak->page.columns, 2u);
    EXPECT_DOUBLE_EQ(sectionEnd->sectionBreak->page.columnGap, 24);
    EXPECT_TRUE(find(document, u"After a page break")->pageBreakBefore);
    EXPECT_DOUBLE_EQ(document.page.width, 612);
    EXPECT_DOUBLE_EQ(document.page.marginTop, 72);

    ASSERT_EQ(document.tables.size(), 1u);
    EXPECT_EQ(document.tables.front().rows, 2u);
    EXPECT_EQ(document.tables.front().columns, 3u);
    std::vector<std::u16string> cells;
    for (std::size_t i = 0; i < document.paragraphs.size(); ++i)
        if (document.paragraphs[i].cell)
            cells.push_back(document.paragraphs[i].text());
    EXPECT_EQ(cells, (std::vector<std::u16string>{u"R0C0", u"R0C1", u"", u"R1C0", u"R1C1", u"R1C2"}));
    EXPECT_EQ(document.paragraphs[document.paragraphs.size() - 1].text(), u"Closing paragraph");
}

TEST(DocExport, RoundTripsTheWordFixtures) {
    for (const auto *name : {"doc-text-formatting.doc", "doc-table.doc", "doc-lists.doc"}) {
        SCOPED_TRACE(name);
        const auto first = parseDoc(fixture(name)).document;
        const auto second = parseDoc(serializeDoc(first)).document;
        ASSERT_EQ(bodyTexts(second), bodyTexts(first));
        ASSERT_EQ(second.tables.size(), first.tables.size());
        for (std::size_t i = 0; i < first.paragraphs.size(); ++i) {
            const auto &a = first.paragraphs[i];
            const auto &b = second.paragraphs[i];
            EXPECT_EQ(b.style, a.style);
            EXPECT_EQ(static_cast<const ParagraphFormat &>(b).alignment, a.alignment);
            EXPECT_DOUBLE_EQ(b.indentLeft, a.indentLeft);
            EXPECT_DOUBLE_EQ(b.indentFirstLine, a.indentFirstLine);
            EXPECT_DOUBLE_EQ(b.spaceBefore, a.spaceBefore);
            EXPECT_DOUBLE_EQ(b.spaceAfter, a.spaceAfter);
            EXPECT_EQ(b.list, a.list);
            EXPECT_EQ(b.pageBreakBefore, a.pageBreakBefore);
            ASSERT_EQ(b.runs.size(), a.runs.size());
            for (std::size_t r = 0; r < a.runs.size(); ++r)
                EXPECT_EQ(b.runs[r].style, a.runs[r].style) << "paragraph " << i << " run " << r;
        }
        EXPECT_EQ(second.page, first.page);
    }
}

TEST(DocExport, SavesThroughTheFormatTable) {
    const auto *format = documentFormatForExtension("doc");
    ASSERT_NE(format, nullptr);
    EXPECT_TRUE(format->canSave);
    const auto bytes = writeDocumentFile(DocumentFormat::Doc, exportSample());
    EXPECT_NO_THROW(readDocumentFile(DocumentFormat::Doc, bytes));
}

TEST(DocExport, RefusesContentItCannotWriteYet) {
    auto withComment = exportSample();
    withComment.comments.push_back({});
    EXPECT_THROW(serializeDoc(withComment), std::invalid_argument);
    auto withBand = exportSample();
    withBand.page.header.center = u"Header";
    EXPECT_THROW(serializeDoc(withBand), std::invalid_argument);
    auto withShading = exportSample();
    withShading.tables.front().shading.push_back({0, 0, 0xFFFF0000});
    EXPECT_THROW(serializeDoc(withShading), std::invalid_argument);
}

TEST(DocExport, WritesLongDocumentsAcrossManyFormattingPages) {
    Document document;
    document.paragraphs.clear();
    for (int i = 0; i < 3000; ++i) {
        auto p = paragraph(document, u"Paragraph " + utf16(std::to_string(i)));
        p.alignment = i % 3 ? Alignment::Left : Alignment::Right;
        p.runs.front().style.bold = i % 2;
        document.paragraphs.push_back(p);
    }
    markDirect(document);
    const auto imported = parseDoc(serializeDoc(document));
    ASSERT_EQ(imported.document.paragraphs.size(), 3000u);
    EXPECT_EQ(imported.document.paragraphs[2999].text(), u"Paragraph 2999");
    EXPECT_TRUE(imported.document.paragraphs[2999].runs.front().style.bold);
    EXPECT_EQ(imported.document.paragraphs[2998].alignment, Alignment::Left);
    EXPECT_EQ(imported.document.paragraphs[2997].alignment, Alignment::Right);
}
} // namespace
