#include "core/formats/rtf.hpp"
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <iterator>

namespace wf {
namespace {
bool warns(const RtfImport &result, std::string_view part) {
    return std::ranges::any_of(result.warnings, [part](const auto &warning) {
        return warning.find(part) != std::string::npos;
    });
}

TEST(Rtf, DecodesCodePagesScopedFallbackAndSurrogatePairs) {
    const auto r = parseRtf(R"({\rtf1\ansi\ansicpg1251\deff0
{\fonttbl{\f0\fnil Default;}{\f1\fnil\fcharset128 MS Gothic;}}
\'cf\'f0\'e8\'e2\'e5\'f2{\f1 \'82\'a0}{\uc2\u2325\'3f\~}\u-10179?\u-8704?\tab\{\\\}})");
    EXPECT_TRUE(r.warnings.empty());
    EXPECT_EQ(r.document.text(), u"\u041f\u0440\u0438\u0432\u0435\u0442\u3042\u0915\U0001f600\t{\\}");
    EXPECT_EQ(r.document.paragraphs[0].runs[1].style.family, "MS Gothic");
}

TEST(Rtf, KeepsJoinersAndWordsNoWidthBreakControlsAsText) {
    const auto r = parseRtf(R"({\rtf1\ansi a\zwj b\zwnj c\zwbo d\zwnbo e})");
    EXPECT_TRUE(r.warnings.empty());
    EXPECT_EQ(r.document.text(), u"a\u200db\u200cc\u200cd\u200de");
}

TEST(Rtf, ImportsScopedCharacterAndParagraphFormatting) {
    const auto r = parseRtf(R"({\rtf1\ansi\deff2
{\fonttbl{\f2\fswiss Arial;}{\f3\froman Georgia;}}
{\colortbl;\red10\green20\blue30;\red255\green255\blue0;}
\pard\qc\li240\fi-120\sa100\sl360\slmult1 A{\f3\fs27\b\i\uldb\strike\super\cf1\highlight2 B{\b0 C}D}E\par
\pard\qr\par\pard Z})");
    EXPECT_TRUE(r.warnings.empty());
    ASSERT_EQ(r.document.paragraphs.size(), 3u);
    EXPECT_EQ(r.document.text(), u"ABCDE\n\nZ");
    const auto &p = r.document.paragraphs[0];
    EXPECT_EQ(p.alignment, Alignment::Center);
    EXPECT_EQ(p.indentLeft, 12);
    EXPECT_EQ(p.indentFirstLine, -6);
    EXPECT_EQ(p.spaceAfter, 5);
    EXPECT_EQ(p.lineSpacing, 1.5);
    ASSERT_EQ(p.runs.size(), 5u);
    const auto &b = p.runs[1].style;
    EXPECT_EQ(b.family, "Georgia");
    EXPECT_EQ(b.size, 13.5);
    EXPECT_TRUE(b.bold && b.italic && b.underline && b.strike);
    EXPECT_EQ(b.underlineStyle, UnderlineStyle::Double);
    EXPECT_EQ(b.baseline, TextBaseline::Superscript);
    EXPECT_EQ(b.color, 0xff0a141eu);
    EXPECT_EQ(b.highlight, 0xffffff00u);
    EXPECT_FALSE(p.runs[2].style.bold);
    EXPECT_EQ(p.runs[3].style, b);
    EXPECT_EQ(p.runs[4].style, p.runs[0].style);
    EXPECT_EQ(r.document.paragraphs[1].alignment, Alignment::Right);
    EXPECT_NO_THROW(validateDocument(r.document));
}

TEST(Rtf, RecoversVisibleTextAndWarnsAboutUnsupportedFeatures) {
    const auto r = parseRtf(R"({\rtf1\ansi
{\*\generator Writer;}{\header Banner}{\*\custom Metadata}
A{\field{\*\fldinst HYPERLINK "https://example.org"}{\fldrslt Link}}{\pict\pngblip 00}
{\v hidden}{\footnote Footnote}\line B\par
\trowd\cellx100\cellx200\intbl One\cell Two\cell\row})");
    // The row is a table, followed by the paragraph every table needs.
    EXPECT_EQ(r.document.text(), u"ALink\nB\nOne\nTwo\n");
    ASSERT_EQ(r.document.tables.size(), 1u);
    EXPECT_EQ(r.document.tables[0].columns, 2u);
    for (const auto *warning : {"header", "destination", "field", "picture", "hidden",
                                "note", "line break"})
        EXPECT_TRUE(warns(r, warning)) << warning;
}

TEST(Rtf, WarnsForUnsupportedCodePageAndReplacesUnpairedUnicode) {
    const auto r = parseRtf(R"({\rtf1\ansi\ansicpg1234 A\'e9\u-10179?Z})");
    EXPECT_EQ(r.document.text(), u"A\u00e9\ufffdZ");
    EXPECT_TRUE(warns(r, "code page"));
    EXPECT_TRUE(warns(r, "Unicode"));
}

TEST(Rtf, RejectsMalformedAndOverLimitInput) {
    for (const auto *input : {"text", R"({\rtf2 text})", R"({\rtf1 text)", R"({\rtf1 \'q0})",
                              R"({\rtf1 {\b text}} trailing)", R"({\rtf1\fs99999999999 text})"})
        EXPECT_THROW(parseRtf(input), std::runtime_error) << input;
    const auto deep = R"({\rtf1)" + std::string(128, '{') + "hello" + std::string(129, '}');
    EXPECT_THROW(parseRtf(deep), std::runtime_error);
    EXPECT_THROW(parseRtf(std::string(16 * 1024 * 1024 + 1, 'x')), std::runtime_error);
}

TEST(Rtf, ExportsUnicodeAndFormattingThroughCanonicalDocument) {
    Document document;
    auto &p = document.paragraphs.edit(0);
    p.alignment = Alignment::Justify;
    p.spaceBefore = 3.25;
    CharacterStyle emph;
    emph.family = "G\u00e9orgie";
    emph.size = 13.5;
    emph.bold = emph.italic = emph.underline = emph.strike = true;
    emph.underlineStyle = UnderlineStyle::Wavy;
    emph.baseline = TextBaseline::Subscript;
    emph.color = 0xff112233;
    emph.highlight = 0xff00ffaa;
    p.runs = {{u" {\\}\t", {}}, {u"\u65e5\u672c\u8a9e \U0001f600", emph}};
    document.paragraphs.push_back(Paragraph{document.allocateId()});
    document.paragraphs.push_back(Paragraph{document.allocateId()});
    adoptStyles(document);

    const auto encoded = serializeRtf(document);
    EXPECT_TRUE(encoded.starts_with(R"({\rtf1\ansi)"));
    EXPECT_TRUE(std::ranges::all_of(encoded, [](unsigned char c) { return c < 128; }));
    EXPECT_NE(encoded.find(R"(\u-10179?\u-8704?)"), std::string::npos);
    const auto result = parseRtf(encoded);
    EXPECT_TRUE(result.warnings.empty());
    EXPECT_EQ(result.document.text(), document.text());
    ASSERT_EQ(result.document.paragraphs.size(), 3u);
    ASSERT_EQ(result.document.paragraphs[0].runs.size(), 2u);
    EXPECT_EQ(result.document.paragraphs[0].alignment, p.alignment);
    EXPECT_EQ(result.document.paragraphs[0].spaceBefore, p.spaceBefore);
    EXPECT_EQ(result.document.paragraphs[0].runs[1].style, emph);
    EXPECT_EQ(serializeRtf(result.document), encoded);
}

TEST(Rtf, ExactAndMinimumLineHeightsRoundTrip) {
    const auto imported = parseRtf(R"({\rtf1\ansi\pard\sl-287\slmult0 a\par\pard\sl600\slmult0 b\par})");
    EXPECT_TRUE(imported.warnings.empty());
    const auto &p = imported.document.paragraphs;
    EXPECT_EQ(p[0].lineHeight, (LineHeight{LineRule::Exactly, 287}));
    EXPECT_EQ(p[1].lineHeight, (LineHeight{LineRule::AtLeast, 600}));
    const auto again = parseRtf(serializeRtf(imported.document)).document;
    EXPECT_EQ(again.paragraphs[0].lineHeight, p[0].lineHeight);
    EXPECT_EQ(again.paragraphs[1].lineHeight, p[1].lineHeight);
}
TEST(Rtf, LineHeightsAtTheNumericLimits) {
    auto read = [](const std::string &sl) {
        return parseRtf("{\\rtf1\\ansi\\pard\\sl" + sl + "\\slmult0 a\\par}");
    };
    EXPECT_EQ(read("-31680").document.paragraphs[0].lineHeight, (LineHeight{LineRule::Exactly, 31680}));
    EXPECT_EQ(read("31680").document.paragraphs[0].lineHeight, (LineHeight{LineRule::AtLeast, 31680}));
    for (const auto *beyond : {"-31681", "31681", "2147483647", "-2147483647", "-2147483648"}) {
        const auto imported = read(beyond);
        EXPECT_EQ(imported.document.paragraphs[0].lineHeight, LineHeight{}) << beyond;
        EXPECT_DOUBLE_EQ(imported.document.paragraphs[0].lineSpacing, 1) << beyond;
        EXPECT_FALSE(imported.warnings.empty()) << beyond;
    }
}
TEST(Rtf, RefusesExportWithActionableErrors) {
    auto refusal = [](Document document, std::string_view reason) {
        adoptStyles(document);
        try {
            (void)serializeRtf(document);
            ADD_FAILURE() << "Export unexpectedly accepted " << reason;
        } catch (const std::invalid_argument &error) {
            EXPECT_NE(std::string_view(error.what()).find(reason), std::string_view::npos)
                << error.what();
        }
    };
    Document document;
    document.paragraphs.edit(0).runs = {{u"link", {}}};
    document.paragraphs.edit(0).runs[0].link = "https://example.org";
    refusal(document, "hyperlink");
    document.paragraphs.edit(0).runs[0].link.clear();
    document.paragraphs.edit(0).runs[0].style.size = 12.25;
    refusal(document, "font size");
    document.paragraphs.edit(0).runs[0].style.size = 12;
    document.page.header.left = u"Header";
    refusal(document, "page setup");
    EXPECT_EQ(document.paragraphs[0].text(), u"link");
}

std::string fixture(const char *name) {
    const auto path = std::filesystem::path(__FILE__).parent_path().parent_path() / "fixtures" / name;
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

// The text of the cell at (row, column), its paragraphs joined by \r.
std::u16string cellText(const Document &document, std::size_t row, std::size_t column) {
    std::u16string text;
    bool first = true;
    for (const auto &paragraph : document.paragraphs)
        if (paragraph.cell && paragraph.cell->row == row && paragraph.cell->column == column) {
            if (!first)
                text += u'\r';
            text += paragraph.text();
            first = false;
        }
    return text;
}

// What Word read back from tests/fixtures/rtf-tables-word.rtf (rtf-tables-word.word.json,
// made by tools/fidelity/make-rtf-table-fixture.ps1).
void expectWordTable(const Document &document) {
    ASSERT_EQ(document.tables.size(), 1u);
    const auto &table = document.tables[0];
    EXPECT_EQ(table.rows, 4u);
    EXPECT_EQ(table.columns, 3u);
    ASSERT_EQ(table.widths.size(), 3u);
    // Widths are relative (the writer scales them to the text width): 72, 144 and 216 pt in Word.
    EXPECT_NEAR(table.widths[1] / table.widths[0], 2, 0.01);
    EXPECT_NEAR(table.widths[2] / table.widths[0], 3, 0.01);
    EXPECT_EQ(table.headerRows, 1u);
    EXPECT_EQ(table.merges, (std::vector<CellMerge>{{1, 0, 2, 1}, {3, 1, 1, 2}}));
    EXPECT_EQ(table.fillAt(0, 0), 0xffffffccu);
    EXPECT_EQ(table.fillAt(0, 1), 0u);
    EXPECT_EQ(table.alignmentAt(1, 1), CellVerticalAlignment::Center);
    EXPECT_EQ(table.alignmentAt(1, 0), CellVerticalAlignment::Top);
    ASSERT_EQ(table.rowHeights.size(), 4u);
    EXPECT_EQ(table.rowHeights[1].rule, RowHeightRule::Exact);
    EXPECT_DOUBLE_EQ(table.rowHeights[1].points, 36);
    EXPECT_EQ(table.rowHeights[0].rule, RowHeightRule::Auto);
    EXPECT_GT(table.borderAt(2, 2, CellSide::Top).width, 0);
    const std::u16string texts[4][3]{{u"Name", u"Role", u"Notes"},
                                     {u"Ada", u"Analyst", u"First line\rSecond line"},
                                     {u"", u"Admiral", u"Plain"},
                                     {u"Alan", u"Wide cell", u""}};
    for (std::size_t r = 0; r < 4; ++r)
        for (std::size_t c = 0; c < 3; ++c)
            EXPECT_EQ(cellText(document, r, c), texts[r][c]) << r << "," << c;
    // Body text around the table.
    EXPECT_EQ(document.paragraphs.front().text(), u"Before the table");
    EXPECT_EQ(document.paragraphs.back().text(), u"After the table");
    EXPECT_NO_THROW(validateDocument(document));
}

TEST(Rtf, ImportsAWordTableWithItsMergesShadingAndRows) {
    const auto imported = parseRtf(fixture("rtf-tables-word.rtf"));
    // Word's font, style and language settings bring their own warnings; none may be about tables.
    for (const auto &warning : imported.warnings)
        EXPECT_EQ(warning.find("table"), std::string::npos) << warning;
    expectWordTable(imported.document);
    EXPECT_EQ(imported.document.tables[0].widths, (std::vector<double>{72, 144, 216}));
}

TEST(Rtf, TablesRoundTripThroughTheRtfWriter) {
    const auto imported = parseRtf(fixture("rtf-tables-word.rtf")).document;
    auto document = imported;
    const auto rtf = serializeRtf(document);
    if (const char *out = std::getenv("WORDFORGE_RTF_TABLES_EXPORT")) {
        std::ofstream file(out, std::ios::binary);
        file << rtf;
    }
    const auto again = parseRtf(rtf);
    EXPECT_TRUE(again.warnings.empty()) << again.warnings.front();
    expectWordTable(again.document);
    EXPECT_EQ(again.document.tables[0].border, imported.tables[0].border);
}

TEST(Rtf, LargeAndNestedTablesAreFlattenedWithAWarning) {
    std::string wide = R"({\rtf1\ansi \trowd)";
    for (int c = 1; c <= 12; ++c)
        wide += "\\cellx" + std::to_string(c * 500);
    for (int c = 1; c <= 12; ++c)
        wide += "\\intbl c" + std::to_string(c) + "\\cell";
    wide += "\\row}";
    const auto flattened = parseRtf(wide);
    EXPECT_TRUE(flattened.document.tables.empty());
    EXPECT_TRUE(warns(flattened, "more than 10 columns"));
    EXPECT_EQ(flattened.document.paragraphs.size(), 12u);

    const auto nested = parseRtf(R"({\rtf1\ansi \trowd\cellx3000\intbl Outer\par
\itap2 Inner\nestcell{\*\nesttableprops\trowd\cellx1000\nestrow}\itap1 \cell\row Done\par})");
    ASSERT_EQ(nested.document.tables.size(), 1u);
    EXPECT_EQ(cellText(nested.document, 0, 0), u"Outer\rInner\r");
    EXPECT_TRUE(warns(nested, "Nested"));
    EXPECT_EQ(nested.document.paragraphs.back().text(), u"Done");
}

TEST(Rtf, TablesWithDiagonalBordersAreRefusedOnExport) {
    auto document = parseRtf(fixture("rtf-tables-word.rtf")).document;
    auto table = document.tables[0];
    table.cellBorders.push_back({3, 2, CellSide::DiagonalDown, TableBorder{}});
    std::vector<Table> tables{table};
    document.tables = tables;
    EXPECT_THROW(serializeRtf(document), std::invalid_argument);
}
} // namespace

// What Word read back from tests/fixtures/rtf-lists-word.rtf (rtf-lists-word.word.json, made by
// tools/fidelity/make-rtf-list-fixture.ps1): bullets with an indented item, then numbers 1) a) 2).
void expectWordLists(const Document &document) {
    ASSERT_EQ(document.paragraphs.size(), 9u);
    const ListKind kinds[]{ListKind::None,    ListKind::Bullet,  ListKind::Bullet,
                           ListKind::Bullet,  ListKind::None,    ListKind::Decimal,
                           ListKind::Decimal, ListKind::Decimal, ListKind::None};
    const int levels[]{0, 0, 0, 0, 0, 0, 1, 0, 0};
    // Word's label positions (left + first-line indent) and text positions (left), in points.
    const double labels[]{0, 18, 36, 18, 0, 0, 18, 0, 0};
    const double texts[]{0, 36, 54, 36, 0, 18, 36, 18, 0};
    for (std::size_t i = 0; i < 9; ++i) {
        const auto &p = document.paragraphs[i];
        EXPECT_EQ(p.list, kinds[i]) << i;
        EXPECT_EQ(p.listLevel, levels[i]) << i;
        if (p.list == ListKind::None)
            continue;
        EXPECT_DOUBLE_EQ(p.indentLeft + p.indentFirstLine, labels[i]) << i;
        EXPECT_DOUBLE_EQ(p.indentLeft + 18, texts[i]) << i;
    }
    EXPECT_EQ(document.paragraphs[2].text(), u"Green apples");
    EXPECT_EQ(document.paragraphs[6].text(), u"Detail of the first step");
}

TEST(Rtf, ImportsWordListsAsEditableLists) {
    const auto imported = parseRtf(fixture("rtf-lists-word.rtf"));
    for (const auto &warning : imported.warnings)
        EXPECT_EQ(warning.find("list"), std::string::npos) << warning;
    expectWordLists(imported.document);
}

TEST(Rtf, ListsRoundTripThroughTheRtfWriter) {
    const auto document = parseRtf(fixture("rtf-lists-word.rtf")).document;
    const auto rtf = serializeRtf(document);
    if (const char *out = std::getenv("WORDFORGE_RTF_LISTS_EXPORT")) {
        std::ofstream file(out, std::ios::binary);
        file << rtf;
    }
    EXPECT_NE(rtf.find(R"({\listtext)"), std::string::npos);
    EXPECT_NE(rtf.find(R"(\ls2\ilvl1)"), std::string::npos);
    const auto again = parseRtf(rtf);
    EXPECT_TRUE(again.warnings.empty()) << again.warnings.front();
    expectWordLists(again.document);
}

TEST(Rtf, ListDefinitionsAreWrittenWithTheirFormats) {
    Document document;
    ListDefinition roman;
    roman.id = document.allocateId();
    for (std::size_t n = 0; n < listLevels; ++n)
        roman.levels[n] = {NumberFormat::UpperRoman, u"(%" + std::u16string(1, char16_t(u'1' + n)) + u")", 3};
    document.lists.push_back(roman);
    document.paragraphs.edit(0).runs = {{u"Third", {}}};
    document.paragraphs.edit(0).list = ListKind::Decimal;
    document.paragraphs.edit(0).listId = roman.id;
    document.paragraphs.edit(0).indentLeft = 18;
    document.paragraphs.edit(0).indentFirstLine = -18;
    adoptStyles(document);
    const auto rtf = serializeRtf(document);
    // Upper roman (\levelnfc1), starting at 3, labelled "(" level-1 number ")".
    EXPECT_NE(rtf.find(R"(\levelnfc1\levelnfcn1\leveljc0\leveljcn0\levelfollow0\levelstartat3)"), std::string::npos);
    EXPECT_NE(rtf.find(R"({\leveltext\'03(\'00);}{\levelnumbers\'02;})"), std::string::npos) << rtf;
    EXPECT_NE(rtf.find(R"(\ls3\ilvl0{\listtext)"), std::string::npos);
    EXPECT_NE(rtf.find(R"( (III)\tab})"), std::string::npos);
    const auto again = parseRtf(rtf).document;
    EXPECT_EQ(again.paragraphs[0].list, ListKind::Decimal);
    EXPECT_DOUBLE_EQ(again.paragraphs[0].indentLeft, 18);
    EXPECT_DOUBLE_EQ(again.paragraphs[0].indentFirstLine, -18);
}
// What Word read back from tests/fixtures/rtf-picture-word.rtf (rtf-picture-word.word.json, made
// by tools/fidelity/make-rtf-picture-fixture.ps1): a 40 x 20 pixel PNG shown at 60 x 30 pt.
const InlineImage *expectWordPicture(const Document &document) {
    EXPECT_EQ(document.paragraphs.size(), 2u);
    const auto &runs = document.paragraphs[0].runs;
    const auto picture = std::ranges::find_if(runs, [](const Run &run) { return run.image() != nullptr; });
    if (picture == runs.end()) {
        ADD_FAILURE() << "no picture";
        return nullptr;
    }
    const auto *image = picture->image();
    EXPECT_DOUBLE_EQ(image->width, 60);
    EXPECT_DOUBLE_EQ(image->height, 30);
    EXPECT_FALSE(image->floating);
    const auto &resource = *document.images.at(image->resourceId);
    EXPECT_EQ(resource.pixelWidth, 40u);
    EXPECT_EQ(resource.pixelHeight, 20u);
    EXPECT_EQ(document.paragraphs[0].text(), u"Before ￼ after");
    EXPECT_EQ(document.paragraphs[1].text(), u"Closing paragraph");
    return image;
}

TEST(Rtf, ImportsWordsInlinePictures) {
    const auto imported = parseRtf(fixture("rtf-picture-word.rtf"));
    for (const auto &warning : imported.warnings)
        EXPECT_EQ(warning.find("picture"), std::string::npos) << warning;
    expectWordPicture(imported.document);
}

TEST(Rtf, PicturesRoundTripThroughTheRtfWriter) {
    const auto document = parseRtf(fixture("rtf-picture-word.rtf")).document;
    const auto rtf = serializeRtf(document);
    if (const char *out = std::getenv("WORDFORGE_RTF_PICTURE_EXPORT")) {
        std::ofstream file(out, std::ios::binary);
        file << rtf;
    }
    EXPECT_NE(rtf.find(R"({\*\shppict{\pict\pngblip\picw40\pich20\picwgoal1200\pichgoal600)"), std::string::npos);
    const auto again = parseRtf(rtf);
    EXPECT_TRUE(again.warnings.empty()) << again.warnings.front();
    const auto *before = expectWordPicture(document);
    const auto *after = expectWordPicture(again.document);
    ASSERT_TRUE(before && after);
    EXPECT_EQ(again.document.images.at(after->resourceId)->png, document.images.at(before->resourceId)->png);
}

TEST(Rtf, JpegPicturesNeedTheConverterAndOtherFormatsAreOmitted) {
    const auto document = parseRtf(fixture("rtf-picture-word.rtf")).document;
    const auto *image = expectWordPicture(document);
    ASSERT_TRUE(image);
    const auto png = document.images.at(image->resourceId)->png;
    const std::string jpeg = R"({\rtf1\ansi {\pict\jpegblip\picwgoal300\pichgoal150 ffd8ffe0}\par})";
    std::string seen;
    const auto converted = parseRtf(jpeg, [&](const std::string &bytes) -> std::optional<std::string> {
        seen = bytes;
        return png;
    });
    EXPECT_EQ(seen, std::string("\xff\xd8\xff\xe0", 4));
    ASSERT_EQ(converted.document.images.size(), 1u);
    EXPECT_DOUBLE_EQ(converted.document.paragraphs[0].runs[0].image()->width, 15);
    const auto unconverted = parseRtf(jpeg);
    EXPECT_TRUE(unconverted.document.images.empty());
    EXPECT_TRUE(warns(unconverted, "PNG and JPEG"));
    EXPECT_TRUE(warns(parseRtf(R"({\rtf1\ansi {\pict\wmetafile8 0102}\par})"), "PNG and JPEG"));
}
} // namespace wf
