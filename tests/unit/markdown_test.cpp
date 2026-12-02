#include <gtest/gtest.h>
#include "core/formats/markdown.hpp"
#include <stdexcept>

namespace {
using namespace wf;

TEST(MarkdownFormat, ImportsCanonicalBlocksAndUnicode) {
    auto result = parseMarkdown(
        "\xef\xbb\xbf# Plan\r\n\r\nDeep heading\r\n------------\r\n\r\n###### Detail\r\n\r\n"
        "- one\r\n- two\r\n\r\n"
        "3. [caf\xc3\xa9](https://example.org/a)\r\n4. next\r\n\r\n"
        "| A | B |\r\n| --- | --- |\r\n| x\\|y | [z](mailto:z@example.org) |\r\n");
    const auto &doc = result.document;
    EXPECT_TRUE(result.warnings.empty());
    EXPECT_NO_THROW(validateDocument(doc));
    ASSERT_EQ(doc.paragraphs.size(), 12u);
    EXPECT_EQ(doc.paragraphs[0].style, "Heading1");
    EXPECT_EQ(doc.paragraphs[1].style, "Heading2");
    EXPECT_EQ(doc.paragraphs[2].style, "Heading6");
    EXPECT_EQ(doc.paragraphs[3].list, ListKind::Bullet);
    EXPECT_EQ(doc.paragraphs[5].list, ListKind::Decimal);
    ASSERT_NE(doc.list(doc.paragraphs[5].listId), nullptr);
    EXPECT_EQ(doc.list(doc.paragraphs[5].listId)->levels[0].start, 3u);
    EXPECT_EQ(doc.paragraphs[5].runs[0].text(), u"caf\u00e9");
    EXPECT_EQ(doc.paragraphs[5].runs[0].link, "https://example.org/a");
    ASSERT_EQ(doc.tables.size(), 1u);
    EXPECT_EQ(doc.tables[0].headerRows, 1u);
    EXPECT_EQ(doc.paragraphs[9].text(), u"x|y");
    EXPECT_EQ(doc.paragraphs[10].runs[0].link, "mailto:z@example.org");
}

TEST(MarkdownFormat, ExportsAnEscapedAndStableSubset) {
    auto original = parseMarkdown(
        "## Title\n\n"
        "\\# \\[literal\\] &amp; [a\\]b](<https://example.org/a(b)?x=1&amp;y=2>)\n\n"
        "7) seven\n1) eight\n1. restart\n\n"
        "| alone |\n| --- |\n| |\n");
    ASSERT_TRUE(original.warnings.empty());
    const auto output = serializeMarkdown(original.document);
    auto restored = parseMarkdown(output);
    EXPECT_TRUE(restored.warnings.empty());
    EXPECT_EQ(restored.document.text(), original.document.text());
    EXPECT_EQ(restored.document.paragraphs[1].runs.back().link,
              "https://example.org/a(b)?x=1&y=2");
    EXPECT_EQ(serializeMarkdown(restored.document), output);
}

TEST(MarkdownFormat, KeepsUnsupportedSyntaxAsTextWithWarnings) {
    auto result = parseMarkdown(
        "> [quoted](https://example.org)\n\n"
        "```text\n[code](https://example.org)\n```\n\n"
        "- [x] task\n  - nested\n\n"
        "![alt](https://example.org/p.png) **bold** <b>html</b>\n\n"
        "| A | B |\n| :--- | ---: |\n| extra | data | retained |\n");
    EXPECT_GE(result.warnings.size(), 5u);
    EXPECT_NE(result.document.text().find(u"retained"), std::u16string::npos);
    EXPECT_NE(result.document.text().find(u"![alt]"), std::u16string::npos);
    EXPECT_NE(result.document.text().find(u"**bold**"), std::u16string::npos);
    for (const auto &p : result.document.paragraphs)
        for (const auto &r : p.runs)
            EXPECT_TRUE(r.link.empty());
}

TEST(MarkdownFormat, RejectsUnsafeLinksAndKeepsTheirLabels) {
    auto result = parseMarkdown(
        "[script](java&#115;cript:alert) [file](file:///tmp/a) "
        "[relative](other.md) [control](https://example.org/&#10;x) "
        "[backslash](<https://example.org/\\a>) [ok](HTTPS://example.org)\n");
    EXPECT_FALSE(result.warnings.empty());
    EXPECT_EQ(result.document.text(), u"script file relative control backslash ok");
    ASSERT_EQ(result.document.paragraphs[0].runs.size(), 2u);
    EXPECT_TRUE(result.document.paragraphs[0].runs[0].link.empty());
    EXPECT_EQ(result.document.paragraphs[0].runs[1].link, "HTTPS://example.org");
}

TEST(MarkdownFormat, RefusesLossyExportAndInvalidInput) {
    auto result = parseMarkdown("Paragraph");
    auto page = result.document;
    page.page.setMargins(55);
    EXPECT_THROW(serializeMarkdown(page), std::invalid_argument);
    result.document.paragraphs.edit(0).runs[0].link = "file:///tmp/example";
    EXPECT_THROW(serializeMarkdown(result.document), std::invalid_argument);
    auto table = parseMarkdown("| A |\n| --- |\n");
    table.document.tables[0].headerRows = 0;
    EXPECT_THROW(serializeMarkdown(table.document), std::invalid_argument);
    EXPECT_THROW(parseMarkdown(std::string("bad\0text", 8)), std::invalid_argument);
    EXPECT_THROW(parseMarkdown("\xc0\xaf"), std::invalid_argument);
    EXPECT_THROW(parseMarkdown(std::string(65537, 'a')), std::invalid_argument);
    EXPECT_THROW(parseMarkdown(std::string(4 * 1024 * 1024 + 1, 'a')), std::invalid_argument);
}
} // namespace
