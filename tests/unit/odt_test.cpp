#include "core/formats/odt.hpp"
#include "core/formats/document_file.hpp"
#include "core/formats/zip_package.hpp"
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <memory>
#include <zip.h>

namespace {
constexpr auto odt = "application/vnd.oasis.opendocument.text";
constexpr auto ott = "application/vnd.oasis.opendocument.text-template";
constexpr auto office = "urn:oasis:names:tc:opendocument:xmlns:office:1.0";

std::string package(const std::string &content, const std::string &kind = odt,
                    const std::string &styles = {}, const std::string &manifestKind = {},
                    const std::string &extraEntry = {}, bool encrypted = false) {
    std::string manifest =
        R"(<m:manifest xmlns:m="urn:oasis:names:tc:opendocument:xmlns:manifest:1.0">)"
        R"(<m:file-entry m:full-path="/" m:media-type=")" +
        (manifestKind.empty() ? kind : manifestKind) +
        R"("/><m:file-entry m:full-path="content.xml" m:media-type="text/xml">)" +
        (encrypted ? "<m:encryption-data/>" : "") + "</m:file-entry>";
    if (!styles.empty())
        manifest += R"(<m:file-entry m:full-path="styles.xml" m:media-type="text/xml"/>)";
    manifest += "</m:manifest>";
    using Source = std::unique_ptr<zip_source_t, decltype(&zip_source_free)>;
    Source source(zip_source_buffer_create(nullptr, 0, 0, nullptr), zip_source_free);
    auto *archive = zip_open_from_source(source.get(), ZIP_CREATE | ZIP_TRUNCATE, nullptr);
    if (!archive)
        throw std::runtime_error("Fixture ZIP open failed");
    zip_source_keep(source.get());
    std::unique_ptr<zip_t, decltype(&zip_discard)> owner(archive, zip_discard);
    auto add = [&](const char *name, const std::string &bytes) {
        Source entry(zip_source_buffer(archive, bytes.data(), bytes.size(), 0), zip_source_free);
        if (!entry || zip_file_add(archive, name, entry.get(), ZIP_FL_ENC_UTF_8) < 0)
            throw std::runtime_error("Fixture ZIP entry failed");
        entry.release();
    };
    add("mimetype", kind);
    if (zip_set_file_compression(archive, 0, ZIP_CM_STORE, 0))
        throw std::runtime_error("Fixture ZIP compression failed");
    add("content.xml", content);
    add("META-INF/manifest.xml", manifest);
    if (!styles.empty())
        add("styles.xml", styles);
    if (!extraEntry.empty())
        add(extraEntry.c_str(), kind);
    if (zip_close(archive))
        throw std::runtime_error("Fixture ZIP close failed");
    owner.release();
    zip_stat_t stat;
    zip_stat_init(&stat);
    if (zip_source_stat(source.get(), &stat) || zip_source_open(source.get()))
        throw std::runtime_error("Fixture ZIP source failed");
    std::string bytes(static_cast<std::size_t>(stat.size), '\0');
    if (zip_source_read(source.get(), bytes.data(), bytes.size()) !=
        static_cast<zip_int64_t>(bytes.size()))
        throw std::runtime_error("Fixture ZIP read failed");
    zip_source_close(source.get());
    return bytes;
}

std::string content(const std::string &body, const std::string &automatic = {},
                    const std::string &officeUri = office) {
    return R"(<o:document-content xmlns:o=")" + officeUri +
           R"(" xmlns="urn:oasis:names:tc:opendocument:xmlns:text:1.0"
            xmlns:t="urn:oasis:names:tc:opendocument:xmlns:text:1.0"
            xmlns:s="urn:oasis:names:tc:opendocument:xmlns:style:1.0"
            xmlns:f="urn:oasis:names:tc:opendocument:xmlns:xsl-fo-compatible:1.0"
            xmlns:l="http://www.w3.org/1999/xlink"
            xmlns:tb="urn:oasis:names:tc:opendocument:xmlns:table:1.0">)" +
           automatic + "<o:body><o:text>" + body + "</o:text></o:body></o:document-content>";
}

bool warns(const wf::OdtImport &result, std::string_view needle) {
    return std::any_of(result.warnings.begin(), result.warnings.end(), [&](const auto &warning) {
        return warning.find(needle) != std::string::npos;
    });
}

TEST(Odt, ExactAndMinimumLineHeightsRoundTrip) {
    wf::Editor e;
    e.replace(u"a\nb");
    e.selection = {{0, 0}, {0, 0}};
    e.formatParagraph([](auto &p) { p.setLineHeight(wf::LineRule::Exactly, 14.35); });
    e.selection = {{1, 0}, {1, 0}};
    e.formatParagraph([](auto &p) { p.setLineHeight(wf::LineRule::AtLeast, 30); });
    const auto read = wf::parseOdt(wf::serializeOdt(e.document)).document;
    EXPECT_EQ(read.paragraphs[0].lineHeight, (wf::LineHeight{wf::LineRule::Exactly, 287}));
    EXPECT_EQ(read.paragraphs[1].lineHeight, (wf::LineHeight{wf::LineRule::AtLeast, 600}));
}
TEST(Odt, AChildStyleReplacesItsParentsLineHeightWhicheverKind) {
    const std::string ns =
        R"(xmlns:office="urn:oasis:names:tc:opendocument:xmlns:office:1.0" )"
        R"(xmlns:style="urn:oasis:names:tc:opendocument:xmlns:style:1.0" )"
        R"(xmlns:text="urn:oasis:names:tc:opendocument:xmlns:text:1.0" )"
        R"(xmlns:fo="urn:oasis:names:tc:opendocument:xmlns:xsl-fo-compatible:1.0")";
    struct Kind { std::string attribute; wf::LineHeight height; double multiple; };
    const Kind kinds[] = {
        {R"(fo:line-height="20pt")", {wf::LineRule::Exactly, 400}, 1},
        {R"(style:line-height-at-least="30pt")", {wf::LineRule::AtLeast, 600}, 1},
        {R"(fo:line-height="150%")", {}, 1.5},
        {R"(fo:line-height="normal")", {}, 1}};
    const auto style = [](const std::string &name, const std::string &parent, const std::string &line) {
        return "<style:style style:name=\"" + name + "\" style:family=\"paragraph\"" +
               (parent.empty() ? "" : " style:parent-style-name=\"" + parent + "\"") +
               "><style:paragraph-properties " + line + "/></style:style>";
    };
    for (const auto &outer : kinds)
        for (const auto &inner : kinds) {
            SCOPED_TRACE(outer.attribute + " then " + inner.attribute);
            const std::string styles =
                "<office:document-styles " + ns + "><office:styles>"
                "<style:default-style style:family=\"paragraph\"><style:paragraph-properties " +
                outer.attribute + "/></style:default-style>" + style("Parent", "", outer.attribute) +
                style("Child", "Parent", inner.attribute) + style("Plain", "", "") +
                "</office:styles></office:document-styles>";
            const std::string content =
                "<office:document-content " + ns + "><office:automatic-styles>" +
                style("P1", "Parent", inner.attribute) + style("P2", "Child", "") +
                style("P3", "", inner.attribute) + style("P4", "", "") +
                "</office:automatic-styles><office:body><office:text>"
                "<text:p text:style-name=\"Child\">a</text:p><text:p text:style-name=\"P1\">b</text:p>"
                "<text:p text:style-name=\"P2\">c</text:p><text:p text:style-name=\"P3\">d</text:p>"
                "<text:p text:style-name=\"P4\">e</text:p></office:text></office:body>"
                "</office:document-content>";
            const auto document = wf::parseOdt(package(content, odt, styles)).document;
            ASSERT_EQ(document.paragraphs.size(), 5u);
            for (std::size_t n = 0; n < 5; ++n) {
                const auto &expected = n < 4 ? inner : outer; // the last has only the default
                EXPECT_EQ(document.paragraphs[n].lineHeight, expected.height) << n;
                EXPECT_DOUBLE_EQ(document.paragraphs[n].lineSpacing, expected.multiple) << n;
            }
        }
}
TEST(Odt, ImportsEditableBulletAndDecimalLists) {
    const auto result = wf::parseOdt(package(content(R"(
      <list t:style-name="Numbered">
        <list-header><p>Header</p></list-header>
        <list-item><p>First</p><p>More about the first item</p></list-item>
        <list-item><p>Second</p><list><list-item><p>Nested</p></list-item></list></list-item>
      </list>
      <list t:style-name="Numbered"><list-item><p>New list</p></list-item></list>
      <list t:style-name="Bullets"><list-item><p>Bullet</p></list-item></list>)",
      R"(<o:automatic-styles>
        <list-style s:name="Numbered">
          <list-level-style-number t:level="1" s:num-format="1" s:num-prefix="(" s:num-suffix="&#41;" t:start-value="4"/>
          <list-level-style-number t:level="2" s:num-format="1" s:num-suffix="."/>
        </list-style>
        <list-style s:name="Bullets">
          <list-level-style-bullet t:level="1" t:bullet-char="★"/>
        </list-style>
      </o:automatic-styles>)")));
    ASSERT_EQ(result.document.paragraphs.size(), 7u);
    EXPECT_TRUE(result.warnings.empty());
    EXPECT_EQ(result.document.paragraphs[0].text(), u"Header");
    EXPECT_EQ(result.document.paragraphs[2].text(), u"More about the first item");
    EXPECT_EQ(result.document.paragraphs[4].text(), u"Nested");
    EXPECT_EQ(result.document.paragraphs[4].listLevel, 1u);
    EXPECT_NE(result.document.paragraphs[1].listId, 0u);
    EXPECT_EQ(result.document.paragraphs[3].listId, result.document.paragraphs[1].listId);
    EXPECT_EQ(result.document.paragraphs[4].listId, result.document.paragraphs[1].listId);
    EXPECT_NE(result.document.paragraphs[5].listId, result.document.paragraphs[1].listId);
    EXPECT_EQ(result.document.paragraphs[6].list, wf::ListKind::Bullet);
    wf::ListNumbering numbering(result.document.lists);
    const std::u16string labels[] = {u"", u"(4)", u"", u"(5)", u"1.", u"(4)", u"★"};
    for (std::size_t i = 0; i < std::size(labels); ++i) {
        const auto &p = result.document.paragraphs[i];
        EXPECT_EQ(numbering.next(p.list, p.listId, p.listLevel, 0), labels[i]);
    }
}

TEST(Odt, ContinuesAnOpenDocumentListAcrossOrdinaryParagraphs) {
    const auto result = wf::parseOdt(package(content(R"(
      <list t:style-name="N" xml:id="original"><list-item><p>First</p></list-item></list>
      <p>Interruption</p>
      <list t:style-name="N" t:continue-numbering="true"><list-item><p>Second</p></list-item></list>
      <list t:style-name="B"><list-item><p>Bullet</p></list-item></list>
      <list t:style-name="N" t:continue-list="original"><list-item><p>Third</p></list-item></list>)",
      R"(<o:automatic-styles>
        <list-style s:name="N"><list-level-style-number t:level="1" s:num-format="1"/></list-style>
        <list-style s:name="B"><list-level-style-bullet t:level="1" t:bullet-char="&#xf0b7;">
          <s:text-properties s:font-name="Symbol"/>
        </list-level-style-bullet></list-style>
      </o:automatic-styles>)")));
    ASSERT_EQ(result.document.paragraphs.size(), 5u);
    EXPECT_TRUE(warns(result, "list label formatting"));
    wf::ListNumbering numbering(result.document.lists);
    const std::u16string labels[] = {u"1", u"", u"2", u"\u2022", u"3"};
    for (std::size_t i = 0; i < std::size(labels); ++i) {
        const auto &p = result.document.paragraphs[i];
        EXPECT_EQ(numbering.next(p.list, p.listId, p.listLevel, 0), labels[i]);
    }
}

TEST(Odt, ImportsEditableRectangularTablesWithRepeatedRowsAndCells) {
    const auto xml = content(R"(<p>Before</p>
      <tb:table tb:name="Example">
        <tb:table-columns><tb:table-column tb:number-columns-repeated="2"/></tb:table-columns>
        <tb:table-header-rows><tb:table-row>
          <tb:table-cell><t:list><t:list-item><p>First</p></t:list-item></t:list></tb:table-cell>
          <tb:table-cell><p>Second</p></tb:table-cell>
        </tb:table-row></tb:table-header-rows>
        <tb:table-row tb:number-rows-repeated="2">
          <tb:table-cell tb:number-columns-repeated="2">
            <p>Cell<t:line-break/>more</p>
          </tb:table-cell>
        </tb:table-row>
      </tb:table><p>After</p>)");
    auto imported = wf::parseOdt(package(xml));
    ASSERT_EQ(imported.document.tables.size(), 1u);
    const auto &table = imported.document.tables.front();
    EXPECT_EQ(table.rows, 3u);
    EXPECT_EQ(table.columns, 2u);
    EXPECT_EQ(table.headerRows, 1u);
    ASSERT_EQ(imported.document.paragraphs.size(), 12u);
    EXPECT_EQ(imported.document.paragraphs.front().text(), u"Before");
    EXPECT_EQ(imported.document.paragraphs[1].text(), u"First");
    EXPECT_TRUE(warns(imported, "without their numbering or bullets"));
    EXPECT_EQ(imported.document.paragraphs.back().text(), u"After");
    for (std::size_t index = 3; index < 11; ++index) {
        const auto &paragraph = imported.document.paragraphs[index];
        ASSERT_TRUE(paragraph.cell);
        EXPECT_EQ(*paragraph.cell, (wf::TableCell{table.id, 1 + (index - 3) / 4,
                                                ((index - 3) / 2) % 2}));
        EXPECT_EQ(paragraph.text(), index % 2 ? u"Cell" : u"more");
    }
    const auto id = table.id;
    wf::Editor editor;
    editor.document = std::move(imported.document);
    editor.selection = {{3, 0}, {3, 4}};
    editor.replace(u"Edited");
    EXPECT_EQ(editor.document.paragraphs[3].text(), u"Edited");
    EXPECT_EQ(editor.document.paragraphs[3].cell->tableId, id);
    EXPECT_EQ(editor.document.paragraphs[5].text(), u"Cell");
}

TEST(Odt, WarnsAndLeavesSurroundingContentWhenTableShapeIsUnsupported) {
    const auto xml = content(R"(<p>Before</p><tb:table><tb:table-row>
       <tb:table-cell tb:number-columns-repeated="1000000000"><p>Hidden</p></tb:table-cell>
    </tb:table-row></tb:table><p>After</p>)");
    const auto imported = wf::parseOdt(package(xml));
    EXPECT_TRUE(imported.document.tables.empty());
    EXPECT_EQ(imported.document.text(), u"Before\nAfter");
    EXPECT_TRUE(warns(imported, "tables and their contents are omitted"));
}

TEST(Odt, ImportsEmptyCellsAndKeepsAdjacentTablesDistinct) {
    const auto xml = content(R"(<tb:table><tb:table-row><tb:table-cell/></tb:table-row></tb:table>
      <tb:table><tb:table-row><tb:table-cell><p>Next</p></tb:table-cell></tb:table-row></tb:table>)");
    const auto imported = wf::parseOdt(package(xml));
    ASSERT_EQ(imported.document.tables.size(), 2u);
    ASSERT_EQ(imported.document.paragraphs.size(), 4u);
    const auto &first = imported.document.paragraphs[0];
    const auto &second = imported.document.paragraphs[2];
    EXPECT_FALSE(imported.document.paragraphs[1].cell);
    EXPECT_FALSE(imported.document.paragraphs[3].cell);
    ASSERT_TRUE(first.cell);
    ASSERT_TRUE(second.cell);
    EXPECT_NE(first.cell->tableId, second.cell->tableId);
    EXPECT_TRUE(first.text().empty());
    EXPECT_EQ(second.text(), u"Next");
}

TEST(Odt, ImportsTemplateWithInheritedFormattingAndWhitespace) {
    const std::string styles = R"(
      <o:document-styles xmlns:o="urn:oasis:names:tc:opendocument:xmlns:office:1.0"
       xmlns:s="urn:oasis:names:tc:opendocument:xmlns:style:1.0"
       xmlns:f="urn:oasis:names:tc:opendocument:xmlns:xsl-fo-compatible:1.0">
        <o:styles>
          <s:default-style s:family="paragraph"><s:text-properties f:font-size="14pt"/></s:default-style>
          <s:style s:name="Base" s:family="paragraph">
            <s:paragraph-properties f:text-align="center" f:margin-left="0.5in"/>
          </s:style>
        </o:styles>
      </o:document-styles>)";
    const auto xml = content(
        R"(<h t:outline-level="2" t:style-name="Child">  Hello
             <span t:style-name="Em">世界</span><s t:c="2"/><tab/><a l:href="https://example.org/?a=1&amp;b=2">link</a> </h><p/>)",
        R"(<o:automatic-styles>
          <s:style s:name="Child" s:family="paragraph" s:parent-style-name="Base">
            <s:paragraph-properties f:margin-top="6pt"/>
          </s:style>
          <s:style s:name="Em" s:family="text">
            <s:text-properties f:font-weight="bold" f:font-style="italic" f:color="#1030fa"/>
          </s:style>
        </o:automatic-styles>)");
    const auto bytes = package(xml, ott, styles);
    const auto imported = wf::parseOdt(bytes, wf::OdtKind::Template);
    EXPECT_EQ(wf::readDocumentFile(wf::DocumentFormat::Ott, bytes).document.text(),
              imported.document.text());
    EXPECT_THROW(wf::writeDocumentFile(wf::DocumentFormat::Ott, imported.document), std::invalid_argument);
    EXPECT_THROW(wf::parseOdt(bytes, wf::OdtKind::Document), std::runtime_error);
    ASSERT_EQ(imported.document.paragraphs.size(), 2u);
    const auto &heading = imported.document.paragraphs[0];
    EXPECT_EQ(heading.style, "Heading2");
    EXPECT_EQ(heading.alignment, wf::Alignment::Center);
    EXPECT_DOUBLE_EQ(heading.indentLeft, 36);
    EXPECT_DOUBLE_EQ(heading.spaceBefore, 6);
    EXPECT_EQ(heading.text(), u"Hello 世界  \tlink");
    ASSERT_EQ(heading.runs.size(), 4u);
    EXPECT_TRUE(heading.runs[1].style.bold);
    EXPECT_TRUE(heading.runs[1].style.italic);
    EXPECT_DOUBLE_EQ(heading.runs[1].style.size, 14);
    EXPECT_EQ(heading.runs[1].style.color, 0xff1030fau);
    EXPECT_EQ(heading.runs[3].link, "https://example.org/?a=1&b=2");
    EXPECT_TRUE(imported.document.paragraphs[1].text().empty());
    EXPECT_TRUE(warns(imported, "Named"));
}

TEST(Odt, ExportsStoredMimetypeAndEditableFormatting) {
    wf::Document document;
    auto &paragraph = document.paragraphs.edit(0);
    paragraph.alignment = wf::Alignment::Right;
    paragraph.pageBreakBefore = true;
    paragraph.direct = wf::AllParagraphFields;
    wf::CharacterStyle style;
    style.family = "Font & Family";
    style.size = 17.5;
    style.strike = true;
    style.underline = true;
    style.underlineStyle = wf::UnderlineStyle::Double;
    style.highlight = 0xfffedcbau;
    paragraph.runs = {wf::Run(u"  Café & <😀>\t ", style)};
    paragraph.runs[0].direct = wf::AllCharacterFields;
    paragraph.runs[0].link = "mailto:hello@example.org";

    const auto bytes = wf::serializeOdt(document);
    EXPECT_EQ(bytes.substr(30, 8), "mimetype");
    EXPECT_EQ(bytes.substr(8, 2), std::string(2, '\0'));  // ZIP store method
    EXPECT_EQ(bytes.substr(28, 2), std::string(2, '\0')); // no local extra field
    const auto entries = wf::opc::read(bytes);
    EXPECT_EQ(entries.at("mimetype"), odt);
    EXPECT_NE(entries.at("META-INF/manifest.xml").find(odt), std::string::npos);
    EXPECT_NE(entries.at("content.xml").find("text:s"), std::string::npos);
    const auto imported = wf::parseOdt(bytes, wf::OdtKind::Document);
    EXPECT_TRUE(imported.warnings.empty());
    EXPECT_THROW(wf::parseOdt(bytes, wf::OdtKind::Template), std::runtime_error);
    ASSERT_EQ(imported.document.paragraphs.size(), 1u);
    const auto &actual = imported.document.paragraphs[0];
    EXPECT_EQ(actual.text(), paragraph.text());
    EXPECT_EQ(actual.alignment, paragraph.alignment);
    EXPECT_TRUE(actual.pageBreakBefore);
    ASSERT_EQ(actual.runs.size(), 1u);
    EXPECT_EQ(actual.runs[0].style, style);
    EXPECT_EQ(actual.runs[0].link, paragraph.runs[0].link);
}

TEST(Odt, RoundTripsEditableRectangularTables) {
    const auto imported = wf::parseOdt(package(content(R"(
      <p>Before</p><tb:table><tb:table-header-rows><tb:table-row>
        <tb:table-cell><p>First</p></tb:table-cell><tb:table-cell><p>Second</p></tb:table-cell>
      </tb:table-row></tb:table-header-rows><tb:table-row>
        <tb:table-cell><p>Café</p><p>Another paragraph</p></tb:table-cell><tb:table-cell/>
      </tb:table-row></tb:table><p>Between</p><tb:table><tb:table-row>
        <tb:table-cell><p>Last cell</p></tb:table-cell>
      </tb:table-row></tb:table>)")));
    const auto reopened = wf::parseOdt(wf::serializeOdt(imported.document));
    ASSERT_EQ(reopened.document.tables.size(), 2u);
    EXPECT_EQ(reopened.document.tables[0].rows, 2u);
    EXPECT_EQ(reopened.document.tables[0].columns, 2u);
    EXPECT_EQ(reopened.document.tables[0].headerRows, 1u);
    ASSERT_EQ(reopened.document.paragraphs.size(), imported.document.paragraphs.size());
    for (std::size_t i = 0; i < imported.document.paragraphs.size(); ++i) {
        SCOPED_TRACE(i);
        EXPECT_EQ(reopened.document.paragraphs[i].text(), imported.document.paragraphs[i].text());
        EXPECT_EQ(reopened.document.paragraphs[i].cell, imported.document.paragraphs[i].cell);
    }

    auto custom = imported.document;
    custom.tables.front().widths = {90, 140};
    EXPECT_THROW(wf::serializeOdt(custom), std::runtime_error);
}

TEST(Odt, RoundTripsMergedCellsAndRejectsTextHiddenByAMerge) {
    const auto imported = wf::parseOdt(package(content(R"(
      <tb:table><tb:table-row>
        <tb:table-cell tb:number-rows-spanned="2" tb:number-columns-spanned="2"><p>Merged</p></tb:table-cell>
        <tb:covered-table-cell/><tb:table-cell><p>Right</p></tb:table-cell>
      </tb:table-row><tb:table-row>
        <tb:covered-table-cell tb:number-columns-repeated="2"/><tb:table-cell><p>Below</p></tb:table-cell>
      </tb:table-row></tb:table><p>After</p>)")));
    ASSERT_EQ(imported.document.tables.size(), 1u);
    const std::vector<wf::CellMerge> expected{{0, 0, 2, 2}};
    EXPECT_EQ(imported.document.tables.front().merges, expected);
    const auto bytes = wf::serializeOdt(imported.document);
    EXPECT_NE(wf::opc::read(bytes).at("content.xml").find("style:column-width="), std::string::npos);
    auto reopened = wf::parseOdt(bytes);
    ASSERT_EQ(reopened.document.tables.size(), 1u);
    EXPECT_EQ(reopened.document.tables.front().merges, expected);
    ASSERT_EQ(reopened.document.paragraphs.size(), 7u);
    EXPECT_EQ(reopened.document.paragraphs[0].text(), u"Merged");
    EXPECT_EQ(reopened.document.paragraphs[2].text(), u"Right");
    EXPECT_EQ(reopened.document.paragraphs[5].text(), u"Below");
    EXPECT_EQ(reopened.document.paragraphs[6].text(), u"After");

    auto &covered = reopened.document.paragraphs.edit(1).runs.front();
    covered = wf::Run(u"Covered text", covered.style);
    covered.direct = wf::AllCharacterFields;
    EXPECT_THROW(wf::serializeOdt(reopened.document), std::runtime_error);
}

TEST(Odt, WarnsWhenMergedCellsAreMissingCoveredSlots) {
    const auto imported = wf::parseOdt(package(content(R"(
      <p>Before</p><tb:table><tb:table-row>
        <tb:table-cell tb:number-columns-spanned="2"><p>Merged</p></tb:table-cell>
        <tb:table-cell><p>Conflicts with the merge</p></tb:table-cell>
      </tb:table-row></tb:table><p>After</p>)")));
    EXPECT_TRUE(imported.document.tables.empty());
    EXPECT_TRUE(warns(imported, "tables and their contents are omitted"));
    ASSERT_EQ(imported.document.paragraphs.size(), 2u);
    EXPECT_EQ(imported.document.paragraphs[0].text(), u"Before");
    EXPECT_EQ(imported.document.paragraphs[1].text(), u"After");
}

TEST(Odt, ReportsLossAndKeepsSafeEditableText) {
    const auto result = wf::parseOdt(package(content(R"(
      <p>One<line-break/>Two <a l:href="file:///private">local</a>
      <span xmlns="urn:foreign">omitted</span><page-number>9</page-number></p>
      <list><list-item><p>Editable item without a recognized style</p></list-item></list>)")));
    ASSERT_EQ(result.document.paragraphs.size(), 3u);
    EXPECT_EQ(result.document.paragraphs[0].text(), u"One");
    EXPECT_EQ(result.document.paragraphs[1].text(), u"Two local 9");
    EXPECT_TRUE(warns(result, "line break"));
    EXPECT_TRUE(warns(result, "Hyperlink"));
    EXPECT_TRUE(warns(result, "inline"));
    EXPECT_TRUE(warns(result, "field"));
    EXPECT_TRUE(warns(result, "list"));
    EXPECT_EQ(result.document.paragraphs[2].text(), u"Editable item without a recognized style");
    EXPECT_EQ(result.document.paragraphs[2].list, wf::ListKind::None);
    for (const auto &run : result.document.paragraphs[1].runs)
        EXPECT_TRUE(run.link.empty());
}

TEST(Odt, RejectsMisidentifiedOrUnsafePackages) {
    const auto xml = content("<p>ok</p>");
    EXPECT_THROW(wf::parseOdt("not a ZIP"), std::runtime_error);
    EXPECT_THROW(wf::parseOdt(package(xml, "application/vnd.oasis.opendocument.spreadsheet")),
                 std::runtime_error);
    EXPECT_THROW(wf::parseOdt(package(xml, odt, {}, ott)), std::runtime_error);
    EXPECT_THROW(wf::parseOdt(package(content("<p>ok</p>", {}, "urn:fake-office"))),
                 std::runtime_error);
    EXPECT_THROW(wf::parseOdt(package(content("<p><unbound:span>bad</unbound:span></p>"))),
                 std::runtime_error);
    EXPECT_THROW(wf::parseOdt(package("<!DOCTYPE root SYSTEM 'https://example.org/x'>" + xml)),
                 std::runtime_error);
    EXPECT_THROW(wf::parseOdt(package(xml, odt, {}, {}, "../outside")), std::runtime_error);
    EXPECT_THROW(wf::parseOdt(package(xml, odt, {}, {}, {}, true)), std::runtime_error);
    EXPECT_THROW(wf::parseOdt(package(content(R"(<p><s t:c="999999999"/></p>)"))),
                 std::runtime_error);
    EXPECT_THROW(
        wf::parseOdt(package(content("<section><p>only unsupported section</p></section>"))),
        std::runtime_error);
}

TEST(Odt, RoundTripsMixedRunsAndHeadingSemantics) {
    wf::Document document;
    auto &p = document.paragraphs.edit(0);
    p.style = "Heading1";
    p.alignment = wf::Alignment::Justify;
    p.indentLeft = 24;
    p.indentFirstLine = -12;
    p.keepWithNext = true;
    p.keepLines = true;
    p.direct = wf::AllParagraphFields;
    wf::CharacterStyle base;
    wf::CharacterStyle marked = base;
    marked.bold = true;
    marked.smallCaps = true;
    marked.baseline = wf::TextBaseline::Superscript;
    marked.spacing = -0.25;
    p.runs = {wf::Run(u"A ", base), wf::Run(u" bold", marked), wf::Run(u" tail", base)};
    for (auto &run : p.runs)
        run.direct = wf::AllCharacterFields;
    p.runs[0].link = p.runs[1].link = "https://example.org/";

    const auto bytes = wf::serializeOdt(document);
    EXPECT_EQ(bytes, wf::serializeOdt(document));
    const auto imported = wf::parseOdt(bytes);
    EXPECT_TRUE(imported.warnings.empty());
    ASSERT_EQ(imported.document.paragraphs.size(), 1u);
    const auto &actual = imported.document.paragraphs[0];
    EXPECT_EQ(actual.style, p.style);
    EXPECT_EQ(static_cast<const wf::ParagraphFormat &>(actual),
              static_cast<const wf::ParagraphFormat &>(p));
    EXPECT_EQ(actual.runs, p.runs);
}

TEST(Odt, UsesChildFontReferenceAndReportsUnresolvedStyles) {
    const auto xml = content(
        R"(<p t:style-name="Child"><span t:style-name="missing">body</span></p>)",
        R"(<o:font-face-decls xmlns:v="urn:oasis:names:tc:opendocument:xmlns:svg-compatible:1.0">
            <s:font-face s:name="Face" v:font-family="'Child Font'"/>
          </o:font-face-decls>
          <o:automatic-styles>
            <s:style s:name="Parent" s:family="paragraph">
              <s:text-properties f:font-family="Parent Font"/>
            </s:style>
            <s:style s:name="Child" s:family="paragraph" s:parent-style-name="Parent">
              <s:text-properties s:font-name="Face"/>
            </s:style>
          </o:automatic-styles>)");
    const auto imported = wf::parseOdt(package(xml));
    ASSERT_EQ(imported.document.paragraphs.size(), 1u);
    ASSERT_EQ(imported.document.paragraphs[0].runs.size(), 1u);
    EXPECT_EQ(imported.document.paragraphs[0].runs[0].style.family, "Child Font");
    EXPECT_TRUE(warns(imported, "could not be resolved"));
}
TEST(Odt, RefusesLossyExport) {
    wf::Document equation;
    equation.paragraphs.edit(0).runs = {wf::Run::fromEquation({u"x^2", false})};
    EXPECT_THROW(wf::serializeOdt(equation), std::runtime_error);

    wf::Document page;
    page.page.columns = 2;
    EXPECT_THROW(wf::serializeOdt(page), std::runtime_error);
}

TEST(Odt, PartialUnderlinePropertiesKeepInheritedEnabledState) {
    const auto xml = content(
        R"(<p><span t:style-name="Double">plain</span><span t:style-name="On"><span t:style-name="Double">marked</span></span></p>)",
        R"(<o:automatic-styles>
          <s:style s:name="Double" s:family="text">
            <s:text-properties s:text-underline-type="double"/>
          </s:style>
          <s:style s:name="On" s:family="text">
            <s:text-properties s:text-underline-style="solid"/>
          </s:style>
        </o:automatic-styles>)");
    const auto imported = wf::parseOdt(package(xml));
    ASSERT_EQ(imported.document.paragraphs[0].runs.size(), 2u);
    EXPECT_FALSE(imported.document.paragraphs[0].runs[0].style.underline);
    EXPECT_TRUE(imported.document.paragraphs[0].runs[1].style.underline);
    EXPECT_EQ(imported.document.paragraphs[0].runs[1].style.underlineStyle,
              wf::UnderlineStyle::Double);
}

TEST(Odt, PartialUnderlineTypeOverridesDoubleAndCanDisableIt) {
    const auto xml = content(
        R"(<p><span t:style-name="On">double<span t:style-name="Single">single</span><span t:style-name="Off">plain</span></span></p>)",
        R"(<o:automatic-styles>
          <s:style s:name="On" s:family="text">
            <s:text-properties s:text-underline-style="solid" s:text-underline-type="double"/>
          </s:style>
          <s:style s:name="Single" s:family="text">
            <s:text-properties s:text-underline-type="single"/>
          </s:style>
          <s:style s:name="Off" s:family="text">
            <s:text-properties s:text-underline-type="none"/>
          </s:style>
        </o:automatic-styles>)");
    const auto imported = wf::parseOdt(package(xml));
    ASSERT_EQ(imported.document.paragraphs[0].runs.size(), 3u);
    const auto &runs = imported.document.paragraphs[0].runs;
    EXPECT_EQ(runs[0].style.underlineStyle, wf::UnderlineStyle::Double);
    EXPECT_TRUE(runs[1].style.underline);
    EXPECT_EQ(runs[1].style.underlineStyle, wf::UnderlineStyle::Single);
    EXPECT_FALSE(runs[2].style.underline);
    EXPECT_EQ(runs[2].style.underlineStyle, wf::UnderlineStyle::Single);
}
} // namespace

namespace {
// A document with Wordforge's own bullets (two levels), a numbered list definition whose second
// level shows "1.2.", a picture from the Word-made RTF fixture and a footnote and an endnote.
wf::Document listsPicturesAndNotes() {
    std::ifstream in(std::filesystem::path(__FILE__).parent_path().parent_path() / "fixtures" /
                         "rtf-picture-word.rtf", std::ios::binary);
    const std::string rtf{std::istreambuf_iterator<char>(in), {}};
    auto document = wf::readDocumentFile(wf::DocumentFormat::Rtf, rtf).document;
    wf::ListDefinition numbers;
    numbers.id = document.allocateId();
    for (std::size_t n = 0; n < wf::listLevels; ++n)
        numbers.levels[n] = wf::builtinListLevel(wf::ListKind::Decimal, n);
    numbers.levels[1] = {wf::NumberFormat::Decimal, u"%1.%2.", 1};
    numbers.levels[0].start = 3;
    document.lists.push_back(numbers);
    for (std::size_t i = 0; i < document.paragraphs.size(); ++i)
        document.paragraphs.edit(i).widowControl = false; // not written to ODT
    const auto closing = document.paragraphs[1];
    auto paragraph = [&](std::u16string text, wf::ListKind kind, std::uint64_t list, std::uint8_t level) {
        auto p = closing;
        p.id = document.allocateId();
        p.runs = {{std::move(text), closing.runs.front().style}};
        p.list = kind;
        p.listId = list;
        p.listLevel = level;
        p.direct = wf::AllParagraphFields;
        p.indentLeft = kind == wf::ListKind::None ? 0 : 18.0 * (level + 1);
        p.indentFirstLine = kind == wf::ListKind::None ? 0 : -18;
        return p;
    };
    document.paragraphs.pop_back();
    document.paragraphs.push_back(paragraph(u"Apples", wf::ListKind::Bullet, 0, 0));
    document.paragraphs.push_back(paragraph(u"Green apples", wf::ListKind::Bullet, 0, 1));
    document.paragraphs.push_back(paragraph(u"Pears", wf::ListKind::Bullet, 0, 0));
    document.paragraphs.push_back(paragraph(u"Between", wf::ListKind::None, 0, 0));
    document.paragraphs.push_back(paragraph(u"Third step", wf::ListKind::Decimal, numbers.id, 0));
    document.paragraphs.push_back(paragraph(u"Its detail", wf::ListKind::Decimal, numbers.id, 1));
    auto noted = paragraph(u"Noted", wf::ListKind::None, 0, 0);
    const auto footnote = document.allocateId(), endnote = document.allocateId();
    document.footnotes.push_back({footnote, u"A footnote in two lines"});
    document.footnotes.push_back({endnote, u"An endnote"});
    noted.runs.push_back(wf::Run::fromNote({footnote, false}, noted.runs.front().style));
    noted.runs.push_back(wf::Run::fromNote({endnote, true}, noted.runs.front().style));
    document.paragraphs.push_back(std::move(noted));
    document.paragraphs.push_back(closing);
    wf::adoptStyles(document);
    return document;
}

void expectListsPicturesAndNotes(const wf::Document &document) {
    ASSERT_EQ(document.paragraphs.size(), 9u);
    const auto &picture = document.paragraphs[0];
    const auto image = std::ranges::find_if(picture.runs, [](const wf::Run &run) { return run.image() != nullptr; });
    ASSERT_NE(image, picture.runs.end());
    EXPECT_DOUBLE_EQ(image->image()->width, 60);
    EXPECT_DOUBLE_EQ(image->image()->height, 30);
    EXPECT_EQ(document.images.at(image->image()->resourceId)->pixelWidth, 40u);
    const wf::ListKind kinds[]{wf::ListKind::None,    wf::ListKind::Bullet, wf::ListKind::Bullet,
                               wf::ListKind::Bullet,  wf::ListKind::None,   wf::ListKind::Decimal,
                               wf::ListKind::Decimal, wf::ListKind::None,   wf::ListKind::None};
    const int levels[]{0, 0, 1, 0, 0, 0, 1, 0, 0};
    wf::ListNumbering numbering(document.lists);
    std::vector<std::u16string> labels;
    for (std::size_t i = 0; i < 9; ++i) {
        const auto &p = document.paragraphs[i];
        EXPECT_EQ(p.list, kinds[i]) << i;
        EXPECT_EQ(p.listLevel, levels[i]) << i;
        labels.push_back(numbering.next(p.list, p.listId, p.listLevel, 0));
        if (p.list != wf::ListKind::None) {
            EXPECT_DOUBLE_EQ(p.indentLeft, 18.0 * (levels[i] + 1)) << i;
            EXPECT_DOUBLE_EQ(p.indentFirstLine, -18) << i;
        }
    }
    EXPECT_EQ(labels[1], u"\u2022");
    EXPECT_EQ(labels[5], u"3.");
    EXPECT_EQ(labels[6], u"3.1.");
    ASSERT_EQ(document.footnotes.size(), 2u);
    const auto &noted = document.paragraphs[7].runs;
    ASSERT_EQ(noted.size(), 3u);
    ASSERT_TRUE(noted[1].note() && noted[2].note());
    EXPECT_FALSE(noted[1].note()->endnote);
    EXPECT_TRUE(noted[2].note()->endnote);
    const auto text = [&](const wf::Run &run) {
        return std::ranges::find(document.footnotes, run.note()->id, &wf::Footnote::id)->text;
    };
    EXPECT_EQ(text(noted[1]), u"A footnote in two lines");
    EXPECT_EQ(text(noted[2]), u"An endnote");
}
} // namespace

TEST(Odt, ListsPicturesAndNotesRoundTrip) {
    const auto document = listsPicturesAndNotes();
    expectListsPicturesAndNotes(document);
    const auto odt = wf::serializeOdt(document);
    if (const char *out = std::getenv("WORDFORGE_ODT_EXPORT")) {
        std::ofstream file(out, std::ios::binary);
        file << odt;
    }
    const auto imported = wf::parseOdt(odt);
    for (const auto &warning : imported.warnings)
        ADD_FAILURE() << warning;
    expectListsPicturesAndNotes(imported.document);
}
