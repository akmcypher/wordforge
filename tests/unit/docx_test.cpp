#include "core/formats/docx.hpp"
#include "core/formats/doc.hpp"
#include "core/formats/document_file.hpp"
#include "core/formats/html.hpp"
#include "core/formats/markdown.hpp"
#include "core/formats/native.hpp"
#include "core/formats/odt.hpp"
#include "core/formats/rtf.hpp"
#include "core/formats/zip_package.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <gtest/gtest.h>
#include <map>
#include <sstream>
#include <pugixml.hpp>
using namespace wf;
TEST(BaselineText, DocxPreservesNominalSizeAndExplicitBaselineAgainstChangedParent) {
    Editor e;
    e.document.styles.find("Normal")->character.baseline = TextBaseline::Superscript;
    e.applyStyle("Normal");
    e.replace(u"a2");
    e.selection = {{0, 1}, {0, 2}};
    e.format([](auto &s) { s.baseline = TextBaseline::Normal; });
    auto parts = opc::read(serializeDocx(e.document));
    pugi::xml_document body, styles;
    ASSERT_TRUE(body.load_string(parts.at("word/document.xml").c_str()));
    auto first = body.select_node("//w:body/w:p/w:r[1]/w:rPr").node();
    EXPECT_FALSE(first.child("w:vertAlign"));
    auto second = body.select_node("//w:body/w:p/w:r[2]/w:rPr").node();
    EXPECT_STREQ(second.child("w:vertAlign").attribute("w:val").value(), "baseline");
    EXPECT_STREQ(second.child("w:sz").attribute("w:val").value(), "24");
    auto imported = parseDocx(opc::write(parts)).document;
    EXPECT_EQ(imported.paragraphs[0].runs[0].style.baseline, TextBaseline::Superscript);
    EXPECT_EQ(imported.paragraphs[0].runs[1].style.baseline, TextBaseline::Normal);
    ASSERT_TRUE(styles.load_string(parts.at("word/styles.xml").c_str()));
    auto normal = styles.select_node("//w:style[@w:styleId='Normal']/w:rPr/w:vertAlign").node();
    ASSERT_TRUE(normal);
    normal.attribute("w:val").set_value("baseline");
    std::ostringstream xml; styles.save(xml); parts["word/styles.xml"] = xml.str();
    imported = parseDocx(opc::write(parts)).document;
    EXPECT_NE(imported.paragraphs[0].runs[1].direct & BaselineField, 0);
    parts = opc::read(serializeDocx(imported));
    ASSERT_TRUE(styles.load_string(parts.at("word/styles.xml").c_str()));
    normal = styles.select_node("//w:style[@w:styleId='Normal']/w:rPr/w:vertAlign").node();
    ASSERT_TRUE(normal);
    normal.attribute("w:val").set_value("subscript");
    std::ostringstream changed; styles.save(changed); parts["word/styles.xml"] = changed.str();
    imported = parseDocx(opc::write(parts)).document;
    EXPECT_EQ(imported.paragraphs[0].runs[0].style.baseline, TextBaseline::Subscript);
    EXPECT_EQ(imported.paragraphs[0].runs[1].style.baseline, TextBaseline::Normal);
    EXPECT_DOUBLE_EQ(imported.paragraphs[0].runs[1].style.size, 12);
}
TEST(BaselineText, AutomaticNoteFormattingDoesNotLeakIntoFollowingTyping) {
    for (bool endnote : {false, true}) {
        Editor e;
        e.replace(u"body");
        e.insertFootnote(u"note", endnote);
        Editor restored;
        restored.reset(parseDocx(serializeDocx(e.document)).document);
        const Position end{0, restored.document.paragraphs[0].text().size()};
        restored.selection = {end, end};
        restored.typingStyle = restored.document.styleAt(end);
        restored.replace(u" appended");
        EXPECT_EQ(restored.document.paragraphs[0].runs.back().style.baseline, TextBaseline::Normal);
    }
}
TEST(Widows, DocxDefaultAndExplicitOverridesSurviveInheritanceChanges) {
    auto parts = opc::read(serializeDocx(Document{}));
    parts["word/styles.xml"] =
        "<w:styles xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/main'/>";
    auto imported = parseDocx(opc::write(parts));
    EXPECT_TRUE(imported.document.paragraphs[0].widowControl);
    EXPECT_TRUE(resolveStyle(imported.document.styles, "Normal").paragraph.widowControl);
    Editor e;
    e.reset(imported.document);
    e.replace(u"override\ninherited");
    e.selection = {{0, 0}, {0, 0}};
    e.formatParagraph([](auto &p) { p.widowControl = false; });
    auto saved = opc::read(serializeDocx(e.document));
    pugi::xml_document body, styles;
    ASSERT_TRUE(body.load_string(saved.at("word/document.xml").c_str()));
    auto flag = body.select_node("//w:body/w:p[1]/w:pPr/w:widowControl").node();
    ASSERT_TRUE(flag);
    EXPECT_STREQ(flag.attribute("w:val").value(), "0");
    EXPECT_EQ(body.select_nodes("//w:body/w:p[2]/w:pPr/w:widowControl").size(), 0u);
    auto restored = parseDocx(opc::write(saved)).document;
    EXPECT_FALSE(restored.paragraphs[0].widowControl);
    EXPECT_TRUE(restored.paragraphs[1].widowControl);
    // An explicit false equal to the base must still override a later true base.
    ASSERT_TRUE(styles.load_string(saved.at("word/styles.xml").c_str()));
    auto normal = styles.select_node("//w:style[@w:styleId='Normal']/w:pPr/w:widowControl").node();
    ASSERT_TRUE(normal);
    normal.attribute("w:val").set_value("0");
    std::ostringstream xml;
    styles.save(xml); saved["word/styles.xml"] = xml.str();
    restored = parseDocx(opc::write(saved)).document;
    EXPECT_FALSE(restored.paragraphs[0].widowControl);
    EXPECT_FALSE(restored.paragraphs[1].widowControl);
    EXPECT_NE(restored.paragraphs[0].direct & WidowControlField, 0);
    EXPECT_EQ(restored.paragraphs[1].direct & WidowControlField, 0);
    saved = opc::read(serializeDocx(restored));
    ASSERT_TRUE(styles.load_string(saved.at("word/styles.xml").c_str()));
    normal = styles.select_node("//w:style[@w:styleId='Normal']/w:pPr/w:widowControl").node();
    ASSERT_TRUE(normal);
    normal.attribute("w:val").set_value("1");
    std::ostringstream changed;
    styles.save(changed); saved["word/styles.xml"] = changed.str();
    restored = parseDocx(opc::write(saved)).document;
    EXPECT_FALSE(restored.paragraphs[0].widowControl);
    EXPECT_TRUE(restored.paragraphs[1].widowControl);
    const auto nativeDefault = parseDocx(serializeDocx(Document{}));
    EXPECT_FALSE(nativeDefault.document.paragraphs[0].widowControl);
}
TEST(Pagination, DocumentDefaultsRemainInheritedWithoutNormalDefinition) {
    auto parts = opc::read(serializeDocx(Document{}));
    parts["word/styles.xml"] =
        "<w:styles xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/main'>"
        "<w:docDefaults><w:pPrDefault><w:pPr><w:keepNext/><w:keepLines/>"
        "</w:pPr></w:pPrDefault></w:docDefaults></w:styles>";
    const auto imported = parseDocx(opc::write(parts));
    EXPECT_TRUE(resolveStyle(imported.document.styles, "Normal").paragraph.keepWithNext);
    EXPECT_TRUE(resolveStyle(imported.document.styles, "Normal").paragraph.keepLines);
    Editor e;
    e.reset(imported.document);
    e.applyStyle("Normal");
    EXPECT_TRUE(e.document.paragraphs[0].keepWithNext);
    EXPECT_TRUE(e.document.paragraphs[0].keepLines);
}
TEST(Pagination, DocxPreservesExplicitKeepsWithoutPinningInheritance) {
    Editor e;
    e.document.styles.find("Normal")->paragraph.keepWithNext = true;
    e.document.styles.find("Heading1")->paragraph.keepWithNext = true;
    e.applyStyle("Normal");
    e.replace(u"direct\ninherited\nheading");
    e.applyStyle("Heading1");
    auto parts = opc::read(serializeDocx(e.document));
    pugi::xml_document body, styles;
    ASSERT_TRUE(body.load_string(parts.at("word/document.xml").c_str()));
    EXPECT_EQ(body.select_nodes("//w:body/w:p[2]/w:pPr/w:keepNext").size(), 0u);
    auto first = body.select_node("//w:body/w:p[1]/w:pPr").node();
    auto direct = first.child("w:keepNext");
    if (!direct) direct = first.append_child("w:keepNext");
    if (!direct.attribute("w:val")) direct.append_attribute("w:val");
    direct.attribute("w:val").set_value("1");
    std::ostringstream xml;
    body.save(xml); parts["word/document.xml"] = xml.str();
    const auto imported = parseDocx(opc::write(parts));
    EXPECT_NE(imported.document.paragraphs[0].direct & KeepWithNextField, 0);
    EXPECT_EQ(imported.document.paragraphs[1].direct & KeepWithNextField, 0);
    EXPECT_EQ(imported.document.styles.find("Heading1")->paragraph.keepWithNext,
              std::optional<bool>(true));
    auto saved = opc::read(serializeDocx(imported.document));
    ASSERT_TRUE(styles.load_string(saved.at("word/styles.xml").c_str()));
    auto normal = styles.select_node("//w:style[@w:styleId='Normal']/w:pPr/w:keepNext").node();
    ASSERT_TRUE(normal);
    normal.attribute("w:val").set_value("0");
    std::ostringstream changed;
    styles.save(changed); saved["word/styles.xml"] = changed.str();
    const auto redefined = parseDocx(opc::write(saved));
    EXPECT_TRUE(redefined.document.paragraphs[0].keepWithNext);
    EXPECT_FALSE(redefined.document.paragraphs[1].keepWithNext);
    EXPECT_TRUE(redefined.document.paragraphs[2].keepWithNext);
}
TEST(Pagination, TableBoundaryKeepIsPreservedWithWarning) {
    Editor e;
    e.replace(u"Heading");
    e.insertTable(1, 1);
    e.selection = {{0, 0}, {0, 0}};
    e.formatParagraph([](auto &p) { p.keepWithNext = true; });
    const auto imported = parseDocx(serializeDocx(e.document));
    EXPECT_TRUE(imported.document.paragraphs[0].keepWithNext);
    EXPECT_TRUE(std::any_of(imported.warnings.begin(), imported.warnings.end(), [](const auto &w) {
        return w.find("Keep with next across table") != std::string::npos;
    }));
}
TEST(Pagination, DocxKeepsStyleInheritanceAndExplicitFalse) {
    Editor e;
    e.document.styles.find("Heading1")->paragraph.keepWithNext = true;
    e.document.styles.find("Heading1")->paragraph.keepLines = true;
    e.applyStyle("Heading1");
    e.replace(u"Heading\nSecond");
    e.selection = {{0, 0}, {0, 0}};
    e.formatParagraph([](auto &p) { p.keepWithNext = p.keepLines = false; });
    const auto parts = opc::read(serializeDocx(e.document));
    pugi::xml_document body, styles;
    ASSERT_TRUE(body.load_string(parts.at("word/document.xml").c_str()));
    ASSERT_TRUE(styles.load_string(parts.at("word/styles.xml").c_str()));
    EXPECT_EQ(body.select_nodes("//w:body/w:p[1]/w:pPr/w:keepNext[@w:val='0']").size(), 1);
    EXPECT_EQ(body.select_nodes("//w:body/w:p[1]/w:pPr/w:keepLines[@w:val='0']").size(), 1);
    EXPECT_EQ(styles.select_nodes("//w:style[@w:styleId='Heading1']/w:pPr/w:keepNext").size(), 1);
    const auto imported = parseDocx(opc::write(parts));
    EXPECT_TRUE(imported.warnings.empty());
    EXPECT_FALSE(imported.document.paragraphs[0].keepWithNext);
    EXPECT_FALSE(imported.document.paragraphs[0].keepLines);
    EXPECT_TRUE(resolveStyle(imported.document.styles, "Heading1").paragraph.keepWithNext);
    // Omitted w:val is true; explicit off remains false.
    auto changed = parts;
    auto keep = body.select_node("//w:body/w:p[1]/w:pPr/w:keepNext").node();
    keep.remove_attribute("w:val");
    std::ostringstream xml;
    body.save(xml);
    changed["word/document.xml"] = xml.str();
    EXPECT_TRUE(parseDocx(opc::write(changed)).document.paragraphs[0].keepWithNext);
}
TEST(Tabs, WarnsAboutCustomDefaultIntervalAndPreservesSettings) {
    Editor e;
    e.replace(u"Heading\t12");
    auto parts = opc::read(serializeDocx(e.document));
    const std::string settings =
        "<w:settings xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/main'>"
        "<w:defaultTabStop w:val='1440'/></w:settings>";
    parts["word/settings.xml"] = settings;
    auto &types = parts["[Content_Types].xml"];
    types.insert(types.rfind("</Types>"),
                 "<Override PartName='/word/settings.xml' ContentType='application/"
                 "vnd.openxmlformats-officedocument.wordprocessingml.settings+xml'/>");
    auto &rels = parts["word/_rels/document.xml.rels"];
    rels.insert(rels.rfind("</Relationships>"),
                "<Relationship Id='customSettings' Type='http://schemas.openxmlformats.org/"
                "officeDocument/2006/relationships/settings' Target='settings.xml'/>");
    const auto imported = parseDocx(opc::write(parts));
    EXPECT_TRUE(std::any_of(imported.warnings.begin(), imported.warnings.end(), [](const auto &w) {
        return w.find("default tab interval") != std::string::npos;
    }));
    EXPECT_EQ(opc::read(serializeDocx(imported.document)).at("word/settings.xml"), settings);
    auto &standard = parts["word/settings.xml"];
    standard.replace(standard.find("1440"), 4, "720");
    const auto usual = parseDocx(opc::write(parts));
    EXPECT_TRUE(usual.warnings.empty());
}
TEST(Tabs, DocxRetainsAlignedStopsAndLeaders) {
    Editor e;
    e.replace(u"Heading\t12");
    e.formatParagraph([](auto &p) { p.tabs = {{240, TabAlignment::Right, TabLeader::Dots}}; });
    const auto bytes = serializeDocx(e.document);
    const auto parts = opc::read(bytes);
    EXPECT_NE(parts.at("word/document.xml").find("w:leader=\"dot\""), std::string::npos);
    const auto restored = parseDocx(bytes);
    EXPECT_EQ(restored.document.paragraphs[0].tabs, e.document.paragraphs[0].tabs);
}
TEST(Docx, ExportsRealRectangularTablesWithMultipleParagraphsAndImages) {
    Document document;
    document.page = wf::PageStyle::uniform(612, 792, 36);
    document.tables = {{10, 2, 2}};
    document.paragraphs = {Paragraph{1}, Paragraph{2}, Paragraph{3}, Paragraph{4},
                           Paragraph{5}, Paragraph{6}, Paragraph{7}};
    document.paragraphs.edit(0).runs = {{u"before", {}}};
    for (std::size_t index = 1; index <= 5; ++index) {
        const auto cell = index < 3 ? 0 : index - 2;
        document.paragraphs.edit(index).cell = TableCell{10, cell / 2, cell % 2};
        document.paragraphs.edit(index).runs = {{u"cell", {}}};
    }
    document.paragraphs.edit(1).runs[0].style.bold = true;
    document.paragraphs.edit(2).runs = {{u"second paragraph", {}}};
    document.paragraphs.edit(6).runs = {{u"after", {}}};
    const auto path =
        std::filesystem::path(__FILE__).parent_path().parent_path() / "fixtures/red-blue.png";
    std::ifstream file(path, std::ios::binary);
    ASSERT_TRUE(file.good());
    const std::string png((std::istreambuf_iterator<char>(file)), {});
    document.images.emplace(11, std::make_shared<const ImageResource>(ImageResource{4, 2, png}));
    document.paragraphs.edit(2).runs.push_back(Run::fromImage({11, 72, 36, "cell picture"}));
    document.nextId = 12;
    adoptStyles(document); // hand-built formatting is direct formatting
    const auto parts = opc::read(serializeDocx(document));
    pugi::xml_document xml;
    ASSERT_TRUE(xml.load_string(parts.at("word/document.xml").c_str()));
    EXPECT_EQ(xml.select_nodes("/w:document/w:body/w:p").size(), 2);
    EXPECT_EQ(xml.select_nodes("//w:tbl").size(), 1);
    EXPECT_EQ(xml.select_nodes("//w:tbl/w:tr").size(), 2);
    EXPECT_EQ(xml.select_nodes("//w:tr/w:tc").size(), 4);
    EXPECT_EQ(xml.select_nodes("(//w:tc)[1]/w:p").size(), 2);
    EXPECT_EQ(xml.select_nodes("(//w:tc)[1]/w:p/w:r/w:drawing").size(), 1);
    EXPECT_STREQ(xml.select_node("(//w:tc)[1]/w:p[2]/w:r/w:t").node().text().get(),
                 "second paragraph");
    EXPECT_STREQ(
        xml.select_node("(//w:tc)[1]/w:p[1]/w:r/w:rPr/w:b").node().attribute("w:val").value(), "1");
    EXPECT_EQ(xml.select_nodes("//w:tblGrid/w:gridCol[@w:w='5400']").size(), 2);
    EXPECT_EQ(xml.select_nodes("//w:tcPr/w:tcW[@w:w='5400'][@w:type='dxa']").size(), 4);
    EXPECT_EQ(xml.select_nodes("//w:tblBorders/*[@w:val='single']").size(), 6);
    EXPECT_EQ(xml.select_nodes("//w:tblCellMar/*[@w:w='80'][@w:type='dxa']").size(), 4);
    EXPECT_EQ(parts.at("word/media/image11.png"), png);
    // Wordforge's own tables and pictures come back without loss or warnings.
    const auto imported = parseDocx(opc::write(parts));
    EXPECT_TRUE(imported.warnings.empty());
    const auto &back = imported.document;
    EXPECT_EQ(back.text(), document.text());
    ASSERT_EQ(back.tables.size(), 1u);
    EXPECT_EQ(back.tables[0].rows, 2u);
    EXPECT_EQ(back.tables[0].columns, 2u);
    ASSERT_EQ(back.paragraphs.size(), 7u);
    for (std::size_t index = 0; index < 7; ++index) {
        EXPECT_EQ(back.paragraphs[index].cell.has_value(),
                  document.paragraphs[index].cell.has_value());
        if (back.paragraphs[index].cell) {
            EXPECT_EQ(back.paragraphs[index].cell->row, document.paragraphs[index].cell->row);
            EXPECT_EQ(back.paragraphs[index].cell->column, document.paragraphs[index].cell->column);
        }
    }
    EXPECT_TRUE(back.paragraphs[1].runs[0].style.bold);
    const auto *picture = back.paragraphs[2].runs.back().image();
    ASSERT_NE(picture, nullptr);
    EXPECT_EQ(picture->width, 72);
    EXPECT_EQ(picture->height, 36);
    EXPECT_EQ(picture->description, "cell picture");
    EXPECT_EQ(back.images.at(picture->resourceId)->png, png);
}
TEST(Docx, ImportsIndependentPythonDocxFixture) {
    const auto path = std::filesystem::path(__FILE__).parent_path().parent_path() /
                      "fixtures/python-docx-basic.docx";
    std::ifstream file(path, std::ios::binary);
    ASSERT_TRUE(file.good());
    const std::string bytes((std::istreambuf_iterator<char>(file)), {});
    const auto imported = parseDocx(bytes);
    EXPECT_EQ(imported.document.text(), u"Independent नमस्ते مرحبا\nnumbered item");
    EXPECT_TRUE(imported.document.paragraphs[0].runs[0].style.bold);
    EXPECT_TRUE(imported.document.paragraphs[0].runs[1].style.italic);
    EXPECT_EQ(imported.document.paragraphs[0].runs[0].style.family, "DejaVu Serif");
    EXPECT_EQ(imported.document.paragraphs[1].list, ListKind::Decimal);
    EXPECT_TRUE(imported.document.page.uniformMargins());
    EXPECT_EQ(imported.document.page.marginTop, 36);
}
TEST(Docx, RoundTripsUnicodeFormattingListsAndPageGeometry) {
    Editor editor;
    editor.replace(u"  Hello नमस्ते & <world>\t\nمرحبا\nsecond list item");
    editor.selection = {{0, 0}, {0, 7}};
    editor.format([](auto &s) {
        s.family = "DejaVu Serif";
        s.size = 18;
        s.bold = s.italic = s.underline = s.strike = true;
        s.color = 0xff805a3b;
        s.highlight = 0xffeeddaa;
    });
    editor.selection = {{1, 0}, {2, 16}};
    editor.formatParagraph([](auto &p) {
        p.list = ListKind::Decimal;
        p.alignment = Alignment::Right;
        p.indentLeft = 18;
        p.spaceBefore = 12;
        p.spaceAfter = 10;
        p.lineSpacing = 1.5;
    });
    editor.document.paragraphs.edit(1).pageBreakBefore = true;
    editor.document.page = wf::PageStyle::uniform(612, 792, 36);
    const auto bytes = serializeDocx(editor.document);
    EXPECT_EQ(bytes.substr(0, 2), "PK");
    const auto imported = parseDocx(bytes);
    const auto &document = imported.document;
    EXPECT_TRUE(imported.warnings.empty());
    EXPECT_EQ(document.text(), editor.document.text());
    EXPECT_EQ(document.paragraphs[0].runs[0].style, editor.document.paragraphs[0].runs[0].style);
    // Wordforge's own list comes back as a Word list with the same levels.
    auto listed = static_cast<ParagraphFormat>(document.paragraphs[1]);
    ASSERT_NE(document.list(listed.listId), nullptr);
    EXPECT_EQ(document.list(listed.listId)->levels[0], builtinListLevel(ListKind::Decimal, 0));
    listed.listId = 0;
    EXPECT_EQ(listed, static_cast<const ParagraphFormat &>(editor.document.paragraphs[1]));
    EXPECT_EQ(document.page.width, 612);
    EXPECT_TRUE(document.page.uniformMargins());
    EXPECT_EQ(document.page.marginTop, 36);
}
TEST(Docx, ResolvesRelationshipsNamespacesAndInheritedStyles) {
    opc::Parts parts{
        {"[Content_Types].xml",
         "<Types xmlns='http://schemas.openxmlformats.org/package/2006/content-types'/>"},
        {"_rels/.rels", "<Relationships "
                        "xmlns='http://schemas.openxmlformats.org/package/2006/"
                        "relationships'><Relationship Id='r1' "
                        "Type='http://schemas.openxmlformats.org/officeDocument/2006/relationships/"
                        "officeDocument' Target='custom/main.xml'/></Relationships>"},
        {"custom/_rels/main.xml.rels",
         "<Relationships "
         "xmlns='http://schemas.openxmlformats.org/package/2006/relationships'><Relationship "
         "Id='s' Type='http://schemas.openxmlformats.org/officeDocument/2006/relationships/styles' "
         "Target='styles.xml'/></Relationships>"},
        {"custom/styles.xml",
         "<x:styles "
         "xmlns:x='http://schemas.openxmlformats.org/wordprocessingml/2006/"
         "main'><x:docDefaults><x:rPrDefault><x:rPr><x:rFonts x:ascii='DejaVu Serif'/><x:sz "
         "x:val='28'/></x:rPr></x:rPrDefault></x:docDefaults><x:style x:type='paragraph' "
         "x:styleId='Base'><x:rPr><x:b/></x:rPr></x:style><x:style x:type='paragraph' "
         "x:styleId='Custom'><x:basedOn x:val='Base'/><x:pPr><x:jc "
         "x:val='center'/></x:pPr><x:rPr><x:i/></x:rPr></x:style></x:styles>"},
        {"custom/main.xml",
         "<x:document "
         "xmlns:x='http://schemas.openxmlformats.org/wordprocessingml/2006/"
         "main'><x:body><x:p><x:pPr><x:pStyle x:val='Custom'/></x:pPr><x:r><x:rPr><x:b "
         "x:val='0'/></x:rPr><x:t xml:space='preserve'>  kept  "
         "</x:t><x:tab/><x:t>नमस्ते</x:t></x:r></x:p></x:body></x:document>"}};
    const auto imported = parseDocx(opc::write(parts));
    EXPECT_EQ(imported.document.text(), u"  kept  \tनमस्ते");
    const auto &paragraph = imported.document.paragraphs[0];
    EXPECT_EQ(paragraph.alignment, Alignment::Center);
    EXPECT_EQ(paragraph.runs[0].style.family, "DejaVu Serif");
    EXPECT_EQ(paragraph.runs[0].style.size, 14);
    EXPECT_FALSE(paragraph.runs[0].style.bold);
    EXPECT_TRUE(paragraph.runs[0].style.italic);
}
TEST(Docx, RejectsBrokenPackagesAndReportsUnsupportedContent) {
    EXPECT_THROW(parseDocx("not a zip"), std::runtime_error);
    EXPECT_THROW(opc::write({{"../escape.xml", "bad"}}), std::runtime_error);
    auto parts = opc::read(serializeDocx(Document{}));
    auto strict = parts;
    const std::string transitional = "http://schemas.openxmlformats.org/wordprocessingml/2006/main";
    const std::string strictNamespace = "http://purl.oclc.org/ooxml/wordprocessingml/main";
    for (auto &[name, part] : strict) {
        for (std::size_t at = 0; (at = part.find(transitional, at)) != std::string::npos;
             at += strictNamespace.size())
            part.replace(at, transitional.size(), strictNamespace);
    }
    EXPECT_NO_THROW(parseDocx(opc::write(strict)));
    parts["word/document.xml"] = "<!DOCTYPE x><w:document "
                                 "xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/"
                                 "main'><w:body/></w:document>";
    EXPECT_THROW(parseDocx(opc::write(parts)), std::runtime_error);
    parts["word/document.xml"] =
        "<w:document "
        "xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/main'><w:body><w:tbl/"
        "><w:p><w:r><w:t>kept</w:t><w:drawing/></w:r></w:p></w:body></w:document>";
    const auto imported = parseDocx(opc::write(parts));
    EXPECT_FALSE(imported.warnings.empty());
    EXPECT_EQ(imported.document.text(), u"kept");
    parts["word/document.xml"] = "<w:document xmlns:w='urn:wrong'><w:body/></w:document>";
    EXPECT_THROW(parseDocx(opc::write(parts)), std::runtime_error);
    parts["word/document.xml"] = "<w:document "
                                 "xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/"
                                 "main'><w:body><w:p><w:bookmarkStart w:id='1' "
                                 "w:name='chapter'/><w:r><w:t>kept</w:t></w:r><w:bookmarkEnd "
                                 "w:id='1'/></w:p></w:body></w:document>";
    const auto bookmarked = parseDocx(opc::write(parts));
    EXPECT_TRUE(bookmarked.warnings.empty());
    ASSERT_EQ(bookmarked.document.bookmarks.size(), 1u);
    EXPECT_EQ(bookmarked.document.bookmarks[0].name, "chapter");
    ASSERT_TRUE(bookmarked.document.bookmarks[0].end);
    EXPECT_EQ(bookmarked.document.bookmarks[0].end->offset, 4u);
}
TEST(Docx, InheritsDefaultTrueStylesAndNumberingWithCustomLabels) {
    auto parts = opc::read(serializeDocx(Document{}));
    parts["word/styles.xml"] =
        "<w:styles xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/main'><w:style "
        "w:type='paragraph' w:default='true' w:styleId='Default'><w:pPr><w:numPr><w:ilvl "
        "w:val='0'/><w:numId "
        "w:val='9'/></w:numPr></w:pPr><w:rPr><w:b/></w:rPr></w:style></w:styles>";
    parts["word/numbering.xml"] =
        "<w:numbering "
        "xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/main'><w:abstractNum "
        "w:abstractNumId='0'><w:lvl w:ilvl='0'><w:start w:val='1'/><w:numFmt "
        "w:val='decimal'/><w:lvlText w:val='Article %1:'/></w:lvl></w:abstractNum><w:num "
        "w:numId='9'><w:abstractNumId w:val='0'/></w:num></w:numbering>";
    parts["word/document.xml"] =
        "<w:document "
        "xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/"
        "main'><w:body><w:p><w:r><w:t>list</w:t></w:r></w:p></w:body></w:document>";
    const auto imported = parseDocx(opc::write(parts));
    EXPECT_TRUE(imported.document.paragraphs[0].runs[0].style.bold);
    EXPECT_EQ(imported.document.paragraphs[0].list, ListKind::Decimal);
    EXPECT_TRUE(imported.warnings.empty()) << imported.warnings.front();
    const auto *list = imported.document.list(imported.document.paragraphs[0].listId);
    ASSERT_NE(list, nullptr);
    EXPECT_EQ(list->levels[0].text, u"Article %1:");
}
TEST(Docx, RejectsDuplicateZipNamesOversizeInputAndCyclicStyles) {
    auto duplicate = opc::write({{"a.xml", "first"}, {"b.xml", "second"}});
    for (std::size_t position = 0;
         (position = duplicate.find("b.xml", position)) != std::string::npos; position += 5)
        duplicate.replace(position, 5, "a.xml");
    EXPECT_THROW(opc::read(duplicate), std::runtime_error);
    EXPECT_THROW(opc::read(std::string(16 * 1024 * 1024 + 1, 'x')), std::runtime_error);
    auto parts = opc::read(serializeDocx(Document{}));
    parts["word/styles.xml"] =
        "<w:styles xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/main'><w:style "
        "w:styleId='Normal'><w:basedOn w:val='Normal'/></w:style></w:styles>";
    EXPECT_THROW(parseDocx(opc::write(parts)), std::runtime_error);
    parts["word/styles.xml"] =
        "<w:styles xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/main'/>";
    std::string nested;
    for (int index = 0; index < 66; ++index)
        nested += "<w:hyperlink>";
    nested += "<w:r><w:t>x</w:t></w:r>";
    for (int index = 0; index < 66; ++index)
        nested += "</w:hyperlink>";
    parts["word/document.xml"] =
        "<w:document "
        "xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/main'><w:body><w:p>" +
        nested + "</w:p></w:body></w:document>";
    EXPECT_THROW(parseDocx(opc::write(parts)), std::runtime_error);
}
TEST(Docx, ResolvesStyleTogglesAndExportsComplexScriptEmphasis) {
    auto parts = opc::read(serializeDocx(Document{}));
    parts["word/document.xml"] =
        "<w:document "
        "xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/"
        "main'><w:body><w:p><w:pPr><w:pStyle "
        "w:val='Normal'/></w:pPr><w:r><w:t>toggle</w:t></w:r></w:p></w:body></w:document>";
    parts["word/styles.xml"] =
        "<w:styles xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/main'><w:style "
        "w:styleId='Base'><w:rPr><w:b/></w:rPr></w:style><w:style w:styleId='Normal'><w:basedOn "
        "w:val='Base'/><w:rPr><w:b/></w:rPr></w:style></w:styles>";
    EXPECT_FALSE(parseDocx(opc::write(parts)).document.paragraphs[0].runs[0].style.bold);
    Editor editor;
    editor.replace(u"مرحبا שלום");
    editor.selection = {{0, 0}, {0, 10}};
    editor.format([](auto &style) { style.bold = style.italic = true; });
    const auto exported = opc::read(serializeDocx(editor.document));
    EXPECT_NE(exported.at("word/document.xml").find("w:bCs"), std::string::npos);
    EXPECT_NE(exported.at("word/document.xml").find("w:iCs"), std::string::npos);
}
TEST(Docx, ExportsInlinePictureMediaRelationshipsAndGeometry) {
    const auto path =
        std::filesystem::path(__FILE__).parent_path().parent_path() / "fixtures/red-blue.png";
    std::ifstream file(path, std::ios::binary);
    ASSERT_TRUE(file.good());
    const std::string png((std::istreambuf_iterator<char>(file)), {});
    Document document;
    document.images.emplace(2, std::make_shared<const ImageResource>(ImageResource{4, 2, png}));
    document.nextId = 3;
    document.paragraphs.edit(0).runs = {{u"before", {}},
                                   Run::fromImage({2, 72, 36, "red & blue"}),
                                   Run::fromImage({2, 36, 18, "second"}),
                                   {u"after", {}}};
    const auto parts = opc::read(serializeDocx(document));
    EXPECT_EQ(parts.at("word/media/image2.png"), png);
    pugi::xml_document xml;
    ASSERT_TRUE(xml.load_string(parts.at("word/document.xml").c_str()));
    EXPECT_EQ(xml.select_nodes("//w:drawing").size(), 2);
    EXPECT_EQ(xml.select_node("//wp:extent").node().attribute("cx").as_llong(), 914400);
    EXPECT_EQ(xml.select_node("//wp:extent").node().attribute("cy").as_llong(), 457200);
    EXPECT_STREQ(xml.select_node("//wp:docPr").node().attribute("descr").value(), "red & blue");
    EXPECT_STREQ(xml.select_node("//a:blip").node().attribute("r:embed").value(), "image2");
    pugi::xml_document relationships;
    ASSERT_TRUE(relationships.load_string(parts.at("word/_rels/document.xml.rels").c_str()));
    EXPECT_EQ(relationships
                  .select_nodes("//Relationship[@Type='http://schemas.openxmlformats.org/"
                                "officeDocument/2006/relationships/image']")
                  .size(),
              1);
    EXPECT_STREQ(relationships.select_node("//Relationship[@Id='image2']")
                     .node()
                     .attribute("Target")
                     .value(),
                 "media/image2.png");
    EXPECT_STRNE(xml.select_node("(//wp:docPr)[1]").node().attribute("id").value(),
                 xml.select_node("(//wp:docPr)[2]").node().attribute("id").value());
    EXPECT_NE(parts.at("[Content_Types].xml").find("image/png"), std::string::npos);
    const auto imported = parseDocx(opc::write(parts));
    EXPECT_TRUE(imported.warnings.empty());
    EXPECT_EQ(imported.document.text(), u"before￼￼after"); // both pictures come back
    EXPECT_EQ(imported.document.images.size(), 2u);
}
TEST(Docx, OmitsUnreferencedImageMediaAndRelationships) {
    const auto path =
        std::filesystem::path(__FILE__).parent_path().parent_path() / "fixtures/red-blue.png";
    std::ifstream file(path, std::ios::binary);
    ASSERT_TRUE(file.good());
    const std::string png((std::istreambuf_iterator<char>(file)), {});
    Document document;
    auto resource = std::make_shared<const ImageResource>(ImageResource{4, 2, png});
    document.images = {{2, resource}, {3, resource}};
    document.nextId = 4;
    document.paragraphs.edit(0).runs = {Run::fromImage({2, 72, 36, "live"})};
    auto parts = opc::read(serializeDocx(document));
    EXPECT_TRUE(parts.contains("word/media/image2.png"));
    EXPECT_FALSE(parts.contains("word/media/image3.png"));
    EXPECT_EQ(parts.at("word/_rels/document.xml.rels").find("image3"), std::string::npos);
    document.paragraphs.edit(0).runs = {{u"deleted picture", {}}};
    parts = opc::read(serializeDocx(document));
    for (const auto &[name, data] : parts)
        EXPECT_FALSE(name.starts_with("word/media/"));
    EXPECT_EQ(parts.at("word/_rels/document.xml.rels").find("/image"), std::string::npos);
    EXPECT_EQ(parts.at("[Content_Types].xml").find("image/png"), std::string::npos);
    EXPECT_EQ(parseDocx(opc::write(parts)).document.text(), u"deleted picture");
}
TEST(Docx, RoundTripsCustomParagraphStylesWithBasesAndNextStyles) {
    Editor editor;
    editor.replace(u"Quote\nNote\nBody");
    editor.selection = {{0, 0}, {0, 0}};
    editor.applyStyle("Heading1");
    editor.selection = {{0, 0}, {0, 5}};
    editor.format([](auto &s) {
        s.family = "Georgia";
        s.italic = true;
        s.bold = false; // un-bolds the bold heading it is based on
    });
    editor.formatParagraph([](auto &p) { p.alignment = Alignment::Center; });
    const auto quote = editor.createStyleFromSelection("Pull quote");
    editor.selection = {{1, 0}, {1, 4}};
    editor.format([](auto &s) { s.highlight = 0xffffee88; });
    editor.formatParagraph([](auto &p) { p.indentLeft = 36; });
    const auto note = editor.createStyleFromSelection("Note");
    editor.document.styles.find(note)->next = quote;
    const auto bytes = serializeDocx(editor.document);
    const auto parts = opc::read(bytes);
    const auto &stylesXml = parts.at("word/styles.xml");
    EXPECT_NE(stylesXml.find("w:styleId=\"Pullquote\""), std::string::npos);
    EXPECT_NE(stylesXml.find("w:val=\"Pull quote\""), std::string::npos);
    EXPECT_NE(stylesXml.find("w:val=\"heading 1\""), std::string::npos);
    EXPECT_NE(parts.at("word/document.xml").find("w:pStyle w:val=\"Pullquote\""),
              std::string::npos);

    const auto imported = parseDocx(bytes);
    EXPECT_TRUE(imported.warnings.empty());
    const auto &document = imported.document;
    for (const auto *id : {"Pullquote", "Note"}) {
        const auto *style = document.styles.find(id);
        ASSERT_NE(style, nullptr) << id;
        const auto *original = editor.document.styles.find(id);
        EXPECT_EQ(style->name, original->name);
        EXPECT_EQ(style->basedOn, original->basedOn);
        EXPECT_EQ(style->next, original->next);
        const auto a = resolveStyle(document.styles, id),
                   b = resolveStyle(editor.document.styles, id);
        EXPECT_EQ(a.character, b.character) << id;
        EXPECT_EQ(static_cast<const ParagraphFormat &>(a.paragraph),
                  static_cast<const ParagraphFormat &>(b.paragraph))
            << id;
    }
    for (std::size_t i = 0; i < 3; ++i) {
        const auto &p = document.paragraphs[i];
        EXPECT_EQ(p.style, editor.document.paragraphs[i].style);
        EXPECT_EQ(p.runs.front().style, editor.document.paragraphs[i].runs.front().style);
        EXPECT_EQ(p.direct, 0) << i; // everything comes from the style again
        EXPECT_EQ(p.runs.front().direct, 0) << i;
    }
}
TEST(Docx, ImportsWordCustomStylesAndKeepsNamesUnique) {
    auto parts = opc::read(serializeDocx(Document{}));
    parts["word/styles.xml"] =
        "<w:styles xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/main'>"
        "<w:style w:type='paragraph' w:default='1' w:styleId='Normal'><w:name w:val='Normal'/>"
        "<w:rPr><w:sz w:val='22'/></w:rPr></w:style>"
        "<w:style w:type='paragraph' w:styleId='MyQuote'><w:name w:val='My Quote'/>"
        "<w:basedOn w:val='Normal'/><w:next w:val='Normal'/><w:pPr><w:jc w:val='center'/></w:pPr>"
        "<w:rPr><w:i/></w:rPr></w:style>"
        "<w:style w:type='paragraph' w:styleId='Fancy'><w:name w:val='Title'/>"
        "<w:basedOn w:val='MyQuote'/><w:rPr><w:color w:val='C00000'/></w:rPr></w:style>"
        "<w:style w:type='paragraph' w:styleId='Unused'><w:name w:val='Unused'/></w:style>"
        "</w:styles>";
    parts["word/document.xml"] =
        "<w:document "
        "xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/main'><w:body>"
        "<w:p><w:pPr><w:pStyle w:val='Fancy'/></w:pPr><w:r><w:t>fancy</w:t></w:r></w:p>"
        "<w:p><w:pPr><w:pStyle w:val='MyQuote'/></w:pPr><w:r><w:rPr><w:b/></w:rPr>"
        "<w:t>quote</w:t></w:r></w:p></w:body></w:document>";
    const auto imported = parseDocx(opc::write(parts));
    const auto &document = imported.document;
    const auto *quote = document.styles.find("MyQuote");
    ASSERT_NE(quote, nullptr);
    EXPECT_EQ(quote->name, "My Quote");
    EXPECT_EQ(quote->basedOn, "Normal");
    EXPECT_EQ(quote->next, "Normal");
    const auto *fancy = document.styles.find("Fancy");
    ASSERT_NE(fancy, nullptr);
    EXPECT_EQ(fancy->name, "Title (2)"); // "Title" is Wordforge's built-in style
    EXPECT_EQ(fancy->basedOn, "MyQuote");
    EXPECT_EQ(document.styles.find("Unused"), nullptr);
    EXPECT_EQ(document.paragraphs[0].style, "Fancy");
    const auto &fancyRun = document.paragraphs[0].runs.front();
    EXPECT_TRUE(fancyRun.style.italic);
    EXPECT_EQ(fancyRun.style.color, 0xffc00000u);
    EXPECT_EQ(fancyRun.style.size, 11);
    EXPECT_EQ(document.paragraphs[0].alignment, Alignment::Center);
    // Word's Normal (11 pt) becomes Wordforge's Normal; styles based on it inherit the size.
    EXPECT_EQ(document.styles.find("Normal")->character.size, 11);
    EXPECT_FALSE(quote->character.size);
    EXPECT_EQ(fancyRun.direct, 0);
    const auto &quoteRun = document.paragraphs[1].runs.front();
    EXPECT_EQ(document.paragraphs[1].style, "MyQuote");
    EXPECT_TRUE(quoteRun.style.bold);
    EXPECT_EQ(quoteRun.direct, BoldField);
}
TEST(Docx, RoundTripsCharacterStyles) {
    Editor editor;
    editor.replace(u"see the Code here");
    editor.selection = {{0, 8}, {0, 12}};
    editor.format([](auto &s) {
        s.family = "Courier New";
        s.color = 0xff2a6a2a;
    });
    editor.createCharacterStyleFromSelection("Inline code");
    const auto bytes = serializeDocx(editor.document);
    const auto parts = opc::read(bytes);
    EXPECT_NE(parts.at("word/document.xml").find("w:rStyle w:val=\"Inlinecode\""),
              std::string::npos);
    EXPECT_NE(parts.at("word/styles.xml").find("w:type=\"character\""), std::string::npos);
    const auto imported = parseDocx(bytes);
    EXPECT_TRUE(imported.warnings.empty());
    const auto &document = imported.document;
    const auto *style = document.styles.findCharacter("Inlinecode");
    ASSERT_NE(style, nullptr);
    EXPECT_EQ(style->name, "Inline code");
    const auto &runs = document.paragraphs[0].runs;
    ASSERT_EQ(runs.size(), 3u);
    EXPECT_EQ(runs[1].characterStyle, "Inlinecode");
    EXPECT_EQ(runs[1].style, editor.document.paragraphs[0].runs[1].style);
    EXPECT_EQ(runs[1].direct, 0);
    EXPECT_TRUE(runs[0].characterStyle.empty());
}

namespace {
opc::Parts wordDocument(const std::string &body, const std::string &rels = {}) {
    auto parts = opc::read(serializeDocx(Document{}));
    parts["word/document.xml"] =
        "<w:document xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/main' "
        "xmlns:wp='http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing' "
        "xmlns:a='http://schemas.openxmlformats.org/drawingml/2006/main' "
        "xmlns:pic='http://schemas.openxmlformats.org/drawingml/2006/picture' "
        "xmlns:r='http://schemas.openxmlformats.org/officeDocument/2006/relationships'><w:body>" +
        body + "</w:body></w:document>";
    if (!rels.empty()) {
        auto &relationships = parts["word/_rels/document.xml.rels"];
        relationships.insert(relationships.rfind("</Relationships>"), rels);
    }
    return parts;
}
std::string cell(const std::string &text, const std::string &properties = {}) {
    return "<w:tc>" + properties + "<w:p><w:r><w:t>" + text + "</w:t></w:r></w:p></w:tc>";
}
std::string drawing(const char *kind, const char *id, long long cx, long long cy) {
    return std::string("<w:r><w:drawing><wp:") + kind + "><wp:extent cx='" + std::to_string(cx) +
           "' cy='" + std::to_string(cy) +
           "'/><wp:docPr id='1' name='Photo' descr='A photo'/><a:graphic><a:graphicData><pic:pic>"
           "<pic:blipFill><a:blip r:embed='" +
           id +
           "'/></pic:blipFill></pic:pic></a:graphicData>"
           "</a:graphic></wp:" +
           kind + "></w:drawing></w:r>";
}
std::string redBluePng() {
    const auto path =
        std::filesystem::path(__FILE__).parent_path().parent_path() / "fixtures/red-blue.png";
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}
} // namespace
TEST(Docx, ImportsWordTablesWithMergesAndNestedTables) {
    // Two adjacent tables, the second at the very end: Wordforge inserts body paragraphs.
    const auto body =
        "<w:p><w:r><w:t>intro</w:t></w:r></w:p>"
        "<w:tbl><w:tblPr><w:tblStyle w:val='TableGrid'/><w:tblLook w:val='04A0'/></w:tblPr>"
        "<w:tblGrid><w:gridCol w:w='3000'/><w:gridCol w:w='3000'/><w:gridCol "
        "w:w='3000'/></w:tblGrid>"
        "<w:tr>" +
        cell("wide", "<w:tcPr><w:gridSpan w:val='2'/></w:tcPr>") + cell("c") +
        "</w:tr>"
        "<w:tr>" +
        cell("a") + cell("b") +
        "</w:tr>" // short row: padded with an empty cell
        "<w:tr><w:tc><w:p><w:r><w:t>outer</w:t></w:r></w:p><w:tbl><w:tr>" +
        cell("inner") + "</w:tr></w:tbl><w:p/></w:tc>" + cell("x") +
        cell("y", "<w:tcPr><w:vMerge/></w:tcPr>") +
        "</w:tr></w:tbl>"
        "<w:tbl><w:tr>" +
        cell("second") + "</w:tr></w:tbl>";
    const auto imported = parseDocx(opc::write(wordDocument(body)));
    const auto &document = imported.document;
    EXPECT_NO_THROW(validateDocument(document));
    ASSERT_EQ(document.tables.size(), 3u);
    EXPECT_EQ(document.tables[1].parent, (TableCell{document.tables[0].id, 2, 0}));
    EXPECT_EQ(document.tables[0].rows, 3u);
    EXPECT_EQ(document.tables[0].columns, 3u);
    EXPECT_EQ(document.tables[2].rows, 1u);
    EXPECT_EQ(document.tables[2].columns, 1u);
    EXPECT_FALSE(document.tables[2].parent);
    auto cellText = [&](std::uint64_t table, std::size_t row, std::size_t column) {
        std::u16string text;
        for (const auto &p : document.paragraphs)
            if (p.cell && p.cell->tableId == table && p.cell->row == row &&
                p.cell->column == column)
                text += p.text() + u"|";
        return text;
    };
    const auto first = document.tables[0].id;
    // gridSpan becomes a merge; the vMerge continuation below has no cell above to join.
    ASSERT_EQ(document.tables[0].merges.size(), 1u);
    EXPECT_EQ(document.tables[0].merges[0], (CellMerge{0, 0, 1, 2}));
    EXPECT_EQ(document.tables[0].widths, (std::vector<double>{150, 150, 150}));
    EXPECT_EQ(cellText(first, 0, 0), u"wide|");
    EXPECT_EQ(cellText(first, 0, 1), u"|"); // covered by the span
    EXPECT_EQ(cellText(first, 0, 2), u"c|");
    EXPECT_EQ(cellText(first, 1, 2), u"|"); // padded
    EXPECT_EQ(cellText(first, 2, 0), u"outer||");
    EXPECT_EQ(cellText(document.tables[1].id, 0, 0), u"inner|");
    EXPECT_FALSE(document.paragraphs.back().cell); // a body paragraph closes the document
    // The tables are separated by a body paragraph.
    std::size_t separators = 0;
    for (std::size_t i = 1; i + 1 < document.paragraphs.size(); ++i)
        if (!document.paragraphs[i].cell && document.paragraphs[i - 1].cell &&
            document.paragraphs[i + 1].cell)
            ++separators;
    EXPECT_EQ(separators, 1u);
    auto warned = [&](const char *text) {
        return std::any_of(
            imported.warnings.begin(), imported.warnings.end(),
                           [&](const auto &warning) { return warning.find(text) != std::string::npos; });
    };
    EXPECT_FALSE(warned("Merged table cells"));
    EXPECT_FALSE(warned("Unsupported"));
}
TEST(Docx, LargeTablesBecomeParagraphs) {
    std::string row = "<w:tr>";
    for (int column = 0; column < 11; ++column)
        row += cell("c" + std::to_string(column));
    row += "</w:tr>";
    const auto imported = parseDocx(opc::write(wordDocument("<w:tbl>" + row + "</w:tbl>")));
    EXPECT_TRUE(imported.document.tables.empty());
    EXPECT_EQ(imported.document.paragraphs.size(), 11u);
    EXPECT_NO_THROW(validateDocument(imported.document));
}
TEST(Docx, ImportsPicturesConvertingOtherFormatsAndFittingThePage) {
    const auto png = redBluePng();
    ASSERT_FALSE(png.empty());
    const std::string rels =
        "<Relationship Id='rPng' Type='http://schemas.openxmlformats.org/officeDocument/2006/"
        "relationships/image' Target='media/a.png'/>"
        "<Relationship Id='rJpg' Type='http://schemas.openxmlformats.org/officeDocument/2006/"
        "relationships/image' Target='media/b.jpeg'/>";
    // A 20-inch-wide inline PNG, and a floating "JPEG".
    const auto body = "<w:p><w:r><w:t>see </w:t></w:r>" +
                      drawing("inline", "rPng", 18288000, 9144000) + "<w:r><w:t> and </w:t></w:r>" +
                      drawing("anchor", "rJpg", 914400, 914400) + "</w:p>";
    auto parts = wordDocument(body, rels);
    parts["word/media/a.png"] = png;
    parts["word/media/b.jpeg"] = "\xff\xd8\xff\xe0 not really a jpeg";
    const auto bytes = opc::write(parts);

    const auto withoutConverter = parseDocx(bytes);
    const auto &plain = withoutConverter.document;
    ASSERT_EQ(plain.images.size(), 1u);
    const auto &runs = plain.paragraphs[0].runs;
    ASSERT_EQ(runs.size(), 3u);
    const auto *picture = runs[1].image();
    ASSERT_NE(picture, nullptr);
    EXPECT_EQ(picture->description, "A photo");
    const double content = plain.page.contentWidth();
    EXPECT_LE(picture->width, content);
    EXPECT_NEAR(picture->width / picture->height, 2.0, 0.01); // aspect ratio kept
    EXPECT_EQ(plain.images.at(picture->resourceId)->png, png);
    auto warned = [](const DocxImport &result, const char *text) {
        return std::any_of(
            result.warnings.begin(), result.warnings.end(),
                           [&](const auto &warning) { return warning.find(text) != std::string::npos; });
    };
    EXPECT_TRUE(warned(withoutConverter, "unsupported format"));
    EXPECT_TRUE(warned(withoutConverter, "Unsupported floating picture positioning"));

    // With a converter (the desktop uses Qt) the second picture is kept too.
    int conversions = 0;
    const auto converted = parseDocx(bytes, [&](const std::string &) {
        ++conversions;
        return std::optional<std::string>(png);
    });
    EXPECT_EQ(conversions, 1);
    EXPECT_EQ(converted.document.images.size(), 2u);
    EXPECT_FALSE(warned(converted, "unsupported format"));
    const auto &last = converted.document.paragraphs[0].runs.back();
    ASSERT_NE(last.image(), nullptr);
    EXPECT_EQ(last.image()->width, 72); // one inch, fits
    EXPECT_FALSE(last.image()->floating);
    EXPECT_EQ(serializeDocx(converted.document), bytes);
    EXPECT_NO_THROW(validateDocument(converted.document));
}

TEST(Docx, HeadersAndFootersRoundTripWithPageFields) {
    Document document;
    document.page.header = {u"Report", u"", u"Draft"};
    document.page.footer = {u"", u"Page {PAGE} of {NUMPAGES}", u""};
    document.page.differentFirstPage = true;
    const auto parts = opc::read(serializeDocx(document));
    ASSERT_TRUE(parts.contains("word/header.xml"));
    ASSERT_TRUE(parts.contains("word/footer.xml"));
    ASSERT_TRUE(parts.contains("word/footerFirst.xml"));
    EXPECT_NE(parts.at("word/footer.xml").find("instr=\" PAGE \""), std::string::npos);
    EXPECT_NE(parts.at("word/footer.xml").find("instr=\" NUMPAGES \""), std::string::npos);
    EXPECT_NE(parts.at("[Content_Types].xml").find("wordprocessingml.footer+xml"),
              std::string::npos);
    pugi::xml_document xml;
    ASSERT_TRUE(xml.load_string(parts.at("word/document.xml").c_str()));
    const auto section = xml.select_node("//w:sectPr").node();
    EXPECT_STREQ(section.first_child().name(), "w:headerReference"); // schema order
    EXPECT_TRUE(section.child("w:titlePg"));
    const auto imported = parseDocx(opc::write(parts));
    EXPECT_TRUE(imported.warnings.empty());
    const auto &page = imported.document.page; // geometry is rounded to twips
    for (const auto &[read, written] : {std::pair{&page.header, &document.page.header},
                                        {&page.footer, &document.page.footer}}) {
        EXPECT_EQ(read->left, written->left);
        EXPECT_EQ(read->center, written->center);
        EXPECT_EQ(read->right, written->right);
        EXPECT_TRUE(read->content); // Word files hold formatted ones
    }
    EXPECT_TRUE(page.differentFirstPage);
}
TEST(Docx, ImportsWordHeadersAndFootersWithComplexFields) {
    const std::string rels =
        "<Relationship Id='rH' Type='http://schemas.openxmlformats.org/officeDocument/2006/"
        "relationships/header' Target='header1.xml'/>"
        "<Relationship Id='rF' Type='http://schemas.openxmlformats.org/officeDocument/2006/"
        "relationships/footer' Target='footer1.xml'/>"
        "<Relationship Id='rE' Type='http://schemas.openxmlformats.org/officeDocument/2006/"
        "relationships/header' Target='header2.xml'/>";
    auto parts =
        wordDocument("<w:p><w:r><w:t>body</w:t></w:r></w:p><w:sectPr>"
        "<w:headerReference w:type='default' r:id='rH'/>"
        "<w:headerReference w:type='even' r:id='rE'/>"
        "<w:footerReference w:type='default' r:id='rF'/>"
        "<w:pgSz w:w='12240' w:h='15840'/><w:pgMar w:top='1440' w:bottom='1440' "
        "w:left='1440' w:right='1440' w:header='720' w:footer='720'/></w:sectPr>",
        rels);
    const std::string ns =
        " xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/main'";
    // Header: "Title<tab><tab>Confidential" with a picture that is dropped.
    parts["word/header1.xml"] =
        "<w:hdr" + ns +
                                "><w:p><w:r><w:t>Title</w:t></w:r><w:r><w:tab/></w:r><w:r><w:tab/>"
                                "<w:t>Confidential</w:t></w:r><w:r><w:drawing/></w:r></w:p></w:hdr>";
    parts["word/header2.xml"] = "<w:hdr" + ns + "><w:p/></w:hdr>";
    // Footer: centred "Page N of M" with Word's complex fields and stale results.
    auto complex = [](const char *code, const char *result) {
        return std::string("<w:r><w:fldChar w:fldCharType='begin'/></w:r><w:r><w:instrText "
                           "xml:space='preserve'> ") +
               code +
               " \\* MERGEFORMAT </w:instrText></w:r><w:r><w:fldChar w:fldCharType='separate'/>"
               "</w:r><w:r><w:t>" +
               result + "</w:t></w:r><w:r><w:fldChar w:fldCharType='end'/></w:r>";
    };
    parts["word/footer1.xml"] = "<w:ftr" + ns +
                                "><w:p><w:pPr><w:jc w:val='center'/></w:pPr><w:r><w:t "
                                "xml:space='preserve'>Page </w:t></w:r>" +
                                complex("PAGE", "7") +
                                "<w:r><w:t xml:space='preserve'> of </w:t></w:r>" +
                                complex("NUMPAGES", "9") + "</w:p></w:ftr>";
    const auto imported = parseDocx(opc::write(parts));
    const auto &page = imported.document.page;
    EXPECT_EQ(page.header.left, u"Title");
    EXPECT_EQ(page.header.center, u"");
    EXPECT_EQ(page.header.right, u"Confidential");
    EXPECT_EQ(page.footer.center, u"Page {PAGE} of {NUMPAGES}");
    EXPECT_EQ(page.footer.left, u"");
    EXPECT_FALSE(page.differentFirstPage);
    auto warned = [&](const char *text) {
        return std::any_of(
            imported.warnings.begin(), imported.warnings.end(),
                           [&](const auto &warning) { return warning.find(text) != std::string::npos; });
    };
    // Without Word's even-page switch in the settings, its even-page header isn't used.
    EXPECT_FALSE(warned("even-page"));
    EXPECT_FALSE(page.differentOddEven);
    EXPECT_TRUE(page.evenHeader.empty());
    EXPECT_TRUE(warned("Some pictures in headers and footers"));
    EXPECT_FALSE(imported.document.docxSource); // the body can still be edited
    EXPECT_FALSE(warned("Section features"));
    EXPECT_NO_THROW(validateDocument(imported.document));
}

TEST(Docx, MergedCellsAndColumnWidthsRoundTrip) {
    Editor e;
    e.insertTable(3, 3);
    e.replace(u"top");
    auto index = [&](std::size_t row, std::size_t column) {
        for (std::size_t i = 0; i < e.document.paragraphs.size(); ++i)
            if (e.document.paragraphs[i].cell == TableCell{e.document.tables[0].id, row, column})
                return i;
        return std::size_t{0};
    };
    e.selection = {{index(0, 0), 0}, {index(1, 1), 0}};
    e.mergeCells();
    e.setColumnWidth(150);
    // Text typed into a covered cell is saved inside the merged cell.
    e.selection = {{index(1, 0), 0}, {index(1, 0), 0}};
    e.replace(u"typed");
    const auto parts = opc::read(serializeDocx(e.document));
    pugi::xml_document xml;
    ASSERT_TRUE(xml.load_string(parts.at("word/document.xml").c_str()));
    EXPECT_EQ(xml.select_nodes("//w:gridCol").size(), 3u);
    EXPECT_STREQ(xml.select_node("(//w:gridCol)[1]").node().attribute("w:w").value(), "3000");
    EXPECT_STREQ(xml.select_node("//w:vMerge[@w:val='restart']/../w:gridSpan")
                     .node()
                     .attribute("w:val")
                     .value(),
                 "2");
    EXPECT_EQ(xml.select_nodes("//w:vMerge[not(@w:val)]").size(), 1u);
    EXPECT_EQ(xml.select_nodes("//w:tr[1]/w:tc").size(), 2u);
    EXPECT_EQ(xml.select_nodes("//w:tr[2]/w:tc").size(), 2u);
    EXPECT_EQ(xml.select_nodes("//w:tr[3]/w:tc").size(), 3u);
    const auto imported = parseDocx(opc::write(parts));
    EXPECT_TRUE(imported.warnings.empty());
    const auto &table = imported.document.tables.at(0);
    EXPECT_EQ(table.merges, e.document.tables[0].merges);
    ASSERT_EQ(table.widths.size(), 3u);
    EXPECT_NEAR(table.widths[0], 150, 0.05);
    std::u16string merged;
    for (const auto &p : imported.document.paragraphs)
        if (p.cell && p.cell->row == 0 && p.cell->column == 0)
            merged += p.text() + u"|";
    EXPECT_EQ(merged, u"top|typed|");
    EXPECT_NO_THROW(validateDocument(imported.document));
}

namespace {
std::string fixture(const char *name) {
    std::ifstream file(std::filesystem::path(__FILE__).parent_path().parent_path() / "fixtures" /
                           name,
                       std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}
const PreservedPart *keptPart(const Document &document, const std::string &path) {
    if (!document.preserved)
        return nullptr;
    for (const auto &part : document.preserved->parts)
        if (part.path == path)
            return &part;
    return nullptr;
}
} // namespace
TEST(Docx, KeepsDocumentPropertiesThemeSettingsAndCustomXmlThroughEditsAndSave) {
    const auto bytes = fixture("python-docx-basic.docx");
    ASSERT_FALSE(bytes.empty());
    const auto source = opc::read(bytes);
    auto imported = parseDocx(bytes);
    auto &document = imported.document;
    ASSERT_TRUE(document.preserved);
    for (const auto *path :
         {"docProps/core.xml", "docProps/app.xml", "word/theme/theme1.xml", "word/settings.xml",
          "word/webSettings.xml", "word/fontTable.xml", "customXml/item1.xml",
          "customXml/_rels/item1.xml.rels", "customXml/itemProps1.xml"}) {
        const auto *part = keptPart(document, path);
        ASSERT_NE(part, nullptr) << path;
        EXPECT_EQ(part->data, source.at(path)) << path; // byte for byte
    }
    EXPECT_FALSE(keptPart(document, "docProps/thumbnail.jpeg")); // stale after edits
    EXPECT_FALSE(keptPart(document, "word/stylesWithEffects.xml"));
    EXPECT_EQ(document.preserved->relationships.size(), 7u);
    for (const auto &warning : imported.warnings)
        EXPECT_EQ(warning.find("not kept"), std::string::npos) << warning;

    // Edit, save, and look at the package Word would read.
    Editor editor;
    editor.document = document;
    editor.selection = {{0, 0}, {0, 0}};
    editor.replace(u"Edited. ");
    const auto saved = opc::read(serializeDocx(editor.document));
    for (const auto *path : {"docProps/core.xml", "word/theme/theme1.xml", "customXml/item1.xml",
                             "customXml/itemProps1.xml", "customXml/_rels/item1.xml.rels"})
        EXPECT_EQ(saved.at(path), source.at(path)) << path;
    pugi::xml_document rels, documentRels, types;
    ASSERT_TRUE(rels.load_string(saved.at("_rels/.rels").c_str()));
    ASSERT_TRUE(documentRels.load_string(saved.at("word/_rels/document.xml.rels").c_str()));
    ASSERT_TRUE(types.load_string(saved.at("[Content_Types].xml").c_str()));
    EXPECT_STREQ(rels.select_node("//*[contains(@Type,'core-properties')]")
                     .node()
                     .attribute("Target")
                     .value(),
                 "docProps/core.xml");
    EXPECT_STREQ(documentRels.select_node("//*[contains(@Type,'/theme')]")
                     .node()
                     .attribute("Target")
                     .value(),
                 "theme/theme1.xml");
    EXPECT_STREQ(documentRels.select_node("//*[contains(@Type,'/customXml')]")
                     .node()
                     .attribute("Target")
                     .value(),
                 "../customXml/item1.xml");
    EXPECT_STREQ(types.select_node("//*[@PartName='/customXml/itemProps1.xml']")
                     .node()
                     .attribute("ContentType")
                     .value(),
                 "application/vnd.openxmlformats-officedocument.customXmlProperties+xml");
    // Every internal relationship target exists.
    for (const auto &[path, data] : saved) {
        if (!path.ends_with(".rels"))
            continue;
        pugi::xml_document relationships;
        ASSERT_TRUE(relationships.load_string(data.c_str()));
        const auto directory = path.substr(0, path.find("_rels/"));
        for (auto node : relationships.document_element().children()) {
            if (std::string_view(node.attribute("TargetMode").value()) == "External")
                continue;
            const auto target =
                (std::filesystem::path(directory) / node.attribute("Target").value())
                                    .lexically_normal()
                                    .generic_string();
            EXPECT_TRUE(saved.contains(target)) << path << " -> " << target;
        }
    }
    // Reopening keeps the same parts.
    const auto again = parseDocx(opc::write(saved));
    ASSERT_TRUE(again.document.preserved);
    // (The kept style properties shrink to the styles Wordforge saved, so they're compared
    // in their own test.)
    auto withoutStyleProperties = [](PreservedPackage package) {
        std::erase_if(package.parts, [](const PreservedPart &part) {
            return part.path == "wordforge/style-properties.xml";
        });
        return package;
    };
    EXPECT_EQ(withoutStyleProperties(*again.document.preserved),
              withoutStyleProperties(*document.preserved));
    EXPECT_EQ(again.document.paragraphs[0].text().substr(0, 8), u"Edited. ");
}
TEST(Docx, NamesDroppedPartsAndKeepsOnlyCompleteOnes) {
    const std::string w = "http://schemas.openxmlformats.org/wordprocessingml/2006/main";
    const std::string rel = "http://schemas.openxmlformats.org/officeDocument/2006/relationships/";
    auto parts = wordDocument("<w:p><w:r><w:t>x</w:t></w:r></w:p>",
                              "<Relationship Id='s' Type='" + rel +
                                  "settings' Target='settings.xml'/>"
                                  "<Relationship Id='t' Type='" +
                                  rel +
                                  "theme' Target='theme/theme1.xml'/>"
                                  "<Relationship Id='c' Type='" +
                                  rel +
                                  "comments' Target='comments.xml'/>"
                                  "<Relationship Id='f' Type='" +
                                  rel +
                                  "footnotes' Target='footnotes.xml'/>"
                                  "<Relationship Id='e' Type='" +
                                  rel + "endnotes' Target='endnotes.xml'/>");
    parts["word/endnotes.xml"] =
        "<w:endnotes xmlns:w='" + w + "'><w:endnote w:id='1'><w:p/></w:endnote></w:endnotes>";
    parts["word/settings.xml"] =
        "<w:settings xmlns:w='" + w +
        "'><w:zoom w:percent='100'/><w:evenAndOddHeaders/>"
        "<w:footnotePr><w:footnote w:id='-1'/></w:footnotePr><w:defaultTabStop w:val='720'/>"
        "</w:settings>";
    // The theme references an image that is missing: it is not kept.
    parts["word/theme/theme1.xml"] = "<a:theme xmlns:a='http://schemas.openxmlformats.org/"
                                     "drawingml/2006/main' name='T'/>";
    parts["word/theme/_rels/theme1.xml.rels"] =
        "<Relationships xmlns='http://schemas.openxmlformats.org/package/2006/relationships'>"
        "<Relationship Id='i' Type='" +
        rel + "image' Target='../media/gone.png'/></Relationships>";
    parts["word/comments.xml"] =
        "<w:comments xmlns:w='" + w + "'><w:comment w:id='1'><w:p/></w:comment></w:comments>";
    parts["word/footnotes.xml"] = "<w:footnotes xmlns:w='" + w +
                                  "'><w:footnote w:type='separator' w:id='-1'><w:p/></w:footnote>"
                                  "</w:footnotes>"; // separators only: nothing to miss
    auto &types = parts["[Content_Types].xml"];
    types.insert(types.rfind("</Types>"),
                 "<Override PartName='/word/settings.xml' ContentType='application/"
                 "vnd.openxmlformats-officedocument.wordprocessingml.settings+xml'/>"
                 "<Override PartName='/word/theme/theme1.xml' ContentType='application/"
                 "vnd.openxmlformats-officedocument.theme+xml'/>");
    const auto imported = parseDocx(opc::write(parts));
    ASSERT_TRUE(imported.document.preserved);
    const auto *settings = keptPart(imported.document, "word/settings.xml");
    ASSERT_NE(settings, nullptr);
    EXPECT_EQ(settings->data.find("footnotePr"), std::string::npos);
    // The even-page switch is kept, and rewritten on saving from the page settings.
    EXPECT_NE(settings->data.find("evenAndOddHeaders"), std::string::npos);
    EXPECT_TRUE(imported.document.page.differentOddEven);
    EXPECT_NE(settings->data.find("defaultTabStop"), std::string::npos);
    EXPECT_FALSE(keptPart(imported.document, "word/theme/theme1.xml"));
    std::string named;
    for (const auto &warning : imported.warnings)
        if (warning.find("not kept when saving") != std::string::npos)
            named = warning;
    EXPECT_EQ(named.find("endnotes"), std::string::npos); // imported since 0.6.8
    EXPECT_EQ(named.find("footnotes"), std::string::npos);
    EXPECT_EQ(named.find("comments"), std::string::npos); // imported (this one has no range)
    // A document without kept parts exports exactly as before.
    EXPECT_FALSE(parseDocx(serializeDocx(Document{})).document.preserved);
}

TEST(Docx, FootnotesRoundTripAndImportFromWord) {
    Editor e;
    e.replace(u"First claim");
    e.insertFootnote(u"First source.");
    e.replace(u" and second");
    e.insertFootnote(u"Second source & more.");
    const auto parts = opc::read(serializeDocx(e.document));
    ASSERT_TRUE(parts.contains("word/footnotes.xml"));
    pugi::xml_document notes;
    ASSERT_TRUE(notes.load_string(parts.at("word/footnotes.xml").c_str()));
    EXPECT_EQ(notes.select_nodes("//w:footnote").size(), 4u); // two separators + two notes
    EXPECT_EQ(notes.select_nodes("//w:footnoteRef").size(), 2u);
    pugi::xml_document body;
    ASSERT_TRUE(body.load_string(parts.at("word/document.xml").c_str()));
    EXPECT_EQ(body.select_nodes("//w:footnoteReference").size(), 2u);
    const auto imported = parseDocx(opc::write(parts));
    EXPECT_TRUE(imported.warnings.empty());
    ASSERT_EQ(imported.document.footnotes.size(), 2u);
    EXPECT_EQ(imported.document.footnotes[0].text, u"First source.");
    EXPECT_EQ(imported.document.footnotes[1].text, u"Second source & more.");
    EXPECT_EQ(imported.document.text(), e.document.text());

    // A Word-style footnotes part: separators, styled reference, two paragraphs in a note.
    const std::string w = "http://schemas.openxmlformats.org/wordprocessingml/2006/main";
    auto word = wordDocument(
        "<w:p><w:r><w:t>Text</w:t></w:r><w:r><w:rPr><w:rStyle w:val='FootnoteReference'/>"
        "<w:vertAlign w:val='superscript'/></w:rPr><w:footnoteReference w:id='1'/></w:r>"
        "<w:r><w:endnoteReference w:id='1'/></w:r></w:p>",
        "<Relationship Id='fn' Type='http://schemas.openxmlformats.org/officeDocument/2006/"
        "relationships/footnotes' Target='footnotes.xml'/>");
    word["word/footnotes.xml"] =
        "<w:footnotes xmlns:w='" + w +
        "'><w:footnote w:type='separator' w:id='-1'><w:p><w:r><w:separator/></w:r></w:p>"
        "</w:footnote><w:footnote w:id='1'><w:p><w:r><w:footnoteRef/></w:r><w:r><w:t "
        "xml:space='preserve'> See page</w:t></w:r><w:r><w:tab/><w:t>12.</w:t></w:r></w:p>"
        "<w:p><w:r><w:t>Also chapter 3.</w:t></w:r></w:p></w:footnote></w:footnotes>";
    const auto fromWord = parseDocx(opc::write(word));
    ASSERT_EQ(fromWord.document.footnotes.size(), 1u);
    EXPECT_EQ(fromWord.document.footnotes[0].text, u"See page 12. Also chapter 3.");
    auto warned = [&](const char *text) {
        return std::any_of(
            fromWord.warnings.begin(), fromWord.warnings.end(),
                           [&](const auto &warning) { return warning.find(text) != std::string::npos; });
    };
    EXPECT_TRUE(warned("one paragraph of plain text"));
    EXPECT_TRUE(warned("text is missing")); // the endnote reference has no endnotes part
    EXPECT_FALSE(warned("vertAlign"));
    EXPECT_FALSE(warned("not kept when saving"));
    EXPECT_NO_THROW(validateDocument(fromWord.document));
}

TEST(Docx, CommentsRoundTripAndImportFromWord) {
    Editor e;
    e.replace(u"Alpha beta gamma\nsecond");
    e.selection = {{0, 6}, {0, 10}}; // "beta"
    e.addComment(u"Check this word.", "Ana Lima", "2026-11-16T10:00:00Z");
    e.selection = {{0, 11}, {1, 3}}; // "gamma" to "sec"
    e.addComment(u"Across paragraphs.", "Bo", "");
    const auto parts = opc::read(serializeDocx(e.document));
    ASSERT_TRUE(parts.contains("word/comments.xml"));
    pugi::xml_document body, comments;
    ASSERT_TRUE(body.load_string(parts.at("word/document.xml").c_str()));
    ASSERT_TRUE(comments.load_string(parts.at("word/comments.xml").c_str()));
    EXPECT_EQ(body.select_nodes("//w:commentRangeStart").size(), 2u);
    EXPECT_EQ(body.select_nodes("//w:commentRangeEnd").size(), 2u);
    EXPECT_EQ(body.select_nodes("//w:commentReference").size(), 2u);
    EXPECT_STREQ(
        comments.select_node("//w:comment[@w:id='0']").node().attribute("w:initials").value(),
                 "AL");
    // The text between the first comment's markers is exactly "beta".
    std::string between;
    bool inside = false;
    for (auto node : body.select_node("//w:p").node().children()) {
        const std::string name = node.name();
        if (name == "w:commentRangeStart" && std::string(node.attribute("w:id").value()) == "0")
            inside = true;
        else if (name == "w:commentRangeEnd" && std::string(node.attribute("w:id").value()) == "0")
            inside = false;
        else if (inside && name == "w:r")
            for (auto t : node.children("w:t"))
                between += t.text().get();
    }
    EXPECT_EQ(between, "beta");
    const auto imported = parseDocx(opc::write(parts));
    EXPECT_TRUE(imported.warnings.empty());
    ASSERT_EQ(imported.document.comments.size(), 2u);
    for (std::size_t i = 0; i < 2; ++i) {
        const auto &a = imported.document.comments[i], &b = e.document.comments[i];
        EXPECT_EQ(a.text, b.text);
        EXPECT_EQ(a.author, b.author);
        EXPECT_EQ(a.date, b.date);
        EXPECT_EQ(imported.document.resolve(a.start), e.document.resolve(b.start));
        EXPECT_EQ(imported.document.resolve(a.end), e.document.resolve(b.end));
    }

    // Word-style: a range across a line break inside one Word paragraph, and a comment
    // without any range.
    const std::string w = "http://schemas.openxmlformats.org/wordprocessingml/2006/main";
    auto word = wordDocument(
        "<w:p><w:r><w:t>one </w:t></w:r><w:commentRangeStart w:id='3'/><w:r><w:t>two</w:t>"
        "<w:br/><w:t>three</w:t></w:r><w:commentRangeEnd w:id='3'/><w:r><w:rPr><w:rStyle "
        "w:val='CommentReference'/></w:rPr><w:commentReference w:id='3'/></w:r></w:p>",
        "<Relationship Id='c' Type='http://schemas.openxmlformats.org/officeDocument/2006/"
        "relationships/comments' Target='comments.xml'/>");
    word["word/comments.xml"] =
        "<w:comments xmlns:w='" + w +
        "'><w:comment w:id='3' w:author='Cy' w:date='2026-01-02T03:04:05Z'><w:p><w:r>"
        "<w:annotationRef/></w:r><w:r><w:t>Reword.</w:t></w:r></w:p></w:comment>"
        "<w:comment w:id='4' w:author='Dee'><w:p><w:r><w:t>Lost</w:t></w:r></w:p></w:comment>"
        "</w:comments>";
    const auto fromWord = parseDocx(opc::write(word));
    ASSERT_EQ(fromWord.document.comments.size(), 1u);
    const auto &comment = fromWord.document.comments[0];
    EXPECT_EQ(comment.author, "Cy");
    EXPECT_EQ(comment.text, u"Reword.");
    const auto start = fromWord.document.resolve(comment.start);
    const auto end = fromWord.document.resolve(comment.end);
    ASSERT_TRUE(start && end);
    EXPECT_EQ(*start, (Position{0, 4}));
    EXPECT_EQ(*end, (Position{1, 5})); // after "three" in the paragraph made by the break
    auto warned = [&](const char *text) {
        return std::any_of(
            fromWord.warnings.begin(), fromWord.warnings.end(),
                           [&](const auto &warning) { return warning.find(text) != std::string::npos; });
    };
    EXPECT_TRUE(warned("without a marked text range"));
    EXPECT_FALSE(warned("not kept when saving"));
    EXPECT_FALSE(warned("commentRange"));
    EXPECT_FALSE(warned("commentReference"));
}

TEST(Docx, TrackedChangesRoundTripAndImportFromWord) {
    Editor e;
    e.replace(u"Alpha beta");
    e.reviewer = "Ana Lima";
    e.reviewDate = "2026-11-16T11:00:00Z";
    e.setTrackChanges(true);
    e.selection = {{0, 6}, {0, 10}};
    e.replace(u"gamma");
    const auto parts = opc::read(serializeDocx(e.document));
    pugi::xml_document body;
    ASSERT_TRUE(body.load_string(parts.at("word/document.xml").c_str()));
    EXPECT_EQ(body.select_nodes("//w:ins/w:r").size(), 1u);
    EXPECT_EQ(body.select_nodes("//w:del/w:r/w:delText").size(), 1u);
    EXPECT_STREQ(body.select_node("//w:ins").node().attribute("w:author").value(), "Ana Lima");
    ASSERT_TRUE(parts.contains("word/settings.xml"));
    EXPECT_NE(parts.at("word/settings.xml").find("trackRevisions"), std::string::npos);
    const auto imported = parseDocx(opc::write(parts));
    EXPECT_TRUE(imported.warnings.empty());
    EXPECT_TRUE(imported.document.trackChanges);
    ASSERT_EQ(imported.document.paragraphs[0].runs.size(), 3u);
    EXPECT_EQ(imported.document.paragraphs[0].text(), u"Alpha betagamma");
    EXPECT_TRUE(imported.document.paragraphs[0].runs[1].deleted);
    EXPECT_TRUE(imported.document.paragraphs[0].runs[2].inserted);
    ASSERT_EQ(imported.document.revisions.size(), 1u);
    EXPECT_EQ(imported.document.revisions[0].author, "Ana Lima");
    EXPECT_EQ(imported.document.revisions[0].date, "2026-11-16T11:00:00Z");

    // Word: an insertion holding a deletion and a line break; a move counts as both.
    auto word = wordDocument(
        "<w:p><w:r><w:t>a</w:t></w:r><w:ins w:id='1' w:author='Cy' w:date='2026-01-01T00:00:00Z'>"
        "<w:r><w:t>b</w:t><w:br/><w:t>c</w:t></w:r><w:del w:id='2' w:author='Dee'><w:r>"
        "<w:delText>d</w:delText></w:r></w:del></w:ins><w:moveFrom w:id='3' w:author='Cy' "
        "w:date='2026-01-01T00:00:00Z'><w:r><w:t>e</w:t></w:r></w:moveFrom></w:p>");
    const auto fromWord = parseDocx(opc::write(word));
    for (const auto &warning : fromWord.warnings)
        EXPECT_EQ(warning.find("omitted"), std::string::npos) << warning;
    ASSERT_EQ(fromWord.document.paragraphs.size(), 2u);
    EXPECT_EQ(fromWord.document.paragraphs[0].text(), u"ab");
    EXPECT_EQ(fromWord.document.paragraphs[1].text(), u"cde");
    const auto &second = fromWord.document.paragraphs[1].runs;
    ASSERT_EQ(second.size(), 3u);
    EXPECT_TRUE(second[0].inserted && !second[0].deleted);
    EXPECT_TRUE(second[1].inserted && second[1].deleted);
    EXPECT_TRUE(!second[2].inserted && second[2].deleted);
    EXPECT_EQ(second[0].inserted, second[2].deleted); // same author and date
    EXPECT_EQ(fromWord.document.revisions.size(), 2u);
    EXPECT_FALSE(fromWord.document.trackChanges);
    EXPECT_NO_THROW(validateDocument(fromWord.document));
}
TEST(Docx, TrackedFormattingRoundTripsAndImportsFromWord) {
    Editor e;
    e.replace(u"Alpha beta\n\nthird");
    e.reviewer = "Ana Lima";
    e.reviewDate = "2026-11-16T11:00:00Z";
    e.setTrackChanges(true);
    e.selection = {{0, 6}, {0, 10}};
    e.format([](auto &s) { s.bold = true; });
    e.selection = {{0, 0}, {2, 5}};
    e.formatParagraph([](auto &p) { p.alignment = Alignment::Center; });
    e.selection = {{1, 0}, {2, 5}};
    e.format([](auto &s) { s.size = 20; });
    e.selection = {{2, 0}, {2, 0}};
    e.applyStyle("Heading1");
    e.selection = {{0, 0}, {0, 0}};
    e.insertFootnote(u"Note");
    e.selection = {{0, 0}, {0, 1}};
    e.format([](auto &s) { s.italic = true; });
    const auto parts = opc::read(serializeDocx(e.document));
    pugi::xml_document body;
    ASSERT_TRUE(body.load_string(parts.at("word/document.xml").c_str()));
    EXPECT_EQ(body.select_nodes("//w:p/w:pPr/w:pPrChange/w:pPr").size(), 3u);
    EXPECT_EQ(body.select_nodes("//w:r/w:rPr/w:rPrChange/w:rPr").size(), 3u);
    EXPECT_EQ(body.select_nodes("//w:pPr/w:rPr/w:rPrChange").size(), 1u); // the empty one
    // Under a changed style, text carries only its own formatting: rejecting the style in
    // Word must bring back the look of the one before.
    EXPECT_FALSE(body.select_node("//w:p[3]/w:r/w:rPr/w:sz"));
    EXPECT_TRUE(body.select_node("//w:p[1]/w:r/w:rPr/w:sz"));
    for (const auto &found : body.select_nodes("//w:rPrChange | //w:pPrChange")) {
        EXPECT_FALSE(found.node().next_sibling()); // last, as the schema has it
        EXPECT_STREQ(found.node().attribute("w:author").value(), "Ana Lima");
    }
    const auto imported = parseDocx(opc::write(parts));
    for (const auto &warning : imported.warnings)
        ADD_FAILURE() << warning;
    EXPECT_EQ(imported.document.revisions.size(), 1u);
    auto rejected = imported.document;
    Editor r, own;
    r.reset(rejected);
    r.rejectAllChanges();
    own.reset(e.document);
    own.rejectAllChanges();
    EXPECT_TRUE(r.document.revisions.empty());
    ASSERT_EQ(r.document.paragraphs.size(), 3u);
    for (std::size_t i = 0; i < 3; ++i) {
        const auto &a = r.document.paragraphs[i], &b = own.document.paragraphs[i];
        EXPECT_EQ(static_cast<const ParagraphFormat &>(a), static_cast<const ParagraphFormat &>(b));
        EXPECT_EQ(a.style, b.style);
        EXPECT_FALSE(a.runs.back().style.bold);
        EXPECT_EQ(a.runs.back().style.size, b.runs.back().style.size) << i;
    }

    // Word: what it was is relative to the styles; a list and an insertion.
    const auto fromWord = parseDocx(opc::write(wordDocument(
        "<w:p><w:pPr><w:jc w:val='center'/><w:pPrChange w:id='1' w:author='Cy'><w:pPr>"
        "<w:ind w:left='720'/><w:jc w:val='right'/></w:pPr></w:pPrChange></w:pPr>"
        "<w:ins w:id='2' w:author='Cy'><w:r><w:rPr><w:b/><w:rPrChange w:id='3' w:author='Dee'>"
        "<w:rPr><w:i/><w:sz w:val='40'/></w:rPr></w:rPrChange></w:rPr><w:t>new</w:t></w:r></w:ins>"
        "</w:p><w:p><w:pPr><w:rPr><w:sz w:val='60'/><w:rPrChange w:id='4' w:author='Dee'><w:rPr>"
        "<w:sz w:val='12'/></w:rPr></w:rPrChange></w:rPr></w:pPr></w:p>")));
    for (const auto &warning : fromWord.warnings)
        ADD_FAILURE() << warning;
    const auto &first = fromWord.document.paragraphs[0];
    ASSERT_TRUE(first.formatChange);
    EXPECT_EQ(first.alignment, Alignment::Center);
    EXPECT_EQ(first.indentLeft, 0);
    EXPECT_EQ(first.formatChange->format.alignment, Alignment::Right);
    EXPECT_EQ(first.formatChange->format.indentLeft, 36);
    ASSERT_TRUE(first.runs[0].formatChange);
    EXPECT_TRUE(first.runs[0].inserted && first.runs[0].style.bold);
    EXPECT_TRUE(first.runs[0].formatChange->style.italic);
    EXPECT_FALSE(first.runs[0].formatChange->style.bold);
    EXPECT_EQ(first.runs[0].formatChange->style.size, 20);
    const auto &mark = fromWord.document.paragraphs[1].runs[0];
    EXPECT_EQ(mark.style.size, 30);
    ASSERT_TRUE(mark.formatChange);
    EXPECT_EQ(mark.formatChange->style.size, 6);
    EXPECT_EQ(fromWord.document.revisions.size(), 2u);
}

TEST(Docx, TrackChangesSwitchFollowsKeptSettings) {
    const std::string w = "http://schemas.openxmlformats.org/wordprocessingml/2006/main";
    const std::string rel = "http://schemas.openxmlformats.org/officeDocument/2006/relationships/";
    auto parts =
        wordDocument("<w:p><w:r><w:t>x</w:t></w:r></w:p>",
                     "<Relationship Id='s' Type='" + rel + "settings' Target='settings.xml'/>");
    parts["word/settings.xml"] = "<w:settings xmlns:w='" + w +
                                 "'><w:zoom w:percent='100'/><w:trackRevisions/>"
                                 "<w:defaultTabStop w:val='720'/></w:settings>";
    auto &types = parts["[Content_Types].xml"];
    types.insert(types.rfind("</Types>"),
                 "<Override PartName='/word/settings.xml' ContentType='application/"
                 "vnd.openxmlformats-officedocument.wordprocessingml.settings+xml'/>");
    auto document = parseDocx(opc::write(parts)).document;
    EXPECT_TRUE(document.trackChanges);
    // Unchanged: the kept bytes are written back as they were.
    EXPECT_EQ(opc::read(serializeDocx(document)).at("word/settings.xml"),
              keptPart(document, "word/settings.xml")->data);
    document.trackChanges = false;
    const auto off = opc::read(serializeDocx(document)).at("word/settings.xml");
    EXPECT_EQ(off.find("trackRevisions"), std::string::npos);
    EXPECT_NE(off.find("defaultTabStop"), std::string::npos);
    auto again = parseDocx(opc::write(opc::read(serializeDocx(document)))).document;
    EXPECT_FALSE(again.trackChanges);
    again.trackChanges = true;
    const auto on = opc::read(serializeDocx(again)).at("word/settings.xml");
    EXPECT_LT(on.find("zoom"), on.find("trackRevisions"));
    EXPECT_LT(on.find("trackRevisions"), on.find("defaultTabStop"));
}

TEST(Docx, TableBordersAndShadingBothWays) {
    Editor e;
    e.insertTable(2, 2);
    e.setTableBorder({1.5, 0xff336699});
    e.shadeCells(0xffffeecc);
    auto parts = opc::read(serializeDocx(e.document));
    pugi::xml_document body;
    ASSERT_TRUE(body.load_string(parts.at("word/document.xml").c_str()));
    const auto top = body.select_node("//w:tblBorders/w:top").node();
    EXPECT_STREQ(top.attribute("w:sz").value(), "12");
    EXPECT_STREQ(top.attribute("w:color").value(), "336699");
    EXPECT_EQ(body.select_nodes("//w:tcPr/w:shd").size(), 1u);
    EXPECT_STREQ(body.select_node("//w:tcPr/w:shd").node().attribute("w:fill").value(), "FFEECC");
    const auto imported = parseDocx(opc::write(parts));
    EXPECT_TRUE(imported.warnings.empty());
    ASSERT_EQ(imported.document.tables.size(), 1u);
    EXPECT_EQ(imported.document.tables[0].border, (TableBorder{1.5, 0xff336699}));
    EXPECT_EQ(imported.document.tables[0].shading, e.document.tables[0].shading);

    // No borders round-trips as "nil".
    e.setTableBorder({0, 0xff000000});
    const auto none = parseDocx(serializeDocx(e.document));
    EXPECT_EQ(none.document.tables[0].border.width, 0);

    // Word: a merged cell shaded on every row, dashed borders and a cell's own borders.
    const auto word = wordDocument(
        "<w:tbl><w:tblPr><w:tblBorders><w:top w:val='dashed' w:sz='8' w:color='auto'/>"
        "<w:insideH w:val='dashed' w:sz='8'/></w:tblBorders></w:tblPr>"
        "<w:tr><w:tc><w:tcPr><w:vMerge w:val='restart'/><w:shd w:val='clear' w:fill='00FF00'/>"
        "</w:tcPr><w:p><w:r><w:t>a</w:t></w:r></w:p></w:tc>"
        "<w:tc><w:tcPr><w:tcBorders><w:top "
        "w:val='single'/></w:tcBorders></w:tcPr><w:p/></w:tc></w:tr>"
        "<w:tr><w:tc><w:tcPr><w:vMerge/><w:shd w:val='clear' w:fill='00FF00'/></w:tcPr><w:p/>"
        "</w:tc><w:tc><w:tcPr><w:shd w:val='clear' w:fill='auto'/></w:tcPr><w:p/></w:tc></w:tr>"
        "</w:tbl><w:p/>");
    const auto fromWord = parseDocx(opc::write(word));
    ASSERT_EQ(fromWord.document.tables.size(), 1u);
    const auto &table = fromWord.document.tables[0];
    // Each side as Word draws it: the table's top line and inside lines, and the second
    // cell's own top line. No sides are set elsewhere, so the table's default is none.
    EXPECT_EQ(table.border.width, 0);
    const TableBorder dashed{1, 0xff000000, BorderStyle::Dashed}, single{0.5, 0xff000000};
    EXPECT_EQ(table.borderAt(0, 0, CellSide::Top), dashed);
    EXPECT_EQ(table.borderAt(1, 0, CellSide::Top), dashed); // the merged cell's
    EXPECT_EQ(table.borderAt(0, 1, CellSide::Top), single);
    EXPECT_EQ(table.borderAt(0, 1, CellSide::Bottom), dashed);
    EXPECT_EQ(table.borderAt(1, 1, CellSide::Top), dashed);
    EXPECT_EQ(table.borderAt(1, 1, CellSide::Bottom).width, 0);
    EXPECT_EQ(table.borderAt(0, 0, CellSide::Right).width, 0);
    ASSERT_EQ(table.shading.size(), 1u);
    EXPECT_EQ(table.shading[0], (CellShading{0, 0, 0xff00ff00}));
    auto warned = [&](const char *text) {
        return std::any_of(
            fromWord.warnings.begin(), fromWord.warnings.end(),
                           [&](const auto &warning) { return warning.find(text) != std::string::npos; });
    };
    EXPECT_FALSE(warned("single lines")); // dashed lines are drawn as such
    EXPECT_FALSE(warned("single cells"));
    EXPECT_FALSE(warned("shading"));
}
TEST(CellBorders, WordDiagonalCellBordersRoundTrip) {
    const auto word = wordDocument(
        "<w:tbl><w:tblPr><w:tblBorders><w:top w:val='single' w:sz='4'/></w:tblBorders></w:tblPr>"
        "<w:tr><w:tc><w:tcPr><w:tcBorders><w:tl2br w:val='single' w:sz='8' w:color='FF0000'/>"
        "</w:tcBorders></w:tcPr><w:p/></w:tc>"
        "<w:tc><w:tcPr><w:tcBorders><w:tr2bl w:val='dashed' w:sz='4'/><w:tl2br w:val='nil'/>"
        "</w:tcBorders></w:tcPr><w:p/></w:tc></w:tr></w:tbl><w:p/>");
    const auto imported = parseDocx(opc::write(word));
    EXPECT_TRUE(imported.warnings.empty());
    const auto &table = imported.document.tables.at(0);
    EXPECT_EQ(table.borderAt(0, 0, CellSide::DiagonalDown), (TableBorder{1, 0xffff0000}));
    EXPECT_EQ(table.borderAt(0, 0, CellSide::DiagonalUp).width, 0);
    EXPECT_EQ(table.borderAt(0, 1, CellSide::DiagonalUp),
              (TableBorder{0.5, 0xff000000, BorderStyle::Dashed}));
    EXPECT_EQ(table.borderAt(0, 1, CellSide::DiagonalDown).width, 0);
    // Diagonals don't change the sides.
    EXPECT_EQ(table.borderAt(0, 0, CellSide::Top), (TableBorder{0.5, 0xff000000}));
    EXPECT_EQ(table.borderAt(0, 0, CellSide::Left).width, 0);

    const auto saved = opc::read(serializeDocx(imported.document));
    EXPECT_NE(saved.at("word/document.xml").find("w:tl2br"), std::string::npos);
    EXPECT_NE(saved.at("word/document.xml").find("w:tr2bl"), std::string::npos);
    const auto again = parseDocx(opc::write(saved)).document.tables.at(0);
    EXPECT_EQ(again.cellBorders, table.cellBorders);
}
TEST(CellBorders, WordDashedDottedAndDoubleLinesRoundTrip) {
    const auto word = wordDocument(
        "<w:tbl><w:tblPr><w:tblBorders><w:top w:val='double' w:sz='4' w:color='FF0000'/>"
        "<w:left w:val='dotted' w:sz='8'/><w:bottom w:val='dashSmallGap' w:sz='8'/>"
        "<w:right w:val='single' w:sz='8'/></w:tblBorders></w:tblPr>"
        "<w:tr><w:tc><w:p/></w:tc></w:tr></w:tbl><w:p/>");
    const auto imported = parseDocx(opc::write(word));
    EXPECT_TRUE(imported.warnings.empty());
    const auto &table = imported.document.tables.at(0);
    // A double line covers both lines and the gap: three times Word's size.
    EXPECT_EQ(table.borderAt(0, 0, CellSide::Top),
              (TableBorder{1.5, 0xffff0000, BorderStyle::Double}));
    EXPECT_EQ(table.borderAt(0, 0, CellSide::Left).style, BorderStyle::Dotted);
    EXPECT_EQ(table.borderAt(0, 0, CellSide::Bottom).style, BorderStyle::Dashed);
    EXPECT_EQ(table.borderAt(0, 0, CellSide::Right).style, BorderStyle::Single);

    const auto saved = opc::read(serializeDocx(imported.document));
    pugi::xml_document body;
    ASSERT_TRUE(body.load_string(saved.at("word/document.xml").c_str()));
    const auto top = body.select_node("//w:tcBorders/w:top|//w:tblBorders/w:top").node();
    EXPECT_STREQ(top.attribute("w:val").value(), "double");
    EXPECT_STREQ(top.attribute("w:sz").value(), "4");
    const auto again = parseDocx(opc::write(saved)).document.tables.at(0);
    for (const auto side : {CellSide::Top, CellSide::Right, CellSide::Bottom, CellSide::Left})
        EXPECT_EQ(again.borderAt(0, 0, side), table.borderAt(0, 0, side));

    // Styles Wordforge doesn't draw still warn.
    const auto wavy = parseDocx(opc::write(wordDocument(
        "<w:tbl><w:tblPr><w:tblBorders><w:top w:val='wave' w:sz='8'/></w:tblBorders></w:tblPr>"
        "<w:tr><w:tc><w:p/></w:tc></w:tr></w:tbl><w:p/>")));
    ASSERT_EQ(wavy.warnings.size(), 1u);
    EXPECT_NE(wavy.warnings[0].find("single lines"), std::string::npos);
}

TEST(Docx, WordPageAndSectionBreaksStartNewPages) {
    const auto word = wordDocument(
        "<w:p><w:r><w:t>one</w:t></w:r></w:p>"
        "<w:p><w:r><w:br w:type='page'/></w:r></w:p>"
        "<w:p><w:r><w:t>two</w:t></w:r></w:p>"
        "<w:p><w:r><w:t>a</w:t><w:br w:type='page'/><w:t>b</w:t></w:r></w:p>"
        "<w:p><w:pPr><w:sectPr><w:type w:val='nextPage'/></w:sectPr></w:pPr><w:r><w:t>end of "
        "section</w:t></w:r></w:p>"
        "<w:p><w:r><w:t>next section</w:t></w:r></w:p>");
    const auto imported = parseDocx(opc::write(word));
    std::vector<std::pair<std::u16string, bool>> got;
    for (const auto &paragraph : imported.document.paragraphs)
        got.emplace_back(paragraph.text(), paragraph.pageBreakBefore);
    const std::vector<std::pair<std::u16string, bool>> expected{
        // As in Word, the paragraph holding only the break starts the new page.
        {u"one", false},         {u"", true},  {u"two", false},
        {u"a", false},           {u"b", true}, {u"end of section", false},
        {u"next section", false}};
    EXPECT_EQ(got, expected);
    // The section ends at its paragraph; the next one starts on a new page.
    const auto &end = imported.document.paragraphs[5].sectionBreak;
    ASSERT_TRUE(end);
    EXPECT_FALSE(end->continuous);
    for (const auto &warning : imported.warnings)
        EXPECT_EQ(warning.find("Inline breaks"), std::string::npos) << warning;
}

TEST(Docx, ThemeFontsAndAutomaticColourSurvive) {
    const std::string rel = "http://schemas.openxmlformats.org/officeDocument/2006/relationships/";
    auto word = wordDocument(
        "<w:p><w:r><w:rPr><w:rFonts w:asciiTheme='minorHAnsi' w:hAnsiTheme='minorHAnsi'/>"
        "<w:color w:val='auto'/></w:rPr><w:t>body</w:t></w:r></w:p>"
        "<w:p><w:r><w:rPr><w:rFonts "
        "w:asciiTheme='majorHAnsi'/></w:rPr><w:t>heading</w:t></w:r></w:p>",
        "<Relationship Id='t' Type='" + rel + "theme' Target='theme/theme1.xml'/>");
    word["word/theme/theme1.xml"] =
        "<a:theme xmlns:a='http://schemas.openxmlformats.org/drawingml/2006/main' name='T'>"
        "<a:themeElements><a:fontScheme name='F'><a:majorFont><a:latin typeface='Aptos Display'/>"
        "</a:majorFont><a:minorFont><a:latin typeface='Aptos'/></a:minorFont></a:fontScheme>"
        "</a:themeElements></a:theme>";
    auto &types = word["[Content_Types].xml"];
    types.insert(types.rfind("</Types>"),
                 "<Override PartName='/word/theme/theme1.xml' ContentType='application/"
                 "vnd.openxmlformats-officedocument.theme+xml'/>");
    const auto imported = parseDocx(opc::write(word));
    ASSERT_GE(imported.document.paragraphs.size(), 2u);
    EXPECT_EQ(imported.document.paragraphs[0].runs[0].style.family, "Aptos");
    EXPECT_EQ(imported.document.paragraphs[1].runs[0].style.family, "Aptos Display");
    EXPECT_EQ(imported.document.paragraphs[0].runs[0].style.color, CharacterStyle{}.color);
    for (const auto &warning : imported.warnings)
        EXPECT_EQ(warning.find("Theme fonts"), std::string::npos) << warning;
    // The default ink goes back out as Word's automatic colour.
    const auto parts = opc::read(serializeDocx(imported.document));
    EXPECT_NE(parts.at("word/document.xml").find("w:color w:val=\"auto\""), std::string::npos);
}

namespace {
opc::Parts themedDocument(const std::string &body) {
    const std::string rel = "http://schemas.openxmlformats.org/officeDocument/2006/relationships/";
    auto word = wordDocument(
        body, "<Relationship Id='t' Type='" + rel + "theme' Target='theme/theme1.xml'/>");
    word["word/theme/theme1.xml"] =
        "<a:theme xmlns:a='http://schemas.openxmlformats.org/drawingml/2006/main' name='T'>"
        "<a:themeElements><a:fontScheme name='F'><a:majorFont><a:latin typeface='Aptos Display'/>"
        "</a:majorFont><a:minorFont><a:latin typeface='Aptos'/></a:minorFont></a:fontScheme>"
        "</a:themeElements></a:theme>";
    auto &types = word["[Content_Types].xml"];
    types.insert(types.rfind("</Types>"),
                 "<Override PartName='/word/theme/theme1.xml' ContentType='application/"
                 "vnd.openxmlformats-officedocument.theme+xml'/>");
    return word;
}
} // namespace
TEST(ThemeFonts, RunsAndStylesKeepTheirThemeReference) {
    auto word = themedDocument(
        "<w:p><w:pPr><w:pStyle w:val='Head'/></w:pPr><w:r><w:t>heading</w:t></w:r></w:p>"
        "<w:p><w:r><w:rPr><w:rFonts w:asciiTheme='minorHAnsi'/></w:rPr><w:t>body</w:t></w:r></w:p>"
        "<w:p><w:r><w:rPr><w:rFonts w:ascii='Aptos' w:hAnsi='Aptos'/></w:rPr><w:t>named</w:t>"
        "</w:r></w:p>");
    word["word/styles.xml"] =
        "<w:styles xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/main'>"
        "<w:style w:type='paragraph' w:styleId='Head'><w:name w:val='Head'/><w:rPr>"
        "<w:rFonts w:asciiTheme='majorHAnsi'/></w:rPr></w:style></w:styles>";
    const auto imported = parseDocx(opc::write(word));
    auto slot = [](const Document &d, std::size_t n) {
        const auto &style = d.paragraphs[n].runs[0].style;
        return activeThemeFont(style.themeFont, style.family);
    };
    EXPECT_EQ(slot(imported.document, 0), ThemeFontSlot::Major);
    EXPECT_EQ(slot(imported.document, 1), ThemeFontSlot::Minor);
    // The same font, named outright, isn't tied to the theme.
    EXPECT_EQ(slot(imported.document, 2), ThemeFontSlot::None);

    const auto saved = opc::read(serializeDocx(imported.document));
    EXPECT_NE(saved.at("word/document.xml").find("w:asciiTheme=\"minorHAnsi\""), std::string::npos);
    const auto &styles = saved.at("word/styles.xml");
    const auto head = styles.find("w:styleId=\"Head\"");
    ASSERT_NE(head, std::string::npos);
    EXPECT_NE(styles.find("w:asciiTheme=\"majorHAnsi\"", head), std::string::npos);
    const auto again = parseDocx(opc::write(saved)).document;
    for (std::size_t n = 0; n < 3; ++n) {
        EXPECT_EQ(slot(again, n), slot(imported.document, n)) << n;
        EXPECT_EQ(again.paragraphs[n].runs[0].style.family,
                  imported.document.paragraphs[n].runs[0].style.family) << n;
    }
}
TEST(ThemeFonts, AnotherFontOrAMissingThemeDropsTheReference) {
    const auto imported = parseDocx(opc::write(themedDocument(
        "<w:p><w:r><w:rPr><w:rFonts w:asciiTheme='minorHAnsi'/></w:rPr><w:t>body</w:t></w:r></w:p>")));
    Editor e;
    e.reset(imported.document);
    e.selection = {{0, 0}, {0, 4}};
    e.format([](CharacterStyle &s) { s.family = "Georgia"; });
    const auto changed = opc::read(serializeDocx(e.document)).at("word/document.xml");
    EXPECT_NE(changed.find("w:ascii=\"Georgia\""), std::string::npos);
    EXPECT_EQ(changed.find("asciiTheme"), std::string::npos);
    // Word follows the theme, not the name, so without the theme only the name is written.
    auto bare = imported.document;
    bare.preserved.reset();
    const auto plain = opc::read(serializeDocx(bare)).at("word/document.xml");
    EXPECT_NE(plain.find("w:ascii=\"Aptos\""), std::string::npos);
    EXPECT_EQ(plain.find("asciiTheme"), std::string::npos);
}

namespace {
// Three sections: A and B name headers, the last goes on with B's; B has a title page.
opc::Parts sectionDocument() {
    const std::string rel = "http://schemas.openxmlformats.org/officeDocument/2006/relationships/";
    const std::string size = "<w:pgSz w:w='11906' w:h='16838'/><w:pgMar w:top='1440' w:bottom='1440' "
                             "w:left='1440' w:right='1440' w:header='600' w:footer='500'/>";
    const auto para = [](const std::string &text, const std::string &section) {
        return "<w:p><w:pPr>" + section + "</w:pPr><w:r><w:t>" + text + "</w:t></w:r></w:p>";
    };
    auto word = wordDocument(
        para("a", "<w:sectPr><w:headerReference w:type='default' r:id='hA'/>" + size + "</w:sectPr>") +
        para("b", "<w:sectPr><w:headerReference w:type='default' r:id='hB'/><w:headerReference "
                  "w:type='first' r:id='hF'/>" + size +
                  "<w:pgNumType w:fmt='lowerRoman' w:start='5'/><w:titlePg/></w:sectPr>") +
        para("c", "") + "<w:sectPr>" + size + "</w:sectPr>",
        "<Relationship Id='hA' Type='" + rel + "header' Target='hA.xml'/><Relationship Id='hB' Type='" +
        rel + "header' Target='hB.xml'/><Relationship Id='hF' Type='" + rel + "header' Target='hF.xml'/>");
    auto &types = word["[Content_Types].xml"];
    for (const std::string name : {"hA", "hB", "hF"}) {
        word["word/" + name + ".xml"] =
            "<w:hdr xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/main'><w:p><w:r>"
            "<w:t>" + name + "</w:t></w:r></w:p></w:hdr>";
        types.insert(types.rfind("</Types>"), "<Override PartName='/word/" + name + ".xml' ContentType='"
            "application/vnd.openxmlformats-officedocument.wordprocessingml.header+xml'/>");
    }
    return word;
}
}
TEST(SectionHeaders, EverySectionKeepsItsOwnThroughWordAndNativeFiles) {
    const auto imported = parseDocx(opc::write(sectionDocument()));
    EXPECT_TRUE(imported.warnings.empty());
    const auto check = [](const Document &d) {
        ASSERT_EQ(d.paragraphs.size(), 3u);
        ASSERT_TRUE(sectionBands(d));
        const auto a = sectionPage(d, 0), b = sectionPage(d, 1), c = sectionPage(d, 2);
        EXPECT_EQ(a.header.left, u"hA");
        EXPECT_FALSE(a.differentFirstPage);
        EXPECT_EQ(b.header.left, u"hB");
        EXPECT_EQ(b.firstHeader.left, u"hF");
        EXPECT_TRUE(b.differentFirstPage);
        EXPECT_EQ(b.firstPageNumber, 5u);
        EXPECT_EQ(b.pageNumberFormat, NumberFormat::LowerRoman);
        EXPECT_EQ(c.header.left, u"hB"); // linked to the previous section
        EXPECT_FALSE(c.differentFirstPage);
        EXPECT_FALSE(c.firstPageNumber);
        for (const auto &page : {a, b, c}) {
            EXPECT_DOUBLE_EQ(page.headerDistance, 30);
            EXPECT_DOUBLE_EQ(page.footerDistance, 25);
        }
    };
    check(imported.document);
    check(parseDocx(serializeDocx(imported.document)).document);
    const auto native = serializeNative(imported.document);
    EXPECT_NE(native.find("version=\"28\""), std::string::npos);
    check(parseNative(native));
    // An unrelated edit leaves every section's headers alone.
    Editor e;
    e.reset(imported.document);
    e.selection = {{0, 1}, {0, 1}};
    e.replace(u" edited");
    check(parseDocx(serializeDocx(e.document)).document);
}
namespace {
const PageBand &headerOf(const Document &document) { return document.page.header; }
}
TEST(FormattedHeaders, FormattingPicturesAndNumbersSurviveWordAndNativeFiles) {
    auto word = sectionDocument();
    std::ifstream file(std::filesystem::path(__FILE__).parent_path().parent_path() /
                           "fixtures/red-blue.png", std::ios::binary);
    const std::string png((std::istreambuf_iterator<char>(file)), {});
    ASSERT_FALSE(png.empty());
    word["word/media/logo.png"] = png;
    word["word/_rels/hB.xml.rels"] =
        "<Relationships xmlns='http://schemas.openxmlformats.org/package/2006/relationships'>"
        "<Relationship Id='logo' Type='http://schemas.openxmlformats.org/officeDocument/2006/"
        "relationships/image' Target='media/logo.png'/></Relationships>";
    word["word/hB.xml"] =
        "<w:hdr xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/main' "
        "xmlns:wp='http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing' "
        "xmlns:a='http://schemas.openxmlformats.org/drawingml/2006/main' "
        "xmlns:pic='http://schemas.openxmlformats.org/drawingml/2006/picture' "
        "xmlns:r='http://schemas.openxmlformats.org/officeDocument/2006/relationships'>"
        "<w:p><w:pPr><w:jc w:val='center'/></w:pPr>" + drawing("inline", "logo", 635000, 254000) +
        "<w:r><w:rPr><w:b/><w:color w:val='C00000'/><w:sz w:val='36'/></w:rPr><w:t>Acme</w:t></w:r></w:p>"
        "<w:p><w:pPr><w:tabs><w:tab w:val='right' w:pos='9026'/></w:tabs></w:pPr><w:r><w:t>Page</w:t>"
        "</w:r><w:r><w:tab/></w:r><w:r><w:rPr><w:i/></w:rPr><w:fldChar w:fldCharType='begin'/></w:r><w:r>"
        "<w:instrText> PAGE </w:instrText></w:r><w:r><w:fldChar w:fldCharType='separate'/></w:r><w:r>"
        "<w:t>7</w:t></w:r><w:r><w:fldChar w:fldCharType='end'/></w:r></w:p></w:hdr>";
    const auto imported = parseDocx(opc::write(word));
    EXPECT_TRUE(imported.warnings.empty());
    const auto check = [&](const Document &document) {
        const auto &band = headerOf(document); // the last section goes on with B's
        ASSERT_TRUE(band.content);
        const auto &p = band.content->paragraphs;
        ASSERT_EQ(p.size(), 2u);
        EXPECT_EQ(p[0].alignment, Alignment::Center);
        ASSERT_EQ(p[0].runs.size(), 2u);
        ASSERT_TRUE(p[0].runs[0].image());
        EXPECT_DOUBLE_EQ(p[0].runs[0].image()->width, 50);
        EXPECT_EQ(document.images.at(p[0].runs[0].image()->resourceId)->png, png);
        EXPECT_EQ(p[0].runs[1].text(), u"Acme");
        EXPECT_TRUE(p[0].runs[1].style.bold);
        EXPECT_DOUBLE_EQ(p[0].runs[1].style.size, 18);
        EXPECT_EQ(p[0].runs[1].style.color, 0xffc00000u);
        ASSERT_EQ(p[1].tabs.size(), 1u);
        EXPECT_EQ(p[1].runs.back().text(), u"{PAGE}"); // not the number Word last showed
        EXPECT_TRUE(p[1].runs.back().style.italic);
        // What it reads, for editing as plain text.
        EXPECT_NE((band.left + band.center + band.right).find(u"Acme"), std::u16string::npos);
        EXPECT_EQ(sectionPage(document, 1).header, band);
        EXPECT_NE(sectionPage(document, 0).header, band);
    };
    check(imported.document);
    const auto saved = serializeDocx(imported.document);
    check(parseDocx(saved).document);
    const auto native = serializeNative(imported.document);
    const auto text = opc::read(native).at("document.xml");
    EXPECT_NE(text.find("version=\"28\""), std::string::npos);
    check(parseNative(native));
    EXPECT_EQ(parseNative(native).page, imported.document.page);
    // Editing the text of the document leaves them alone.
    Editor e;
    e.reset(imported.document);
    e.selection = {{0, 1}, {0, 1}};
    e.replace(u" edited");
    check(parseDocx(serializeDocx(e.document)).document);
    // A picture a header names must exist.
    auto broken = imported.document;
    broken.images.clear();
    EXPECT_THROW(validateDocument(broken), std::invalid_argument);
}
TEST(FormattedHeaders, WordsFramedPageNumberIsOnItsBlankLine) {
    auto word = sectionDocument();
    const std::string number =
        "<w:p><w:pPr><w:framePr w:wrap='around' w:vAnchor='text' w:hAnchor='margin' w:xAlign='center' "
        "w:y='1'/></w:pPr><w:fldSimple w:instr=' PAGE '><w:r><w:t>1</w:t></w:r></w:fldSimple></w:p>";
    const std::string open = "<w:hdr xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/main'>";
    word["word/hB.xml"] = open + number + "<w:p/></w:hdr>";
    const auto imported = parseDocx(opc::write(word));
    EXPECT_TRUE(imported.warnings.empty());
    const auto &content = headerOf(imported.document).content;
    ASSERT_TRUE(content);
    ASSERT_EQ(content->paragraphs.size(), 1u);
    EXPECT_EQ(content->paragraphs[0].alignment, Alignment::Center);
    EXPECT_EQ(content->paragraphs[0].text(), u"{PAGE}");
    // Beside other text it takes a line of its own, and that is said.
    word["word/hB.xml"] = open + number + "<w:p><w:r><w:t>Report</w:t></w:r></w:p></w:hdr>";
    const auto beside = parseDocx(opc::write(word));
    EXPECT_EQ(beside.warnings.size(), 1u);
    EXPECT_EQ(headerOf(beside.document).content->paragraphs.size(), 2u);
}
TEST(FormattedHeaders, FixedMarginsTablesAndBlankHeaders) {
    auto word = sectionDocument();
    auto &body = word["word/document.xml"];
    for (std::size_t at = 0; (at = body.find("w:top='1440'", at)) != std::string::npos; at += 13)
        body.replace(at, 12, "w:top='-1440'");
    word["word/hA.xml"] = "<w:hdr xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/main'>"
                          "<w:tbl><w:tr><w:tc><w:p><w:r><w:t>left cell</w:t></w:r></w:p></w:tc><w:tc><w:p>"
                          "<w:r><w:t>right cell</w:t><w:br/><w:t>below</w:t></w:r></w:p></w:tc></w:tr></w:tbl>"
                          "<w:p/></w:hdr>";
    word["word/hF.xml"] = "<w:hdr xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/main'>"
                          "<w:p/></w:hdr>";
    const auto imported = parseDocx(opc::write(word));
    EXPECT_TRUE(imported.warnings.empty());
    const auto first = sectionPage(imported.document, 0);
    ASSERT_TRUE(first.header.content);
    std::vector<std::u16string> lines;
    for (const auto &p : first.header.content->paragraphs)
        lines.push_back(p.text());
    EXPECT_EQ(lines, (std::vector<std::u16string>{u"left cell", u"right cell", u"below", u""}));
    ASSERT_EQ(first.header.content->tables.size(), 1u);
    EXPECT_EQ(first.header.content->paragraphs[2].cell, (TableCell{1, 0, 1}));
    EXPECT_FALSE(first.header.content->paragraphs[3].cell);
    EXPECT_TRUE(imported.document.tables.empty()); // the body has none
    EXPECT_TRUE(sectionPage(imported.document, 1).firstHeader.empty());
    for (const auto &document : {imported.document, parseDocx(serializeDocx(imported.document)).document,
                                 parseNative(serializeNative(imported.document))}) {
        EXPECT_TRUE(sectionPage(document, 0).fixedTop); // text does not move for a tall header
        EXPECT_FALSE(sectionPage(document, 0).fixedBottom);
        EXPECT_DOUBLE_EQ(sectionPage(document, 0).marginTop, 72);
    }
}
TEST(FormattedHeaders, TablesSurviveWordAndNativeFiles) {
    auto word = sectionDocument();
    const std::string open = "<w:hdr xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/main'>";
    const std::string number = "<w:r><w:fldChar w:fldCharType='begin'/></w:r><w:r><w:instrText> PAGE </w:instrText></w:r>"
                               "<w:r><w:fldChar w:fldCharType='end'/></w:r>";
    word["word/hB.xml"] = open +
        "<w:tbl><w:tblPr><w:tblBorders><w:top w:val='single' w:sz='8' w:color='FF0000'/></w:tblBorders></w:tblPr>"
        "<w:tblGrid><w:gridCol w:w='2000'/><w:gridCol w:w='4000'/><w:gridCol w:w='2000'/></w:tblGrid>"
        "<w:tr><w:trPr><w:trHeight w:val='600' w:hRule='exact'/></w:trPr>"
        "<w:tc><w:tcPr><w:vMerge w:val='restart'/><w:shd w:val='clear' w:fill='DDEBF7'/><w:vAlign w:val='center'/></w:tcPr>"
        "<w:bookmarkStart w:id='7' w:name='inHeader'/><w:p><w:r><w:rPr><w:b/></w:rPr><w:t>Logo</w:t></w:r></w:p><w:bookmarkEnd w:id='7'/></w:tc>"
        "<w:tc><w:tcPr><w:gridSpan w:val='2'/></w:tcPr><w:sdt><w:sdtContent><w:p><w:pPr><w:jc w:val='right'/></w:pPr>" + number + "</w:p></w:sdtContent></w:sdt></w:tc></w:tr>"
        "<w:tr><w:tc><w:tcPr><w:vMerge/></w:tcPr><w:p/></w:tc><w:tc>"
        "<w:tbl><w:tr><w:tc><w:p><w:r><w:t>inner</w:t></w:r></w:p></w:tc></w:tr></w:tbl><w:p/></w:tc>"
        "<w:tc><w:p><w:r><w:t>last</w:t></w:r></w:p></w:tc></w:tr></w:tbl><w:p/></w:hdr>";
    const auto imported = parseDocx(opc::write(word));
    EXPECT_TRUE(imported.warnings.empty());
    EXPECT_TRUE(imported.document.bookmarks.empty());
    EXPECT_TRUE(imported.document.controls.empty());
    const auto check = [&](const Document &document) {
        EXPECT_NO_THROW(validateDocument(document));
        EXPECT_TRUE(document.tables.empty());
        const auto &content = headerOf(document).content;
        ASSERT_TRUE(content);
        ASSERT_EQ(content->tables.size(), 2u);
        const auto &outer = content->tables[0], &inner = content->tables[1];
        EXPECT_EQ(outer.id, 1u);
        EXPECT_EQ(inner.id, 2u);
        EXPECT_EQ(inner.parent, (TableCell{1, 1, 1}));
        EXPECT_EQ(outer.merges.size(), 2u);
        EXPECT_EQ(outer.fillAt(0, 0), 0xffddebf7u);
        EXPECT_EQ(outer.alignmentAt(0, 0), CellVerticalAlignment::Center);
        ASSERT_EQ(outer.rowHeights.size(), 2u);
        EXPECT_EQ(outer.rowHeights[0], (RowHeight{RowHeightRule::Exact, 30}));
        const auto at = [&](const std::u16string &text) {
            for (const auto &p : content->paragraphs)
                if (p.text() == text)
                    return p;
            return Paragraph{};
        };
        EXPECT_EQ(at(u"Logo").cell, (TableCell{1, 0, 0}));
        EXPECT_TRUE(at(u"Logo").runs[0].style.bold);
        EXPECT_EQ(at(u"{PAGE}").cell, (TableCell{1, 0, 1}));
        EXPECT_EQ(at(u"{PAGE}").alignment, Alignment::Right);
        EXPECT_EQ(at(u"inner").cell, (TableCell{2, 0, 0}));
        EXPECT_EQ(at(u"last").cell, (TableCell{1, 1, 2}));
        EXPECT_FALSE(content->paragraphs.back().cell);
    };
    check(imported.document);
    const auto native = serializeNative(imported.document);
    check(parseNative(native));
    EXPECT_EQ(serializeNative(parseNative(native)), native);
    const auto again = parseDocx(serializeDocx(imported.document));
    EXPECT_TRUE(again.warnings.empty());
    check(again.document);
    // Editing it changes nothing by itself.
    const auto place = BandPlace{sectionStart(imported.document, 0) ? 0u : 1u, true, BandKind::Default};
    const auto draft = bandDraft(imported.document, place);
    EXPECT_NO_THROW(validateDocument(draft));
    const auto same = bandContent(draft);
    ASSERT_TRUE(same);
    EXPECT_EQ(same->tables, headerOf(imported.document).content->tables);
    EXPECT_EQ(same->paragraphs.size(), headerOf(imported.document).content->paragraphs.size());
}
TEST(FormattedHeaders, TablesHeadersCannotHoldBecomeText) {
    auto word = sectionDocument();
    std::string row = "<w:tr>";
    for (int n = 0; n < 11; ++n)
        row += "<w:tc><w:p><w:r><w:t>c" + std::to_string(n) + "</w:t></w:r></w:p></w:tc>";
    word["word/hB.xml"] = "<w:hdr xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/main'>"
                          "<w:tbl>" + row + "</w:tr></w:tbl><w:p/></w:hdr>";
    const auto imported = parseDocx(opc::write(word));
    EXPECT_EQ(imported.warnings.size(), 1u);
    ASSERT_TRUE(headerOf(imported.document).content);
    EXPECT_TRUE(headerOf(imported.document).content->tables.empty());
    EXPECT_EQ(headerOf(imported.document).content->paragraphs.size(), 12u);
}
TEST(FormattedHeaders, InvalidTablesAreRefused) {
    Editor e, header;
    header.insertTable(1, 2);
    e.setBand({0, true, BandKind::Default}, header.document, 12);
    const auto good = *e.document.page.header.content;
    const auto refused = [&](const auto &change) {
        auto content = good;
        change(content);
        auto document = e.document;
        document.page.header.content = std::make_shared<const BandContent>(std::move(content));
        EXPECT_THROW(validateDocument(document), std::invalid_argument);
    };
    refused([](BandContent &c) { c.tables.clear(); });
    refused([](BandContent &c) { c.tables.push_back(c.tables[0]); });
    refused([](BandContent &c) { c.paragraphs.erase(c.paragraphs.begin()); });
    refused([](BandContent &c) { c.paragraphs[0].cell->column = 5; });
    // Before WFG31 no header held a table.
    auto bytes = serializeNative(e.document);
    const auto at = bytes.find("version=\"31\"");
    ASSERT_NE(at, std::string::npos);
    bytes.replace(at, 12, "version=\"30\"");
    EXPECT_THROW(parseNative(bytes), std::runtime_error);
}
TEST(SectionHeaders, SharedHeadersNeedNoneOfTheirOwn) {
    auto word = sectionDocument();
    auto &body = word["word/document.xml"];
    for (const std::string gone : {"<w:headerReference w:type='default' r:id='hB'/>", "<w:titlePg/>",
                                   "<w:pgNumType w:fmt='lowerRoman' w:start='5'/>"})
        body.erase(body.find(gone), gone.size());
    auto document = parseDocx(opc::write(word)).document;
    EXPECT_FALSE(sectionBands(document));
    EXPECT_EQ(document.page.header.left, u"hA");
    const auto saved = opc::read(serializeDocx(document));
    EXPECT_TRUE(saved.contains("word/header.xml")); // one part, named by every section
    EXPECT_FALSE(saved.contains("word/header1.xml"));
    // Without distances from Word nothing here needs WFG27.
    document.page.headerDistance = document.page.footerDistance = -1;
    document.paragraphs.editEach([](Paragraph &p) {
        if (p.sectionBreak)
            p.sectionBreak->page.headerDistance = p.sectionBreak->page.footerDistance = -1;
    });
    EXPECT_EQ(serializeNative(document).find("version=\"27\""), std::string::npos);
    auto native = serializeNative(parseDocx(opc::write(sectionDocument())).document);
    const std::string id = "<sectionBands paragraph=\"";
    native.replace(native.find(id) + id.size(), 1, "9");
    EXPECT_THROW(parseNative(native), std::runtime_error); // headers of no section
}
TEST(LineHeights, WordExactAndMinimumHeightsRoundTrip) {
    auto word = wordDocument(
        "<w:p><w:pPr><w:spacing w:line='287' w:lineRule='exact'/></w:pPr><w:r><w:t>a</w:t></w:r></w:p>"
        "<w:p><w:pPr><w:spacing w:line='600' w:lineRule='atLeast'/></w:pPr><w:r><w:t>b</w:t></w:r></w:p>"
        "<w:p><w:pPr><w:pStyle w:val='Form'/></w:pPr><w:r><w:t>c</w:t></w:r></w:p>"
        "<w:p><w:pPr><w:pStyle w:val='Form'/><w:spacing w:line='360' w:lineRule='auto'/></w:pPr>"
        "<w:r><w:t>d</w:t></w:r></w:p>");
    word["word/styles.xml"] =
        "<w:styles xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/main'>"
        "<w:style w:type='paragraph' w:styleId='Form'><w:name w:val='Form'/><w:pPr>"
        "<w:spacing w:line='400' w:lineRule='exact'/></w:pPr></w:style></w:styles>";
    const auto imported = parseDocx(opc::write(word));
    EXPECT_TRUE(imported.warnings.empty());
    const auto &p = imported.document.paragraphs;
    EXPECT_EQ(p[0].lineHeight, (LineHeight{LineRule::Exactly, 287}));
    EXPECT_EQ(p[1].lineHeight, (LineHeight{LineRule::AtLeast, 600}));
    EXPECT_EQ(p[2].lineHeight, (LineHeight{LineRule::Exactly, 400})); // from the style
    EXPECT_EQ(p[3].lineHeight, LineHeight{});                         // overrides the style's
    EXPECT_DOUBLE_EQ(p[3].lineSpacing, 1.5);
    const auto saved = opc::read(serializeDocx(imported.document));
    EXPECT_NE(saved.at("word/document.xml").find("w:line=\"287\" w:lineRule=\"exact\""),
              std::string::npos);
    EXPECT_NE(saved.at("word/styles.xml").find("w:line=\"400\" w:lineRule=\"exact\""),
              std::string::npos);
    const auto again = parseDocx(opc::write(saved)).document;
    for (std::size_t n = 0; n < 4; ++n) {
        EXPECT_EQ(again.paragraphs[n].lineHeight, p[n].lineHeight) << n;
        EXPECT_DOUBLE_EQ(again.paragraphs[n].lineSpacing, p[n].lineSpacing) << n;
    }
}
TEST(LineHeights, TallLinesKeepTheirValueWhateverTheSection) {
    const std::string tall = "<w:spacing w:line='8000' w:lineRule='exact'/>",
                      margins = "<w:pgMar w:top='1440' w:bottom='1440' w:left='1440' w:right='1440'/>";
    auto word = wordDocument(
        "<w:p><w:pPr>" + tall + "</w:pPr><w:r><w:t>a</w:t></w:r></w:p>"
        "<w:p><w:pPr>" + tall + "<w:sectPr><w:pgSz w:w='11906' w:h='16838'/>" + margins +
        "</w:sectPr></w:pPr><w:r><w:t>b</w:t></w:r></w:p>"
        "<w:p><w:pPr><w:pStyle w:val='Tall'/></w:pPr><w:r><w:t>c</w:t></w:r></w:p>"
        "<w:sectPr><w:pgSz w:w='16838' w:h='7900'/>" + margins + "</w:sectPr>");
    word["word/styles.xml"] =
        "<w:styles xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/main'>"
        "<w:style w:type='paragraph' w:styleId='Tall'><w:name w:val='Tall'/><w:pPr>" + tall +
        "</w:pPr></w:style></w:styles>";
    const auto opened = readDocumentFile(DocumentFormat::Docx, opc::write(word));
    auto document = opened.document;
    for (int pass = 0; pass < 2; ++pass) {
        ASSERT_EQ(document.paragraphs.size(), 3u);
        for (std::size_t n = 0; n < 3; ++n)
            EXPECT_EQ(document.paragraphs[n].lineHeight, (LineHeight{LineRule::Exactly, 8000})) << n;
        // Set by the style, so still following it.
        EXPECT_FALSE(document.paragraphs[2].direct & LineSpacingField);
        document = parseDocx(serializeDocx(document)).document;
    }
    // Only the last section is too short for its line; that is said once.
    EXPECT_EQ(std::ranges::count(opened.warnings, std::string(tallLineWarning)), 1);
    word["word/document.xml"].replace(word["word/document.xml"].find("w:h='7900'"), 10, "w:h='16838'");
    EXPECT_EQ(std::ranges::count(readDocumentFile(DocumentFormat::Docx, opc::write(word)).warnings,
                                 std::string(tallLineWarning)), 0);
}
TEST(Docx, IndentsAndJustificationBothWays) {
    const auto word = wordDocument(
        "<w:p><w:pPr><w:ind w:left='720' w:hanging='360' w:right='1440'/><w:jc w:val='both'/>"
        "</w:pPr><w:r><w:t>hanging</w:t></w:r></w:p>"
        "<w:p><w:pPr><w:ind w:start='0' w:firstLine='480' w:end='240'/><w:jc w:val='distribute'/>"
        "</w:pPr><w:r><w:t>first</w:t></w:r></w:p>"
        "<w:p><w:pPr><w:ind w:left='-200'/></w:pPr><w:r><w:t>margin</w:t></w:r></w:p>");
    const auto imported = parseDocx(opc::write(word));
    const auto &p = imported.document.paragraphs;
    ASSERT_EQ(p.size(), 3u);
    EXPECT_EQ(p[0].indentLeft, 36);
    EXPECT_EQ(p[0].indentFirstLine, -18);
    EXPECT_EQ(p[0].indentRight, 72);
    EXPECT_EQ(p[0].alignment, Alignment::Justify);
    EXPECT_EQ(p[1].indentFirstLine, 24);
    EXPECT_EQ(p[1].indentRight, 12);
    EXPECT_EQ(p[1].alignment, Alignment::Justify);
    EXPECT_EQ(p[2].indentLeft, 0);
    auto warned = [&](const char *text) {
        return std::any_of(imported.warnings.begin(), imported.warnings.end(),
                           [&](const auto &w) { return w.find(text) != std::string::npos; });
    };
    EXPECT_TRUE(warned("Distributed"));
    EXPECT_TRUE(warned("page margin"));
    EXPECT_FALSE(warned("not preserved"));
    const auto back = parseDocx(serializeDocx(imported.document));
    for (std::size_t n = 0; n < 3; ++n) {
        EXPECT_EQ(back.document.paragraphs[n].indentLeft, p[n].indentLeft) << n;
        EXPECT_EQ(back.document.paragraphs[n].indentFirstLine, p[n].indentFirstLine) << n;
        EXPECT_EQ(back.document.paragraphs[n].indentRight, p[n].indentRight) << n;
        EXPECT_EQ(back.document.paragraphs[n].alignment, p[n].alignment) << n;
    }
    const auto xml = opc::read(serializeDocx(imported.document)).at("word/document.xml");
    EXPECT_NE(xml.find("w:hanging=\"360\""), std::string::npos);
    EXPECT_NE(xml.find("w:val=\"both\""), std::string::npos);
}

TEST(Docx, WordListIndentsComeFromTheirLevel) {
    auto parts = wordDocument(
        "<w:p><w:pPr><w:numPr><w:ilvl w:val='0'/><w:numId w:val='9'/></w:numPr></w:pPr>"
        "<w:r><w:t>one</w:t></w:r></w:p>"
        "<w:p><w:pPr><w:numPr><w:ilvl w:val='1'/><w:numId w:val='9'/></w:numPr></w:pPr>"
        "<w:r><w:t>nested</w:t></w:r></w:p>");
    parts["word/numbering.xml"] =
        "<w:numbering xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/main'>"
        "<w:abstractNum w:abstractNumId='0'>"
        "<w:lvl w:ilvl='0'><w:start w:val='1'/><w:numFmt w:val='bullet'/><w:lvlText w:val='•'/>"
        "<w:pPr><w:ind w:left='720' w:hanging='360'/></w:pPr></w:lvl>"
        "<w:lvl w:ilvl='1'><w:start w:val='1'/><w:numFmt w:val='bullet'/><w:lvlText w:val='o'/>"
        "<w:pPr><w:ind w:left='1440' w:hanging='360'/></w:pPr></w:lvl></w:abstractNum>"
        "<w:num w:numId='9'><w:abstractNumId w:val='0'/></w:num></w:numbering>";
    const auto imported = parseDocx(opc::write(parts));
    const auto &p = imported.document.paragraphs;
    ASSERT_EQ(p.size(), 2u);
    EXPECT_EQ(p[0].list, ListKind::Bullet);
    EXPECT_EQ(p[0].indentLeft, 18); // bullet at 18 pt, text at 36 pt, as in Word
    EXPECT_EQ(p[0].indentFirstLine, 0);
    EXPECT_EQ(p[1].indentLeft, 54); // the nested level shows indented
    for (const auto &w : imported.warnings)
        EXPECT_EQ(w.find("approximated"), std::string::npos) << w;
    const auto xml = opc::read(serializeDocx(imported.document)).at("word/document.xml");
    EXPECT_NE(xml.find("w:left=\"720\" w:hanging=\"360\""), std::string::npos);
    EXPECT_NE(xml.find("w:left=\"1440\" w:hanging=\"360\""), std::string::npos);
}

TEST(Docx, StrictOpenXmlLengthsWithUnits) {
    // Word's "Strict Open XML" writes universal measures instead of twips.
    const auto word = wordDocument(
        "<w:p><w:pPr><w:spacing w:before='6pt' w:after='0pt' w:line='13.8pt' w:lineRule='auto'/>"
        "<w:ind w:start='0.5in' w:hanging='18pt' w:end='1.27cm'/></w:pPr>"
        "<w:r><w:rPr><w:sz w:val='14pt'/></w:rPr><w:t>strict</w:t></w:r></w:p>"
        "<w:sectPr><w:pgSz w:w='595.3pt' w:h='841.9pt'/></w:sectPr>");
    const auto imported = parseDocx(opc::write(word));
    const auto &p = imported.document.paragraphs[0];
    EXPECT_EQ(p.spaceBefore, 6);
    EXPECT_NEAR(p.lineSpacing, 1.15, 0.001); // 240ths of a line, written as 13.8pt
    EXPECT_EQ(p.indentLeft, 36);
    EXPECT_EQ(p.indentFirstLine, -18);
    EXPECT_NEAR(p.indentRight, 36, 0.01);
    EXPECT_EQ(p.runs[0].style.size, 14);
    EXPECT_NEAR(imported.document.page.width, 595.3, 0.01);
    EXPECT_THROW(parseDocx(opc::write(
                     wordDocument("<w:p><w:pPr><w:ind w:start='3furlongs'/></w:pPr></w:p>"))),
                 std::runtime_error);
}
TEST(Docx, WordHeadingStylesAndThemeColoursSurviveARoundTrip) {
    auto parts = opc::read(serializeDocx(Document{}));
    parts["word/styles.xml"] =
        "<w:styles xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/main'>"
        "<w:style w:type='paragraph' w:default='1' w:styleId='Normal'><w:name w:val='Normal'/>"
        "<w:rPr><w:rFonts w:ascii='Aptos'/><w:sz w:val='24'/></w:rPr></w:style>"
        "<w:style w:type='paragraph' w:styleId='Heading1'><w:name w:val='heading 1'/>"
        "<w:basedOn w:val='Normal'/><w:pPr><w:spacing w:before='360' w:after='80'/></w:pPr>"
        "<w:rPr><w:rFonts w:ascii='Aptos Display'/><w:color w:val='0F4761' "
        "w:themeColor='accent1' w:themeShade='BF'/><w:sz w:val='40'/></w:rPr></w:style>"
        "</w:styles>";
    parts["word/document.xml"] =
        "<w:document "
        "xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/main'><w:body>"
        "<w:p><w:pPr><w:pStyle w:val='Heading1'/></w:pPr><w:r><w:t>Heading</w:t></w:r></w:p>"
        "<w:p><w:r><w:rPr><w:color w:val='E97132' w:themeColor='accent2'/></w:rPr>"
        "<w:t>body</w:t></w:r></w:p></w:body></w:document>";
    const auto imported = parseDocx(opc::write(parts));
    EXPECT_TRUE(std::none_of(imported.warnings.begin(), imported.warnings.end(),
                             [](const auto &w) { return w.find("Theme colors") != w.npos; }));
    const auto &document = imported.document;
    // Word's definitions replace Wordforge's built-in ones.
    const auto *heading = document.styles.find("Heading1");
    ASSERT_NE(heading, nullptr);
    EXPECT_EQ(heading->character.family, "Aptos Display");
    EXPECT_EQ(heading->character.size, 20);
    // Wordforge's Heading 1 is bold; Word's is not.
    EXPECT_FALSE(resolveStyle(document.styles, "Heading1").character.bold);
    ASSERT_TRUE(heading->character.theme);
    EXPECT_EQ(heading->character.theme->index, themeColorIndex("accent1"));
    EXPECT_EQ(heading->character.theme->shade, 0xbf);
    EXPECT_EQ(heading->paragraph.spaceBefore, 18);
    EXPECT_EQ(document.styles.find("Normal")->character.family, "Aptos");
    const auto &headingRun = document.paragraphs[0].runs.front();
    EXPECT_EQ(headingRun.style.color, 0xff0f4761u);
    EXPECT_EQ(headingRun.direct, 0);
    const auto &bodyRun = document.paragraphs[1].runs.front();
    EXPECT_EQ(bodyRun.style.theme.index, themeColorIndex("accent2"));
    EXPECT_EQ(bodyRun.style.theme.shade, -1);

    // Saved again: the style and the run name their theme colours.
    const auto saved = opc::read(serializeDocx(document));
    const auto &styles = saved.at("word/styles.xml");
    EXPECT_NE(styles.find("w:themeColor=\"accent1\" w:themeShade=\"BF\""), std::string::npos);
    EXPECT_NE(styles.find("Aptos Display"), std::string::npos);
    EXPECT_NE(saved.at("word/document.xml").find("w:themeColor=\"accent2\""), std::string::npos);
    const auto again = parseDocx(serializeDocx(document)).document;
    EXPECT_EQ(again.paragraphs[1].runs.front().style.theme, bodyRun.style.theme);
    EXPECT_EQ(*again.styles.find("Heading1"), *heading);

    // A colour changed in Wordforge drops the theme reference.
    auto changed = document;
    changed.paragraphs.edit(1).runs.front().style.color = 0xff00aa00;
    changed.paragraphs.edit(1).runs.front().direct |= ColorField;
    const auto plain = opc::read(serializeDocx(changed)).at("word/document.xml");
    EXPECT_EQ(plain.find("accent2"), std::string::npos);
    EXPECT_NE(plain.find("00AA00"), std::string::npos);
}
TEST(Docx, HyperlinksBothWays) {
    auto parts = opc::read(serializeDocx(Document{}));
    parts["word/_rels/document.xml.rels"] =
        "<Relationships xmlns='http://schemas.openxmlformats.org/package/2006/relationships'>"
        "<Relationship Id='rId9' Type='http://schemas.openxmlformats.org/officeDocument/2006/"
        "relationships/hyperlink' Target='https://example.com/page?a=1&amp;b=2' "
        "TargetMode='External'/><Relationship Id='rId8' Type='http://schemas.openxmlformats.org/"
        "officeDocument/2006/relationships/hyperlink' Target='javascript:alert(1)' "
        "TargetMode='External'/><Relationship Id='styles' Type='http://schemas.openxmlformats.org/"
        "officeDocument/2006/relationships/styles' Target='styles.xml'/></Relationships>";
    parts["word/document.xml"] =
        "<w:document xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/main' "
        "xmlns:r='http://schemas.openxmlformats.org/officeDocument/2006/relationships'><w:body>"
        "<w:p><w:r><w:t xml:space='preserve'>Go to </w:t></w:r><w:hyperlink r:id='rId9'>"
        "<w:r><w:t>the</w:t></w:r><w:r><w:rPr><w:b/></w:rPr><w:t xml:space='preserve'> page"
        "</w:t></w:r></w:hyperlink><w:r><w:t xml:space='preserve'> or </w:t></w:r>"
        "<w:hyperlink w:anchor='Intro'><w:r><w:t>intro</w:t></w:r></w:hyperlink>"
        "<w:hyperlink r:id='rId8'><w:r><w:t>bad</w:t></w:r></w:hyperlink></w:p>"
        "</w:body></w:document>";
    const auto imported = parseDocx(opc::write(parts));
    const auto &runs = imported.document.paragraphs[0].runs;
    std::map<std::u16string, std::string> links;
    for (const auto &run : runs)
        links[run.text()] = run.link;
    EXPECT_EQ(links[u"Go to "], "");
    EXPECT_EQ(links[u"the"], "https://example.com/page?a=1&b=2");
    EXPECT_EQ(links[u" page"], "https://example.com/page?a=1&b=2");
    EXPECT_EQ(links[u"intro"], "#Intro");
    EXPECT_EQ(links[u"bad"], ""); // unsafe targets keep their text only
    EXPECT_TRUE(std::any_of(imported.warnings.begin(), imported.warnings.end(),
                            [](const auto &w) { return w.find("link targets") != w.npos; }));
    // Saved: one w:hyperlink holding both runs of the first link, an External relationship.
    const auto saved = opc::read(serializeDocx(imported.document));
    const auto &document = saved.at("word/document.xml");
    const auto first = document.find("<w:hyperlink r:id=\"link1\"");
    ASSERT_NE(first, std::string::npos);
    EXPECT_EQ(document.find("<w:hyperlink r:id=", first + 1), std::string::npos);
    EXPECT_NE(document.find("w:anchor=\"Intro\""), std::string::npos);
    const auto &relationships = saved.at("word/_rels/document.xml.rels");
    EXPECT_NE(relationships.find("Target=\"https://example.com/page?a=1&amp;b=2\" "
                                 "TargetMode=\"External\""),
              std::string::npos);
    const auto again = parseDocx(serializeDocx(imported.document)).document;
    EXPECT_EQ(again.paragraphs[0].runs, imported.document.paragraphs[0].runs);
}
TEST(Docx, EndnotesRoundTripAndImportFromWord) {
    Editor e;
    e.replace(u"Claim");
    e.insertFootnote(u"A footnote.");
    e.replace(u" and more");
    e.insertFootnote(u"First endnote & source.", true);
    e.insertFootnote(u"Second endnote.", true);
    const auto parts = opc::read(serializeDocx(e.document));
    ASSERT_TRUE(parts.contains("word/endnotes.xml"));
    pugi::xml_document notes;
    ASSERT_TRUE(notes.load_string(parts.at("word/endnotes.xml").c_str()));
    EXPECT_EQ(notes.select_nodes("//w:endnote").size(), 4u); // two separators + two notes
    EXPECT_EQ(notes.select_nodes("//w:endnoteRef").size(), 2u);
    EXPECT_NE(parts.at("word/_rels/document.xml.rels").find("relationships/endnotes"),
              std::string::npos);
    EXPECT_NE(parts.at("[Content_Types].xml").find("endnotes+xml"), std::string::npos);
    pugi::xml_document body;
    ASSERT_TRUE(body.load_string(parts.at("word/document.xml").c_str()));
    EXPECT_EQ(body.select_nodes("//w:endnoteReference").size(), 2u);
    EXPECT_EQ(body.select_nodes("//w:footnoteReference").size(), 1u);
    const auto imported = parseDocx(opc::write(parts));
    EXPECT_TRUE(imported.warnings.empty());
    std::vector<std::pair<bool, std::u16string>> found;
    for (const auto &run : imported.document.paragraphs[0].runs)
        if (const auto *note = run.note())
            found.emplace_back(note->endnote, imported.document.footnote(note->id)->text);
    const std::vector<std::pair<bool, std::u16string>> expected{
        {false, u"A footnote."}, {true, u"First endnote & source."}, {true, u"Second endnote."}};
    EXPECT_EQ(found, expected);
}
TEST(Docx, FieldsAndTablesOfContentsBothWays) {
    auto parts = opc::read(serializeDocx(Document{}));
    auto r = [](const std::string &inner) { return "<w:r>" + inner + "</w:r>"; };
    auto fld = [&](const char *type) {
        return r(std::string("<w:fldChar w:fldCharType='") + type + "'/>");
    };
    auto instr = [&](const char *text) {
        return r(std::string("<w:instrText xml:space='preserve'>") + text + "</w:instrText>");
    };
    auto entry = [&](const char *anchor, const char *text, const char *page) {
        return std::string("<w:p><w:hyperlink w:anchor='") + anchor + "'>" +
               r(std::string("<w:t>") + text + "</w:t>") + r("<w:tab/>") + fld("begin") +
               instr(" PAGEREF _Toc1 \\h ") + fld("separate") +
               r(std::string("<w:t>") + page + "</w:t>") + fld("end") + "</w:hyperlink>";
    };
    parts["word/document.xml"] =
        "<w:document "
        "xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/main'><w:body>" +
        std::string("<w:p>") + fld("begin") + instr(" TOC \\o \"1-3\" \\h \\z \\u ") +
        fld("separate") + entry("_Toc1", "One", "1").substr(5) + "</w:p>" +
        entry("_Toc2", "Two", "2") + fld("end") + "</w:p>" +
        "<w:p><w:r><w:t xml:space='preserve'>Page </w:t></w:r><w:fldSimple w:instr=' PAGE '>"
        "<w:r><w:t>4</w:t></w:r></w:fldSimple></w:p></w:body></w:document>";
    const auto imported = parseDocx(opc::write(parts));
    const auto &document = imported.document;
    EXPECT_TRUE(std::none_of(imported.warnings.begin(), imported.warnings.end(), [](const auto &w) {
        return w.find("fldChar") != w.npos || w.find("instrText") != w.npos;
    }));
    ASSERT_EQ(document.fields.size(), 4u);
    std::vector<std::string> instructions;
    for (const auto &field : document.fields)
        instructions.push_back(field.instruction);
    EXPECT_EQ(instructions[0], "TOC \\o \"1-3\" \\h \\z \\u");
    EXPECT_EQ(instructions[1], "PAGEREF _Toc1 \\h");
    EXPECT_EQ(instructions[3], "PAGE");
    EXPECT_EQ(document.paragraphs[0].text(), u"One\t1");
    EXPECT_EQ(document.paragraphs[1].text(), u"Two\t2");
    const auto toc = document.resolve(document.fields[0].end);
    ASSERT_TRUE(toc);
    EXPECT_EQ(toc->paragraph, 1u);
    // Saved and read again: the same fields over the same text, links intact.
    const auto saved = serializeDocx(document);
    const auto xml = opc::read(saved).at("word/document.xml");
    EXPECT_NE(xml.find("TOC \\o"), std::string::npos);
    const auto again = parseDocx(saved).document;
    ASSERT_EQ(again.fields.size(), 4u);
    for (std::size_t i = 0; i < 4; ++i) {
        EXPECT_EQ(again.fields[i].instruction, document.fields[i].instruction);
        EXPECT_EQ(again.resolve(again.fields[i].start), document.resolve(document.fields[i].start));
        EXPECT_EQ(again.resolve(again.fields[i].end), document.resolve(document.fields[i].end));
    }
    EXPECT_EQ(again.paragraphs[0].runs.back().link, "#_Toc1");
    EXPECT_NO_THROW(validateDocument(again));
}
TEST(Docx, SectionsWithOrientationAndColumnsBothWays) {
    Editor e;
    e.replace(u"Portrait");
    e.insertSectionBreak(false);
    e.selection = {{1, 0}, {1, 0}};
    e.replace(u"Landscape in two columns");
    auto page = e.sectionPage();
    std::swap(page.width, page.height);
    page.columns = 2;
    page.columnGap = 18;
    e.setPage(page);
    e.insertSectionBreak(true);
    e.selection = {{2, 0}, {2, 0}};
    e.replace(u"Continuous, one column");
    auto last = e.sectionPage(); // landscape, from the section it was split from
    last.columns = 1;
    e.setPage(last);
    const auto parts = opc::read(serializeDocx(e.document));
    pugi::xml_document body;
    ASSERT_TRUE(body.load_string(parts.at("word/document.xml").c_str()));
    EXPECT_EQ(body.select_nodes("//w:p/w:pPr/w:sectPr").size(), 2u);
    EXPECT_EQ(body.select_nodes("//w:sectPr/w:cols[@w:num='2']").size(), 1u);
    EXPECT_EQ(body.select_nodes("//w:sectPr/w:pgSz[@w:orient='landscape']").size(), 2u);
    // The third section starts continuously: its own (body) sectPr says so.
    EXPECT_EQ(body.select_nodes("/w:document/w:body/w:sectPr/w:type[@w:val='continuous']").size(),
              1u);
    const auto imported = parseDocx(opc::write(parts));
    const auto &paragraphs = imported.document.paragraphs;
    ASSERT_EQ(paragraphs.size(), 3u);
    ASSERT_TRUE(paragraphs[0].sectionBreak && paragraphs[1].sectionBreak);
    EXPECT_FALSE(paragraphs[0].sectionBreak->continuous);
    EXPECT_TRUE(paragraphs[1].sectionBreak->continuous);
    EXPECT_EQ(paragraphs[1].sectionBreak->page.columns, 2u);
    EXPECT_EQ(paragraphs[1].sectionBreak->page.columnGap, 18);
    EXPECT_GT(paragraphs[1].sectionBreak->page.width, paragraphs[1].sectionBreak->page.height);
    EXPECT_LT(paragraphs[0].sectionBreak->page.width, paragraphs[0].sectionBreak->page.height);
    EXPECT_FALSE(paragraphs[2].sectionBreak);
    EXPECT_GT(imported.document.page.width, imported.document.page.height);
    for (const auto &warning : imported.warnings)
        EXPECT_EQ(warning.find("Section"), std::string::npos) << warning;
}
TEST(Docx, AppliesWordTableStylesToCellShadingTextAndSpacing) {
    // A style like Word's "Grid Table 4": blue header row with white bold text, banded
    // rows, grey borders and no space after cell paragraphs; based on a style that sets
    // the space after.
    const std::string styles =
        "<w:style w:type='table' w:styleId='Base'><w:name w:val='Base'/>"
        "<w:pPr><w:spacing w:after='120'/></w:pPr></w:style>"
        "<w:style w:type='table' w:styleId='GridTable4'><w:name w:val='Grid Table 4'/>"
        "<w:basedOn w:val='Base'/><w:pPr><w:spacing w:after='0' w:line='240' "
        "w:lineRule='auto'/></w:pPr>"
        "<w:tblPr><w:tblStyleRowBandSize w:val='1'/><w:tblBorders>"
        "<w:top w:val='single' w:sz='4' w:color='8EAADB'/><w:bottom w:val='single' w:sz='4' "
        "w:color='8EAADB'/><w:insideH w:val='single' w:sz='4' w:color='8EAADB'/></w:tblBorders>"
        "</w:tblPr>"
        "<w:tblStylePr w:type='firstRow'><w:rPr><w:b/><w:color w:val='FFFFFF'/></w:rPr>"
        "<w:tcPr><w:shd w:val='clear' w:color='auto' w:fill='4472C4'/></w:tcPr></w:tblStylePr>"
        "<w:tblStylePr w:type='band1Horz'><w:tcPr><w:shd w:val='clear' w:color='auto' "
        "w:fill='D9E2F3'/></w:tcPr></w:tblStylePr>"
        "<w:tblStylePr w:type='firstCol'><w:rPr><w:i/></w:rPr></w:tblStylePr></w:style>"
        "<w:style w:type='table' w:default='1' w:styleId='TableNormal'>"
        "<w:name w:val='Normal Table'/></w:style>";
    auto row = [](const char *a, const char *b) {
        return std::string("<w:tr>") + cell(a) + cell(b) + "</w:tr>";
    };
    const auto body =
        "<w:tbl><w:tblPr><w:tblStyle w:val='GridTable4'/><w:tblLook w:firstRow='1' "
        "w:lastRow='0' w:firstColumn='0' w:lastColumn='0' w:noHBand='0' w:noVBand='1'/>"
        "</w:tblPr><w:tblGrid><w:gridCol w:w='3000'/><w:gridCol w:w='3000'/></w:tblGrid>" +
        row("Site", "Value") + row("North", "8") + row("Mill", "7") +
        "<w:tr>" + cell("Delta", "<w:tcPr><w:shd w:val='clear' w:fill='FFEEDD'/></w:tcPr>") +
        cell("6") + "</w:tr></w:tbl>"
        "<w:p/><w:tbl><w:tblPr><w:tblLook w:val='04A0'/></w:tblPr><w:tr>" + cell("plain") +
        "</w:tr></w:tbl>";
    auto parts = wordDocument(body);
    auto &styleXml = parts["word/styles.xml"];
    styleXml.insert(styleXml.rfind("</w:styles>"), styles);
    const auto imported = parseDocx(opc::write(parts));
    EXPECT_TRUE(imported.warnings.empty()) << imported.warnings.front();
    const auto &document = imported.document;
    ASSERT_EQ(document.tables.size(), 2u);
    const auto &table = document.tables[0];
    EXPECT_EQ(table.fillAt(0, 0), 0xff4472c4u); // header row
    EXPECT_EQ(table.fillAt(0, 1), 0xff4472c4u);
    EXPECT_EQ(table.fillAt(1, 0), 0xffd9e2f3u); // first band
    EXPECT_EQ(table.fillAt(2, 1), 0u);          // second band
    EXPECT_EQ(table.fillAt(3, 0), 0xffffeeddu); // the cell's own shading wins
    EXPECT_EQ(table.fillAt(3, 1), 0xffd9e2f3u);
    EXPECT_DOUBLE_EQ(table.border.width, 0.5);
    EXPECT_EQ(table.border.color, 0xff8eaadbu);
    // The default table style has no borders, so neither does a table without a style.
    EXPECT_DOUBLE_EQ(document.tables[1].border.width, 0);
    auto at = [&](std::size_t row, std::size_t column) -> const Paragraph & {
        for (const auto &p : document.paragraphs)
            if (p.cell && p.cell->tableId == table.id && p.cell->row == row &&
                p.cell->column == column)
                return p;
        throw std::runtime_error("missing cell");
    };
    EXPECT_TRUE(at(0, 0).runs[0].style.bold);
    EXPECT_EQ(at(0, 0).runs[0].style.color, 0xffffffffu);
    EXPECT_FALSE(at(1, 0).runs[0].style.bold);
    EXPECT_FALSE(at(1, 0).runs[0].style.italic); // firstColumn is off in tblLook
    EXPECT_DOUBLE_EQ(at(1, 0).spaceAfter, 0);
    // Saved as direct formatting, it survives a round trip.
    const auto again = parseDocx(serializeDocx(document)).document;
    EXPECT_EQ(again.tables[0].fillAt(0, 0), 0xff4472c4u);
    EXPECT_EQ(again.tables[0].fillAt(1, 1), 0xffd9e2f3u);
    for (const auto &p : again.paragraphs)
        if (p.cell && p.cell->tableId == again.tables[0].id && p.cell->row == 0) {
            EXPECT_TRUE(p.runs[0].style.bold);
            EXPECT_EQ(p.runs[0].style.color, 0xffffffffu);
        }
}
TEST(Docx, KeepsWordStyleDefaultsWithoutWarningAndSavesThemBack) {
    // What Word writes into every document: kerning and ligatures in the defaults, outline
    // levels on headings, a document grid without a type, and in some styles spacing
    // options Wordforge doesn't show yet.
    auto parts = wordDocument(
        "<w:p><w:pPr><w:pStyle w:val='Chapter'/></w:pPr><w:r><w:t>Title</w:t></w:r></w:p>"
        "<w:p><w:r><w:t>Body</w:t></w:r></w:p>"
        "<w:sectPr><w:pgSz w:w='11906' w:h='16838'/><w:pgMar w:top='1440' w:right='1440' "
        "w:bottom='1440' w:left='1440'/><w:docGrid w:linePitch='360'/></w:sectPr>");
    auto &styles = parts["word/styles.xml"];
    const auto open = styles.find('>', styles.find("<w:styles")) ;
    styles.insert(open, " xmlns:mc='http://schemas.openxmlformats.org/markup-compatibility/2006' "
                        "xmlns:w14='http://schemas.microsoft.com/office/word/2010/wordml' "
                        "mc:Ignorable='w14'");
    const auto defaults = styles.find("</w:rPr>", styles.find("<w:rPrDefault>"));
    ASSERT_NE(defaults, std::string::npos);
    styles.insert(defaults, "<w:kern w:val='2'/><w14:ligatures w14:val='standardContextual'/>");
    styles.insert(styles.rfind("</w:styles>"),
                  "<w:style w:type='paragraph' w:styleId='Chapter'><w:name w:val='Chapter'/>"
                  "<w:pPr><w:keepNext/><w:spacing w:before='240'/><w:outlineLvl w:val='0'/>"
                  "</w:pPr><w:rPr><w:b/><w:kern w:val='32'/><w:sz w:val='32'/></w:rPr></w:style>"
                  "<w:style w:type='paragraph' w:styleId='ListParagraph'><w:name w:val='List "
                  "Paragraph'/><w:pPr><w:ind w:left='720'/><w:contextualSpacing/></w:pPr></w:style>");
    const auto imported = parseDocx(opc::write(parts));
    EXPECT_TRUE(imported.warnings.empty()) << imported.warnings.front();
    // Saved back into the same styles, in schema order and with their namespaces.
    const auto saved = opc::read(serializeDocx(imported.document));
    EXPECT_FALSE(saved.contains("wordforge/style-properties.xml"));
    pugi::xml_document out;
    ASSERT_TRUE(out.load_string(saved.at("word/styles.xml").c_str()));
    const auto root = out.document_element();
    EXPECT_STREQ(root.attribute("mc:Ignorable").value(), "w14");
    EXPECT_STREQ(root.attribute("xmlns:w14").value(),
                 "http://schemas.microsoft.com/office/word/2010/wordml");
    const auto rPrDefault = root.child("w:docDefaults").child("w:rPrDefault").child("w:rPr");
    EXPECT_STREQ(rPrDefault.child("w:kern").attribute("w:val").value(), "2");
    EXPECT_STREQ(rPrDefault.child("w14:ligatures").attribute("w14:val").value(),
                 "standardContextual");
    EXPECT_STREQ(rPrDefault.last_child().name(), "w14:ligatures");
    auto style = [&](const char *id) {
        for (auto node : root.children("w:style"))
            if (std::string_view(node.attribute("w:styleId").value()) == id)
                return node;
        return pugi::xml_node{};
    };
    const auto heading = style("Chapter");
    ASSERT_TRUE(heading);
    EXPECT_STREQ(heading.child("w:pPr").child("w:outlineLvl").attribute("w:val").value(), "0");
    // kern comes before sz in a run's properties.
    const auto headingRun = heading.child("w:rPr");
    EXPECT_TRUE(headingRun.child("w:kern"));
    bool kernFirst = false;
    for (auto node : headingRun.children()) {
        if (std::string_view(node.name()) == "w:kern")
            kernFirst = true;
        if (std::string_view(node.name()) == "w:sz") {
            EXPECT_TRUE(kernFirst);
            break;
        }
    }
    // A style that wasn't saved (List Paragraph is unused) takes its properties with it;
    // the rest survive a second round trip.
    const auto again = parseDocx(opc::write(saved));
    EXPECT_TRUE(again.warnings.empty()) << again.warnings.front();
    const auto twice = opc::read(serializeDocx(again.document));
    EXPECT_NE(twice.at("word/styles.xml").find("w:outlineLvl"), std::string::npos);
    EXPECT_NE(twice.at("word/styles.xml").find("w14:ligatures"), std::string::npos);
}
TEST(Docx, WarnsAboutKeptStyleOptionsThatAreNotShown) {
    auto parts = wordDocument("<w:p><w:pPr><w:pStyle w:val='ListParagraph'/></w:pPr><w:r>"
                              "<w:t>item</w:t></w:r></w:p>");
    auto &styles = parts["word/styles.xml"];
    styles.insert(styles.rfind("</w:styles>"),
                  "<w:style w:type='paragraph' w:styleId='ListParagraph'><w:name w:val='List "
                  "Paragraph'/><w:pPr><w:mirrorIndents/></w:pPr><w:rPr><w:emboss/>"
                  "</w:rPr></w:style>");
    const auto imported = parseDocx(opc::write(parts));
    EXPECT_EQ(imported.warnings,
              (std::vector<std::string>{
                  "Some paragraph options are kept but not shown: mirrorIndents",
                  "Some character options are kept but not shown: emboss"}));
    const auto saved = opc::read(serializeDocx(imported.document));
    EXPECT_NE(saved.at("word/styles.xml").find("<w:mirrorIndents"), std::string::npos);
    // A direct (not style) option is still dropped with the old warning.
    const auto direct = parseDocx(opc::write(wordDocument(
        "<w:p><w:pPr><w:mirrorIndents/></w:pPr><w:r><w:t>x</w:t></w:r></w:p>")));
    EXPECT_EQ(direct.warnings, (std::vector<std::string>{
                                   "Some paragraph options are not supported: mirrorIndents"}));
}
TEST(Docx, ReadsShowsAndSavesContextualAndCharacterSpacing) {
    auto parts = wordDocument(
        "<w:p><w:pPr><w:pStyle w:val='ListParagraph'/></w:pPr><w:r><w:t>one</w:t></w:r></w:p>"
        "<w:p><w:pPr><w:pStyle w:val='ListParagraph'/></w:pPr><w:r><w:t>two</w:t></w:r></w:p>"
        "<w:p><w:pPr><w:contextualSpacing w:val='0'/></w:pPr><w:r><w:rPr><w:spacing "
        "w:val='-10'/></w:rPr><w:t>three</w:t></w:r></w:p>");
    auto &styles = parts["word/styles.xml"];
    styles.insert(styles.rfind("</w:styles>"),
                  "<w:style w:type='paragraph' w:styleId='ListParagraph'><w:name w:val='List "
                  "Paragraph'/><w:pPr><w:spacing w:after='200'/><w:ind w:left='720'/>"
                  "<w:contextualSpacing/></w:pPr><w:rPr><w:spacing w:val='40'/></w:rPr></w:style>");
    const auto imported = parseDocx(opc::write(parts));
    EXPECT_TRUE(imported.warnings.empty()) << imported.warnings.front();
    auto check = [](const Document &d) {
        ASSERT_EQ(d.paragraphs.size(), 3u);
        EXPECT_TRUE(d.paragraphs[0].contextualSpacing);
        EXPECT_EQ(d.paragraphs[0].direct & ContextualSpacingField, 0);
        EXPECT_DOUBLE_EQ(d.paragraphs[0].runs[0].style.spacing, 2);
        EXPECT_FALSE(d.paragraphs[2].contextualSpacing);
        EXPECT_NE(d.paragraphs[2].direct & ContextualSpacingField, 0);
        EXPECT_DOUBLE_EQ(d.paragraphs[2].runs[0].style.spacing, -0.5);
        const auto style = resolveStyle(d.styles, "ListParagraph");
        EXPECT_TRUE(style.paragraph.contextualSpacing);
        EXPECT_DOUBLE_EQ(style.character.spacing, 2);
    };
    check(imported.document);
    const auto saved = opc::read(serializeDocx(imported.document));
    pugi::xml_document body, out;
    ASSERT_TRUE(body.load_string(saved.at("word/document.xml").c_str()));
    ASSERT_TRUE(out.load_string(saved.at("word/styles.xml").c_str()));
    // Schema order: w:contextualSpacing after w:ind, w:spacing (in a run) before w:sz.
    auto before = [](pugi::xml_node parent, const char *first, const char *second) {
        int a = -1, b = -1, n = 0;
        for (auto node : parent.children()) {
            if (std::string_view(node.name()) == first) a = n;
            if (std::string_view(node.name()) == second) b = n;
            ++n;
        }
        return a >= 0 && b >= 0 && a < b;
    };
    const auto ppr = body.select_node("//w:body/w:p[3]/w:pPr").node();
    EXPECT_STREQ(ppr.child("w:contextualSpacing").attribute("w:val").value(), "0");
    EXPECT_TRUE(before(ppr, "w:ind", "w:contextualSpacing"));
    EXPECT_TRUE(before(ppr, "w:contextualSpacing", "w:jc"));
    EXPECT_FALSE(body.select_node("//w:body/w:p[1]/w:pPr/w:contextualSpacing"));
    const auto rpr = body.select_node("//w:body/w:p[3]/w:r/w:rPr").node();
    EXPECT_STREQ(rpr.child("w:spacing").attribute("w:val").value(), "-10");
    EXPECT_TRUE(before(rpr, "w:spacing", "w:sz"));
    const auto list = out.select_node("//w:style[@w:styleId='ListParagraph']").node();
    EXPECT_STREQ(list.child("w:pPr").child("w:contextualSpacing").attribute("w:val").value(), "1");
    EXPECT_TRUE(before(list.child("w:pPr"), "w:ind", "w:contextualSpacing"));
    EXPECT_STREQ(list.child("w:rPr").child("w:spacing").attribute("w:val").value(), "40");
    check(parseDocx(opc::write(saved)).document);
}
TEST(Docx, ReadsWordListLevelsLabelsBulletsAndRestarts) {
    auto item = [](const char *num, const char *level, const char *text) {
        return std::string("<w:p><w:pPr><w:numPr><w:ilvl w:val='") + level +
               "'/><w:numId w:val='" + num + "'/></w:numPr></w:pPr><w:r><w:t>" + text +
               "</w:t></w:r></w:p>";
    };
    auto parts = wordDocument(item("1", "0", "one") + item("1", "1", "sub") +
                              item("1", "1", "sub2") + item("1", "0", "two") +
                              item("2", "0", "restart") + item("3", "0", "bullet") +
                              "<w:p><w:r><w:t>body</w:t></w:r></w:p>" + item("1", "0", "three"));
    parts["word/numbering.xml"] =
        "<w:numbering xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/main'>"
        "<w:abstractNum w:abstractNumId='0'><w:multiLevelType w:val='hybridMultilevel'/>"
        "<w:lvl w:ilvl='0'><w:start w:val='1'/><w:numFmt w:val='decimal'/>"
        "<w:lvlText w:val='%1)'/><w:lvlJc w:val='left'/><w:pPr><w:ind w:left='720' "
        "w:hanging='360'/></w:pPr></w:lvl>"
        "<w:lvl w:ilvl='1'><w:start w:val='1'/><w:numFmt w:val='lowerLetter'/>"
        "<w:lvlText w:val='%2)'/><w:lvlJc w:val='left'/><w:pPr><w:ind w:left='1440' "
        "w:hanging='360'/></w:pPr></w:lvl></w:abstractNum>"
        "<w:abstractNum w:abstractNumId='1'><w:lvl w:ilvl='0'><w:start w:val='1'/>"
        "<w:numFmt w:val='bullet'/><w:lvlText w:val='\xef\x82\xb7'/><w:lvlJc w:val='left'/>"
        "<w:pPr><w:ind w:left='720' w:hanging='360'/></w:pPr><w:rPr><w:rFonts "
        "w:ascii='Symbol' w:hAnsi='Symbol' w:hint='default'/></w:rPr></w:lvl></w:abstractNum>"
        "<w:num w:numId='1'><w:abstractNumId w:val='0'/></w:num>"
        "<w:num w:numId='2'><w:abstractNumId w:val='0'/><w:lvlOverride w:ilvl='0'>"
        "<w:startOverride w:val='5'/></w:lvlOverride></w:num>"
        "<w:num w:numId='3'><w:abstractNumId w:val='1'/></w:num></w:numbering>";
    const auto imported = parseDocx(opc::write(parts));
    EXPECT_TRUE(imported.warnings.empty()) << imported.warnings.front();
    auto labels = [](const Document &d) {
        ListNumbering numbering(d.lists);
        std::vector<std::u16string> result;
        for (const auto &p : d.paragraphs)
            result.push_back(numbering.next(p.list, p.listId, p.listLevel, 0));
        return result;
    };
    const std::vector<std::u16string> expected{u"1)", u"a)", u"b)", u"2)", u"5)",
                                               u"•", u"", u"3)"};
    EXPECT_EQ(labels(imported.document), expected);
    EXPECT_EQ(imported.document.paragraphs[1].listLevel, 1);
    EXPECT_EQ(imported.document.paragraphs[5].list, ListKind::Bullet);
    // Saved and opened again: the same lists, levels and labels.
    const auto saved = opc::read(serializeDocx(imported.document));
    pugi::xml_document numbering;
    ASSERT_TRUE(numbering.load_string(saved.at("word/numbering.xml").c_str()));
    // Every abstract list comes before the first instance.
    bool instance = false;
    for (auto node : numbering.document_element().children()) {
        if (std::string_view(node.name()) == "w:num")
            instance = true;
        else
            EXPECT_FALSE(instance) << node.name();
    }
    const auto again = parseDocx(opc::write(saved));
    EXPECT_TRUE(again.warnings.empty()) << again.warnings.front();
    EXPECT_EQ(labels(again.document), expected);
}
TEST(Docx, WarnsOnlyForListOptionsThatAreApproximated) {
    auto parts = wordDocument(
        "<w:p><w:pPr><w:numPr><w:ilvl w:val='0'/><w:numId w:val='1'/></w:numPr></w:pPr>"
        "<w:r><w:t>x</w:t></w:r></w:p>");
    parts["word/numbering.xml"] =
        "<w:numbering xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/main'>"
        "<w:abstractNum w:abstractNumId='0'><w:lvl w:ilvl='0'><w:start w:val='1'/>"
        "<w:numFmt w:val='ordinal'/><w:lvlText w:val='%1'/><w:lvlJc w:val='right'/>"
        "<w:suff w:val='space'/></w:lvl></w:abstractNum>"
        "<w:num w:numId='1'><w:abstractNumId w:val='0'/></w:num></w:numbering>";
    const auto imported = parseDocx(opc::write(parts));
    EXPECT_EQ(imported.warnings,
              (std::vector<std::string>{"Some list options are approximated: number style ordinal",
                                        "Some list options are approximated: number alignment",
                                        "Some list options are approximated: number spacing"}));
}

TEST(Bookmarks, WordRangesAndPlacesRoundTripWithWordNames) {
    // A range inside one paragraph, a place, a range across paragraphs whose start and end
    // sit between blocks, a repeated name and an unnamed start.
    const auto imported = parseDocx(opc::write(wordDocument(
        "<w:p><w:r><w:t xml:space='preserve'>The </w:t></w:r><w:bookmarkStart w:id='1' "
        "w:name='_Toc1'/><w:r><w:t>heading</w:t></w:r><w:bookmarkEnd w:id='1'/>"
        "<w:bookmarkStart w:id='2' w:name='_GoBack'/><w:bookmarkEnd w:id='2'/></w:p>"
        "<w:bookmarkStart w:id='3' w:name='span'/>"
        "<w:p><w:r><w:t>one</w:t></w:r></w:p><w:p><w:r><w:t>two</w:t></w:r></w:p>"
        "<w:bookmarkEnd w:id='3'/>"
        "<w:p><w:bookmarkStart w:id='4' w:name='span'/><w:r><w:t>x</w:t></w:r>"
        "<w:bookmarkEnd w:id='4'/><w:bookmarkStart w:id='5'/><w:bookmarkEnd w:id='5'/></w:p>")));
    const auto &document = imported.document;
    ASSERT_EQ(document.bookmarks.size(), 3u);
    auto position = [&](const Anchor &anchor) { return *document.resolve(anchor); };
    EXPECT_EQ(document.bookmarks[0].name, "_Toc1");
    EXPECT_EQ(position(document.bookmarks[0].anchor), (Position{0, 4}));
    ASSERT_TRUE(document.bookmarks[0].end);
    EXPECT_EQ(position(*document.bookmarks[0].end), (Position{0, 11}));
    EXPECT_EQ(document.bookmarks[1].name, "_GoBack");
    EXPECT_FALSE(document.bookmarks[1].end);
    EXPECT_EQ(position(document.bookmarks[1].anchor), (Position{0, 11}));
    EXPECT_EQ(document.bookmarks[2].name, "span");
    EXPECT_EQ(position(document.bookmarks[2].anchor), (Position{1, 0}));
    ASSERT_TRUE(document.bookmarks[2].end);
    EXPECT_EQ(position(*document.bookmarks[2].end), (Position{2, 3}));
    EXPECT_EQ(imported.warnings, (std::vector<std::string>{
                                     "Bookmarks without a name or a place in the text were left out."}));

    // Saved and read again: the same names, places and ranges.
    const auto again = parseDocx(serializeDocx(document));
    EXPECT_TRUE(again.warnings.empty());
    ASSERT_EQ(again.document.bookmarks.size(), 3u);
    for (std::size_t i = 0; i < 3; ++i) {
        const auto &a = document.bookmarks[i], &b = again.document.bookmarks[i];
        EXPECT_EQ(a.name, b.name);
        EXPECT_EQ(position(a.anchor), *again.document.resolve(b.anchor));
        ASSERT_EQ(a.end.has_value(), b.end.has_value());
        if (a.end)
            EXPECT_EQ(position(*a.end), *again.document.resolve(*b.end));
    }

    // Typing inside a range grows it; the range is kept in WFG19.
    Editor editor;
    editor.document = document;
    editor.selection = {{0, 6}, {0, 6}};
    editor.replace(u"--");
    EXPECT_EQ(editor.document.resolve(*editor.document.bookmarks[0].end), (Position{0, 13}));
    const auto native = serializeNative(editor.document);
    EXPECT_NE(native.find("version=\"19\""), std::string::npos);
    EXPECT_EQ(parseNative(native).bookmarks, editor.document.bookmarks);
    // Going to a range selects it.
    ASSERT_TRUE(editor.goToBookmark(editor.document.bookmarks[0].id));
    EXPECT_EQ(editor.selection.anchor, (Position{0, 4}));
    EXPECT_EQ(editor.selection.focus, (Position{0, 13}));
}
TEST(Bookmarks, NamesWordWouldRejectAreRenamedWithTheirLinks) {
    Editor editor;
    editor.replace(u"first\nsecond");
    editor.addBookmark("my chapter");
    editor.selection = {{0, 0}, {0, 0}};
    editor.addBookmark("2nd");
    editor.addBookmark("my_chapter");
    // A link to the renamed bookmark follows it.
    editor.selection = {{0, 0}, {0, 5}};
    editor.setLink("#2nd");
    const auto saved = serializeDocx(editor.document);
    const auto parts = opc::read(saved);
    const auto &xml = parts.at("word/document.xml");
    EXPECT_NE(xml.find("w:name=\"my_chapter_2\""), std::string::npos);
    EXPECT_NE(xml.find("w:name=\"B2nd\""), std::string::npos);
    EXPECT_NE(xml.find("w:anchor=\"B2nd\""), std::string::npos);
    const auto imported = parseDocx(saved);
    ASSERT_EQ(imported.document.bookmarks.size(), 3u);
    EXPECT_TRUE(imported.warnings.empty());
    // Without ranges, the file keeps its earlier version.
    EXPECT_EQ(serializeNative(editor.document).find("version=\"19\""), std::string::npos);
}
TEST(FirstPage, WordFirstPageHeadersRoundTrip) {
    const std::string rels =
        "<Relationship Id='rH' Type='http://schemas.openxmlformats.org/officeDocument/2006/"
        "relationships/header' Target='header1.xml'/>"
        "<Relationship Id='rF' Type='http://schemas.openxmlformats.org/officeDocument/2006/"
        "relationships/header' Target='header2.xml'/>"
        "<Relationship Id='rG' Type='http://schemas.openxmlformats.org/officeDocument/2006/"
        "relationships/footer' Target='footer1.xml'/>";
    auto section = [](bool titlePage) {
        return std::string("<w:p><w:r><w:t>body</w:t></w:r></w:p><w:sectPr>"
                           "<w:headerReference w:type='default' r:id='rH'/>"
                           "<w:headerReference w:type='first' r:id='rF'/>"
                           "<w:footerReference w:type='first' r:id='rG'/>") +
               (titlePage ? "<w:titlePg/>" : "") + "</w:sectPr>";
    };
    const std::string ns =
        " xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/main'";
    auto parts = wordDocument(section(true), rels);
    parts["word/header1.xml"] = "<w:hdr" + ns + "><w:p><w:r><w:t>Running</w:t></w:r></w:p></w:hdr>";
    parts["word/header2.xml"] = "<w:hdr" + ns + "><w:p><w:r><w:t>Title</w:t></w:r></w:p></w:hdr>";
    parts["word/footer1.xml"] = "<w:ftr" + ns +
                                "><w:p><w:pPr><w:jc w:val='center'/></w:pPr><w:r><w:t>Cover"
                                "</w:t></w:r></w:p></w:ftr>";
    const auto imported = parseDocx(opc::write(parts));
    EXPECT_TRUE(imported.warnings.empty());
    const auto &page = imported.document.page;
    EXPECT_TRUE(page.differentFirstPage);
    EXPECT_EQ(page.header.left, u"Running");
    EXPECT_EQ(page.firstHeader.left, u"Title");
    EXPECT_EQ(page.firstFooter.center, u"Cover");
    EXPECT_EQ(page.band(true, true, 1), &page.firstHeader);
    EXPECT_EQ(page.band(false, true, 1), &page.firstFooter);
    EXPECT_EQ(page.band(true, false, 2), &page.header);

    const auto saved = opc::read(serializeDocx(imported.document));
    EXPECT_NE(saved.at("word/headerFirst.xml").find("Title"), std::string::npos);
    EXPECT_NE(saved.at("word/footerFirst.xml").find("Cover"), std::string::npos);
    const auto again = parseDocx(opc::write(saved)).document.page;
    EXPECT_EQ(again.firstHeader, page.firstHeader);
    EXPECT_EQ(again.firstFooter, page.firstFooter);
    EXPECT_TRUE(again.differentFirstPage);

    // Without a title page, Word ignores the first-page parts.
    auto plain = wordDocument(section(false), rels);
    for (auto name : {"word/header1.xml", "word/header2.xml", "word/footer1.xml"})
        plain[name] = parts[name];
    const auto ignored = parseDocx(opc::write(plain));
    EXPECT_TRUE(ignored.warnings.empty());
    EXPECT_FALSE(ignored.document.page.differentFirstPage);
    EXPECT_TRUE(ignored.document.page.firstHeader.empty());
    EXPECT_TRUE(ignored.document.page.firstFooter.empty());
}
TEST(EvenPages, WordEvenPageHeadersAndTheSwitchRoundTrip) {
    const std::string rels =
        "<Relationship Id='rH' Type='http://schemas.openxmlformats.org/officeDocument/2006/"
        "relationships/header' Target='header1.xml'/>"
        "<Relationship Id='rE' Type='http://schemas.openxmlformats.org/officeDocument/2006/"
        "relationships/header' Target='header2.xml'/>"
        "<Relationship Id='rS' Type='http://schemas.openxmlformats.org/officeDocument/2006/"
        "relationships/settings' Target='settings.xml'/>";
    auto parts = wordDocument("<w:p><w:r><w:t>body</w:t></w:r></w:p><w:sectPr>"
                              "<w:headerReference w:type='default' r:id='rH'/>"
                              "<w:headerReference w:type='even' r:id='rE'/></w:sectPr>",
                              rels);
    const std::string ns =
        " xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/main'";
    parts["word/header1.xml"] = "<w:hdr" + ns + "><w:p><w:r><w:t>Odd</w:t></w:r></w:p></w:hdr>";
    parts["word/header2.xml"] = "<w:hdr" + ns + "><w:p><w:r><w:t>Even</w:t></w:r></w:p></w:hdr>";
    parts["word/settings.xml"] = "<w:settings" + ns +
                                 "><w:zoom w:percent='100'/><w:evenAndOddHeaders/>"
                                 "<w:defaultTabStop w:val='720'/></w:settings>";
    auto &types = parts["[Content_Types].xml"];
    types.insert(types.rfind("</Types>"),
                 "<Override PartName='/word/settings.xml' ContentType='application/"
                 "vnd.openxmlformats-officedocument.wordprocessingml.settings+xml'/>");
    const auto imported = parseDocx(opc::write(parts));
    EXPECT_TRUE(imported.warnings.empty());
    const auto &page = imported.document.page;
    EXPECT_TRUE(page.differentOddEven);
    EXPECT_EQ(page.header.left, u"Odd");
    EXPECT_EQ(page.evenHeader.left, u"Even");
    EXPECT_TRUE(page.evenFooter.empty());
    EXPECT_EQ(page.band(true, true, 1), &page.header);
    EXPECT_EQ(page.band(true, false, 2), &page.evenHeader);
    EXPECT_EQ(page.band(false, false, 2), &page.evenFooter);

    auto saved = opc::read(serializeDocx(imported.document));
    EXPECT_NE(saved.at("word/document.xml").find("w:type=\"even\""), std::string::npos);
    EXPECT_NE(saved.at("word/settings.xml").find("evenAndOddHeaders"), std::string::npos);
    const auto again = parseDocx(opc::write(saved));
    EXPECT_EQ(again.document.page.evenHeader.left, u"Even");
    EXPECT_TRUE(again.document.page.differentOddEven);

    // Turning the switch off removes it from the kept settings.
    Editor editor;
    editor.document = imported.document;
    auto off = editor.sectionPage();
    off.differentOddEven = false;
    editor.setPage(off);
    saved = opc::read(serializeDocx(editor.document));
    EXPECT_EQ(saved.at("word/settings.xml").find("evenAndOddHeaders"), std::string::npos);
    EXPECT_EQ(saved.at("word/document.xml").find("w:type=\"even\""), std::string::npos);
    EXPECT_NE(saved.at("word/settings.xml").find("defaultTabStop"), std::string::npos);

    // A new document with even-page headers gets its own settings part; WFG19 keeps them.
    Document fresh;
    fresh.page.differentOddEven = true;
    fresh.page.evenFooter.center = u"{PAGE}";
    saved = opc::read(serializeDocx(fresh));
    ASSERT_TRUE(saved.contains("word/settings.xml"));
    EXPECT_NE(saved.at("word/settings.xml").find("evenAndOddHeaders"), std::string::npos);
    EXPECT_EQ(parseDocx(opc::write(saved)).document.page.evenFooter.center, u"{PAGE}");
    const auto native = serializeNative(fresh);
    EXPECT_NE(native.find("version=\"19\""), std::string::npos);
    EXPECT_EQ(parseNative(native).page, fresh.page);
    EXPECT_EQ(serializeNative(Document{}).find("version=\"19\""), std::string::npos);
}

TEST(CellBorders, WordCellAndStyleBordersShowSideBySideAndRoundTrip) {
    // A style with a top and bottom rule and a line under its header row, plus a cell
    // with its own thick left side.
    auto parts = wordDocument(
        "<w:tbl><w:tblPr><w:tblStyle w:val='Rules'/><w:tblLook w:firstRow='1'/></w:tblPr>"
        "<w:tblGrid><w:gridCol w:w='2000'/><w:gridCol w:w='2000'/></w:tblGrid>"
        "<w:tr><w:tc><w:p><w:r><w:t>h1</w:t></w:r></w:p></w:tc>"
        "<w:tc><w:p><w:r><w:t>h2</w:t></w:r></w:p></w:tc></w:tr>"
        "<w:tr><w:tc><w:p><w:r><w:t>a</w:t></w:r></w:p></w:tc>"
        "<w:tc><w:tcPr><w:tcBorders><w:left w:val='single' w:sz='24' w:color='FF0000'/>"
        "</w:tcBorders></w:tcPr><w:p><w:r><w:t>b</w:t></w:r></w:p></w:tc></w:tr>"
        "<w:tr><w:tc><w:p><w:r><w:t>c</w:t></w:r></w:p></w:tc>"
        "<w:tc><w:p><w:r><w:t>d</w:t></w:r></w:p></w:tc></w:tr></w:tbl><w:p/>");
    auto &styles = parts["word/styles.xml"];
    styles.insert(styles.rfind("</w:styles>"),
                  "<w:style w:type='table' w:styleId='Rules'><w:name w:val='Rules'/>"
                  "<w:tblPr><w:tblBorders><w:top w:val='single' w:sz='12' w:color='000000'/>"
                  "<w:bottom w:val='single' w:sz='12' w:color='000000'/></w:tblBorders></w:tblPr>"
                  "<w:tblStylePr w:type='firstRow'><w:tcPr><w:tcBorders><w:bottom w:val='single' "
                  "w:sz='4' w:color='000000'/></w:tcBorders></w:tcPr></w:tblStylePr></w:style>");
    const auto imported = parseDocx(opc::write(parts));
    EXPECT_TRUE(imported.warnings.empty());
    ASSERT_EQ(imported.document.tables.size(), 1u);
    const auto &table = imported.document.tables[0];
    const TableBorder rule{1.5, 0xff000000}, thin{0.5, 0xff000000}, red{3, 0xffff0000};
    EXPECT_EQ(table.border.width, 0); // most sides have no line
    for (std::size_t c = 0; c < 2; ++c) {
        EXPECT_EQ(table.borderAt(0, c, CellSide::Top), rule);
        EXPECT_EQ(table.borderAt(0, c, CellSide::Bottom), thin);
        EXPECT_EQ(table.borderAt(1, c, CellSide::Top), thin); // the same line, shared
        EXPECT_EQ(table.borderAt(1, c, CellSide::Bottom).width, 0);
        EXPECT_EQ(table.borderAt(2, c, CellSide::Bottom), rule);
    }
    EXPECT_EQ(table.borderAt(1, 1, CellSide::Left), red);
    EXPECT_EQ(table.borderAt(1, 0, CellSide::Right), red); // shared with its neighbour
    EXPECT_EQ(table.borderAt(0, 0, CellSide::Right).width, 0);

    // Saved: the table has no lines, each cell's own sides are tcBorders; read again alike.
    const auto saved = serializeDocx(imported.document);
    const auto again = parseDocx(saved);
    EXPECT_TRUE(again.warnings.empty());
    ASSERT_EQ(again.document.tables.size(), 1u);
    for (std::size_t r = 0; r < 3; ++r)
        for (std::size_t c = 0; c < 2; ++c)
            for (int side = 0; side < 4; ++side)
                EXPECT_EQ(again.document.tables[0].borderAt(r, c, static_cast<CellSide>(side)),
                          table.borderAt(r, c, static_cast<CellSide>(side)))
                    << r << "," << c << "," << side;
    pugi::xml_document body;
    ASSERT_TRUE(body.load_string(opc::read(saved).at("word/document.xml").c_str()));
    // Cells with sides of their own: both header cells, the red one, both last-row cells.
    EXPECT_EQ(body.select_nodes("//w:tcBorders").size(), 5u);

    // Cell borders need WFG19, but imported Word geometry also needs WFG22:
    // zero vertical padding, 5.4 pt horizontal padding and no native 24 pt minimum.
    EXPECT_EQ(table.padding, (CellPadding{0, 5.4, 0, 5.4}));
    EXPECT_DOUBLE_EQ(table.minimumRowHeight, 0);
    const auto native = serializeNative(imported.document);
    EXPECT_NE(opc::read(native).at("document.xml").find("version=\"22\""), std::string::npos);
    EXPECT_EQ(parseNative(native).tables, imported.document.tables);
}

TEST(PageMargins, WordUnequalMarginsRoundTrip) {
    // Word 2003's default: 1 in top and bottom, 1.25 in left and right; a negative top
    // margin keeps its distance and its meaning, that a tall header does not move the text.
    const auto imported = parseDocx(opc::write(wordDocument(
        "<w:p><w:r><w:t>body</w:t></w:r></w:p><w:sectPr><w:pgSz w:w='12240' w:h='15840'/>"
        "<w:pgMar w:top='-1440' w:bottom='1080' w:left='1800' w:right='1700' w:header='720' "
        "w:footer='720' w:gutter='0'/></w:sectPr>")));
    EXPECT_TRUE(imported.warnings.empty());
    const auto &page = imported.document.page;
    EXPECT_DOUBLE_EQ(page.marginTop, 72);
    EXPECT_DOUBLE_EQ(page.marginBottom, 54);
    EXPECT_DOUBLE_EQ(page.marginLeft, 90);
    EXPECT_DOUBLE_EQ(page.marginRight, 85);
    EXPECT_DOUBLE_EQ(page.contentWidth(), 612 - 175);

    const auto saved = opc::read(serializeDocx(imported.document));
    const auto &xml = saved.at("word/document.xml");
    EXPECT_NE(xml.find("w:top=\"-1440\""), std::string::npos);
    EXPECT_NE(xml.find("w:left=\"1800\""), std::string::npos);
    EXPECT_NE(xml.find("w:right=\"1700\""), std::string::npos);
    // Kept though there is no header or footer to place.
    EXPECT_NE(xml.find("w:header=\"720\""), std::string::npos);
    EXPECT_NE(xml.find("w:footer=\"720\""), std::string::npos);
    const auto again = parseDocx(opc::write(saved)).document.page;
    EXPECT_EQ(again, page);
}

TEST(Capitals, WordCapsAndSmallCapsRoundTrip) {
    const auto imported = parseDocx(opc::write(wordDocument(
        "<w:p><w:r><w:rPr><w:caps/></w:rPr><w:t>a</w:t></w:r>"
        "<w:r><w:rPr><w:smallCaps/></w:rPr><w:t>b</w:t></w:r>"
        "<w:r><w:rPr><w:caps w:val='0'/></w:rPr><w:t>c</w:t></w:r></w:p>")));
    EXPECT_TRUE(imported.warnings.empty());
    const auto &runs = imported.document.paragraphs[0].runs;
    ASSERT_EQ(runs.size(), 3u);
    EXPECT_TRUE(runs[0].style.caps);
    EXPECT_FALSE(runs[0].style.smallCaps);
    EXPECT_TRUE(runs[1].style.smallCaps);
    EXPECT_FALSE(runs[2].style.caps);

    const auto saved = opc::read(serializeDocx(imported.document));
    const auto &xml = saved.at("word/document.xml");
    EXPECT_NE(xml.find("<w:caps w:val=\"1\""), std::string::npos);
    EXPECT_NE(xml.find("<w:smallCaps w:val=\"1\""), std::string::npos);
    // Written in schema order: after italic, before strikethrough.
    EXPECT_LT(xml.find("<w:iCs"), xml.find("<w:caps"));
    EXPECT_LT(xml.find("<w:caps"), xml.find("<w:strike"));
    const auto again = parseDocx(opc::write(saved)).document.paragraphs[0].runs;
    ASSERT_EQ(again.size(), runs.size());
    for (std::size_t i = 0; i < runs.size(); ++i)
        EXPECT_EQ(again[i].style, runs[i].style) << i;
}
TEST(Capitals, StylesWithCapsAreReadNotKept) {
    auto parts = wordDocument(
        "<w:p><w:pPr><w:pStyle w:val='Shout'/></w:pPr><w:r><w:t>loud</w:t></w:r></w:p>");
    parts["word/styles.xml"] =
        "<w:styles xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/main'>"
        "<w:style w:type='paragraph' w:styleId='Shout'><w:name w:val='Shout'/>"
        "<w:rPr><w:caps/></w:rPr></w:style></w:styles>";
    const auto imported = parseDocx(opc::write(parts));
    EXPECT_TRUE(imported.warnings.empty());
    EXPECT_TRUE(imported.document.paragraphs[0].runs[0].style.caps);
    const auto saved = opc::read(serializeDocx(imported.document));
    const auto &styles = saved.at("word/styles.xml");
    const auto shout = styles.find("w:styleId=\"Shout\"");
    ASSERT_NE(shout, std::string::npos);
    EXPECT_NE(styles.find("<w:caps", shout), std::string::npos);
    EXPECT_TRUE(parseDocx(opc::write(saved)).document.paragraphs[0].runs[0].style.caps);
}
TEST(Underlines, WordUnderlineStylesRoundTrip) {
    auto run = [](const char *value, const char *text) {
        return std::string("<w:r><w:rPr><w:u w:val='") + value + "'/></w:rPr><w:t>" + text +
               "</w:t></w:r>";
    };
    const auto imported = parseDocx(opc::write(wordDocument(
        "<w:p>" + run("double", "a") + run("thick", "b") + run("dotted", "c") +
        run("dashLongHeavy", "d") + run("wave", "e") + run("single", "f") + run("none", "g") +
        "</w:p>")));
    EXPECT_TRUE(imported.warnings.empty());
    const auto &runs = imported.document.paragraphs[0].runs;
    ASSERT_EQ(runs.size(), 7u);
    const UnderlineStyle expected[] = {UnderlineStyle::Double, UnderlineStyle::Thick,
                                       UnderlineStyle::Dotted, UnderlineStyle::Dashed,
                                       UnderlineStyle::Wavy,   UnderlineStyle::Single};
    for (std::size_t i = 0; i < 6; ++i) {
        EXPECT_TRUE(runs[i].style.underline) << i;
        EXPECT_EQ(runs[i].style.underlineStyle, expected[i]) << i;
    }
    EXPECT_FALSE(runs[6].style.underline);
    EXPECT_EQ(runs[6].style.underlineStyle, UnderlineStyle::Single);

    const auto saved = opc::read(serializeDocx(imported.document));
    const auto &xml = saved.at("word/document.xml");
    for (const char *name : {"double", "thick", "dotted", "dash", "wave"})
        EXPECT_NE(xml.find(std::string("w:val=\"") + name + "\""), std::string::npos) << name;
    const auto again = parseDocx(opc::write(saved)).document.paragraphs[0].runs;
    ASSERT_EQ(again.size(), runs.size());
    for (std::size_t i = 0; i < runs.size(); ++i)
        EXPECT_EQ(again[i].style, runs[i].style) << i;

    // Patterns Wordforge doesn't draw are approximated, with a warning.
    const auto dotDash = parseDocx(opc::write(wordDocument("<w:p>" + run("dotDash", "x") +
                                                           run("words", "y") + "</w:p>")));
    EXPECT_FALSE(dotDash.warnings.empty());
    EXPECT_EQ(dotDash.document.paragraphs[0].runs[0].style.underlineStyle, UnderlineStyle::Dashed);
    EXPECT_EQ(dotDash.document.paragraphs[0].runs[1].style.underlineStyle, UnderlineStyle::Single);
}


TEST(Docx, TableGeometryInheritanceAndRoundTrip) {
    auto parts = opc::read(serializeDocx(Document{}));
    auto &styles = parts["word/styles.xml"];
    styles.insert(styles.rfind("</w:styles>"),
        "<w:style w:type='table' w:styleId='BaseGeometry'><w:tblPr><w:tblCellMar>"
        "<w:left w:w='160' w:type='dxa'/><w:right w:w='180' w:type='dxa'/>"
        "</w:tblCellMar></w:tblPr><w:tcPr><w:vAlign w:val='center'/></w:tcPr></w:style>"
        "<w:style w:type='table' w:styleId='Geometry'><w:basedOn w:val='BaseGeometry'/>"
        "<w:tblPr><w:tblCellMar><w:top w:w='40' w:type='dxa'/></w:tblCellMar></w:tblPr>"
        "<w:tblStylePr w:type='firstRow'><w:tcPr><w:tcMar>"
        "<w:top w:w='100' w:type='dxa'/><w:bottom w:w='60' w:type='dxa'/>"
        "</w:tcMar><w:vAlign w:val='bottom'/></w:tcPr>"
        "</w:tblStylePr></w:style>");
    parts["word/document.xml"] =
        "<w:document xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/main'><w:body>"
        "<w:tbl><w:tblPr><w:tblStyle w:val='Geometry'/><w:tblLook w:firstRow='1'/>"
        "<w:tblCellMar><w:top w:w='0' w:type='dxa'/></w:tblCellMar></w:tblPr>"
        "<w:tr><w:trPr><w:trHeight w:val='600' w:hRule='exact'/></w:trPr>"
        "<w:tc><w:tcPr><w:tcMar><w:left w:w='0' w:type='dxa'/></w:tcMar>"
        "<w:vAlign w:val='top'/></w:tcPr><w:p/></w:tc><w:tc><w:p/></w:tc></w:tr>"
        "<w:tr><w:trPr><w:trHeight w:val='400'/></w:trPr><w:tc><w:p/></w:tc><w:tc><w:p/></w:tc></w:tr>"
        "<w:tr><w:trPr><w:trHeight w:val='0' w:hRule='auto'/></w:trPr>"
        "<w:tc><w:p/></w:tc><w:tc><w:p/></w:tc></w:tr></w:tbl></w:body></w:document>";
    const auto imported = parseDocx(opc::write(parts));
    ASSERT_TRUE(imported.warnings.empty());
    const auto &table = imported.document.tables.at(0);
    EXPECT_EQ(table.padding, (CellPadding{0, 9, 0, 8}));
    EXPECT_DOUBLE_EQ(table.minimumRowHeight, 0);
    EXPECT_EQ(table.paddingAt(0, 0), (CellPadding{0, 9, 3, 0}));
    EXPECT_EQ(table.paddingAt(0, 1), (CellPadding{0, 9, 3, 8}));
    EXPECT_EQ(table.alignmentAt(0, 0), CellVerticalAlignment::Top);
    EXPECT_EQ(table.alignmentAt(0, 1), CellVerticalAlignment::Bottom);
    EXPECT_EQ(table.alignmentAt(1, 0), CellVerticalAlignment::Center);
    ASSERT_EQ(table.rowHeights.size(), 3u);
    EXPECT_EQ(table.rowHeights[0], (RowHeight{RowHeightRule::Exact, 30}));
    EXPECT_EQ(table.rowHeights[1], (RowHeight{RowHeightRule::AtLeast, 20}));
    EXPECT_EQ(table.rowHeights[2], (RowHeight{RowHeightRule::Auto, 0}));
    const auto again = parseDocx(serializeDocx(imported.document));
    EXPECT_TRUE(again.warnings.empty());
    const auto &back = again.document.tables.at(0);
    EXPECT_EQ(back.padding, table.padding);
    EXPECT_EQ(back.rowHeights, table.rowHeights);
    for (std::size_t r = 0; r < table.rows; ++r)
        for (std::size_t c = 0; c < table.columns; ++c) {
            EXPECT_EQ(back.paddingAt(r, c), table.paddingAt(r, c));
            EXPECT_EQ(back.alignmentAt(r, c), table.alignmentAt(r, c));
        }
}

TEST(Docx, TableGeometryWordDefaultsAndUnsupportedValues) {
    auto parts = opc::read(serializeDocx(Document{}));
    parts["word/document.xml"] =
        "<w:document xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/main'><w:body>"
        "<w:tbl><w:tblPr><w:tblCellMar><w:left w:w='100' w:type='pct'/></w:tblCellMar></w:tblPr>"
        "<w:tr><w:trPr><w:trHeight w:val='100' w:hRule='unknown'/></w:trPr>"
        "<w:tc><w:tcPr><w:vAlign w:val='both'/></w:tcPr><w:p/></w:tc></w:tr>"
        "</w:tbl></w:body></w:document>";
    const auto imported = parseDocx(opc::write(parts));
    const auto &table = imported.document.tables.at(0);
    EXPECT_EQ(table.paddingAt(0, 0), (CellPadding{0, 5.4, 0, 5.4}));
    EXPECT_EQ(table.alignmentAt(0, 0), CellVerticalAlignment::Top);
    EXPECT_DOUBLE_EQ(table.minimumRowHeight, 0);
    EXPECT_GE(imported.warnings.size(), 3u);
}

TEST(Docx, NativeTableGeometryDefaultsExportExplicitly) {
    Editor editor;
    editor.insertTable(1, 1);
    const auto imported = parseDocx(serializeDocx(editor.document));
    const auto &table = imported.document.tables.at(0);
    EXPECT_EQ(table.paddingAt(0, 0), CellPadding{});
    ASSERT_EQ(table.rowHeights.size(), 1u);
    EXPECT_EQ(table.rowHeights[0], (RowHeight{RowHeightRule::AtLeast, 24}));
}


TEST(Docx, CustomPaddingKeepsCellTopOverrideSeparateFromRowPlacement) {
    // Geometry from the Word-created custom-padding fixture. Word's rendered row
    // placement must not be encoded by replacing the other cell's stored padding.
    const auto imported = parseDocx(opc::write(wordDocument(
        "<w:tbl><w:tblPr><w:tblCellMar>"
        "<w:top w:w='120' w:type='dxa'/><w:left w:w='240' w:type='dxa'/>"
        "<w:bottom w:w='200' w:type='dxa'/><w:right w:w='360' w:type='dxa'/>"
        "</w:tblCellMar></w:tblPr><w:tr><w:tc><w:p/></w:tc>"
        "<w:tc><w:tcPr><w:tcMar><w:top w:w='300' w:type='dxa'/></w:tcMar>"
        "</w:tcPr><w:p/></w:tc></w:tr><w:tr><w:tc><w:p/></w:tc>"
        "<w:tc><w:p/></w:tc></w:tr></w:tbl><w:p/>")));
    ASSERT_TRUE(imported.warnings.empty());
    const auto &table = imported.document.tables.at(0);
    EXPECT_EQ(table.padding, (CellPadding{6, 18, 10, 12}));
    EXPECT_EQ(table.paddingAt(0, 0), table.padding);
    EXPECT_EQ(table.paddingAt(0, 1), (CellPadding{15, 18, 10, 12}));
    EXPECT_EQ(table.paddingAt(1, 0), table.padding);
    EXPECT_EQ(table.paddingAt(1, 1), table.padding);
    const auto again = parseDocx(serializeDocx(imported.document));
    ASSERT_TRUE(again.warnings.empty());
    const auto &back = again.document.tables.at(0);
    EXPECT_EQ(back.padding, table.padding);
    EXPECT_EQ(back.cellFormats, table.cellFormats);
}

TEST(Docx, RowPaginationImportsBooleanValuesAndOnlyContiguousHeaders) {
    const auto imported = parseDocx(opc::write(wordDocument(
        "<w:tbl>"
        "<w:tr><w:trPr><w:cantSplit/><w:tblHeader/></w:trPr><w:tc><w:p/></w:tc></w:tr>"
        "<w:tr><w:trPr><w:cantSplit w:val='off'/><w:tblHeader w:val='1'/></w:trPr><w:tc><w:p/></w:tc></w:tr>"
        "<w:tr><w:trPr><w:cantSplit w:val='true'/><w:tblHeader w:val='false'/></w:trPr><w:tc><w:p/></w:tc></w:tr>"
        "<w:tr><w:trPr><w:tblHeader/></w:trPr><w:tc><w:p/></w:tc></w:tr>"
        "</w:tbl><w:p/>")));
    EXPECT_TRUE(imported.warnings.empty());
    const auto &table = imported.document.tables.at(0);
    EXPECT_EQ(table.rowCantSplit, (std::vector<bool>{true, false, true, false}));
    EXPECT_EQ(table.headerRows, 2u);
    const auto parts = opc::read(serializeDocx(imported.document));
    pugi::xml_document xml;
    ASSERT_TRUE(xml.load_string(parts.at("word/document.xml").c_str()));
    EXPECT_EQ(xml.select_nodes("//w:trPr/w:cantSplit").size(), 2u);
    EXPECT_EQ(xml.select_nodes("//w:trPr/w:tblHeader").size(), 2u);
    const auto back = parseDocx(serializeDocx(imported.document));
    EXPECT_EQ(back.document.tables[0].rowCantSplit, table.rowCantSplit);
    EXPECT_EQ(back.document.tables[0].headerRows, table.headerRows);
}

TEST(Docx, DefaultRowsExportWithoutSplitProhibitionOrHeaders) {
    Editor e;
    e.insertTable(2, 1);
    const auto xml = opc::read(serializeDocx(e.document)).at("word/document.xml");
    EXPECT_EQ(xml.find("cantSplit"), std::string::npos);
    EXPECT_EQ(xml.find("tblHeader"), std::string::npos);
    const auto back = parseDocx(serializeDocx(e.document));
    EXPECT_TRUE(back.document.tables[0].rowCantSplit.empty());
    EXPECT_EQ(back.document.tables[0].headerRows, 0u);
}

TEST(Docx, UnsupportedBodyNoEditRoundTripKeepsExactSourcePackage) {
    auto parts = wordDocument("<w:p><w:r><w:t>editable</w:t></w:r>"
        "<w:customXml w:element='kept'><w:r><w:t>opaque</w:t></w:r></w:customXml></w:p>");
    parts["vendor/opaque.bin"] = std::string("opaque\0bytes", 12);
    const auto bytes = opc::write(parts);
    const auto imported = parseDocx(bytes);
    ASSERT_FALSE(imported.warnings.empty());
    EXPECT_EQ(serializeDocx(imported.document), bytes);
}

TEST(Docx, UnsupportedSourceRejectsEditsAndNativeLossButUndoRestoresExactExport) {
    const auto bytes = opc::write(wordDocument("<w:p><w:r><w:t>editable</w:t></w:r>"
        "<w:customXml w:element='kept'><w:r><w:t>opaque</w:t></w:r></w:customXml></w:p>"));
    auto imported = parseDocx(bytes);
    ASSERT_FALSE(imported.warnings.empty());
    Editor e;
    e.reset(imported.document);
    e.replace(u"changed\n"); // structural edits remain outside the safe text-span slice
    EXPECT_THROW(serializeDocx(e.document), std::runtime_error);
    EXPECT_THROW(serializeNative(e.document), std::runtime_error);
    ASSERT_TRUE(e.undo());
    EXPECT_EQ(serializeDocx(e.document), bytes);
    EXPECT_THROW(serializeNative(e.document), std::runtime_error);
    ASSERT_TRUE(e.redo());
    EXPECT_THROW(serializeDocx(e.document), std::runtime_error);
}

TEST(Docx, OriginalSourceGuardChecksContentBeyondTextAndRevisionNumbers) {
    const auto bytes = opc::write(wordDocument("<w:p><w:r><w:t>editable</w:t></w:r>"
        "<w:customXml w:element='opaque'/></w:p>"));
    const auto imported = parseDocx(bytes);
    ASSERT_FALSE(imported.warnings.empty());
    auto reject = [&](auto change) {
        auto copy = imported.document;
        change(copy);
        copy.revision = imported.document.revision; // a revision stamp is not evidence
        EXPECT_THROW(serializeDocx(copy), std::exception);
    };
    reject([](Document &d) { d.page.marginLeft += 1; });
    reject([](Document &d) { d.trackChanges = !d.trackChanges; });
    reject([](Document &d) { d.styles.find("Normal")->name = "Renamed"; });
    reject([](Document &d) { d.paragraphs.edit(0).spaceBefore += 1; });
    reject([](Document &d) { d.paragraphs.edit(0).runs[0].link = "https://example.com/new"; });
    reject([](Document &d) { d.preserved = std::make_shared<const PreservedPackage>(); });
    Editor e;
    e.reset(imported.document);
    e.replace(u"new\nparagraph"); // allocate an ID; undo retains allocator high-water mark
    ASSERT_TRUE(e.undo());
    EXPECT_GT(e.document.nextId, imported.document.nextId);
    EXPECT_EQ(serializeDocx(e.document), bytes);
    auto cacheOnly = imported.document;
    cacheOnly.revision += 10;
    cacheOnly.paragraphs.edit(0).revision += 20;
    EXPECT_EQ(serializeDocx(cacheOnly), bytes);
}

TEST(Docx, SupportedImportsStillAllowEditedDocxAndNativeSaving) {
    const auto imported = parseDocx(opc::write(wordDocument("<w:p><w:r><w:t>plain</w:t></w:r></w:p>")));
    ASSERT_TRUE(imported.warnings.empty());
    Editor e;
    e.reset(imported.document);
    e.replace(u"new ");
    const auto saved = serializeDocx(e.document);
    EXPECT_EQ(parseDocx(saved).document.text(), e.document.text());
    EXPECT_NO_THROW(parseNative(serializeNative(e.document)));
}

TEST(Docx, SafeSingleTextEditPreservesOpaqueSiblingAndRelationshipPayloads) {
    auto parts = wordDocument("<w:p><w:r><w:t>Unique plain text</w:t></w:r>"
        "<w:opaque r:id='opaque1' xmlns:r='http://schemas.openxmlformats.org/officeDocument/2006/relationships'>"
        "<w:payload attr='leave me alone'/></w:opaque></w:p>",
        "<Relationship Id='opaque1' Type='urn:vendor:opaque' Target='../vendor/data.bin'/>");
    parts["vendor/data.bin"] = std::string("opaque\0payload", 14);
    const auto original = opc::write(parts);
    const auto imported = parseDocx(original);
    ASSERT_FALSE(imported.warnings.empty());
    Editor e;
    e.reset(imported.document);
    e.selection = {{0, 7}, {0, 12}};
    e.replace(u"safe & <new>");
    const auto saved = serializeDocx(e.document);
    const auto back = opc::read(saved);
    ASSERT_EQ(back.size(), parts.size());
    for (const auto &[name, payload] : parts)
        if (name != "word/document.xml") EXPECT_EQ(back.at(name), payload) << name;
    auto expectedXml = parts.at("word/document.xml");
    expectedXml.replace(expectedXml.find("Unique plain text"), 17, "Unique safe &amp; &lt;new&gt; text");
    EXPECT_EQ(back.at("word/document.xml"), expectedXml);
    const auto again = parseDocx(saved);
    EXPECT_EQ(again.document.text(), e.document.text());
    EXPECT_EQ(again.warnings, imported.warnings);
    EXPECT_EQ(serializeDocx(again.document), saved);
    EXPECT_THROW(serializeNative(e.document), std::runtime_error);
    ASSERT_TRUE(e.undo());
    EXPECT_EQ(serializeDocx(e.document), original);
}

TEST(Docx, ControlledEditRejectsAmbiguousTextAndOpaqueDescendants) {
    for (const auto &body : {
        std::string("<w:p><w:r><w:t>same</w:t></w:r></w:p><w:p><w:r><w:t>same</w:t></w:r><w:opaque/></w:p>"),
        std::string("<w:p><w:r><w:t>same</w:t><w:opaque/></w:r></w:p>"),
        std::string("<w:p><w:r><w:t>same</w:t></w:r><w:opaque><w:t>same</w:t></w:opaque></w:p>")}) {
        const auto imported = parseDocx(opc::write(wordDocument(body)));
        ASSERT_FALSE(imported.warnings.empty());
        Editor e;
        e.reset(imported.document);
        e.selection = {{0, 0}, {0, 4}};
        e.replace(u"different");
        EXPECT_THROW(serializeDocx(e.document), std::runtime_error) << body;
    }
}

TEST(Docx, OpaqueRetentionIsExplicitAndOtherEditsRemainGuarded) {
    const auto body = "<w:p><w:r><w:t>unique one</w:t></w:r><w:opaque/></w:p>"
                      "<w:p><w:r><w:t>unique two</w:t></w:r></w:p>";
    const auto imported = parseDocx(opc::write(wordDocument(body)));
    ASSERT_TRUE(imported.document.docxSource);
    Editor e;
    e.reset(imported.document);
    e.replace(u"first ");
    e.selection = {{1, 0}, {1, 0}};
    e.replace(u"second ");
    EXPECT_THROW(serializeDocx(e.document), std::runtime_error); // two spans
    ASSERT_TRUE(e.undo());
    EXPECT_NO_THROW(serializeDocx(e.document));
    e.selection = {{0, 0}, {0, 5}};
    e.format([](CharacterStyle &style) { style.bold = true; });
    EXPECT_THROW(serializeDocx(e.document), std::runtime_error); // text plus formatting
    ASSERT_TRUE(e.undo());
    e.selection = {{0, 0}, {0, 0}};
    e.replace(u" "); // no existing xml:space='preserve': do not alter Word's whitespace meaning
    EXPECT_THROW(serializeDocx(e.document), std::runtime_error);

    const auto approximate = parseDocx(opc::write(wordDocument(
        "<w:p><w:pPr><w:jc w:val='distribute'/></w:pPr><w:r><w:t>text</w:t></w:r></w:p>")));
    ASSERT_FALSE(approximate.warnings.empty());
    EXPECT_FALSE(approximate.document.docxSource);
    EXPECT_NO_THROW(serializeNative(approximate.document));
    EXPECT_NO_THROW(serializeDocx(approximate.document));
}

TEST(Docx, KeepsOpaqueParagraphMarkAndTableRevisions) {
    for (const auto *body : {
        "<w:tbl><w:tblPr><w:tblPrChange w:id='1' w:author='Corpus'><w:tblPr/></w:tblPrChange>"
        "</w:tblPr><w:tr><w:tc><w:p><w:r><w:t>Text</w:t></w:r></w:p></w:tc></w:tr></w:tbl>",
        "<w:tbl><w:tr><w:trPr><w:ins w:id='1' w:author='Corpus'/></w:trPr><w:tc><w:p><w:r>"
        "<w:t>Text</w:t></w:r></w:p></w:tc></w:tr></w:tbl>",
        "<w:p><w:pPr><w:rPr><w:ins w:id='1' w:author='Corpus'/></w:rPr></w:pPr>"
        "<w:r><w:t>Text</w:t></w:r></w:p>",
        "<w:p><w:pPr><w:rPr><w:del w:id='1' w:author='Corpus'/></w:rPr></w:pPr>"
        "<w:r><w:t>Text</w:t></w:r></w:p>"}) {
        SCOPED_TRACE(body);
        const auto bytes = opc::write(wordDocument(body));
        const auto imported = parseDocx(bytes);
        ASSERT_TRUE(imported.document.docxSource);
        EXPECT_FALSE(imported.warnings.empty());
        EXPECT_EQ(serializeDocx(imported.document), bytes);
    }
}

TEST(Docx, OpaquePackageRelationshipEnablesRetentionWithoutBodyWarnings) {
    auto parts = wordDocument("<w:p><w:r><w:t>package text</w:t></w:r></w:p>",
        "<Relationship Id='opaque1' Type='urn:vendor:opaque' Target='../vendor/data.bin'/>");
    parts["vendor/data.bin"] = "opaque package data";
    const auto bytes = opc::write(parts);
    auto imported = parseDocx(bytes);
    ASSERT_TRUE(imported.document.docxSource);
    EXPECT_EQ(serializeDocx(imported.document), bytes);
    Editor e;
    e.reset(imported.document);
    e.selection = {{0, 8}, {0, 12}};
    e.replace(u"edit");
    const auto saved = opc::read(serializeDocx(e.document));
    EXPECT_EQ(saved.at("vendor/data.bin"), parts.at("vendor/data.bin"));
    EXPECT_EQ(saved.at("word/_rels/document.xml.rels"), parts.at("word/_rels/document.xml.rels"));
}

TEST(Docx, OriginalOpaquePackageCannotBypassRejectedLinkSecurity) {
    auto parts = wordDocument("<w:p><w:hyperlink r:id='bad' "
        "xmlns:r='http://schemas.openxmlformats.org/officeDocument/2006/relationships'>"
        "<w:r><w:t>link</w:t></w:r></w:hyperlink><w:opaque/></w:p>",
        "<Relationship Id='bad' Type='http://schemas.openxmlformats.org/officeDocument/2006/relationships/hyperlink' "
        "Target='javascript:alert(1)' TargetMode='External'/>");
    const auto imported = parseDocx(opc::write(parts));
    ASSERT_TRUE(imported.document.docxSource);
    EXPECT_THROW(serializeDocx(imported.document), std::runtime_error);
    EXPECT_THROW(serializeNative(imported.document), std::runtime_error);
}

TEST(Docx, MacroPackagesKeepInertBytesOnlyInTheirOriginalFormat) {
    for (const auto format : {DocumentFormat::Docm, DocumentFormat::Dotm}) {
        auto parts = wordDocument("<w:p><w:r><w:t>package text</w:t></w:r></w:p>",
            "<Relationship Id='vba' Type='http://schemas.microsoft.com/office/2006/relationships/vbaProject' "
            "Target='vbaProject.bin'/>");
        parts["[Content_Types].xml"] =
            "<Types xmlns='http://schemas.openxmlformats.org/package/2006/content-types'>"
            "<Default Extension='rels' ContentType='application/vnd.openxmlformats-package.relationships+xml'/>"
            "<Override PartName='/word/vbaProject.bin' ContentType='application/vnd.ms-office.vbaProject'/>"
            "<Override PartName='/word/document.xml' ContentType='application/vnd.ms-word." +
            std::string(format == DocumentFormat::Docm ? "document.macroEnabled" : "template.macroEnabledTemplate") +
            ".main+xml'/></Types>";
        parts["word/vbaProject.bin"] = std::string("inert\0test data", 15);
        const auto bytes = opc::write(parts);
        const auto other = format == DocumentFormat::Docm ? DocumentFormat::Dotm : DocumentFormat::Docm;
        EXPECT_THROW(readDocumentFile(other, bytes), std::runtime_error);
        EXPECT_THROW(readDocumentFile(DocumentFormat::Docx, bytes), std::runtime_error);
        const auto imported = readDocumentFile(format, bytes);
        ASSERT_TRUE(imported.document.docxSource);
        EXPECT_EQ(writeDocumentFile(format, imported.document), bytes);
        EXPECT_THROW(writeDocumentFile(other, imported.document), std::runtime_error);
        EXPECT_THROW(serializeDocx(imported.document), std::runtime_error);
        EXPECT_THROW(serializeNative(imported.document), std::runtime_error);
        Editor e;
        e.reset(imported.document);
        e.selection = {{0, 8}, {0, 12}};
        e.replace(u"edit");
        const auto edited = writeDocumentFile(format, e.document);
        const auto saved = opc::read(edited);
        EXPECT_EQ(saved.at("word/vbaProject.bin"), parts.at("word/vbaProject.bin"));
        EXPECT_EQ(saved.at("word/_rels/document.xml.rels"), parts.at("word/_rels/document.xml.rels"));
        EXPECT_EQ(saved.at("[Content_Types].xml"), parts.at("[Content_Types].xml"));
        EXPECT_EQ(readDocumentFile(format, edited).document.text(), u"package edit");
        e.selection = {{0, 0}, {0, 0}};
        e.replace(u"second\nparagraph\n");
        EXPECT_THROW(writeDocumentFile(format, e.document), std::runtime_error);
    }
}

TEST(Docx, UndeclaredVbaRelationshipBlocksOriginalPackageExport) {
    auto parts = wordDocument("<w:p><w:r><w:t>package text</w:t></w:r></w:p>",
        "<Relationship Id='vba' Type='http://schemas.microsoft.com/office/2006/relationships/vbaProject' "
        "Target='odd.bin'/>");
    parts["word/odd.bin"] = "inert bytes";
    const auto imported = parseDocx(opc::write(parts));
    EXPECT_FALSE(wordMacroPackage(imported.document));
    EXPECT_FALSE(imported.warnings.empty());
    EXPECT_THROW(serializeDocx(imported.document), std::runtime_error);
    EXPECT_THROW(serializeDocx(imported.document, WordMacroPackage::Document), std::runtime_error);
}
// Tables in cells: docs/evidence/2026-12-27-nested-tables.md.
namespace {
std::string nestedTable(const std::string &content) {
    return "<w:tbl><w:tblGrid><w:gridCol w:w='4000'/></w:tblGrid><w:tr><w:tc>" + content +
           "</w:tc></w:tr></w:tbl>";
}
std::string plainText(const std::string &text) {
    return "<w:p><w:r><w:t>" + text + "</w:t></w:r></w:p>";
}
} // namespace
TEST(NestedTables, DocxKeepsThemThroughSavingAndReopening) {
    // Two tables in a row, and one that ends its cell without the paragraph Word asks for.
    const auto body = plainText("intro") +
                      nestedTable(plainText("top") + nestedTable(plainText("one")) +
                                  nestedTable(plainText("two") + nestedTable(plainText("deep")))) +
                      plainText("end");
    const auto imported = parseDocx(opc::write(wordDocument(body)));
    const auto &document = imported.document;
    EXPECT_TRUE(imported.warnings.empty());
    ASSERT_NO_THROW(validateDocument(document));
    ASSERT_EQ(document.tables.size(), 4u);
    EXPECT_EQ(document.tables[1].parent, (TableCell{document.tables[0].id, 0, 0}));
    EXPECT_EQ(document.tables[2].parent, document.tables[1].parent);
    EXPECT_EQ(document.tables[3].parent, (TableCell{document.tables[2].id, 0, 0}));
    const auto saved = serializeDocx(document);
    const auto xml = opc::read(saved).at("word/document.xml");
    std::size_t tables = 0, open = 0, deepest = 0;
    for (std::size_t at = 0; (at = xml.find('<', at)) != std::string::npos; ++at) {
        if (xml.compare(at, 7, "<w:tbl>") == 0)
            ++tables, deepest = std::max(deepest, ++open);
        else if (xml.compare(at, 8, "</w:tbl>") == 0)
            --open;
    }
    EXPECT_EQ(tables, 4u);
    EXPECT_EQ(deepest, 3u);
    // A cell always ends with a paragraph.
    EXPECT_EQ(xml.find("</w:tbl></w:tc>"), std::string::npos);
    const auto again = parseDocx(saved);
    EXPECT_TRUE(again.warnings.empty());
    ASSERT_EQ(again.document.paragraphs.size(), document.paragraphs.size());
    ASSERT_EQ(again.document.tables.size(), 4u);
    for (std::size_t i = 0; i < document.paragraphs.size(); ++i)
        EXPECT_EQ(again.document.paragraphs[i].text(), document.paragraphs[i].text());
    EXPECT_EQ(serializeDocx(again.document), saved);
}
TEST(NestedTables, DeeperThanEightAreFlattenedWithAWarning) {
    auto body = plainText("d10");
    for (int depth = 9; depth > 0; --depth)
        body = plainText("d" + std::to_string(depth)) + nestedTable(body) + "<w:p/>";
    const auto imported = parseDocx(opc::write(wordDocument(body)));
    EXPECT_EQ(imported.document.tables.size(), maximumTableDepth);
    EXPECT_NO_THROW(validateDocument(imported.document));
    EXPECT_NE(imported.document.text().find(u"d10"), std::u16string::npos);
    ASSERT_EQ(imported.warnings.size(), 1u);
    EXPECT_NE(imported.warnings[0].find("8 deep"), std::string::npos);
}
TEST(NestedTables, AControlAroundOneKeepsItsPlace) {
    const auto control = [](const std::string &content) {
        return "<w:sdt><w:sdtPr><w:tag w:val='box'/><w:richText/></w:sdtPr><w:sdtContent>" + content +
               "</w:sdtContent></w:sdt>";
    };
    const std::string row = "<w:tr><w:tc>" + plainText("in") + "</w:tc></w:tr>";
    const auto two = "<w:tbl>" + row + row + "</w:tbl>";
    const auto body = nestedTable(plainText("top") + control(two) + "<w:p/>") +
                      plainText("end");
    const auto imported = parseDocx(opc::write(wordDocument(body)));
    ASSERT_EQ(imported.document.tables.size(), 2u);
    ASSERT_EQ(imported.document.controls.size(), 1u);
    const auto xml = opc::read(serializeDocx(imported.document)).at("word/document.xml");
    EXPECT_NE(xml.find("<w:sdtContent><w:tbl>"), std::string::npos);
    EXPECT_NE(xml.find("</w:tbl></w:sdtContent>"), std::string::npos);
}
TEST(NestedTables, BlankLinesKeepTheSizeOfTheirMark) {
    const auto imported = parseDocx(opc::write(wordDocument(
        "<w:p><w:pPr><w:rPr><w:sz w:val='48'/></w:rPr></w:pPr></w:p>" + plainText("end"))));
    EXPECT_DOUBLE_EQ(imported.document.paragraphs[0].runs[0].style.size, 24);
    const auto again = parseDocx(serializeDocx(imported.document));
    EXPECT_DOUBLE_EQ(again.document.paragraphs[0].runs[0].style.size, 24);
}
TEST(NestedTables, NativeFilesKeepThemAndRejectBrokenOnes) {
    Editor e;
    e.insertTable(1, 2);
    const auto contents = [](const Document &document) {
        const auto saved = serializeNative(document);
        return saved.starts_with("PK") ? opc::read(saved).at("document.xml") : saved;
    };
    const auto plain = contents(e.document);
    e.insertTable(2, 1);
    e.replace(u"inner");
    const auto bytes = contents(e.document);
    EXPECT_NE(bytes.find("version=\"29\""), std::string::npos);
    EXPECT_EQ(plain.find("version=\"29\""), std::string::npos);
    EXPECT_EQ(parseNative(bytes).tables, e.document.tables);
    auto changed = [&](const std::string &from, const std::string &to) {
        auto copy = bytes;
        const auto at = copy.find(from);
        EXPECT_NE(at, std::string::npos) << from;
        return copy.replace(at, from.size(), to);
    };
    EXPECT_ANY_THROW(parseNative(changed("version=\"29\"", "version=\"28\"")));
    EXPECT_ANY_THROW(parseNative(changed("inRow=\"0\"", "inRow=\"7\"")));
    EXPECT_ANY_THROW(parseNative(changed(" inRow=\"0\"", "")));
}
TEST(NestedTables, FormatsWithoutThemRefuseToLoseThem) {
    Editor e;
    e.insertTable(1, 1);
    e.insertTable(1, 1);
    e.replace(u"inner");
    for (const auto &save : {serializeHtml, serializeMhtml, serializeMarkdown, serializeRtf,
                             serializeOdt, serializeDoc})
        try {
            save(e.document);
            ADD_FAILURE() << "saved without the inner table";
        } catch (const std::exception &error) {
            EXPECT_NE(std::string(error.what()).find("inside table cells"), std::string::npos)
                << error.what();
        }
}
