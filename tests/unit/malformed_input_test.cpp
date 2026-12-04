// Damaged and hostile input for every import adapter. Each adapter must either reject the
// input with a std::exception or return a document that passes validateDocument.
#include "core/formats/document_file.hpp"
#include "core/formats/mail_merge.hpp"
#include "core/formats/zip_package.hpp"
#include "tools/fuzz/format_fuzzer.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace wf {
namespace {
enum class Outcome { Rejected, Accepted };

// Selector order of tools/fuzz/format_fuzzer.cpp.
constexpr DocumentFormat adapters[]{
    DocumentFormat::Native,   DocumentFormat::Docx, DocumentFormat::Docm,
    DocumentFormat::Dotx,     DocumentFormat::Dotm, DocumentFormat::PlainText,
    DocumentFormat::Rtf,      DocumentFormat::Markdown, DocumentFormat::Odt,
    DocumentFormat::Ott,      DocumentFormat::Html, DocumentFormat::Mhtml,
    DocumentFormat::Doc,
};

Outcome parse(DocumentFormat format, const std::string &bytes) {
    fuzz::ensureGuiApplication();
    DocumentFileImport imported;
    try {
        imported = readDocumentFile(format, bytes);
    } catch (const std::exception &) {
        return Outcome::Rejected;
    }
    EXPECT_NO_THROW(validateDocument(imported.document));
    return Outcome::Accepted;
}

std::string zip(opc::Parts parts) { return opc::write(parts); }

std::string nested(std::string_view open, std::string_view close, std::size_t depth,
                   std::string_view inner = "x") {
    std::string text;
    for (std::size_t i = 0; i < depth; ++i)
        text += open;
    text += inner;
    for (std::size_t i = 0; i < depth; ++i)
        text += close;
    return text;
}

std::string docxWithBody(const std::string &body) {
    return zip({{"[Content_Types].xml",
                 R"(<?xml version="1.0"?><Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">)"
                 R"(<Default Extension="xml" ContentType="application/xml"/>)"
                 R"(<Override PartName="/word/document.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml"/></Types>)"},
                {"_rels/.rels",
                 R"(<?xml version="1.0"?><Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">)"
                 R"(<Relationship Id="r1" Type="http://schemas.openxmlformats.org/officeDocument/2006/relationships/officeDocument" Target="word/document.xml"/></Relationships>)"},
                {"word/document.xml",
                 R"(<?xml version="1.0"?><w:document xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main"><w:body>)" +
                     body + "</w:body></w:document>"}});
}
} // namespace

// Every truncation and a sweep of single-byte damage of a valid file of each adapter.
TEST(MalformedInput, TruncatedAndDamagedFilesAreRejectedOrValid) {
    std::vector<std::size_t> covered(std::size(adapters) + 1);
    for (const auto &seed : fuzz::seeds()) {
        const auto selector = static_cast<unsigned char>(seed[0]);
        ++covered[selector];
        if (selector == std::size(adapters))
            continue; // CSV: HostileMailMergeCsvIsRejectedOrUsable
        const auto file = seed.substr(1);
        // Seeds are documents, not templates or macro packages: macro-enabled formats refuse
        // a DOCX without macros and the OpenDocument template reader refuses a document.
        const bool otherKind = adapters[selector] == DocumentFormat::Docm ||
                               adapters[selector] == DocumentFormat::Dotm ||
                               adapters[selector] == DocumentFormat::Ott;
        EXPECT_EQ(parse(adapters[selector], file),
                  otherKind ? Outcome::Rejected : Outcome::Accepted)
            << "seed " << selector;
        const auto step = std::max<std::size_t>(1, file.size() / 97);
        std::size_t rejected = 0;
        for (std::size_t length = 0; length < file.size(); length += step)
            rejected += parse(adapters[selector], file.substr(0, length)) == Outcome::Rejected;
        // Packages and structured formats cannot be cut anywhere and still load.
        if (adapters[selector] != DocumentFormat::PlainText &&
            adapters[selector] != DocumentFormat::Markdown &&
            adapters[selector] != DocumentFormat::Html)
            EXPECT_GT(rejected, 0u) << "seed " << selector;
        for (std::size_t at = 0; at < file.size(); at += step)
            for (const unsigned char value : {0x00, 0x3c, 0x7b, 0xff}) {
                auto damaged = file;
                damaged[at] = static_cast<char>(value);
                parse(adapters[selector], damaged);
            }
    }
    // Every adapter has at least one seed (DOC: the Word-saved fixtures).
    for (std::size_t selector = 0; selector < covered.size(); ++selector)
        EXPECT_GT(covered[selector], 0u) << "no seed for selector " << selector;
}

TEST(MalformedInput, PackagePartsThatAreDamagedOrMissingAreRejectedOrValid) {
    const auto seeds = fuzz::seeds();
    for (const auto selector : {1u, 8u}) { // DOCX, ODT
        const auto parts = opc::read(seeds[selector].substr(1));
        for (const auto &[name, content] : parts) {
            auto without = parts;
            without.erase(name);
            parse(adapters[selector], zip(without));
            auto cut = parts;
            cut[name] = content.substr(0, content.size() / 2);
            parse(adapters[selector], zip(cut));
            auto empty = parts;
            empty[name].clear();
            parse(adapters[selector], zip(empty));
        }
    }
}

TEST(MalformedInput, HostileDocxIsBoundedAndRejectedOrValid) {
    // Deep element nesting, an entity-expansion attempt, a cyclic-looking relationship and
    // a declared size far beyond the package limit.
    parse(DocumentFormat::Docx, docxWithBody(nested("<w:sdt><w:sdtContent>",
                                                    "</w:sdtContent></w:sdt>", 20000,
                                                    "<w:p><w:r><w:t>x</w:t></w:r></w:p>")));
    parse(DocumentFormat::Docx,
          docxWithBody(nested("<w:p><w:r><w:t>", "</w:t></w:r></w:p>", 20000)));
    const std::string laughs = R"(<?xml version="1.0"?><!DOCTYPE d [<!ENTITY a "aaaaaaaaaa">)"
                               R"(<!ENTITY b "&a;&a;&a;&a;&a;&a;&a;&a;&a;&a;">)"
                               R"(<!ENTITY c "&b;&b;&b;&b;&b;&b;&b;&b;&b;&b;">]>)";
    auto parts = opc::read(docxWithBody("<w:p><w:r><w:t>&c;</w:t></w:r></w:p>"));
    parts["word/document.xml"].replace(0, parts["word/document.xml"].find("<w:document"),
                                       laughs);
    parse(DocumentFormat::Docx, zip(parts));
    parse(DocumentFormat::Docx, docxWithBody(std::string(200000, '<')));
    parse(DocumentFormat::Docx, docxWithBody(R"(<w:p><w:hyperlink r:id="r1"/></w:p>)"));
    parse(DocumentFormat::Docx, docxWithBody(R"(<w:tbl><w:tr><w:tc></w:tc></w:tr></w:tbl>)"));
    parse(DocumentFormat::Docx, docxWithBody(R"(<w:tbl><w:tblGrid/><w:tr/></w:tbl>)"));
    parse(DocumentFormat::Docx,
          docxWithBody(R"(<w:p><w:pPr><w:numPr><w:ilvl w:val="99999999999"/><w:numId w:val="-1"/></w:numPr></w:pPr></w:p>)"));
    parse(DocumentFormat::Docx,
          docxWithBody(R"(<w:p><w:r><w:rPr><w:sz w:val="-40"/></w:rPr><w:t>x</w:t></w:r></w:p>)"
                       R"(<w:sectPr><w:pgSz w:w="0" w:h="99999999"/><w:pgMar w:top="-99999"/><w:cols w:num="999"/></w:sectPr>)"));
    EXPECT_EQ(parse(DocumentFormat::Docx, std::string("PK\x03\x04", 4) + std::string(64, '\0')),
              Outcome::Rejected);
}

TEST(MalformedInput, HostileTextFormatsAreBoundedAndRejectedOrValid) {
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    // RTF: deep groups, a binary run longer than the file, out-of-range Unicode, tables.
    EXPECT_EQ(parse(DocumentFormat::Rtf, R"({\rtf1)" + nested("{", "}", 100000) + "}"),
              Outcome::Rejected);
    parse(DocumentFormat::Rtf, R"({\rtf1 \bin999999999 x})");
    parse(DocumentFormat::Rtf, R"({\rtf1 香9999999 \u-99999999 즙99 x})");
    parse(DocumentFormat::Rtf, R"({\rtf1 \trowd\cellx-5\cellx99999999 a\cell\row\cell\row})");
    parse(DocumentFormat::Rtf, R"({\rtf1 {\fonttbl)" + nested("{\\f1 ", "}", 1000) + "}}");
    // HTML and MHTML: deep nesting, unclosed tables, bad base64 and boundaries.
    // Qt's reader is quadratic in nesting, so deep nesting is refused before it runs.
    EXPECT_EQ(parse(DocumentFormat::Html, nested("<div>", "</div>", 100000)), Outcome::Rejected);
    EXPECT_EQ(parse(DocumentFormat::Html, nested("<ul><li>", "", 5000)), Outcome::Rejected);
    EXPECT_EQ(parse(DocumentFormat::Html, nested("<div>", "</div>", 200)), Outcome::Accepted);
    // Unclosed paragraphs and list items are ordinary HTML, not nesting.
    EXPECT_EQ(parse(DocumentFormat::Html, "<ul>" + nested("<li>item<p>text", "", 3000) + "</ul>"),
              Outcome::Accepted);
    parse(DocumentFormat::Html, nested("<table><tr><td>", "", 200));
    parse(DocumentFormat::Html, std::string(200000, '<') + "a");
    // Font-relative CSS units, found by fuzzing (Qt measures them with the font system).
    parse(DocumentFormat::Html, R"(<p style="margin-right:0Ex;text-indent:2em">a</p>)");
    parse(DocumentFormat::Html, "<img src=\"data:image/png;base64,!!!!\">" +
                                    std::string(100000, '&'));
    for (const auto *archive :
         {"MIME-Version: 1.0\r\nContent-Type: multipart/related; boundary=\"\"\r\n\r\n",
          "MIME-Version: 1.0\r\nContent-Type: multipart/related; boundary=b\r\n\r\n--b\r\n"
          "Content-Transfer-Encoding: base64\r\nContent-Type: text/html\r\n\r\n@@@@\r\n--b--",
          "MIME-Version: 1.0\r\nContent-Type: multipart/related; boundary=b\r\n\r\n--b\r\n"
          "Content-Transfer-Encoding: quoted-printable\r\nContent-Type: text/html\r\n\r\n=Z=\r\n",
          "Content-Type: text/html\r\n"})
        parse(DocumentFormat::Mhtml, archive);
    // Markdown: deep quotes and lists, long lines, huge tables, unclosed fences.
    parse(DocumentFormat::Markdown, std::string(50000, '>') + " quote");
    parse(DocumentFormat::Markdown, nested("- ", "", 2000) + "\n");
    parse(DocumentFormat::Markdown, std::string(70000, 'a'));
    std::string table = "|a|b|\n|-|-|\n";
    for (int i = 0; i < 1500; ++i)
        table += "|1|2|\n";
    parse(DocumentFormat::Markdown, table + "```\nunclosed");
    parse(DocumentFormat::Markdown, "[x](" + std::string(100000, '(') + ")");
    // Plain text: invalid UTF-8 and a lone BOM.
    parse(DocumentFormat::PlainText, "\xef\xbb\xbf\xff\xfe\xc3(\xed\xa0\x80");
    // Native: deep nesting and unknown versions.
    parse(DocumentFormat::Native, nested("<p>", "</p>", 20000));
    EXPECT_EQ(parse(DocumentFormat::Native, R"(<wordforge version="999999"><p/></wordforge>)"),
              Outcome::Rejected);
    // None of the bounded cases may take long. This catches hangs and quadratic parsing,
    // not ordinary speed: it takes about 1 s on a developer machine, but took 31 s on a
    // hosted Windows x64 runner (v0.6.23 release run), so the limit leaves that room.
    EXPECT_LT(std::chrono::duration<double>(Clock::now() - start).count(), 120.0);
}

// Found by fuzzing: one byte of a Word table's paragraph properties (offset 3689 of the
// fixture) leaves a row without its end mark before an ordinary paragraph. The reader kept
// that row's cells, which indexed paragraphs of the finished table, and wrote out of bounds
// when the next table started.
TEST(MalformedInput, DocRowWithoutAnEndMarkBeforeABodyParagraphIsKept) {
    std::ifstream in(std::filesystem::path(WORDFORGE_FIXTURES) / "doc" / "doc-table.doc",
                     std::ios::binary);
    std::string file{std::istreambuf_iterator<char>(in), {}};
    ASSERT_EQ(file.size(), 29696u);
    ASSERT_EQ(static_cast<unsigned char>(file[3689]), 0xf7);
    file[3689] = 0x59;
    fuzz::ensureGuiApplication();
    const auto imported = readDocumentFile(DocumentFormat::Doc, file);
    EXPECT_NO_THROW(validateDocument(imported.document));
    EXPECT_NE(std::ranges::find(imported.warnings, "An unfinished table row was kept as "
                                                   "ordinary paragraphs after its table."),
              imported.warnings.end());
}

TEST(MalformedInput, HostileMailMergeCsvIsRejectedOrUsable) {
    for (const std::string csv :
         {std::string("a,b\n\"unterminated"), std::string("a,a\n1,2\n"), std::string(""),
          std::string("\xff\xfe,\n"), std::string("a\n") + std::string(100000, ','),
          std::string("a,b\n\"x\"y,z\n")}) {
        try {
            const auto data = readMailMergeCsv(csv);
            Document form;
            form.paragraphs.edit(0).runs = {{u"{{a}}", {}}};
            for (std::size_t record = 0; record < data.records.size(); ++record)
                EXPECT_NO_THROW(validateDocument(mergeMailRecord(form, data, record)));
        } catch (const std::exception &) {
        }
    }
    EXPECT_THROW(readMailMergeCsv(std::string(maxMailMergeCsvBytes + 1, 'a')), std::exception);
}
} // namespace wf
