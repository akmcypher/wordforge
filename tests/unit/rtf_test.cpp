#include "core/formats/rtf.hpp"
#include <algorithm>
#include <gtest/gtest.h>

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
    EXPECT_EQ(r.document.text(), u"ALink\nB\nOne\nTwo");
    for (const auto *warning : {"header", "destination", "field", "picture", "hidden",
                                "note", "line break", "table"})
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
    document.paragraphs.edit(0).list = ListKind::Bullet;
    refusal(document, "list");
    document.paragraphs.edit(0).list = ListKind::None;
    document.paragraphs.edit(0).runs[0].style.size = 12.25;
    refusal(document, "font size");
    document.paragraphs.edit(0).runs[0].style.size = 12;
    document.page.header.left = u"Header";
    refusal(document, "page setup");
    EXPECT_EQ(document.paragraphs[0].text(), u"link");
}
} // namespace
} // namespace wf
