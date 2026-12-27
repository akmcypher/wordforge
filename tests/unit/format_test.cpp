#include "core/formats/native.hpp"
#include "core/formats/document_file.hpp"
#include "core/formats/mail_merge.hpp"
#include "core/formats/plain_text.hpp"
#include <unicode/ucnv.h>
#include "core/formats/zip_package.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
using namespace wf;
TEST(HtmlFormat, OpensFormattedUtf8AsAnEditableCopy) {
    const auto *format = documentFormatForExtension(".HTML");
    ASSERT_NE(format, nullptr);
    const auto *alias = documentFormatForExtension("htm");
    ASSERT_NE(alias, nullptr);
    ASSERT_EQ(format->format, alias->format);
    EXPECT_TRUE(format->opensAsCopy);
    const auto imported = readDocumentFile(
        format->format,
        "<!doctype html><html><body><h1>Heading</h1><p><b>Bold</b> "
        "<a href='https://example.com/'>Link</a><br>caf\xc3\xa9</p>"
        "<p><a href='javascript:void(0)'>Plain</a></p></body></html>");
    EXPECT_EQ(imported.document.text(), u"Heading\nBold Link\ncaf\u00e9\nPlain");
    ASSERT_EQ(imported.document.paragraphs.size(), 4u);
    EXPECT_EQ(imported.document.paragraphs[0].style, "Heading1");
    EXPECT_TRUE(imported.document.paragraphs[1].runs.front().style.bold);
    EXPECT_TRUE(std::ranges::any_of(imported.document.paragraphs[1].runs, [](const wf::Run &run) {
        return run.text() == u"Link" && run.link == "https://example.com/";
    }));
    EXPECT_TRUE(imported.document.paragraphs[3].runs.front().link.empty());
    EXPECT_FALSE(imported.warnings.empty());
}

TEST(HtmlFormat, RejectsInvalidAndOversizedInputs) {
    const auto *format = documentFormatForExtension("html");
    ASSERT_NE(format, nullptr);
    EXPECT_THROW(readDocumentFile(format->format, "<p>\xff</p>"), std::exception);
    EXPECT_THROW(readDocumentFile(format->format, std::string(4 * 1024 * 1024 + 1, 'a')),
                 std::exception);
}

TEST(MhtmlFormat, ReadsQuotedPrintableRootAndIgnoresOtherParts) {
    const auto *format = documentFormatForExtension(".MHT");
    ASSERT_NE(format, nullptr);
    const auto *alias = documentFormatForExtension("mhtml");
    ASSERT_NE(alias, nullptr);
    EXPECT_EQ(format->format, alias->format);
    EXPECT_TRUE(format->opensAsCopy);
    const auto imported = readDocumentFile(
        format->format,
        "MIME-Version: 1.0\r\nContent-Type: multipart/related;\r\n"
        "\tboundary=\"sample\"; type=\"text/html\"\r\n\r\nPrelude\r\n"
        "--sample\r\nContent-Type: text/html; charset=iso-8859-1\r\n"
        "Content-Transfer-Encoding: Quoted-Printable\r\n\r\n"
        "<h1>caf=E9</h1><p>line=\r\n continuation</p>\r\n"
        "--sample\r\nContent-Type: image/png\r\nContent-Transfer-Encoding: base64\r\n\r\n"
        "not an image\r\n--sample--\r\n");
    EXPECT_EQ(imported.document.text(), u"caf\u00e9\nline continuation");
    EXPECT_FALSE(imported.warnings.empty());
}

TEST(MhtmlFormat, SelectsNamedRootAndRejectsTruncatedOrInvalidArchives) {
    const auto *format = documentFormatForExtension("mhtml");
    ASSERT_NE(format, nullptr);
    const std::string headers = "Content-Type: multipart/related; boundary=a; start=\"<root>\"\n\n";
    const std::string parts =
        "--a\nContent-Type: text/html\nContent-ID: <other>\n\n<p>Wrong</p>\n"
        "--a\nContent-Type: text/html; charset=UTF-8\nContent-ID: <root>\n"
        "Content-Transfer-Encoding: base64\n\n";
    EXPECT_EQ(readDocumentFile(format->format, headers + parts + "PHA+SGVsbG88L3A+\n--a--\n")
                  .document.text(), u"Hello");
    EXPECT_THROW(readDocumentFile(format->format, headers + parts + "PHA+SGVsbG88L3A+\n"),
                 std::invalid_argument);
    EXPECT_THROW(readDocumentFile(format->format, headers + parts + "not?valid\n--a--\n"),
                 std::invalid_argument);
}

TEST(HtmlExport, ReopensFormattedDocumentsInBothFormats) {
    Editor editor;
    editor.replace(u"Heading\nLeading  space <&> caf\u00e9 ");
    editor.selection = {{0, 0}, {0, 7}};
    editor.applyPreset(ParagraphPreset::Heading1);
    editor.selection = {{1, 0}, {1, 7}};
    editor.format([](auto &style) { style.bold = true; });
    editor.selection = {{1, 8}, {1, 13}};
    editor.setLink("https://example.com/?a=1&b=2");
    editor.formatParagraph([](auto &format) { format.alignment = Alignment::Center; });

    for (const auto *extension : {"html", "htm", "mhtml", "mht"}) {
        const auto *format = documentFormatForExtension(extension);
        ASSERT_NE(format, nullptr);
        EXPECT_TRUE(format->canSave);
        const auto bytes = writeDocumentFile(format->format, editor.document);
        const auto imported = readDocumentFile(format->format, bytes).document;
        EXPECT_EQ(imported.text(), editor.document.text());
        EXPECT_EQ(imported.paragraphs[0].style, "Heading1");
        EXPECT_EQ(imported.paragraphs[1].alignment, Alignment::Center);
        EXPECT_NEAR(imported.paragraphs[1].spaceAfter, editor.document.paragraphs[1].spaceAfter,
                    0.375);
        EXPECT_TRUE(imported.paragraphs[1].runs.front().style.bold);
        EXPECT_TRUE(std::ranges::any_of(imported.paragraphs[1].runs, [](const wf::Run &run) {
            return run.link == "https://example.com/?a=1&b=2";
        }));
    }
}

TEST(HtmlExport, RefusesUnsupportedContent) {
    Editor editor;
    editor.replace(u"Styled");
    editor.selection = {{0, 0}, {0, 6}};
    editor.format([](auto &style) { style.spacing = 1; });
    for (const auto *extension : {"html", "mhtml"}) {
        const auto *format = documentFormatForExtension(extension);
        ASSERT_NE(format, nullptr);
        EXPECT_THROW(writeDocumentFile(format->format, editor.document), std::invalid_argument);
    }
}

TEST(HtmlFormat, OpensAndSavesTablesWithMergedCellsAndHeaderRows) {
    const auto *format = documentFormatForExtension("html");
    ASSERT_NE(format, nullptr);
    const auto imported = readDocumentFile(
        format->format,
        "<p>Before</p><table border=1>"
        "<thead><tr><td width=\"25%\">Name</td><td width=\"75%\" colspan=1>Notes</td></tr></thead>"
        "<tr><td rowspan=2>Tall</td><td>one<br>two</td></tr>"
        "<tr><td>three</td></tr>"
        "<tr><td colspan=2>Wide</td></tr></table>"
        "<table><tr><td>Next</td></tr></table><p>After</p>"
        "<table><tr><td>Outer<table><tr><td>Inner</td></tr></table></td></tr></table>");
    const auto &doc = imported.document;
    ASSERT_EQ(doc.tables.size(), 2u);
    const auto &grid = doc.tables[0];
    EXPECT_EQ(grid.rows, 4u);
    EXPECT_EQ(grid.columns, 2u);
    EXPECT_EQ(grid.headerRows, 1u);
    EXPECT_EQ(grid.merges, (std::vector<CellMerge>{{1, 0, 2, 1}, {3, 0, 1, 2}}));
    ASSERT_EQ(grid.widths.size(), 2u);
    EXPECT_NEAR(grid.widths[1] / grid.widths[0], 3, 1e-6);
    std::vector<std::u16string> texts;
    for (const auto &p : doc.paragraphs)
        texts.push_back(p.text());
    // Covered cells keep one empty paragraph; nested tables keep their text as paragraphs.
    const std::vector<std::u16string> expected{
        u"Before", u"Name", u"Notes", u"Tall", u"one", u"two", u"", u"three", u"Wide", u"",
        u"",       u"Next", u"After", u"Outer", u"Inner"};
    EXPECT_EQ(texts, expected);
    EXPECT_EQ(doc.paragraphs[5].cell, (TableCell{grid.id, 1, 1}));
    EXPECT_EQ(doc.paragraphs[9].cell, (TableCell{grid.id, 3, 1}));
    EXPECT_FALSE(doc.paragraphs[10].cell);
    EXPECT_EQ(doc.paragraphs[11].cell, (TableCell{doc.tables[1].id, 0, 0}));
    EXPECT_FALSE(doc.paragraphs[12].cell);
    EXPECT_FALSE(doc.paragraphs[13].cell);

    for (const auto *extension : {"html", "mhtml"}) {
        const auto *target = documentFormatForExtension(extension);
        ASSERT_NE(target, nullptr);
        const auto bytes = writeDocumentFile(target->format, doc);
        const auto restored = readDocumentFile(target->format, bytes).document;
        EXPECT_EQ(restored.text(), doc.text()) << extension;
        ASSERT_EQ(restored.tables.size(), 2u) << extension;
        EXPECT_EQ(restored.tables[0].merges, grid.merges) << extension;
        EXPECT_EQ(restored.tables[0].headerRows, 1u) << extension;
        ASSERT_EQ(restored.tables[0].widths.size(), 2u) << extension;
        EXPECT_NEAR(restored.tables[0].widths[1] / restored.tables[0].widths[0], 3, 1e-3);
        if (const char *out = std::getenv("WORDFORGE_HTML_TABLE_EXPORT"); out && *extension == 'h') {
            std::ofstream file(out, std::ios::binary);
            file << bytes;
        }
    }
    auto shaded = doc;
    shaded.tables[0].shading.push_back({0, 0, 0xffeeeeee});
    EXPECT_THROW(writeDocumentFile(format->format, shaded), std::invalid_argument);
}

TEST(NativeFormat, RoundTripsTableCellsImagesAndExactIdentifiersInV5) {
    Document document;
    const auto tableId = 9007199254740993ull;
    document.tables = {{tableId, 1, 2}};
    document.paragraphs = {Paragraph{1}, Paragraph{2}, Paragraph{3}, Paragraph{4}};
    document.paragraphs.edit(0).cell = document.paragraphs.edit(1).cell = TableCell{tableId, 0, 0};
    document.paragraphs.edit(2).cell = TableCell{tableId, 0, 1};
    document.paragraphs.edit(0).runs = {{u"first नमस्ते", {}}};
    document.paragraphs.edit(1).runs = {{u"second paragraph", {}}};
    document.paragraphs.edit(2).runs = {{u"right", {}}};
    document.nextId = tableId + 1;
    auto bytes = serializeNative(document);
    ASSERT_TRUE(bytes.starts_with("PK"));
    EXPECT_NE(opc::read(bytes).at("document.xml").find("version=\"5\""), std::string::npos);
    auto restored = parseNative(bytes);
    EXPECT_EQ(restored.tables, document.tables);
    EXPECT_EQ(restored.nextId, document.nextId);
    EXPECT_EQ(restored.paragraphs, document.paragraphs);
    const auto path =
        std::filesystem::path(__FILE__).parent_path().parent_path() / "fixtures/red-blue.png";
    std::ifstream file(path, std::ios::binary);
    ASSERT_TRUE(file.good());
    const std::string png((std::istreambuf_iterator<char>(file)), {});
    document.images.emplace(5, std::make_shared<const ImageResource>(ImageResource{4, 2, png}));
    document.paragraphs.edit(1).runs.push_back(Run::fromImage({5, 72, 36, "cell picture"}));
    document.bookmarks.push_back({6, "cell", {2, 0, Affinity::After}});
    restored = parseNative(serializeNative(document));
    EXPECT_EQ(restored.paragraphs, document.paragraphs);
    EXPECT_EQ(restored.tables, document.tables);
    EXPECT_EQ(restored.bookmarks, document.bookmarks);
    EXPECT_EQ(*restored.images.at(5), *document.images.at(5));
}
TEST(NativeFormat, RejectsMalformedOrIncompleteV5TableMembership) {
    const auto package = [](const std::string &content) {
        return opc::write(
            {{"document.xml", "<wordforge version='5' nextId='99'>" + content + "</wordforge>"}});
    };
    const std::string table = "<table id='10' rows='1' columns='2'/>";
    const std::string cells = "<p id='1' table='10' row='0' column='0'/><p id='2' table='10' "
                              "row='0' column='1'/><p id='3'/>";
    EXPECT_NO_THROW(parseNative(package(table + cells)));
    for (const auto *metadata :
         {"id='10' rows='1.0' columns='2'", "id='10' rows='+1' columns='2'",
          "id='10' rows='0' columns='2'", "id='10' rows='1001' columns='2'",
          "id='10' rows='1' columns='11'", "id='10' rows='1' columns='2' future='x'",
          "id='10' rows='1'", "id='1' rows='1' columns='2'"})
        EXPECT_THROW(parseNative(package(std::string("<table ") + metadata + "/>" + cells)),
                     std::exception)
            << metadata;
    for (const auto *content :
         {"<p id='1' table='10' row='0'/><p id='2'/>", "<p id='1' row='0' column='0'/><p id='2'/>",
          "<p id='1' table='10' row='0.0' column='0'/><p id='2'/>",
          "<p id='1' table='10' row='18446744073709551616' column='0'/><p id='2'/>",
          "<p id='1' table='11' row='0' column='0'/><p id='2'/>",
          "<p id='1' table='10' row='0' column='1'/><p id='2' table='10' row='0' column='0'/><p "
          "id='3'/>",
          "<p id='1' table='10' row='0' column='0'/><p id='2'/><p id='3' table='10' row='0' "
          "column='1'/><p id='4'/>",
          "<p id='1' table='10' row='0' column='0'/><p id='2' table='10' row='0' column='1'/>",
          "<p id='1'/>", "<table id='10' rows='1' columns='2'/><p id='1'/>"})
        EXPECT_THROW(parseNative(package(table + content)), std::exception) << content;
    EXPECT_THROW(parseNative(package(cells)), std::exception);
    EXPECT_THROW(parseNative(package(table + "<table id='10' rows='1' columns='2'/>" + cells)),
                 std::exception);
    EXPECT_THROW(
        parseNative(package("<table id='10' rows='1' columns='2'><future/></table>" + cells)),
        std::exception);
    EXPECT_THROW(
        parseNative("<wordforge version='5' nextId='99'>" + table + cells + "</wordforge>"),
        std::exception);
    EXPECT_THROW(parseNative(opc::write({{"document.xml", "<wordforge version='4' nextId='99'>" +
                                                              table + cells + "</wordforge>"}})),
                 std::exception);
}
TEST(NativeFormat, PersistsBookmarksAndRejectsDanglingAnchors) {
    Editor editor;
    editor.replace(u"first\nsecond");
    editor.selection = {{1, 2}, {1, 2}};
    const auto id = editor.addBookmark("chapter");
    const auto restored = parseNative(serializeNative(editor.document));
    ASSERT_EQ(restored.bookmarks.size(), 1);
    EXPECT_EQ(restored.bookmarks[0], editor.document.bookmarks[0]);
    EXPECT_EQ(restored.bookmarks[0].id, id);
    EXPECT_EQ(restored.resolve(restored.bookmarks[0].anchor), (Position{1, 2}));
    for (const auto *attributes :
         {"id='1' name='duplicate' paragraph='1' offset='0' affinity='after'",
          "id='2' name='' paragraph='1' offset='0' affinity='after'",
          "id='2' name='bad' paragraph='1' offset='99' affinity='after'",
          "id='2' name='bad' paragraph='1' offset='0' affinity='sideways'"}) {
        const auto invalid =
            std::string("<wordforge version='3' nextId='3'><p id='1'/><bookmark ") + attributes +
            "/></wordforge>";
        EXPECT_THROW(parseNative(invalid), std::exception);
    }
    EXPECT_THROW(parseNative("<wordforge version='3' nextId='3'><p id='1'/><bookmark id='2' "
                             "name='bad' paragraph='99' offset='0' affinity='after'/></wordforge>"),
                 std::exception);
}
TEST(NativeFormat, PreservesParagraphFeaturesAndTextDecorations) {
    Editor e;
    e.replace(u"marked\nnext");
    e.selection = {{0, 0}, {0, 6}};
    e.applyPreset(ParagraphPreset::Heading2);
    e.format([](auto &s) {
        s.strike = true;
        s.highlight = 0xffffff00;
    });
    e.formatParagraph([](auto &p) {
        p.list = ListKind::Decimal;
        p.indentLeft = 18;
        p.spaceBefore = 12;
        p.lineSpacing = 2;
        p.pageBreakBefore = true;
    });
    auto restored = parseNative(serializeNative(e.document));
    const auto &p = restored.paragraphs[0];
    EXPECT_EQ(p.list, ListKind::Decimal);
    EXPECT_EQ(p.indentLeft, 18);
    EXPECT_EQ(p.spaceBefore, 12);
    EXPECT_EQ(p.lineSpacing, 2);
    EXPECT_TRUE(p.pageBreakBefore);
    EXPECT_EQ(p.style, "Heading2");
    EXPECT_TRUE(p.runs[0].style.strike);
    EXPECT_EQ(p.runs[0].style.highlight, 0xffffff00);
}
TEST(NativeFormat, MigratesV1AndPersistsExactSparseV2Identifiers) {
    const auto fixture =
        std::filesystem::path(__FILE__).parent_path().parent_path() / "fixtures/legacy-v1.wfg";
    std::ifstream file(fixture, std::ios::binary);
    ASSERT_TRUE(file.good());
    auto legacy = parseNative(std::string((std::istreambuf_iterator<char>(file)), {}));
    EXPECT_EQ(legacy.text(), u"old नमस्ते\ntwo");
    EXPECT_TRUE(legacy.page.uniformMargins());
    EXPECT_EQ(legacy.page.marginTop, 36);
    EXPECT_EQ(legacy.paragraphs[0].alignment, Alignment::Center);
    EXPECT_TRUE(legacy.paragraphs[0].runs[0].style.bold);
    EXPECT_EQ(legacy.paragraphs[1].list, ListKind::Decimal);
    EXPECT_EQ(legacy.paragraphs[0].id, 1);
    EXPECT_EQ(legacy.paragraphs[1].id, 2);
    legacy.paragraphs.edit(0).id = 9007199254740993ull;
    legacy.paragraphs.edit(1).id = 9007199254741001ull;
    legacy.nextId = 9007199254741010ull;
    const auto bytes = serializeNative(legacy);
    EXPECT_NE(bytes.find("version=\"2\""), std::string::npos);
    const auto restored = parseNative(bytes);
    EXPECT_EQ(restored.text(), legacy.text());
    EXPECT_EQ(restored.paragraphs[0].id, legacy.paragraphs[0].id);
    EXPECT_EQ(restored.paragraphs[1].id, legacy.paragraphs[1].id);
    EXPECT_EQ(restored.nextId, legacy.nextId);
    EXPECT_THROW(
        parseNative("<wordforge version='2' nextId='3'><p id='1'/><p id='1'/></wordforge>"),
        std::exception);
    EXPECT_THROW(parseNative("<wordforge version='2' nextId='2'><p id='2'/></wordforge>"),
                 std::exception);
    EXPECT_THROW(parseNative("<wordforge version='2' nextId='3'><p id='+1'/></wordforge>"),
                 std::exception);
    EXPECT_THROW(
        parseNative("<wordforge version='2' nextId='18446744073709551616'><p id='1'/></wordforge>"),
        std::exception);
}
TEST(NativeFormat, RoundTripsUnicodeRunsAndPageGeometry) {
    Editor e;
    e.replace(u"First\nनमस्ते & <text>");
    e.selection = {{1, 0}, {1, 6}};
    e.format([](auto &s) {
        s.bold = true;
        s.size = 22;
    });
    e.align(Alignment::Center);
    e.document.page = wf::PageStyle::uniform(612, 792, 36);
    const auto d = parseNative(serializeNative(e.document));
    EXPECT_EQ(d.text(), u"First\nनमस्ते & <text>");
    ASSERT_EQ(d.paragraphs.size(), 2u);
    EXPECT_EQ(d.paragraphs[1].alignment, Alignment::Center);
    EXPECT_TRUE(d.paragraphs[1].runs.front().style.bold);
    EXPECT_EQ(d.page.width, 612);
    EXPECT_TRUE(d.page.uniformMargins());
    EXPECT_EQ(d.page.marginTop, 36);
}
TEST(NativeFormat, RejectsMalformedAndUnsafeGeometry) {
    EXPECT_THROW(parseNative("broken"), std::runtime_error);
    EXPECT_THROW(parseNative("<wordforge version='99'/>"), std::runtime_error);
    EXPECT_THROW(parseNative("<wordforge version='1' width='100' height='100' "
                             "margin='90'><p><r>x</r></p></wordforge>"),
                 std::runtime_error);
    EXPECT_THROW(parseNative("<!DOCTYPE x [<!ENTITY e SYSTEM 'file:///etc/passwd'>]><wordforge "
                             "version='1'><p><r>&e;</r></p></wordforge>"),
                 std::runtime_error);
}
TEST(NativeFormat, PreservesWhitespaceAndAllTextNodes) {
    Editor e;
    e.replace(u"   \n\t  ");
    EXPECT_EQ(parseNative(serializeNative(e.document)).text(), u"   \n\t  ");
    auto parsed = parseNative(
        "<wordforge version='1'><p><r>before<![CDATA[ & middle]]>after</r></p></wordforge>");
    EXPECT_EQ(parsed.text(), u"before & middleafter");
    EXPECT_THROW(
        parseNative("<wordforge version='1'><p><r>first</r></p></wordforge><other>lost</other>"),
        std::runtime_error);
}
TEST(NativeFormat, RoundTripsTypedImagesWithStylesAndBookmarks) {
    const auto path =
        std::filesystem::path(__FILE__).parent_path().parent_path() / "fixtures/red-blue.png";
    std::ifstream file(path, std::ios::binary);
    ASSERT_TRUE(file.good());
    const std::string png((std::istreambuf_iterator<char>(file)), {});
    Document document;
    document.images.emplace(2, std::make_shared<const ImageResource>(ImageResource{4, 2, png}));
    CharacterStyle style;
    style.bold = true;
    document.paragraphs.edit(0).runs = {
        {u"before", {}}, Run::fromImage({2, 72, 36, "red & blue"}, style), {u"after", {}}};
    document.bookmarks.push_back({3, "picture", {1, 6, Affinity::Before}});
    document.nextId = 4;
    adoptStyles(document); // hand-built formatting is direct formatting
    const auto bytes = serializeNative(document);
    ASSERT_EQ(bytes.substr(0, 2), "PK");
    const auto parts = opc::read(bytes);
    EXPECT_EQ(parts.at("images/2.png"), png);
    const auto restored = parseNative(bytes);
    ASSERT_EQ(restored.images.size(), 1);
    EXPECT_EQ(*restored.images.at(2), *document.images.at(2));
    EXPECT_EQ(restored.paragraphs[0].runs, document.paragraphs[0].runs);
    EXPECT_EQ(restored.text(), u"before\ufffcafter");
    EXPECT_EQ(restored.bookmarks, document.bookmarks);
}
TEST(NativeFormat, RejectsInvalidImagePackagesWithoutLosingUnknownParts) {
    const auto path =
        std::filesystem::path(__FILE__).parent_path().parent_path() / "fixtures/red-blue.png";
    std::ifstream file(path, std::ios::binary);
    ASSERT_TRUE(file.good());
    const std::string png((std::istreambuf_iterator<char>(file)), {});
    const std::string prefix = "<wordforge version='4' nextId='3'><imageResource id='2' "
                               "path='images/2.png' pixelWidth='4' pixelHeight='2'/>";
    const std::string suffix = "</wordforge>";
    opc::Parts good{
        {"document.xml",
         prefix + "<p id='1'><image resource='2' width='72' height='36'/></p>" + suffix},
        {"images/2.png", png}};
    EXPECT_NO_THROW(parseNative(opc::write(good)));
    for (const auto *image : {"<image resource='99' width='72' height='36'/>",
                              "<image resource='2' width='0' height='36'/>",
                              "<image resource='2' width='72' height='nan'/>"}) {
        auto parts = good;
        parts["document.xml"] = prefix + "<p id='1'>" + image + "</p>" + suffix;
        EXPECT_THROW(parseNative(opc::write(parts)), std::exception);
    }
    auto extra = good;
    extra["future.xml"] = "preserve me";
    EXPECT_THROW(parseNative(opc::write(extra)), std::exception);
    auto missing = good;
    missing.erase("images/2.png");
    EXPECT_THROW(parseNative(opc::write(missing)), std::exception);
    auto duplicate = good;
    duplicate["document.xml"] =
        prefix +
        "<imageResource id='2' path='images/2.png' pixelWidth='4' pixelHeight='2'/><p id='1'/>" +
        suffix;
    EXPECT_THROW(parseNative(opc::write(duplicate)), std::exception);
    auto invalid = good;
    invalid["images/2.png"] = "not a PNG";
    EXPECT_THROW(parseNative(opc::write(invalid)), std::exception);
    EXPECT_THROW(parseNative(good.at("document.xml")), std::exception);
    for (const auto *metadata :
         {"id='2' path='other.png' pixelWidth='4' pixelHeight='2'",
          "id='2' path='../images/2.png' pixelWidth='4' pixelHeight='2'",
          "id='2' path='images/2.png' pixelWidth='5' pixelHeight='2'",
          "id='2' path='images/2.png' pixelWidth='4294967296' pixelHeight='2'",
          "id='1' path='images/1.png' pixelWidth='4' pixelHeight='2'"}) {
        auto parts = good;
        parts["document.xml"] = std::string("<wordforge version='4' nextId='3'><imageResource ") +
                                metadata + "/><p id='1'/></wordforge>";
        if (std::string_view(metadata).starts_with("id='1'"))
            parts["images/1.png"] = png;
        EXPECT_THROW(parseNative(opc::write(parts)), std::exception);
    }
}
TEST(NativeFormat, OmitsUnreferencedImageResourcesFromSavedDocuments) {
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
    const auto parts = opc::read(serializeNative(document));
    EXPECT_TRUE(parts.contains("images/2.png"));
    EXPECT_FALSE(parts.contains("images/3.png"));
    EXPECT_EQ(parseNative(opc::write(parts)).images.size(), 1);
    document.paragraphs.edit(0).runs = {{u"deleted picture", {}}};
    const auto saved = serializeNative(document);
    EXPECT_FALSE(saved.starts_with("PK"));
    const auto restored = parseNative(saved);
    EXPECT_TRUE(restored.images.empty());
    EXPECT_EQ(restored.text(), u"deleted picture");
    document.bookmarks.push_back({4, "kept", {1, 0, Affinity::After}});
    document.nextId = 5;
    const auto bookmarked = serializeNative(document);
    EXPECT_FALSE(bookmarked.starts_with("PK"));
    EXPECT_EQ(parseNative(bookmarked).bookmarks, document.bookmarks);
}

TEST(NativeFormat, FirstPageHeadersNeedWfg20Only) {
    Document document;
    document.page.header = {u"Running", u"", u""};
    document.page.differentFirstPage = true;
    EXPECT_EQ(serializeNative(document).find("version=\"20\""), std::string::npos);
    document.page.firstHeader = {u"", u"Title", u""};
    document.page.firstFooter = {u"", u"", u"{PAGE}"};
    const auto bytes = serializeNative(document);
    EXPECT_NE(bytes.find("version=\"20\""), std::string::npos);
    EXPECT_EQ(parseNative(bytes).page, document.page);
    // WFG19 doesn't know first-page bands.
    auto older = bytes;
    older.replace(older.find("version=\"20\""), 12, "version=\"19\"");
    EXPECT_THROW(parseNative(older), std::runtime_error);
    auto twice = bytes;
    const auto at = twice.find("<firstHeader");
    twice.insert(at, twice.substr(at, twice.find("/>", at) + 2 - at));
    EXPECT_THROW(parseNative(twice), std::runtime_error);
}

TEST(NativeFormat, BorderStylesNeedWfg20Only) {
    Editor e;
    e.insertTable(1, 2);
    auto document = e.document;
    validateDocument(document);
    EXPECT_EQ(serializeNative(document).find("version=\"20\""), std::string::npos);
    document.tables[0].border = {1, 0xff000000, BorderStyle::Dotted};
    document.tables[0].cellBorders = {{0, 1, CellSide::Top, {3, 0xff112233, BorderStyle::Double}}};
    const auto bytes = serializeNative(document);
    const auto xml = opc::read(bytes).at("document.xml");
    EXPECT_NE(xml.find("version=\"20\""), std::string::npos);
    EXPECT_NE(xml.find("borderStyle=\"dotted\""), std::string::npos);
    EXPECT_NE(xml.find("style=\"double\""), std::string::npos);
    EXPECT_EQ(parseNative(bytes).tables, document.tables);
}

TEST(NativeFormat, DiagonalCellBordersNeedWfg20Only) {
    Editor e;
    e.insertTable(1, 2);
    auto document = e.document;
    document.tables[0].cellBorders = {{0, 1, CellSide::DiagonalUp, {1, 0xff000000}}};
    validateDocument(document);
    const auto bytes = serializeNative(document);
    const auto xml = opc::read(bytes).at("document.xml");
    EXPECT_NE(xml.find("version=\"20\""), std::string::npos);
    EXPECT_NE(xml.find("side=\"diagonalUp\""), std::string::npos);
    EXPECT_EQ(parseNative(bytes).tables, document.tables);
}

TEST(NativeFormat, HeadersAndFootersRoundTripInV8Only) {
    Document document;
    EXPECT_EQ(serializeNative(document).find("version=\"8\""), std::string::npos);
    document.page.header = {u"Left & <left>", u"", u"Draft"};
    document.page.footer = {u"", u"Page {PAGE} of {NUMPAGES}", u""};
    document.page.differentFirstPage = true;
    const auto bytes = serializeNative(document);
    EXPECT_NE(bytes.find("version=\"8\""), std::string::npos);
    const auto restored = parseNative(bytes);
    EXPECT_EQ(restored.page, document.page);
    // Only the first-page option still needs WFG8.
    Document firstOnly;
    firstOnly.page.differentFirstPage = true;
    EXPECT_TRUE(parseNative(serializeNative(firstOnly)).page.differentFirstPage);

    // Malformed variants of a valid file.
    Document simple;
    simple.page.footer.center = u"{PAGE}";
    const auto valid = serializeNative(simple);
    const auto start = valid.find("<footer");
    ASSERT_NE(start, std::string::npos);
    const auto footer = valid.substr(start, valid.find("/>", start) + 2 - start);
    auto variant = [&](const std::string &from, const std::string &to) {
        auto text = valid;
        text.replace(text.find(from), from.size(), to);
        return text;
    };
    EXPECT_NO_THROW(parseNative(valid));
    EXPECT_THROW(parseNative(variant("version=\"8\"", "version=\"7\"")), std::exception);
    for (const auto *bad :
         {"<footer middle='x'/>", "<footer/>", "<footer left='a'/><footer left='b'/>",
          "<footer left='a&#10;b'/>", "<footer left='a'><x/></footer>",
          "<footer left='a' differentFirstPage='true'/>"})
        EXPECT_THROW(parseNative(variant(footer, bad)), std::exception) << bad;
    EXPECT_THROW(parseNative(variant("version=\"8\"", "version=\"8\" differentFirstPage=\"x\"")),
                 std::exception);
}

TEST(NativeFormat, TableWidthsAndMergesRoundTripInV8) {
    Editor e;
    e.insertTable(2, 3);
    std::size_t last = 0;
    for (std::size_t i = 0; i < e.document.paragraphs.size(); ++i)
        if (e.document.paragraphs[i].cell == TableCell{e.document.tables[0].id, 1, 1})
            last = i;
    e.selection = {{0, 0}, {last, 0}};
    e.mergeCells();
    e.setColumnWidth(120.5);
    const auto bytes = serializeNative(e.document);
    const auto restored = parseNative(bytes);
    EXPECT_EQ(restored.tables, e.document.tables);
    // Hand-edited invalid metadata is rejected.
    auto variant = [&](const std::string &from, const std::string &to) {
        auto parts = opc::read(bytes);
        auto &xml = parts.at("document.xml");
        const auto at = xml.find(from);
        EXPECT_NE(at, std::string::npos) << from;
        xml.replace(at, from.size(), to);
        return opc::write(parts);
    };
    EXPECT_THROW(parseNative(variant("rows=\"2\" columns=\"2\"", "rows=\"3\" columns=\"2\"")),
                 std::exception);
    EXPECT_THROW(parseNative(variant("<merge ", "<merge extra=\"1\" ")), std::exception);
    EXPECT_THROW(parseNative(variant("width=\"120.5\"", "width=\"-1\"")), std::exception);
    EXPECT_THROW(parseNative(variant("version=\"8\"", "version=\"7\"")), std::exception);
}

TEST(NativeFormat, HeaderDocumentsWithDirectFormattingReopen) {
    // WFG8 must store direct-formatting masks even without custom styles.
    Editor e;
    e.replace(u"plain bold");
    e.selection = {{0, 6}, {0, 10}};
    e.format([](CharacterStyle &style) { style.bold = true; });
    auto page = e.document.page;
    page.footer.center = u"{PAGE}";
    e.setPage(page);
    const auto restored = parseNative(serializeNative(e.document));
    ASSERT_EQ(restored.paragraphs.size(), 1u);
    const auto &runs = restored.paragraphs[0].runs;
    EXPECT_EQ(restored.paragraphs[0].text(), u"plain bold");
    ASSERT_EQ(runs.size(), e.document.paragraphs[0].runs.size());
    for (std::size_t i = 0; i < runs.size(); ++i) {
        EXPECT_EQ(runs[i].style, e.document.paragraphs[0].runs[i].style);
        EXPECT_EQ(runs[i].direct, e.document.paragraphs[0].runs[i].direct);
    }
    EXPECT_TRUE(runs.back().style.bold);
    EXPECT_EQ(restored.page, e.document.page);
}

TEST(NativeFormat, KeptDocxPartsRoundTripInV9) {
    Document document;
    EXPECT_EQ(serializeNative(document).find("version=\"9\""), std::string::npos);
    auto kept = std::make_shared<PreservedPackage>();
    kept->parts = {{"docProps/core.xml", "application/vnd.openxmlformats-package.core-properties+xml",
                    "<cp:coreProperties/>"},
                   {"customXml/item1.xml", "application/xml", std::string("\0binary\xff", 8)},
                   {"customXml/_rels/item1.xml.rels", "", "<Relationships/>"}};
    kept->relationships = {{true, "http://example/core-properties", "docProps/core.xml"},
                           {false, "http://example/customXml", "customXml/item1.xml"}};
    document.preserved = kept;
    const auto bytes = serializeNative(document);
    const auto restored = parseNative(bytes);
    ASSERT_TRUE(restored.preserved);
    EXPECT_EQ(*restored.preserved, *kept);
    auto variant = [&](const std::string &from, const std::string &to) {
        auto parts = opc::read(bytes);
        auto &xml = parts.at("document.xml");
        const auto at = xml.find(from);
        EXPECT_NE(at, std::string::npos) << from;
        xml.replace(at, from.size(), to);
        return opc::write(parts);
    };
    EXPECT_THROW(parseNative(variant("version=\"9\"", "version=\"8\"")), std::exception);
    EXPECT_THROW(parseNative(variant("path=\"docProps/core.xml\"", "path=\"../core.xml\"")),
                 std::exception);
    EXPECT_THROW(parseNative(variant("path=\"docProps/core.xml\"", "path=\"word/document.xml\"")),
                 std::exception);
    EXPECT_THROW(parseNative(variant("target=\"customXml/item1.xml\"", "target=\"missing.xml\"")),
                 std::exception);
    EXPECT_THROW(parseNative(variant("part=\"preserved/0\"", "part=\"preserved/1\"")),
                 std::exception);
}

TEST(NativeFormat, FootnotesRoundTripInV9) {
    Editor e;
    e.replace(u"text");
    const auto id = e.insertFootnote(u"A note with <markup> & \"quotes\"");
    const auto bytes = serializeNative(e.document);
    EXPECT_NE(bytes.find("version=\"9\""), std::string::npos);
    const auto restored = parseNative(bytes);
    ASSERT_EQ(restored.footnotes, e.document.footnotes);
    ASSERT_NE(restored.paragraphs[0].runs.back().note(), nullptr);
    EXPECT_EQ(restored.paragraphs[0].runs.back().note()->id, id);
    auto variant = [&](const std::string &from, const std::string &to) {
        auto text = bytes;
        const auto at = text.find(from);
        EXPECT_NE(at, std::string::npos) << from;
        text.replace(at, from.size(), to);
        return text;
    };
    EXPECT_THROW(parseNative(variant("version=\"9\"", "version=\"8\"")), std::exception);
    EXPECT_THROW(parseNative(variant("<footnote id=", "<footnote extra=\"1\" id=")),
                 std::exception);
    // A reference to a missing footnote.
    EXPECT_THROW(parseNative(variant("<note id=\"" + std::to_string(id),
                                     "<note id=\"" + std::to_string(id + 50))),
                 std::exception);
}

TEST(NativeFormat, CommentsRoundTripInV9) {
    Editor e;
    e.replace(u"first\nsecond line");
    e.selection = {{0, 2}, {1, 6}};
    e.addComment(u"Spans two paragraphs & <more>", "Ana Lima", "2026-11-16T10:00:00Z");
    const auto bytes = serializeNative(e.document);
    EXPECT_NE(bytes.find("version=\"9\""), std::string::npos);
    const auto restored = parseNative(bytes);
    EXPECT_EQ(restored.comments, e.document.comments);
    auto variant = [&](const std::string &from, const std::string &to) {
        auto text = bytes;
        const auto at = text.find(from);
        EXPECT_NE(at, std::string::npos) << from;
        text.replace(at, from.size(), to);
        return text;
    };
    EXPECT_THROW(parseNative(variant("startOffset=\"2\"", "startOffset=\"99\"")), std::exception);
    EXPECT_THROW(parseNative(variant("<comment ", "<comment color=\"red\" ")), std::exception);
}

TEST(NativeFormat, TrackedChangesRoundTripInV10) {
    Editor e;
    e.replace(u"keep old text");
    e.reviewer = "Ana Lima";
    e.reviewDate = "2026-11-16T11:00:00Z";
    e.setTrackChanges(true);
    e.selection = {{0, 5}, {0, 8}};
    e.replace(u"new");
    const auto bytes = serializeNative(e.document);
    EXPECT_NE(bytes.find("version=\"10\""), std::string::npos);
    EXPECT_NE(bytes.find("trackChanges=\"true\""), std::string::npos);
    const auto restored = parseNative(bytes);
    EXPECT_TRUE(restored.trackChanges);
    EXPECT_EQ(restored.revisions, e.document.revisions);
    EXPECT_EQ(restored.paragraphs[0].runs, e.document.paragraphs[0].runs);
    auto variant = [&](const std::string &from, const std::string &to) {
        auto text = bytes;
        const auto at = text.find(from);
        EXPECT_NE(at, std::string::npos) << from;
        text.replace(at, from.size(), to);
        return text;
    };
    EXPECT_THROW(parseNative(variant("<revision ", "<revision color=\"red\" ")), std::exception);
    EXPECT_THROW(parseNative(variant("version=\"10\"", "version=\"9\"")), std::exception);
    // Tracking switched on with no changes yet still needs WFG10; plain files stay older.
    Editor plain;
    plain.replace(u"x");
    EXPECT_EQ(serializeNative(plain.document).find("version=\"10\""), std::string::npos);
    plain.setTrackChanges(true);
    EXPECT_TRUE(parseNative(serializeNative(plain.document)).trackChanges);
}

TEST(NativeFormat, TrackedFormattingRoundTripsInV30) {
    Editor e;
    e.replace(u"keep old text\n");
    e.reviewer = "Ana Lima";
    e.setTrackChanges(true);
    e.selection = {{0, 0}, {1, 0}};
    e.applyStyle("Heading1");
    e.selection = {{0, 5}, {0, 8}};
    e.format([](auto &s) { s.italic = true, s.color = 0xff112233; });
    e.selection = {{1, 0}, {1, 0}};
    e.formatParagraph([](auto &p) { p.list = ListKind::Decimal, p.indentLeft = 18; });
    const auto bytes = serializeNative(e.document);
    EXPECT_NE(bytes.find("version=\"30\""), std::string::npos);
    const auto restored = parseNative(bytes);
    EXPECT_EQ(restored.revisions, e.document.revisions);
    ASSERT_EQ(restored.paragraphs.size(), 2u);
    for (std::size_t i = 0; i < 2; ++i) {
        EXPECT_EQ(restored.paragraphs[i].formatChange, e.document.paragraphs[i].formatChange);
        EXPECT_EQ(restored.paragraphs[i].runs, e.document.paragraphs[i].runs);
    }
    auto variant = [&](const std::string &from, const std::string &to) {
        auto text = bytes;
        const auto at = text.find(from);
        EXPECT_NE(at, std::string::npos) << from;
        text.replace(at, from.size(), to);
        return text;
    };
    EXPECT_THROW(parseNative(variant("version=\"30\"", "version=\"29\"")), std::exception);
    EXPECT_THROW(parseNative(variant("<formatWas ", "<formatWas id=\"1\" ")), std::exception);
    EXPECT_THROW(parseNative(variant("<textWas revision=\"", "<textWas revision=\"9")),
                 std::exception);
    // Accepted, the file is again one that older versions open.
    e.acceptAllChanges();
    EXPECT_EQ(serializeNative(e.document).find("version=\"30\""), std::string::npos);
}

TEST(NativeFormat, TableBordersAndShadingRoundTripInV11) {
    Editor e;
    e.insertTable(2, 2);
    // Tables travel in the ZIP transport; the XML is document.xml.
    auto xml = [](const std::string &bytes) { return opc::read(bytes).at("document.xml"); };
    EXPECT_EQ(xml(serializeNative(e.document)).find("version=\"11\""), std::string::npos);
    e.setTableBorder({0, 0xff000000});
    e.shadeCells(0xffaabbcc);
    const auto bytes = serializeNative(e.document);
    EXPECT_NE(xml(bytes).find("version=\"11\""), std::string::npos);
    const auto restored = parseNative(bytes);
    EXPECT_EQ(restored.tables, e.document.tables);
    auto variant = [&](const std::string &from, const std::string &to) {
        auto parts = opc::read(bytes);
        auto &text = parts.at("document.xml");
        const auto at = text.find(from);
        EXPECT_NE(at, std::string::npos) << from;
        text.replace(at, from.size(), to);
        return opc::write(parts);
    };
    EXPECT_THROW(parseNative(variant("<shade ", "<shade tint=\"1\" ")), std::exception);
    EXPECT_THROW(parseNative(variant("version=\"11\"", "version=\"10\"")), std::exception);
}

TEST(NativeFormat, IndentsAndJustificationRoundTripInV11) {
    Editor e;
    e.replace(u"text");
    auto xml = [](const std::string &bytes) {
        return bytes.starts_with("PK") ? opc::read(bytes).at("document.xml") : bytes;
    };
    EXPECT_EQ(xml(serializeNative(e.document)).find("version=\"11\""), std::string::npos);
    e.formatParagraph([](auto &p) {
        p.indentLeft = 36;
        p.indentFirstLine = -18;
        p.indentRight = 12;
        p.alignment = Alignment::Justify;
    });
    const auto bytes = serializeNative(e.document);
    EXPECT_NE(xml(bytes).find("version=\"11\""), std::string::npos);
    const auto restored = parseNative(bytes);
    EXPECT_EQ(static_cast<const ParagraphFormat &>(restored.paragraphs[0]),
              static_cast<const ParagraphFormat &>(e.document.paragraphs[0]));
    // Earlier versions do not know these attributes.
    ASSERT_FALSE(bytes.starts_with("PK")); // plain text travels as XML
    auto older = bytes;
    older.replace(older.find("version=\"11\""), 12, "version=\"10\"");
    EXPECT_THROW(parseNative(older), std::exception);
}

TEST(NativeFormat, ThemeColoursRoundTripInV12) {
    Editor e;
    e.replace(u"text");
    auto xml = [](const std::string &bytes) {
        return bytes.starts_with("PK") ? opc::read(bytes).at("document.xml") : bytes;
    };
    EXPECT_EQ(xml(serializeNative(e.document)).find("version=\"12\""), std::string::npos);
    auto &run = e.document.paragraphs.edit(0).runs.front();
    run.style.color = 0xff0f4761;
    run.style.theme = {themeColorIndex("accent1"), 0xbf, -1, 0xff0f4761};
    run.direct |= ColorField;
    auto *heading = e.document.styles.find("Heading1");
    heading->character.color = 0xffe97132;
    heading->character.theme = ThemeColor{themeColorIndex("accent2"), -1, 0x99, 0xffe97132};
    const auto bytes = serializeNative(e.document);
    EXPECT_NE(xml(bytes).find("version=\"12\""), std::string::npos);
    EXPECT_NE(xml(bytes).find("theme=\"accent1 s:BF\""), std::string::npos);
    const auto restored = parseNative(bytes);
    EXPECT_EQ(restored.paragraphs[0].runs.front().style, run.style);
    EXPECT_EQ(*restored.styles.find("Heading1"), *heading);
    // Earlier versions do not know the attribute, and malformed values are refused.
    auto older = bytes;
    older.replace(older.find("version=\"12\""), 12, "version=\"11\"");
    EXPECT_THROW(parseNative(older), std::exception);
    auto broken = bytes;
    broken.replace(broken.find("accent1 s:BF"), 12, "accent9 s:BF");
    EXPECT_THROW(parseNative(broken), std::exception);
    // A lapsed reference (colour changed since) is not written.
    run.style.color = 0xff112233;
    heading->character.theme.reset();
    EXPECT_EQ(xml(serializeNative(e.document)).find("theme="), std::string::npos);
}

TEST(NativeFormat, LinksRoundTripInV12) {
    Editor e;
    e.replace(u"a link here");
    e.selection = {{0, 2}, {0, 6}};
    e.setLink("https://example.com/?q=1&r=2");
    const auto bytes = serializeNative(e.document);
    const auto xml = bytes.starts_with("PK") ? opc::read(bytes).at("document.xml") : bytes;
    EXPECT_NE(xml.find("version=\"12\""), std::string::npos);
    const auto restored = parseNative(bytes);
    EXPECT_EQ(restored.paragraphs[0].runs, e.document.paragraphs[0].runs);
    auto unsafe = bytes;
    unsafe.replace(unsafe.find("https://example.com/?q=1&amp;r=2"), 32, "javascript:alert(1)");
    EXPECT_THROW(parseNative(unsafe), std::exception);
}

TEST(NativeFormat, EndnotesRoundTripInV12) {
    Editor e;
    e.replace(u"text");
    e.insertFootnote(u"foot");
    e.insertFootnote(u"end", true);
    const auto bytes = serializeNative(e.document);
    const auto restored = parseNative(bytes);
    EXPECT_EQ(restored.paragraphs[0].runs, e.document.paragraphs[0].runs);
    EXPECT_EQ(restored.footnotes, e.document.footnotes);
}

TEST(NativeFormat, FieldsRoundTripInV12) {
    Editor e;
    e.replace(u"Heading");
    e.applyStyle("Heading1");
    e.insertParagraphBreak();
    e.selection = {{0, 0}, {0, 0}};
    e.insertTableOfContents([](std::size_t) { return 3; });
    const auto bytes = serializeNative(e.document);
    const auto restored = parseNative(bytes);
    EXPECT_EQ(restored.fields, e.document.fields);
    auto broken = bytes;
    const auto at = broken.find("instruction=\"");
    ASSERT_NE(at, std::string::npos);
    broken.insert(at + 13, "&#9;");
    EXPECT_THROW(parseNative(broken), std::exception);
}

TEST(NativeFormat, SectionsRoundTripInV13) {
    Editor e;
    e.replace(u"one two");
    e.selection = {{0, 3}, {0, 3}};
    e.insertSectionBreak(true);
    e.selection = {{0, 0}, {0, 0}};
    auto page = e.sectionPage();
    page.columns = 2;
    e.setPage(page);
    const auto bytes = serializeNative(e.document);
    const auto xml = bytes.starts_with("PK") ? opc::read(bytes).at("document.xml") : bytes;
    EXPECT_NE(xml.find("version=\"13\""), std::string::npos);
    const auto restored = parseNative(bytes);
    EXPECT_EQ(restored.paragraphs[0].sectionBreak, e.document.paragraphs[0].sectionBreak);
    EXPECT_EQ(restored.page, e.document.page);
    auto older = bytes;
    older.replace(older.find("version=\"13\""), 12, "version=\"12\"");
    EXPECT_THROW(parseNative(older), std::exception);
}

namespace {
std::string encode(const std::u16string &text, const char *encoding) {
    UErrorCode error = U_ZERO_ERROR;
    auto *converter = ucnv_open(encoding, &error);
    std::string out(text.size() * 4 + 8, '\0');
    const auto length = ucnv_fromUChars(converter, out.data(), static_cast<int32_t>(out.size()),
                                        reinterpret_cast<const UChar *>(text.data()),
                                        static_cast<int32_t>(text.size()), &error);
    ucnv_close(converter);
    EXPECT_TRUE(U_SUCCESS(error)) << encoding;
    out.resize(static_cast<std::size_t>(length));
    return out;
}
} // namespace

TEST(PlainText, DecodesTheWorldsCommonEncodings) {
    // Marked and unmarked Unicode, with Windows and old Mac line endings.
    const std::u16string mixed = u"English, Ελληνικά, Русский, العربية, עברית, हिन्दी, ไทย, "
                                 u"中文, 日本語, 한국어 🙂";
    for (const char *encoding : {"UTF-8", "UTF-16LE", "UTF-16BE"}) {
        const auto plain = encode(mixed + u"\r\nsecond\rthird", encoding);
        const auto decoded = decodePlainText(plain);
        EXPECT_EQ(decoded.text, mixed + u"\nsecond\nthird") << encoding;
        EXPECT_EQ(decoded.format.encoding, encoding);
    }
    EXPECT_EQ(decodePlainText("\xef\xbb\xbf" "caf\xc3\xa9").text, u"café");
    EXPECT_EQ(decodePlainText("\xff\xfe" + encode(u"Ω", "UTF-16LE")).format.encoding, "UTF-16LE");
    EXPECT_EQ(decodePlainText(std::string("\xff\xfe\0\0", 4) + encode(u"Ω", "UTF-32LE")).text, u"Ω");
    // Legacy code pages, detected from the bytes.
    struct Sample {
        const char *encoding;
        std::u16string text;
    };
    const std::vector<Sample> samples{
        {"Shift_JIS", u"日本語の文章です。これは文字コードの判定を確かめるための長めの文章で、"
                      u"ひらがなとカタカナと漢字を含んでいます。東京都の天気は晴れです。"},
        {"GB18030", u"这是一段用于检测字符编码的中文文本。我们希望软件能够正确地识别简体中文，"
                    u"并且显示所有的汉字。北京的天气很好，大家都很高兴。"},
        {"Big5", u"這是一段用於檢測字元編碼的繁體中文文字。我們希望軟體能夠正確地識別繁體中文，"
                 u"並且顯示所有的漢字。臺北的天氣很好，大家都很高興。"},
        {"EUC-KR", u"이것은 문자 인코딩을 확인하기 위한 한국어 문장입니다. 프로그램이 한글을 "
                   u"올바르게 인식하고 표시하기를 바랍니다. 서울의 날씨는 맑습니다."},
        {"windows-1251", u"Это русский текст для проверки определения кодировки. Программа "
                         u"должна правильно распознать кириллицу и показать все буквы. "
                         u"Сегодня в Москве хорошая погода, и все люди очень довольны."},
        // Short Big5 text, once taken for Thai.
        {"Big5", u"今天臺北的天氣非常好，陽光明媚。\n感謝您的快速回覆和幫助。\n學生們正在圖書館裡安靜地學習。"},
        {"windows-874", u"วันนี้อากาศที่กรุงเทพดีมากและมีแดดจัด ขอบคุณสำหรับคำตอบที่รวดเร็วและความช่วยเหลือ "
                        u"นักเรียนกำลังอ่านหนังสืออย่างเงียบ ๆ ในห้องสมุด"},
        {"windows-1252", u"Le café était très agréable, et la crème brûlée était délicieuse. "
                         u"Où êtes-vous allés pendant les vacances d'été ? À bientôt !"},
    };
    for (const auto &sample : samples) {
        const auto decoded = decodePlainText(encode(sample.text, sample.encoding));
        EXPECT_EQ(decoded.text, sample.text) << sample.encoding << " detected as " << decoded.format.encoding;
    }
    // Control characters other than tabs and line breaks are dropped.
    EXPECT_EQ(decodePlainText(std::string("a\0b\tc\fd", 7)).text, u"ab\tc\nd");
}

TEST(PlainText, PreservesMixedLineEndingsAndUnicodeByteOrderMark) {
    const std::string original = "\xef\xbb\xbf" "one\r\ntwo\rthree\nfour\xe2\x80\xa8";
    const auto decoded = decodePlainText(original);
    EXPECT_EQ(decoded.text, u"one\ntwo\nthree\nfour\n");
    EXPECT_TRUE(decoded.format.byteOrderMark);
    EXPECT_EQ(encodePlainText(decoded.text, decoded.format), original);
    EXPECT_EQ(encodePlainText(u"edited\ntwo\nthree\nfour\n", decoded.format),
              "\xef\xbb\xbf" "edited\r\ntwo\rthree\nfour\xe2\x80\xa8");
}

TEST(PlainText, SelectedEncodingReportsInvalidInputAndUnrepresentableOutput) {
    EXPECT_EQ(decodePlainText("caf\xe9", "windows-1252").text, u"café");
    EXPECT_THROW(decodePlainText("caf\xe9", "UTF-8"), std::runtime_error);
    EXPECT_THROW(decodePlainText("\xef\xbb\xbf" "text", "UTF-16LE"), std::runtime_error);
    const std::string utf16("\xff\xfe" "x\0", 4);
    const auto selected = decodePlainText(utf16, "UTF-16");
    EXPECT_EQ(selected.text, u"x");
    EXPECT_EQ(encodePlainText(selected.text, selected.format), utf16);
    const auto latin = decodePlainText("caf\xe9\r\n", "windows-1252");
    EXPECT_EQ(encodePlainText(latin.text, latin.format), "caf\xe9\r\n");
    EXPECT_THROW(encodePlainText(u"Arabic العربية", latin.format), std::runtime_error);
    EXPECT_TRUE(decodePlainText(std::string("a\0b", 3)).discardedControls);
}

TEST(NativeFormat, UnequalMarginsNeedWfg21Only) {
    Document document;
    document.page.setMargins(72);
    EXPECT_EQ(serializeNative(document).find("version=\"21\""), std::string::npos);
    document.page.marginLeft = 90;
    document.page.marginRight = 90;
    const auto bytes = serializeNative(document);
    EXPECT_NE(bytes.find("version=\"21\""), std::string::npos);
    EXPECT_EQ(parseNative(bytes).page, document.page);
    // WFG20 doesn't know separate margins.
    auto older = bytes;
    older.replace(older.find("version=\"21\""), 12, "version=\"20\"");
    EXPECT_THROW(parseNative(older), std::runtime_error);

    // A section with its own unequal margins also needs WFG21.
    Editor e;
    e.replace(u"one");
    e.insertSectionBreak(false);
    auto page = e.document.page;
    page.marginBottom = 30;
    e.setPage(page);
    const auto sectioned = serializeNative(e.document);
    EXPECT_NE(sectioned.find("version=\"21\""), std::string::npos);
    const auto read = parseNative(sectioned);
    ASSERT_EQ(read.paragraphs.size(), e.document.paragraphs.size());
    for (std::size_t i = 0; i < read.paragraphs.size(); ++i)
        EXPECT_EQ(read.paragraphs[i].sectionBreak.has_value(),
                  e.document.paragraphs[i].sectionBreak.has_value());
    EXPECT_EQ(read.page, e.document.page);
}

TEST(NativeFormat, UnderlineStylesNeedWfg21Only) {
    Editor e;
    e.replace(u"plain");
    e.selection = {{0, 0}, {0, 5}};
    e.format([](CharacterStyle &s) { s.underline = true; });
    EXPECT_EQ(serializeNative(e.document).find("version=\"21\""), std::string::npos);
    e.format([](CharacterStyle &s) { s.underlineStyle = UnderlineStyle::Wavy; });
    const auto bytes = serializeNative(e.document);
    EXPECT_NE(bytes.find("version=\"21\""), std::string::npos);
    EXPECT_NE(bytes.find("underlineStyle=\"wavy\""), std::string::npos);
    const auto read = parseNative(bytes);
    EXPECT_EQ(read.paragraphs[0].runs[0].style, e.document.paragraphs[0].runs[0].style);
    // WFG20 doesn't know underline styles, and a style needs the underline on.
    auto older = bytes;
    older.replace(older.find("version=\"21\""), 12, "version=\"20\"");
    EXPECT_THROW(parseNative(older), std::runtime_error);
    auto off = bytes;
    off.replace(off.find("underline=\"true\""), 16, "underline=\"false\"");
    EXPECT_THROW(parseNative(off), std::runtime_error);
}

TEST(NativeFormat, CapitalsNeedWfg21Only) {
    Editor e;
    e.replace(u"plain");
    EXPECT_EQ(serializeNative(e.document).find("version=\"21\""), std::string::npos);
    e.selection = {{0, 0}, {0, 5}};
    e.format([](CharacterStyle &s) { s.smallCaps = true; });
    const auto bytes = serializeNative(e.document);
    EXPECT_NE(bytes.find("version=\"21\""), std::string::npos);
    EXPECT_NE(bytes.find("smallCaps=\"true\""), std::string::npos);
    EXPECT_EQ(parseNative(bytes).paragraphs[0].runs[0].style, e.document.paragraphs[0].runs[0].style);
    auto older = bytes;
    older.replace(older.find("version=\"21\""), 12, "version=\"20\"");
    EXPECT_THROW(parseNative(older), std::runtime_error);

    Document document;
    NamedCharacterStyle shout;
    shout.id = shout.name = "Shout";
    shout.character.caps = true;
    document.styles.characterStyles.push_back(shout);
    const auto read = parseNative(serializeNative(document));
    ASSERT_EQ(read.styles.characterStyles.size(), 1u);
    EXPECT_EQ(read.styles.characterStyles[0].character, shout.character);
    EXPECT_TRUE(inheritedCharacter(read.styles, CharacterStyle{}, "Shout").caps);
}

TEST(NativeFormat, ThemeFontsNeedWfg26Only) {
    Editor e;
    e.replace(u"plain");
    EXPECT_EQ(serializeNative(e.document).find("version=\"26\""), std::string::npos);
    e.selection = {{0, 0}, {0, 5}};
    e.format([](CharacterStyle &s) {
        s.family = "Aptos";
        s.themeFont = makeThemeFont(ThemeFontSlot::Minor, s.family);
    });
    const auto bytes = serializeNative(e.document);
    EXPECT_NE(bytes.find("version=\"26\""), std::string::npos);
    EXPECT_NE(bytes.find("themeFont=\"minor\""), std::string::npos);
    EXPECT_EQ(parseNative(bytes).paragraphs[0].runs[0].style, e.document.paragraphs[0].runs[0].style);
    auto older = bytes;
    older.replace(older.find("version=\"26\""), 12, "version=\"25\"");
    EXPECT_THROW(parseNative(older), std::runtime_error);
    auto unknown = bytes;
    unknown.replace(unknown.find("themeFont=\"minor\""), 17, "themeFont=\"other\"");
    EXPECT_THROW(parseNative(unknown), std::runtime_error);
    // Another font drops the reference, and with it the need for WFG26.
    e.format([](CharacterStyle &s) { s.family = "Georgia"; });
    EXPECT_EQ(serializeNative(e.document).find("themeFont"), std::string::npos);
    EXPECT_NO_THROW(parseNative(serializeNative(e.document)));

    Document document;
    NamedCharacterStyle title;
    title.id = title.name = "Themed";
    title.character.family = "Aptos Display";
    title.character.themeFont = makeThemeFont(ThemeFontSlot::Major, "Aptos Display");
    document.styles.characterStyles.push_back(title);
    const auto read = parseNative(serializeNative(document));
    ASSERT_EQ(read.styles.characterStyles.size(), 1u);
    EXPECT_EQ(read.styles.characterStyles[0].character, title.character);
}

TEST(NativeFormat, LineHeightsNeedWfg27Only) {
    Editor e;
    e.replace(u"plain");
    e.formatParagraph([](auto &p) { p.setLineHeight(LineRule::Exactly, 14.35); });
    const auto bytes = serializeNative(e.document);
    EXPECT_NE(bytes.find("version=\"27\""), std::string::npos);
    EXPECT_NE(bytes.find("lineRule=\"exactly\" lineHeight=\"287\""), std::string::npos);
    EXPECT_EQ(parseNative(bytes).paragraphs[0].lineHeight, (LineHeight{LineRule::Exactly, 287}));
    auto changed = [&](const std::string &from, const std::string &to) {
        auto copy = bytes;
        copy.replace(copy.find(from), from.size(), to);
        return copy;
    };
    EXPECT_THROW(parseNative(changed("version=\"27\"", "version=\"26\"")), std::runtime_error);
    EXPECT_THROW(parseNative(changed(" lineHeight=\"287\"", "")), std::runtime_error);
    EXPECT_THROW(parseNative(changed("exactly", "roughly")), std::runtime_error);
    EXPECT_THROW(parseNative(changed("\"287\"", "\"0\"")), std::runtime_error);
    e.formatParagraph([](auto &p) { p.setLineMultiple(1.5); });
    EXPECT_EQ(serializeNative(e.document).find("version=\"27\""), std::string::npos);

    Document document;
    ParagraphStyle form;
    form.id = form.name = "Form";
    form.basedOn = "Normal";
    form.paragraph.lineSpacing = 1;
    form.paragraph.lineHeight = LineHeight{LineRule::AtLeast, 400};
    document.styles.paragraphStyles.push_back(form);
    const auto read = parseNative(serializeNative(document));
    EXPECT_EQ(read.styles.paragraphStyles.back().paragraph, form.paragraph);
    EXPECT_EQ(resolveStyle(read.styles, "Form").paragraph.lineHeight, *form.paragraph.lineHeight);
}

TEST(NativeFormat, CharacterStylesKeepTheirUnderlineStyle) {
    Document document;
    NamedCharacterStyle emphasis;
    emphasis.id = emphasis.name = "Emphasis";
    emphasis.character.underline = true;
    emphasis.character.underlineStyle = UnderlineStyle::Double;
    document.styles.characterStyles.push_back(emphasis);
    const auto bytes = serializeNative(document);
    EXPECT_NE(bytes.find("version=\"21\""), std::string::npos);
    const auto read = parseNative(bytes);
    ASSERT_EQ(read.styles.characterStyles.size(), 1u);
    EXPECT_EQ(read.styles.characterStyles[0].character, emphasis.character);
    // A run in that style is drawn with a double underline.
    const auto shown = inheritedCharacter(read.styles, CharacterStyle{}, "Emphasis");
    EXPECT_TRUE(shown.underline);
    EXPECT_EQ(shown.underlineStyle, UnderlineStyle::Double);
}

TEST(NativeFormat, RoundTripsWfg22TableGeometry) {
    Editor editor;
    editor.insertTable(3, 2);
    editor.replace(u"cell");
    editor.selection = {{0, 0}, {0, 4}};
    editor.format([](CharacterStyle &style) { style.bold = true; });
    editor.formatParagraph([](ParagraphFormat &format) { format.spaceBefore = 7; });
    auto &table = editor.document.tables[0];
    table.padding = {1.25, 2.5, 3.75, 5};
    table.minimumRowHeight = 0;
    table.rowHeights = {{RowHeightRule::Auto, 0}, {RowHeightRule::AtLeast, 32.5},
                        {RowHeightRule::Exact, 18.25}};
    table.cellFormats = {{0, 0, {0, 1, 2, 3}, CellVerticalAlignment::Center},
                         {1, 1, {4, 3, 2, 1}, CellVerticalAlignment::Bottom},
                         {2, 0, {2, 2, 2, 2}, CellVerticalAlignment::Top}};
    const auto bytes = serializeNative(editor.document);
    EXPECT_NE(opc::read(bytes).at("document.xml").find("version=\"22\""), std::string::npos);
    const auto restored = parseNative(bytes);
    EXPECT_EQ(restored.styles, editor.document.styles);
    EXPECT_EQ(restored.tables, editor.document.tables);
    ASSERT_EQ(restored.paragraphs.size(), editor.document.paragraphs.size());
    for (std::size_t i = 0; i < restored.paragraphs.size(); ++i) {
        auto expected = editor.document.paragraphs[i];
        expected.revision = 0; // transient layout-cache generation is not file content
        EXPECT_EQ(restored.paragraphs[i], expected) << i;
    }
    EXPECT_EQ(parseNative(serializeNative(restored)).tables, restored.tables);
}

TEST(NativeFormat, DefaultTableGeometryKeepsWfg21Readable) {
    Editor editor;
    editor.insertTable(1, 1);
    editor.document.page.marginLeft += 1;
    const auto bytes = serializeNative(editor.document);
    EXPECT_NE(opc::read(bytes).at("document.xml").find("version=\"21\""), std::string::npos);
    const auto restored = parseNative(bytes);
    EXPECT_EQ(restored.tables, editor.document.tables);
    EXPECT_EQ(restored.tables[0].padding, CellPadding{});
    EXPECT_EQ(restored.tables[0].minimumRowHeight, 24);
    EXPECT_TRUE(restored.tables[0].rowHeights.empty());
    EXPECT_TRUE(restored.tables[0].cellFormats.empty());
    for (int feature = 0; feature < 4; ++feature) {
        auto document = editor.document;
        auto &table = document.tables[0];
        if (feature == 0) table.padding.left = 6;
        if (feature == 1) table.minimumRowHeight = 12;
        if (feature == 2) table.rowHeights = {{RowHeightRule::Exact, 20}};
        if (feature == 3) table.cellFormats = {{0, 0, {}, CellVerticalAlignment::Center}};
        EXPECT_NE(opc::read(serializeNative(document)).at("document.xml").find("version=\"22\""),
                  std::string::npos);
    }
}

TEST(NativeFormat, RejectsMalformedWfg22TableGeometry) {
    // Keep the surrounding WFG22 document valid so rejection exercises geometry.
    Editor seed;
    seed.insertTable(1, 1);
    seed.document.tables[0].minimumRowHeight = 0;
    const auto seedXml = opc::read(serializeNative(seed.document)).at("document.xml");
    const auto stylesBegin = seedXml.find("<style ");
    const auto stylesEnd = seedXml.find("<table ");
    ASSERT_NE(stylesBegin, std::string::npos);
    ASSERT_NE(stylesEnd, std::string::npos);
    ASSERT_LT(stylesBegin, stylesEnd);
    const auto stylesXml = seedXml.substr(stylesBegin, stylesEnd - stylesBegin);
    const auto package = [&stylesXml](const std::string &attrs, const std::string &children,
                            const std::string &version = "22", int rows = 1) {
        return opc::write({{"document.xml", "<wordforge version='" + version +
            "' nextId='99'>" + stylesXml + "<table id='10' rows='" + std::to_string(rows) +
            "' columns='1' " + attrs + ">" + children +
            "</table><p id='1' table='10' row='0' column='0'/>" +
            (rows == 2 ? "<p id='3' table='10' row='1' column='0'/>" : "") +
            "<p id='2'/></wordforge>"}});
    };
    EXPECT_NO_THROW(parseNative(package("", "")));
    for (const auto *attrs : {"paddingTop='-1'", "paddingRight='nan'", "paddingBottom='inf'",
                              "paddingLeft='145'", "minimumRowHeight='-1'",
                              "minimumRowHeight='2881'", "paddingTop='1' paddingTop='2'",
                              "future='1'"})
        EXPECT_THROW(parseNative(package(attrs, "")), std::exception) << attrs;
    const std::string cell = "<cellFormat row='0' column='0' paddingTop='1' paddingRight='2' "
                             "paddingBottom='3' paddingLeft='4' alignment='center'/>";
    const std::string row = "<rowHeight rule='exact' points='20'/>";
    EXPECT_NO_THROW(parseNative(package("", cell + row)));
    EXPECT_THROW(parseNative(package("", cell + cell)), std::exception);
    EXPECT_THROW(parseNative(package("", row + row)), std::exception);
    EXPECT_THROW(parseNative(package("", row, "22", 2)), std::exception);
    for (const auto *child : {
             "<cellFormat row='1' column='0'/>", "<cellFormat row='0' column='1'/>",
             "<cellFormat row='0.0' column='0'/>", "<cellFormat row='0'/>",
             "<cellFormat row='0' column='0' alignment='middle'/>",
             "<cellFormat row='0' column='0' paddingLeft='-1'/>",
             "<cellFormat row='0' column='0' future='1'/>",
             "<cellFormat row='0' column='0'><future/></cellFormat>",
             "<rowHeight rule='unknown' points='1'/>", "<rowHeight rule='exact'/>",
             "<rowHeight rule='auto' points='1'/>", "<rowHeight rule='exact' points='0'/>",
             "<rowHeight rule='atLeast' points='0'/>",
             "<rowHeight rule='exact' points='-1'/>", "<rowHeight rule='exact' points='nan'/>",
             "<rowHeight rule='exact' points='2881'/>", "<rowHeight points='20'/>",
             "<rowHeight rule='auto' points='0' future='1'/>",
             "<rowHeight rule='auto' points='0'><future/></rowHeight>"})
        EXPECT_THROW(parseNative(package("", child)), std::exception) << child;
    EXPECT_THROW(parseNative(package("paddingLeft='1'", "", "21")), std::exception);
    EXPECT_THROW(parseNative(package("", cell, "21")), std::exception);
    EXPECT_THROW(parseNative(package("", row, "21")), std::exception);
}

TEST(NativeFormat, RowPaginationSelectsWfg23AndPreservesSemanticParagraphs) {
    for (bool headersOnly : {false, true}) {
        Editor e;
        e.insertTable(2, 1);
        e.replace(u"semantic");
        e.selection = {{0, 0}, {0, 8}};
        e.format([](CharacterStyle &style) { style.bold = true; });
        e.formatParagraph([](ParagraphFormat &format) { format.spaceBefore = 7; });
        if (headersOnly) e.setTableHeaderRows(1);
        else e.setRowAllowSplit(false);
        auto bytes = serializeNative(e.document);
        EXPECT_NE(opc::read(bytes).at("document.xml").find("version=\"23\""), std::string::npos);
        auto back = parseNative(bytes);
        EXPECT_EQ(back.tables, e.document.tables);
        EXPECT_EQ(back.styles, e.document.styles);
        auto expected = e.document.paragraphs[0];
        expected.revision = 0;
        EXPECT_EQ(back.paragraphs[0], expected);
        EXPECT_EQ(parseNative(serializeNative(back)).tables, back.tables);
    }
    Editor defaults;
    defaults.insertTable(2, 1);
    defaults.document.tables[0].rowCantSplit = {false, false};
    auto bytes = serializeNative(defaults.document);
    EXPECT_EQ(opc::read(bytes).at("document.xml").find("version=\"23\""), std::string::npos);
    auto old = parseNative(bytes);
    EXPECT_TRUE(old.tables[0].rowCantSplit.empty());
    EXPECT_EQ(old.tables[0].headerRows, 0u);
}

TEST(NativeFormat, StrictWfg23RowPaginationAndOlderVersionRejection) {
    Editor e;
    e.insertTable(2, 1);
    e.setTableHeaderRows(1);
    e.document.tables[0].widths = {100}; // ensure a nonempty table element
    const auto xml = opc::read(serializeNative(e.document)).at("document.xml");
    auto package = [&](const std::string &attrs, const std::string &children,
                       const std::string &version = "23") {
        auto candidate = xml;
        auto at = candidate.find("headerRows=\"1\"");
        candidate.replace(at, std::string("headerRows=\"1\"").size(), attrs);
        candidate.insert(candidate.find("</table>"), children);
        at = candidate.find("version=\"23\"");
        candidate.replace(at, std::string("version=\"23\"").size(), "version=\"" + version + "\"");
        return opc::write({{"document.xml", candidate}});
    };
    const std::string flag = "<rowPagination cantSplit='true'/>";
    EXPECT_NO_THROW(parseNative(package("", flag + flag)));
    for (auto attrs : {"headerRows='3'", "headerRows='-1'", "headerRows='1.5'",
                       "headerRows='1' headerRows='1'"})
        EXPECT_THROW(parseNative(package(attrs, "")), std::exception) << attrs;
    for (const auto &children : {flag, flag + flag + flag,
            std::string("<rowPagination/><rowPagination/>"),
            std::string("<rowPagination cantSplit='1'/>") + flag,
            std::string("<rowPagination cantSplit='true' extra='1'/>") + flag,
            std::string("<rowPagination cantSplit='true'><x/></rowPagination>") + flag})
        EXPECT_THROW(parseNative(package("", children)), std::exception) << children;
    for (auto version : {"5", "21", "22"}) {
        EXPECT_THROW(parseNative(package("headerRows='1'", "", version)), std::exception);
        EXPECT_THROW(parseNative(package("", flag + flag, version)), std::exception);
    }
}
TEST(MailMerge, ReadsQuotedUtf8CsvWithBomAndEmbeddedNewlines) {
    const auto data = readMailMergeCsv(
        "\xef\xbb\xbf" "Name,Address,Note\r\n"
        "Zo\xc3\xab,\"31 Main St, Apt 1\",\"Line 1\r\nLine \"\"2\"\"\"\r\n"
        "Pat,,\r\n");
    EXPECT_EQ(data.columns, (std::vector<std::u16string>{u"Name", u"Address", u"Note"}));
    EXPECT_EQ(data.records,
              (std::vector<std::vector<std::u16string>>{
                  {u"Zo\u00eb", u"31 Main St, Apt 1", u"Line 1\nLine \"2\""},
                  {u"Pat", u"", u""}}));
}

TEST(MailMerge, RejectsAmbiguousOrMalformedCsv) {
    EXPECT_THROW(readMailMergeCsv("Name,Name\nA,B"), std::invalid_argument);
    EXPECT_THROW(readMailMergeCsv("Name,\nA,B"), std::invalid_argument);
    EXPECT_THROW(readMailMergeCsv("Name,Address\nA"), std::invalid_argument);
    EXPECT_THROW(readMailMergeCsv("Name\n\"A"), std::invalid_argument);
    EXPECT_THROW(readMailMergeCsv("Name\n\"A\"B"), std::invalid_argument);
    EXPECT_THROW(readMailMergeCsv("Name\nA\"B"), std::invalid_argument);
}

TEST(MailMerge, SkipsBlankLines) {
    const auto data = readMailMergeCsv("Name,City\r\n\r\nAda,London\r\n\nGrace,Arlington\r\n\r\n");
    ASSERT_EQ(data.records.size(), 2u);
    EXPECT_EQ(data.records[1][0], u"Grace");
    EXPECT_THROW(readMailMergeCsv("Name,City\n\n"), std::invalid_argument);
}
TEST(MailMerge, ReplacesSplitFieldsWithoutEditingTheTemplateOrRecursing) {
    Document document;
    CharacterStyle bold;
    bold.bold = true;
    document.paragraphs.edit(0).runs = {
        wf::Run(u"Dear "), wf::Run(u"{{Na", bold), wf::Run(u"me}}", bold), wf::Run(u" / {{Note}}")};
    document.paragraphs.edit(0).runs[1].direct = BoldField;
    document.paragraphs.edit(0).runs[2].direct = BoldField;
    const auto data = readMailMergeCsv("Name,Note\nAda,{{Name}}\nBen,\"A\nB\"");
    const auto first = mergeMailRecord(document, data, 0);
    const auto second = mergeMailRecord(document, data, 1);
    EXPECT_EQ(first.text(), u"Dear Ada / {{Name}}");
    EXPECT_EQ(second.text(), u"Dear Ben / A\nB");
    ASSERT_GE(first.paragraphs[0].runs.size(), 3u);
    EXPECT_TRUE(first.paragraphs[0].runs[1].style.bold);
    EXPECT_EQ(document.text(), u"Dear {{Name}} / {{Note}}");
    EXPECT_THROW(mergeMailRecord(document, data, 2), std::out_of_range);
}

TEST(MailMerge, ReportsMissingColumnBeforeGeneratingDocuments) {
    Document document;
    document.paragraphs.edit(0).runs = {wf::Run(u"Dear {{Name}}")};
    EXPECT_THROW(mergeMailRecord(document, readMailMergeCsv("Address\nMain Street"), 0),
                 std::invalid_argument);
}
