#include "core/layout/inspect.hpp"
#include "core/layout/layout.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <set>
#include <tuple>
#include <gtest/gtest.h>
#include <map>
#include <random>
using namespace wf;
namespace {
Editor widowFixture(Shaper &shaper, std::size_t leading, std::size_t words, double slots) {
    Paragraph probe;
    probe.runs = {{u"lineword ", {}}};
    const auto line = shaper.shape(probe, 0, probe.text().size());
    std::u16string text;
    for (std::size_t n = 0; n < leading; ++n) text += u"lineword\n";
    for (std::size_t n = 0; n < words; ++n) text += n ? u" lineword" : u"lineword";
    Editor e;
    e.replace(text);
    e.selection = {{0, 0}, Position{e.document.paragraphs.size() - 1, e.document.paragraphs.back().text().size()}};
    // Spacing 1.1: two and a half lines of a 12 pt font at single spacing (Word's 13.8 pt
    // for Arial) would leave less than the smallest allowed text area.
    e.formatParagraph([](auto &p) { p.spaceBefore = p.spaceAfter = 0; p.lineSpacing = 1.1; });
    e.document.page = wf::PageStyle::uniform(line.width + 42, (line.ascent + line.descent) * 1.1 * slots + 40, 20);
    e.selection = {{leading, 0}, {leading, 0}};
    return e;
}
}
TEST(CapitalText, AllCapsAndSmallCapsShowCapitalsWithoutChangingTheText) {
    Shaper shaper(systemFontFiles());
    auto glyphs = [&](const Paragraph &p) {
        std::vector<std::uint16_t> ids;
        for (const auto &run : shaper.shape(p, 0, p.text().size()).runs)
            for (const auto &glyph : run.glyphs)
                ids.push_back(glyph.id);
        return ids;
    };
    Paragraph capitals, caps;
    capitals.runs = {{u"ABC", {}}};
    caps.runs = {{u"abc", {}}};
    caps.runs[0].style.caps = true;
    EXPECT_EQ(glyphs(caps), glyphs(capitals));
    EXPECT_EQ(caps.text(), u"abc"); // only shown in capitals
    // A capital that is two letters (sharp s) is left as typed, so indices stay aligned.
    caps.runs[0] = {u"aßb", caps.runs[0].style};
    const auto sharp = shaper.shape(caps, 0, 3);
    EXPECT_EQ(sharp.runs.back().end, 3u);

    // Small caps: lower-case letters become capitals at 80% of the size.
    Paragraph small;
    small.runs = {{u"Ab", {}}};
    small.runs[0].style.smallCaps = true;
    const auto line = shaper.shape(small, 0, 2);
    ASSERT_EQ(line.runs.size(), 2u);
    EXPECT_DOUBLE_EQ(line.runs[0].style.size, 12);
    EXPECT_DOUBLE_EQ(line.runs[1].style.size, 12 * 0.8);
    capitals.runs = {{u"AB", {}}};
    EXPECT_EQ(glyphs(small), glyphs(capitals));
    // All caps wins over small caps: everything at full size.
    small.runs[0].style.caps = true;
    const auto both = shaper.shape(small, 0, 2);
    ASSERT_EQ(both.runs.size(), 1u);
    EXPECT_DOUBLE_EQ(both.runs[0].style.size, 12);
}
TEST(BaselineText, ShapingMovesAndScalesTextWithoutChangingModelSize) {
    Shaper shaper(systemFontFiles());
    Paragraph p;
    p.runs = {{u"x2", {}}};
    const auto ordinary = shaper.shape(p, 0, 2);
    p.runs[0].style.baseline = TextBaseline::Superscript;
    const auto raised = shaper.shape(p, 0, 2);
    EXPECT_LT(raised.width, ordinary.width);
    EXPECT_LT(raised.runs[0].glyphs[0].y, ordinary.runs[0].glyphs[0].y);
    p.runs[0].style.baseline = TextBaseline::Subscript;
    const auto lowered = shaper.shape(p, 0, 2);
    EXPECT_GT(lowered.runs[0].glyphs[0].y, ordinary.runs[0].glyphs[0].y);
    EXPECT_GT(lowered.descent, ordinary.descent);
    EXPECT_DOUBLE_EQ(p.runs[0].style.size, 12);
}
TEST(BaselineText, AutomaticFootnoteDoesNotDoubleScaleWithCharacterMode) {
    Shaper shaper(systemFontFiles());
    Editor e;
    e.insertFootnote(u"note");
    auto &p = e.document.paragraphs.edit(0);
    const auto ordinary = shaper.shape(p, 0, 1);
    p.runs[0].style.baseline = TextBaseline::Superscript;
    const auto raised = shaper.shape(p, 0, 1);
    EXPECT_DOUBLE_EQ(ordinary.width, raised.width);
    ASSERT_EQ(ordinary.runs.size(), raised.runs.size());
    EXPECT_DOUBLE_EQ(ordinary.runs[0].glyphs[0].y, raised.runs[0].glyphs[0].y);
}
TEST(BaselineText, DottedLeadersUseTheSameEffectiveSizeAndBaseline) {
    Shaper shaper(systemFontFiles());
    Paragraph p;
    p.runs = {{u"x\t2", {}}};
    p.runs[0].style.baseline = TextBaseline::Superscript;
    p.tabs = {{150, TabAlignment::Right, TabLeader::Dots}};
    const auto shaped = shaper.shape(p, 0, 3);
    ASSERT_EQ(shaped.runs.size(), 3u);
    const auto &tab = shaped.runs[1];
    ASSERT_FALSE(tab.glyphs.empty());
    Paragraph dot;
    dot.runs = {{u".", {}}};
    dot.runs[0].style.size *= 0.65;
    const auto expected = shaper.shape(dot, 0, 1);
    EXPECT_NEAR(tab.glyphs[0].advance, expected.runs[0].glyphs[0].advance, 0.001);
    EXPECT_NEAR(tab.glyphs[0].y, expected.runs[0].glyphs[0].y + tab.baselineOffset, 0.001);
}
TEST(Widows, AvoidsSingleFirstAndLastLinesAndKeepsThreeLines) {
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    auto orphan = widowFixture(shaper, 3, 4, 4.5);
    EXPECT_EQ(engine.compose(orphan.document).lines[3].page, 0u);
    orphan.formatParagraph([](auto &p) { p.widowControl = true; });
    const auto protectedFirst = engine.compose(orphan.document);
    ASSERT_EQ(protectedFirst.lines.size(), 7u);
    for (std::size_t i = 3; i < 7; ++i) EXPECT_EQ(protectedFirst.lines[i].page, 1u);
    engine.clear();
    auto widow = widowFixture(shaper, 0, 4, 3.5);
    widow.formatParagraph([](auto &p) { p.widowControl = true; });
    const auto protectedLast = engine.compose(widow.document);
    ASSERT_EQ(protectedLast.lines.size(), 4u);
    EXPECT_EQ(protectedLast.lines[0].page, 0u);
    EXPECT_EQ(protectedLast.lines[1].page, 0u);
    EXPECT_EQ(protectedLast.lines[2].page, 1u);
    EXPECT_EQ(protectedLast.lines[3].page, 1u);
    engine.clear();
    auto three = widowFixture(shaper, 2, 3, 4.5);
    three.formatParagraph([](auto &p) { p.widowControl = true; });
    const auto protectedThree = engine.compose(three.document);
    ASSERT_EQ(protectedThree.lines.size(), 5u);
    for (std::size_t i = 2; i < 5; ++i) EXPECT_EQ(protectedThree.lines[i].page, 1u);
}
TEST(Widows, ColumnsContinuousSectionsAndKeepsUseTheSameReservations) {
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    auto columns = widowFixture(shaper, 0, 7, 3.5);
    columns.document.page.width = 2 * (columns.document.page.width - 40) + 40 +
                                  columns.document.page.columnGap;
    columns.document.page.columns = 2;
    columns.formatParagraph([](auto &p) { p.widowControl = true; });
    const auto layout = engine.compose(columns.document);
    ASSERT_EQ(layout.lines.size(), 7u);
    EXPECT_EQ(layout.lines[0].page, 0u);
    EXPECT_EQ(layout.lines[3].page, 0u);
    EXPECT_GT(layout.lines[3].x, layout.lines[0].x);
    EXPECT_EQ(layout.lines[4].page, 0u);
    EXPECT_EQ(layout.lines[5].page, 1u);
    EXPECT_EQ(layout.lines[6].page, 1u);
    engine.clear();
    auto continuous = widowFixture(shaper, 3, 4, 4.5);
    continuous.document.paragraphs.edit(2).sectionBreak = SectionBreak{continuous.document.page, true};
    continuous.formatParagraph([](auto &p) { p.widowControl = true; });
    const auto continued = engine.compose(continuous.document);
    EXPECT_EQ(continued.lines[3].page, 1u);
    EXPECT_EQ(continued.lines.back().page, 1u);
    engine.clear();
    auto kept = widowFixture(shaper, 3, 3, 4.5);
    kept.formatParagraph([](auto &p) { p.widowControl = true; });
    kept.selection = {{2, 0}, {2, 0}};
    kept.formatParagraph([](auto &p) { p.keepWithNext = true; });
    const auto grouped = engine.compose(kept.document);
    EXPECT_EQ(grouped.lines[2].page, 1u);
    for (std::size_t n = 3; n < 6; ++n) EXPECT_EQ(grouped.lines[n].page, 1u);
}
TEST(Widows, FeasibleKeepPairWinsWhenThreeLineBodyCannotFitWithHeading) {
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    auto e = widowFixture(shaper, 1, 3, 3.5);
    e.formatParagraph([](auto &p) { p.widowControl = true; });
    e.selection = {{0, 0}, {0, 0}};
    e.formatParagraph([](auto &p) { p.keepWithNext = true; });
    const auto layout = engine.compose(e.document);
    ASSERT_EQ(layout.lines.size(), 4u);
    EXPECT_EQ(layout.lines[0].page, layout.lines[1].page);
    EXPECT_EQ(layout.lines[1].page, layout.lines[2].page);
}
TEST(Widows, FootnotesReserveSpaceBelowEarlierColumns) {
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    Editor e;
    e.replace(u"a\nb\nc\nd\nbody words words words words words words words words words words words");
    e.selection = {{0, 0}, {4, e.document.paragraphs[4].text().size()}};
    e.formatParagraph([](auto &p) {
        p.spaceBefore = p.spaceAfter = 0; p.lineSpacing = 1;
    });
    const double height = engine.compose(e.document).lines[0].height;
    e.document.page = wf::PageStyle::uniform(320, height * 4.5 + 40, 20);
    e.document.page.columns = 2;
    e.selection = {{4, 4}, {4, 4}};
    e.insertFootnote(u"A note.");
    e.formatParagraph([](auto &p) { p.widowControl = true; });
    const auto layout = engine.compose(e.document);
    ASSERT_EQ(layout.noteSeparators.size(), 1u);
    EXPECT_EQ(layout.lines[4].page, 1u);
    for (const auto &line : layout.lines)
        if (line.page == layout.noteSeparators[0].first)
            EXPECT_LE(line.baseline - line.shaped.ascent + line.height,
                      layout.noteSeparators[0].second);
}
TEST(Widows, LateFootnoteDoesNotCreateAnAvoidableFinalWidow) {
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    auto e = widowFixture(shaper, 0, 7, 4.1);
    e.document.page.width += 3;
    e.selection = {{0, e.document.paragraphs[0].text().size()},
                   {0, e.document.paragraphs[0].text().size()}};
    e.insertFootnote(u"A note.");
    e.formatParagraph([](auto &p) { p.widowControl = true; });
    const auto layout = engine.compose(e.document);
    ASSERT_EQ(layout.lines.size(), 7u);
    EXPECT_EQ(layout.lines[0].page, 0u);
    EXPECT_EQ(layout.lines[2].page, 0u);
    EXPECT_EQ(layout.lines[3].page, 1u);
    EXPECT_EQ(layout.lines[4].page, 1u);
    EXPECT_EQ(layout.lines[5].page, 2u);
    EXPECT_EQ(layout.lines[6].page, 2u);
}
TEST(Widows, ImpossibleConstraintsRelaxAndEditsMatchFreshComposition) {
    Shaper shaper(systemFontFiles());
    LayoutEngine cached(shaper);
    auto e = widowFixture(shaper, 0, 3, 2.5);
    e.formatParagraph([](auto &p) { p.widowControl = true; });
    auto layout = cached.compose(e.document);
    EXPECT_EQ(layout.pageCount, 2u);
    EXPECT_EQ(layout.lines.front().page, 0u);
    e.replace(u"lineword lineword lineword lineword lineword lineword lineword");
    e.formatParagraph([](auto &p) { p.widowControl = true; p.pageBreakBefore = true; });
    layout = cached.compose(e.document);
    LayoutEngine fresh(shaper);
    const auto oracle = fresh.compose(e.document);
    ASSERT_EQ(layout.lines.size(), oracle.lines.size());
    EXPECT_EQ(layout.pageCount, oracle.pageCount);
    for (std::size_t n = 0; n < layout.lines.size(); ++n) {
        EXPECT_EQ(layout.lines[n].page, oracle.lines[n].page);
        EXPECT_DOUBLE_EQ(layout.lines[n].baseline, oracle.lines[n].baseline);
    }
}
TEST(Pagination, KeepsHeadingAndShortParagraphTogether) {
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    Editor e;
    e.replace(u"filler\nheading\nbody\nmore");
    e.selection = {{0, 0}, {3, 4}};
    e.formatParagraph([](auto &p) { p.spaceBefore = p.spaceAfter = 0; p.lineSpacing = 1.1; });
    const auto natural = engine.compose(e.document);
    const double height = natural.lines[0].height;
    e.document.page = wf::PageStyle::uniform(300, height * 2.5 + 40, 20);
    e.selection = {{1, 0}, {1, 0}};
    e.formatParagraph([](auto &p) { p.keepWithNext = true; });
    const auto kept = engine.compose(e.document);
    ASSERT_EQ(kept.lines.size(), 4u);
    EXPECT_EQ(kept.lines[0].page, 0u);
    EXPECT_EQ(kept.lines[1].page, 1u);
    EXPECT_EQ(kept.lines[2].page, 1u);
    e.undo();
    EXPECT_EQ(engine.compose(e.document).lines[1].page, 0u);
    // A two-line paragraph fits on a page, but not below the filler.
    e.selection = {{1, 0}, {1, 7}};
    e.replace(u"words words words words words words words words words words words words");
    e.formatParagraph([](auto &p) { p.keepLines = true; });
    const auto together = engine.compose(e.document);
    std::size_t count = 0;
    for (const auto &line : together.lines)
        if (line.paragraph == 1) { EXPECT_EQ(line.page, 1u); ++count; }
    EXPECT_EQ(count, 2u);
}
TEST(Pagination, KeepsUseColumnsAndExplicitBreaksWin) {
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    Editor e;
    e.replace(u"filler\nheading\nbody");
    e.selection = {{0, 0}, {2, 4}};
    e.formatParagraph([](auto &p) { p.spaceBefore = p.spaceAfter = 0; p.lineSpacing = 1.1; });
    const double height = engine.compose(e.document).lines[0].height;
    auto page = e.document.page;
    page.width = 320; page.height = height * 2.5 + 40; page.setMargins(20); page.columns = 2;
    e.setPage(page);
    e.selection = {{1, 0}, {1, 0}};
    e.formatParagraph([](auto &p) { p.keepWithNext = true; });
    const auto kept = engine.compose(e.document);
    ASSERT_EQ(kept.lines.size(), 3u);
    EXPECT_EQ(kept.lines[1].page, 0u);
    EXPECT_GT(kept.lines[1].x, kept.lines[0].x);
    EXPECT_DOUBLE_EQ(kept.lines[1].x, kept.lines[2].x);
    e.selection = {{2, 0}, {2, 0}};
    e.formatParagraph([](auto &p) { p.pageBreakBefore = true; });
    const auto broken = engine.compose(e.document);
    EXPECT_EQ(broken.lines[1].page, 0u);
    EXPECT_DOUBLE_EQ(broken.lines[1].x, broken.lines[0].x);
    EXPECT_EQ(broken.lines[2].page, 1u);
    // A fresh engine is the oracle after changes; cached measurement must not retain placement.
    LayoutEngine fresh(shaper);
    const auto oracle = fresh.compose(e.document);
    ASSERT_EQ(broken.lines.size(), oracle.lines.size());
    for (std::size_t i = 0; i < broken.lines.size(); ++i) {
        EXPECT_EQ(broken.lines[i].page, oracle.lines[i].page);
        EXPECT_DOUBLE_EQ(broken.lines[i].baseline, oracle.lines[i].baseline);
    }
    e.document.paragraphs.edit(2).pageBreakBefore = false;
    e.document.paragraphs.edit(1).sectionBreak = SectionBreak{e.document.page, false};
    const auto section = engine.compose(e.document);
    EXPECT_EQ(section.lines[1].page, 0u);
    EXPECT_DOUBLE_EQ(section.lines[1].x, section.lines[0].x);
    EXPECT_EQ(section.lines[2].page, 1u);
}
TEST(Pagination, FootnotesMoveWithTheKeptGroup) {
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    Editor e;
    e.replace(u"filler\nfiller\nfiller\nheading\nbody");
    e.selection = {{0, 0}, {4, 4}};
    e.formatParagraph([](auto &p) { p.spaceBefore = p.spaceAfter = 0; p.lineSpacing = 1; });
    const double height = engine.compose(e.document).lines[0].height;
    e.document.page = wf::PageStyle::uniform(300, height * 5 + 40, 20);
    e.selection = {{4, 4}, {4, 4}};
    e.insertFootnote(u"A footnote.");
    e.selection = {{3, 0}, {3, 0}};
    e.formatParagraph([](auto &p) { p.keepWithNext = true; });
    const auto kept = engine.compose(e.document);
    EXPECT_EQ(kept.lines[3].page, 1u);
    EXPECT_EQ(kept.lines[4].page, 1u);
    ASSERT_FALSE(kept.furniture().empty());
    EXPECT_EQ(kept.furniture()[0].page, 1u);
}
TEST(Pagination, OversizedKeepsSplitWithoutBlankPages) {
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    Editor e;
    e.replace(u"filler\na\nb\nc\nd\ne\nf\ng\nh");
    e.selection = {{0, 0}, {8, 1}};
    e.formatParagraph([](auto &p) { p.spaceBefore = p.spaceAfter = 0; p.lineSpacing = 1; });
    const double height = engine.compose(e.document).lines[0].height;
    e.document.page = wf::PageStyle::uniform(300, height * 3.5 + 40, 20);
    e.selection = {{1, 0}, {8, 1}};
    e.formatParagraph([](auto &p) { p.keepWithNext = p.keepLines = true; });
    const auto kept = engine.compose(e.document);
    EXPECT_EQ(kept.lines[0].page, 0u);
    EXPECT_EQ(kept.lines[1].page, 1u);
    EXPECT_EQ(kept.pageCount, 4u);
    for (std::size_t page = 0; page < kept.pageCount; ++page)
        EXPECT_TRUE(std::any_of(kept.lines.begin(), kept.lines.end(),
                               [&](const auto &line) { return line.page == page; }));
    e.selection = {{1, 0}, {1, 1}};
    e.replace(std::u16string(500, u'W'));
    const auto longParagraph = engine.compose(e.document);
    EXPECT_GT(longParagraph.pageCount, 4u);
    EXPECT_EQ(longParagraph.lines.back().paragraph, 8u);
}
TEST(Pagination, ContinuousSectionPreflightsItsFirstKeptHeading) {
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    Editor e;
    e.replace(u"first\nsecond\nheading\nbody");
    e.selection = {{0, 0}, {3, 4}};
    e.formatParagraph([](auto &p) { p.spaceBefore = p.spaceAfter = 0; p.lineSpacing = 1; });
    const double height = engine.compose(e.document).lines[0].height;
    e.document.page = wf::PageStyle::uniform(300, height * 3.5 + 40, 20);
    e.document.paragraphs.edit(1).sectionBreak = SectionBreak{e.document.page, true};
    e.selection = {{2, 0}, {2, 0}};
    e.formatParagraph([](auto &p) { p.keepWithNext = true; });
    const auto kept = engine.compose(e.document);
    EXPECT_EQ(kept.lines[2].page, 1u);
    EXPECT_EQ(kept.lines[3].page, 1u);
}
TEST(Pagination, KeptColumnNotesDoNotOverlapEarlierColumns) {
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    Editor e;
    e.replace(u"a\nb\nc\nd\nheading\nbody");
    e.selection = {{0, 0}, {5, 4}};
    e.formatParagraph([](auto &p) { p.spaceBefore = p.spaceAfter = 0; p.lineSpacing = 1; });
    const double height = engine.compose(e.document).lines[0].height;
    e.document.page = wf::PageStyle::uniform(320, height * 4.5 + 40, 20);
    e.document.page.columns = 2;
    e.selection = {{5, 4}, {5, 4}};
    e.insertFootnote(u"A note.");
    e.selection = {{4, 0}, {4, 0}};
    e.formatParagraph([](auto &p) { p.keepWithNext = true; });
    const auto kept = engine.compose(e.document);
    EXPECT_EQ(kept.lines[4].page, 1u);
    EXPECT_EQ(kept.lines[5].page, 1u);
    ASSERT_EQ(kept.noteSeparators.size(), 1u);
    for (const auto &line : kept.lines)
        if (line.page == kept.noteSeparators[0].first)
            EXPECT_LE(line.baseline - line.shaped.ascent + line.height,
                      kept.noteSeparators[0].second);
}
TEST(Pagination, OversizedChainStillHonoursIndividualKeepLines) {
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    Editor e;
    const auto twice = u"words words words words words words words words words words words words";
    e.replace(std::u16string(twice) + u"\n" + twice + u"\n" + twice + u"\nend");
    e.selection = {{0, 0}, {3, 3}};
    e.formatParagraph([](auto &p) {
        p.spaceBefore = p.spaceAfter = 0; p.lineSpacing = 1; p.keepWithNext = true;
    });
    const double height = engine.compose(e.document).lines[0].height;
    e.document.page = wf::PageStyle::uniform(300, height * 3.5 + 40, 20);
    e.selection = {{1, 0}, {1, 0}};
    e.formatParagraph([](auto &p) { p.keepLines = true; });
    const auto kept = engine.compose(e.document);
    std::vector<std::size_t> pages;
    for (const auto &line : kept.lines)
        if (line.paragraph == 1) pages.push_back(line.page);
    ASSERT_EQ(pages.size(), 2u);
    EXPECT_EQ(pages[0], pages[1]);
}
TEST(Tabs, AlignmentsUseShapedFieldsAcrossFormattingAndIndents) {
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    for (auto alignment : {TabAlignment::Left, TabAlignment::Center, TabAlignment::Right}) {
        Editor e;
        e.replace(u"Title\tWide 123");
        e.selection = {{0, 6}, {0, 10}};
        e.format([](auto &style) { style.bold = true; style.size = 18; });
        e.formatParagraph([&](auto &p) {
            p.indentLeft = 18;
            p.indentFirstLine = 12;
            p.tabs = {{240, alignment, TabLeader::Dots}};
        });
        for (bool listed : {false, true}) {
            e.formatParagraph([&](auto &p) { p.list = listed ? ListKind::Bullet : ListKind::None; });
            const auto layout = engine.compose(e.document);
            ASSERT_EQ(layout.lines.size(), 1u);
            const double begin = layout.caret({0, 6}).x;
            const double end = layout.caret({0, 14}).x;
            const double anchor = alignment == TabAlignment::Right ? end
                                  : alignment == TabAlignment::Center ? (begin + end) / 2
                                                                     : begin;
            EXPECT_NEAR(anchor, e.document.page.marginLeft + 240, 0.1);
        }
    }
}
TEST(Tabs, AlignedMultiwordFieldMovesTogetherAfterUnbrokenPrefix) {
    Shaper shaper(systemFontFiles());
    Paragraph prefix, field;
    prefix.runs = {{u"Unbrokenprefix12345678901234567890", {}}};
    field.runs = {{u"field with several words", {}}};
    const auto width = shaper.shape(prefix, 0, prefix.text().size()).width +
                       shaper.shape(field, 0, field.text().size()).width - 20;
    Editor e;
    e.document.page.width = width + 72;
    e.document.page.setMargins(36);
    e.replace(prefix.text() + u"\t" + field.text());
    e.formatParagraph([&](auto &p) { p.tabs = {{width, TabAlignment::Right}}; });
    LayoutEngine engine(shaper);
    const auto layout = engine.compose(e.document);
    ASSERT_EQ(layout.lines.size(), 2);
    EXPECT_EQ(layout.lines[0].end, prefix.text().size());
    EXPECT_EQ(layout.lines[1].start, prefix.text().size());
    EXPECT_EQ(layout.lines[1].end, e.document.text().size());
}
TEST(Tabs, RightAlignedFieldAndLeaderKeepCaretEdges) {
    Editor editor;
    editor.replace(u"Heading\t123");
    editor.formatParagraph([](auto &p) { p.tabs = {{240, TabAlignment::Right, TabLeader::Dots}}; });
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    const auto layout = engine.compose(editor.document);
    EXPECT_NEAR(layout.caret({0, 11}).x, editor.document.page.marginLeft + 240, 0.1);
    EXPECT_GT(layout.caret({0, 8}).x, layout.caret({0, 7}).x);
    EXPECT_EQ(layout.hitTest(layout.caret({0, 8}).x, layout.lines[0].baseline - 2, 0).offset, 8);
}
TEST(Layout, RightToLeftImageCaretUsesLogicalEdges) {
    std::ifstream file(std::filesystem::path(__FILE__).parent_path().parent_path() /
                           "fixtures/red-blue.png",
                       std::ios::binary);
    ASSERT_TRUE(file.good());
    auto resource = std::make_shared<const ImageResource>(
        ImageResource{4, 2, std::string((std::istreambuf_iterator<char>(file)), {})});
    Editor editor;
    editor.replace(u"אב גד");
    editor.selection = {{0, 3}, {0, 3}};
    editor.insertImage(resource, 72, 36);
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    const auto layout = engine.compose(editor.document);
    const auto &line = layout.lines[0];
    const auto picture = std::find_if(line.shaped.runs.begin(), line.shaped.runs.end(),
                                      [](const auto &run) { return run.image.has_value(); });
    ASSERT_NE(picture, line.shaped.runs.end());
    ASSERT_TRUE(picture->rtl);
    EXPECT_NEAR(layout.caret({0, 3}).x, line.x + picture->x + picture->width, 0.01);
    EXPECT_EQ(
        layout.hitTest(line.x + picture->x + picture->width, line.baseline - 5, line.page).offset,
        3);
}
TEST(Typography, FontChoiceCacheStaysBoundedAndPreservesShaping) {
    const auto fonts = systemFontFiles();
    Shaper shaper(fonts, 2);
    Shaper uncached(fonts, 0);
    Paragraph paragraph;
    auto shape = [&](Shaper &engine, std::u16string text, std::string family = {}) {
        paragraph.runs = {{std::move(text), {}}};
        if (!family.empty())
            paragraph.runs[0].style.family = std::move(family);
        return engine.shape(paragraph, 0, paragraph.runs.front().text().size());
    };
    const auto before = shape(shaper, u"a");
    EXPECT_EQ(shaper.cachedFontChoices(), 1u);
    shape(shaper, u"b");
    shape(shaper, u"c");
    EXPECT_EQ(shaper.cachedFontChoices(), 2u);
    const auto after = shape(shaper, u"a");
    ASSERT_EQ(before.runs.size(), after.runs.size());
    EXPECT_EQ(before.width, after.width);
    for (std::size_t i = 0; i < before.runs.size(); ++i)
        EXPECT_EQ(before.runs[i].fontPath, after.runs[i].fontPath);
    EXPECT_EQ(shape(uncached, u"a").width, before.width);
    EXPECT_EQ(uncached.cachedFontChoices(), 0u);

    Shaper oversized(fonts, 2);
    EXPECT_GT(shape(oversized, u"a" + std::u16string(2048, u'\u0301')).width, 0);
    EXPECT_GT(shape(oversized, u"text", std::string(1024, 'x')).width, 0);
    EXPECT_EQ(oversized.cachedFontChoices(), 0u);
}
TEST(Typography, UbuntuBitmapEmojiUsesRequestedPointSize) {
    const std::string path = "/usr/share/fonts/truetype/noto/NotoColorEmoji.ttf";
    if (!std::filesystem::exists(path))
        GTEST_SKIP() << "Ubuntu Noto Color Emoji fixture not installed";
    Shaper shaper({path});
    Paragraph p;
    p.runs = {{u"🙂", {}}};
    auto small = shaper.shape(p, 0, p.text().size());
    p.runs[0].style.size = 24;
    auto large = shaper.shape(p, 0, p.text().size());
    EXPECT_NEAR(large.width / small.width, 2, 0.05);
    EXPECT_LT(small.ascent, 30);
    ASSERT_FALSE(small.runs.empty());
    EXPECT_NE(small.runs[0].glyphs[0].id, 0);
}
TEST(Layout, NumberingRenumbersAfterInsertionAndMarkerDoesNotBecomeEditableText) {
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    Editor e;
    e.replace(u"one\ntwo");
    e.selection = {{0, 0}, {1, 3}};
    e.formatParagraph([](auto &p) { p.list = ListKind::Decimal; });
    auto layout = engine.compose(e.document);
    ASSERT_EQ(layout.lines.size(), 2u);
    EXPECT_EQ(layout.lines[0].markerText(), u"1.");
    EXPECT_EQ(layout.lines[1].markerText(), u"2.");
    EXPECT_EQ(e.document.text(), u"one\ntwo");
    e.selection = {{0, 0}, {0, 0}};
    e.insertParagraphBreak();
    layout = engine.compose(e.document);
    ASSERT_EQ(layout.lines.size(), 3u);
    EXPECT_EQ(layout.lines[2].markerText(), u"3.");
}
TEST(Layout, AppliesIndentSpacingAndExplicitPageBreaks) {
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    Editor e;
    e.replace(u"first\nsecond");
    e.selection = {{0, 0}, {0, 5}};
    e.formatParagraph([](auto &p) {
        p.indentLeft = 36;
        p.lineSpacing = 2;
    });
    e.selection = {{1, 0}, {1, 6}};
    e.formatParagraph([](auto &p) { p.pageBreakBefore = true; });
    auto layout = engine.compose(e.document);
    ASSERT_EQ(layout.lines.size(), 2u);
    EXPECT_DOUBLE_EQ(layout.lines[0].x, e.document.page.marginLeft + 36);
    EXPECT_GT(layout.lines[0].height, layout.lines[1].height);
    EXPECT_EQ(layout.lines[1].page, 1u);
    EXPECT_EQ(layout.pageCount, 2u);
}
TEST(Typography, ShapesLatinArabicAndIndicWithRealGlyphs) {
    Shaper s(systemFontFiles());
    for (auto text : {u"office", u"مرحبا", u"नमस्ते"}) {
        Paragraph p;
        p.runs = {{text, {}}};
        auto line = s.shape(p, 0, p.text().size());
        EXPECT_GT(line.width, 10);
        EXPECT_GT(line.ascent, 0);
        ASSERT_FALSE(line.runs.empty());
        for (auto &run : line.runs)
            for (auto g : run.glyphs)
                EXPECT_NE(g.id, 0);
    }
}
TEST(Typography, OffersEveryInstalledFamilyAndFallsBackToACommonFace) {
    Shaper s(systemFontFiles());
    const auto families = s.families();
    // Every installed font is offered, not a short built-in list.
    EXPECT_GT(families.size(), 20u);
    std::string common;
    for (auto name : {"Arial", "Liberation Sans", "DejaVu Sans", "Noto Sans"})
        if (common.empty() && std::find(families.begin(), families.end(), name) != families.end())
            common = name;
    ASSERT_FALSE(common.empty());
    auto shapedWith = [&](std::string family) {
        Paragraph p;
        CharacterStyle style;
        style.family = family;
        p.runs = {{u"office", style}};
        return s.shape(p, 0, p.text().size()).runs.at(0).fontPath;
    };
    // A missing family (e.g. Calibri in an imported DOCX) uses a common face.
    EXPECT_EQ(shapedWith("No Such Font Family"), shapedWith(common));
}
TEST(Layout, PaginatesWithinMarginsAndReusesUnchangedParagraphs) {
    Shaper s(systemFontFiles());
    LayoutEngine engine(s);
    Editor e;
    e.document.page = wf::PageStyle::uniform(220, 140, 25);
    e.replace(u"Words wrap on a small page. This sentence needs several lines.\nSecond "
              u"paragraph.\nThird paragraph with more words that must wrap.");
    auto first = engine.compose(e.document);
    EXPECT_GT(first.pageCount, 1u);
    EXPECT_EQ(first.measuredParagraphs, 3u);
    for (const auto &line : first.lines) {
        EXPECT_GE(line.x, 25);
        EXPECT_LE(line.x + line.shaped.width, 195.01);
        EXPECT_LE(line.baseline + line.shaped.descent, 115.01);
    }
    auto unchanged = engine.compose(e.document);
    EXPECT_EQ(unchanged.measuredParagraphs, 0u);
    e.replace(u"!");
    auto edited = engine.compose(e.document);
    EXPECT_EQ(edited.measuredParagraphs, 1u);
}
TEST(Layout, WrapsLongTokensWithoutSplittingEmoji) {
    Shaper s(systemFontFiles());
    LayoutEngine engine(s);
    Editor e;
    e.document.page = wf::PageStyle::uniform(100, 200, 20);
    e.replace(u"abcdefghijklmnopqrstuv👩‍💻xyz");
    auto l = engine.compose(e.document);
    ASSERT_GT(l.lines.size(), 1u);
    for (auto &line : l.lines) {
        EXPECT_NE(line.end, 23u);
        EXPECT_NE(line.end, 24u);
        EXPECT_NE(line.end, 25u);
        EXPECT_NE(line.end, 26u);
    }
}
TEST(Typography, TabsAdvanceToPhysicalStopsWithoutMissingGlyphs) {
    Shaper shaper(systemFontFiles());
    Paragraph paragraph;
    paragraph.runs = {{u"a\tb", {}}};
    const auto shaped = shaper.shape(paragraph, 0, 3);
    bool found = false;
    for (const auto &run : shaped.runs) {
        for (const auto &glyph : run.glyphs)
            EXPECT_NE(glyph.id, 0);
        if (run.start == 2) {
            EXPECT_DOUBLE_EQ(run.x, 36);
            found = true;
        }
    }
    EXPECT_TRUE(found);
}
TEST(Layout, TableCellsWrapHitTestAndPaginateAsWholeRows) {
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    Editor e;
    e.insertTable(12, 2);
    e.replace(u"left cell words wrap within a narrow column with several more words");
    e.nextCell();
    e.replace(u"right");
    auto layout = engine.compose(e.document);
    auto left = layout.caret({0, 0}), right = layout.caret({1, 0});
    EXPECT_GT(right.x - left.x, 100);
    EXPECT_NEAR(left.y, right.y, 0.01);
    EXPECT_EQ(layout.hitTest(right.x + 1, right.y + 2, right.page).paragraph, 1);
    EXPECT_EQ(layout.hitTest(left.x + 1, left.y + 2, left.page).paragraph, 0);
    auto page = e.document.page;
    page.height = 200;
    page.setMargins(20);
    e.setPage(page);
    layout = engine.compose(e.document);
    EXPECT_GT(layout.pageCount, 1);
    for (std::size_t row = 0; row < 12; ++row)
        EXPECT_EQ(layout.caret({row * 2, 0}).page, layout.caret({1 + row * 2, 0}).page);
    e.selection = {{0, 0}, {0, 0}};
    e.setRowAllowSplit(false);
    e.replace(std::u16string(600, u'X'));
    ASSERT_NO_THROW(layout = engine.compose(e.document));
    EXPECT_GT(layout.caret({0, 600}).page, layout.caret({0, 0}).page);
    EXPECT_TRUE(e.document.tables[0].rowCantSplit[0]);
}
TEST(Layout, NumberedListsInsideCellsRestartAtOnePerCell) {
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    Editor e;
    e.insertTable(1, 2);
    e.replace(u"first\nsecond");
    e.selection = {{0, 0}, {1, 6}};
    e.formatParagraph([](auto &p) { p.list = ListKind::Decimal; });
    e.nextCell();
    e.replace(u"other");
    e.formatParagraph([](auto &p) { p.list = ListKind::Decimal; });
    auto layout = engine.compose(e.document);
    std::vector<std::u16string> markers;
    for (const auto &line : layout.lines)
        if (!line.markerText().empty())
            markers.push_back(line.markerText());
    ASSERT_EQ(markers.size(), 3);
    EXPECT_EQ(markers[0], u"1.");
    EXPECT_EQ(markers[1], u"2.");
    EXPECT_EQ(markers[2], u"1.");
}

namespace {
Editor threePages() {
    Editor editor;
    editor.replace(u"one");
    editor.insertPageBreak();
    editor.replace(u"two");
    editor.insertPageBreak();
    editor.replace(u"three");
    return editor;
}
} // namespace
TEST(Layout, HeadersAndFootersRepeatInTheMarginsWithPageNumbers) {
    EXPECT_EQ(bandText(u"Page {PAGE} of {NUMPAGES}", u"2", 3), u"Page 2 of 3");
    EXPECT_EQ(bandText(u"{PAGE", u"2", 3), u"{PAGE");
    auto editor = threePages();
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    const auto plain = engine.compose(editor.document);
    ASSERT_EQ(plain.pageCount, 3u);
    EXPECT_TRUE(plain.furniture().empty());
    auto page = editor.document.page;
    page.header = {u"Report", u"", u"Draft"};
    page.footer = {u"", u"Page {PAGE} of {NUMPAGES}", u""};
    editor.setPage(page);
    const auto layout = engine.compose(editor.document);
    ASSERT_EQ(layout.furniture().size(), 9u); // three pieces on each of three pages
    for (std::size_t i = 0; i < layout.furniture().size(); ++i) {
        const auto line = layout.furniture()[i];
        EXPECT_EQ(line.page, i / 3);
        const double top = line.baseline - line.shaped.ascent;
        if (i % 3 < 2) { // header: left at the margin, right ending at the margin
            EXPECT_GT(top, 0);
            EXPECT_LT(line.baseline, page.marginTop);
            EXPECT_NEAR(i % 3 == 0 ? line.x : line.x + line.shaped.width,
                        i % 3 == 0 ? page.marginLeft : page.width - page.marginRight, 0.01);
        } else { // footer, centred
            EXPECT_GT(top, page.height - page.marginBottom);
            EXPECT_LT(line.baseline, page.height);
            EXPECT_NEAR(line.x + line.shaped.width / 2, page.width / 2, 0.01);
        }
    }
    // The body does not move.
    ASSERT_EQ(layout.lines.size(), plain.lines.size());
    for (std::size_t i = 0; i < layout.lines.size(); ++i)
        EXPECT_EQ(layout.lines[i].baseline, plain.lines[i].baseline);

    page.differentFirstPage = true;
    editor.setPage(page);
    const auto skipped = engine.compose(editor.document);
    ASSERT_EQ(skipped.furniture().size(), 6u);
    EXPECT_EQ(skipped.furniture().front().page, 1u);

    page.setMargins(20); // no room
    editor.setPage(page);
    EXPECT_TRUE(engine.compose(editor.document).furniture().empty());
}
TEST(Layout, FirstPageShowsItsOwnHeaderAndFooter) {
    auto editor = threePages();
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    auto page = editor.document.page;
    page.header = {u"Running", u"", u""};
    page.firstHeader = {u"", u"", u"Title"};
    page.firstFooter = {u"", u"{PAGE}", u""};
    editor.setPage(page);
    // Without the switch the first-page bands are unused.
    ASSERT_EQ(engine.compose(editor.document).furniture().size(), 3u);
    page.differentFirstPage = true;
    editor.setPage(page);
    const auto layout = engine.compose(editor.document);
    // Page 1: the first-page header and footer; pages 2 and 3: the header.
    ASSERT_EQ(layout.furniture().size(), 4u);
    EXPECT_EQ(layout.furniture()[0].page, 0u);
    EXPECT_NEAR(layout.furniture()[0].x + layout.furniture()[0].shaped.width,
                page.width - page.marginRight, 0.01);
    EXPECT_EQ(layout.furniture()[1].page, 0u);
    EXPECT_GT(layout.furniture()[1].baseline, page.height - page.marginBottom);
    EXPECT_EQ(layout.furniture()[2].page, 1u);
    EXPECT_EQ(layout.furniture()[3].page, 2u);
}
TEST(Layout, EvenPagesShowTheirOwnHeaderAndFooter) {
    auto editor = threePages();
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    auto page = editor.document.page;
    page.header = {u"Odd", u"", u""};
    page.evenHeader = {u"", u"", u"Even"};
    page.evenFooter = {u"", u"{PAGE}", u""};
    editor.setPage(page);
    // Without the switch, every page shows the header alone.
    auto layout = engine.compose(editor.document);
    ASSERT_EQ(layout.furniture().size(), 3u);
    page.differentOddEven = true;
    editor.setPage(page);
    layout = engine.compose(editor.document);
    // Pages 1 and 3: the header; page 2: the even-page header and footer.
    ASSERT_EQ(layout.furniture().size(), 4u);
    EXPECT_EQ(layout.furniture()[0].page, 0u);
    EXPECT_EQ(layout.furniture()[1].page, 1u);
    EXPECT_NEAR(layout.furniture()[1].x + layout.furniture()[1].shaped.width,
                page.width - page.marginRight, 0.01);
    EXPECT_EQ(layout.furniture()[2].page, 1u);
    EXPECT_GT(layout.furniture()[2].baseline, page.height - page.marginBottom);
    EXPECT_EQ(layout.furniture()[3].page, 2u);
    // An empty odd header with even-page text still draws the even pages.
    page.header = {};
    editor.setPage(page);
    EXPECT_EQ(engine.compose(editor.document).furniture().size(), 2u);
}
TEST(Layout, HeaderTextIsValidated) {
    PageStyle page;
    page.footer.center = u"a\nb";
    EXPECT_THROW(validatePage(page), std::invalid_argument);
    page.footer.center = std::u16string(501, u'x');
    EXPECT_THROW(validatePage(page), std::invalid_argument);
    page.footer.center = u"Page {PAGE}";
    EXPECT_NO_THROW(validatePage(page));
}

TEST(Layout, MergedCellsSpanTheirRowsAndColumnsWithCustomWidths) {
    Editor e;
    e.insertTable(3, 3);
    e.replace(u"merged");
    // Select (0,0) to (1,1).
    std::size_t target = 0;
    for (std::size_t i = 0; i < e.document.paragraphs.size(); ++i)
        if (e.document.paragraphs[i].cell == TableCell{e.document.tables[0].id, 1, 1})
            target = i;
    e.selection = {{0, 0}, {target, 0}};
    e.mergeCells();
    e.setColumnWidth(200); // column 0 (caret in the merged cell)
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    const auto layout = engine.compose(e.document);
    ASSERT_EQ(layout.cells.size(), 6u); // 9 cells, 4 of them merged into one
    const auto &merged = layout.cells[0];
    const auto &right = layout.cells[1]; // (0,2)
    const auto &below = layout.cells[3]; // (2,0)
    const double width = e.document.page.contentWidth();
    EXPECT_NEAR(merged.x, e.document.page.marginLeft, 1e-9);
    // Column 0 is 200 pt; columns 1 and 2 share the rest.
    EXPECT_NEAR(merged.width, 200 + (width - 200) / 2, 1e-6);
    EXPECT_NEAR(right.x, merged.x + merged.width, 1e-6);
    EXPECT_NEAR(merged.height, layout.cells[2].y + layout.cells[2].height - merged.y, 1e-6);
    EXPECT_NEAR(below.y, merged.y + merged.height, 1e-6);
    // Clicking anywhere in the merged cell lands in its text.
    const auto hit = layout.hitTest(merged.x + merged.width - 5, merged.y + merged.height - 3, 0);
    EXPECT_EQ(e.document.paragraphs[hit.paragraph].cell,
              (TableCell{e.document.tables[0].id, 0, 0}));
    // Covered cells add no height: the merged cell is about two plain rows tall.
    EXPECT_GE(merged.height, 48);
    EXPECT_LT(merged.height, 56);
    // The caret in a covered cell shows inside the merged cell.
    const auto caret = layout.caret({target, 0});
    EXPECT_GE(caret.x, merged.x);
    EXPECT_LE(caret.x, merged.x + merged.width);
    EXPECT_GE(caret.y, merged.y);
    EXPECT_LE(caret.y, merged.y + merged.height);
}
TEST(TablePagination, TallRowsSplitWithoutLosingTextOrHitTargets) {
    Editor e;
    e.document.page = PageStyle::uniform(300, 200, 20);
    e.insertTable(1, 2);
    e.document.tables[0].border.width = 0; // border space is tested apart
    e.replace(std::u16string(600, u'W'));
    e.nextCell();
    e.replace(u"Short");
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    Layout layout;
    ASSERT_NO_THROW(layout = engine.compose(e.document));
    ASSERT_GT(layout.pageCount, 1u);
    std::size_t end = 0;
    for (const auto &line : layout.lines) {
        if (line.paragraph != 0) continue;
        EXPECT_EQ(line.start, end);
        end = line.end;
        ASSERT_LT(line.box, layout.cells.size());
        const auto &box = layout.cells[line.box];
        EXPECT_EQ(box.page, line.page);
        EXPECT_GE(line.baseline - line.shaped.ascent, box.y - 0.001);
        EXPECT_LE(line.baseline - line.shaped.ascent + line.height,
                  box.y + box.height + 0.001);
        EXPECT_EQ(layout.hitTest(line.x + 1, line.baseline, line.page).paragraph, 0u);
    }
    EXPECT_EQ(end, 600u);
    for (const auto &box : layout.cells) {
        EXPECT_GE(box.y, 20);
        EXPECT_LE(box.y + box.height, 180.001);
        if (box.firstParagraph == 1 && box.page > 0)
            EXPECT_EQ(layout.hitTest(box.x + 1, box.y + 1, box.page), (Position{1, 5}));
    }
}

TEST(TablePagination, MixedLineSpacingLetsBothCellsUseTheFirstPage) {
    Editor editor;
    editor.document.page = PageStyle::uniform(300, 200, 20);
    editor.insertTable(1, 2);
    editor.replace(std::u16string(500, u'W'));
    editor.nextCell();
    editor.replace(std::u16string(500, u'W'));
    editor.document.paragraphs.edit(1).lineSpacing = 1.35;
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    const auto layout = engine.compose(editor.document);
    ASSERT_GT(layout.pageCount, 1u);
    for (std::size_t cell = 0; cell < 2; ++cell) {
        std::size_t end = 0, firstPageLines = 0;
        for (const auto &line : layout.lines) {
            if (line.paragraph != cell) continue;
            EXPECT_EQ(line.start, end);
            end = line.end;
            if (line.page == 0)
                ++firstPageLines;
            ASSERT_LT(line.box, layout.cells.size());
            const auto &box = layout.cells[line.box];
            EXPECT_EQ(box.page, line.page);
            EXPECT_GE(line.baseline - line.shaped.ascent, box.y - 0.001);
            EXPECT_LE(line.baseline - line.shaped.ascent + line.height,
                      box.y + box.height + 0.001);
        }
        EXPECT_EQ(end, 500u);
        EXPECT_GE(firstPageLines, 7u) << "cell " << cell;
    }
}

TEST(TablePagination, SplitRowReservesSpaceForItsFootnoteOnce) {
    Editor editor;
    editor.document.page = PageStyle::uniform(300, 200, 20);
    editor.insertTable(1, 2);
    editor.replace(std::u16string(500, u'W'));
    editor.nextCell();
    editor.replace(std::u16string(80, u'W'));
    editor.insertFootnote(u"One note belonging to the second cell.");
    editor.replace(std::u16string(200, u'W'));
    editor.document.paragraphs.edit(1).lineSpacing = 1.35;
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    const auto layout = engine.compose(editor.document);
    ASSERT_EQ(layout.noteSeparators.size(), 1u);
    const auto [notePage, separator] = layout.noteSeparators.front();
    std::size_t markers = 0;
    for (const auto &line : layout.lines)
        if (line.paragraph == 1 && line.start <= 80 && 80 < line.end) {
            ++markers;
            EXPECT_EQ(line.page, notePage);
        }
    EXPECT_EQ(markers, 1u);
    for (const auto &cell : layout.cells)
        if (cell.page == notePage)
            EXPECT_LE(cell.y + cell.height, separator + 0.001);
}

TEST(TablePagination, RepeatedHeadersRemainLinkedToTheirSource) {
    Editor e;
    e.document.page = PageStyle::uniform(300, 200, 20);
    e.insertTable(12, 2);
    e.document.tables[0].headerRows = 2;
    e.replace(u"Header");
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    auto layout = engine.compose(e.document);
    ASSERT_GT(layout.pageCount, 1u);
    for (std::size_t page = 1; page < layout.pageCount; ++page) {
        std::size_t headers = 0;
        for (const auto &box : layout.cells)
            if (box.page == page && box.repeatedHeader) {
                ++headers;
                ASSERT_TRUE(e.document.paragraphs[box.firstParagraph].cell);
                EXPECT_LT(e.document.paragraphs[box.firstParagraph].cell->row, 2u);
                EXPECT_EQ(layout.hitTest(box.x + 2, box.y + 2, page).paragraph,
                          box.firstParagraph);
            }
        EXPECT_EQ(headers, 4u);
    }
    EXPECT_EQ(layout.caret({0, 1}).page, 0u);
    e.selection = {{0, 0}, {0, 6}};
    e.replace(u"Changed");
    layout = engine.compose(e.document, std::move(layout));
    for (const auto &line : layout.lines)
        if (line.paragraph == 0)
            EXPECT_EQ(line.end, 7u);
}

TEST(TablePagination, CantSplitRowsMoveIntactAndExactRowsKeepClipping) {
    Editor e;
    e.document.page = PageStyle::uniform(300, 200, 20);
    e.insertTable(2, 1);
    e.document.tables[0].border.width = 0; // border space is tested apart
    e.document.tables[0].rowHeights = {{RowHeightRule::Exact, 100},
                                     {RowHeightRule::AtLeast, 100}};
    e.document.tables[0].rowCantSplit = {false, true};
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    const auto layout = engine.compose(e.document);
    ASSERT_EQ(layout.cells.size(), 2u);
    EXPECT_EQ(layout.cells[0].page, 0u);
    EXPECT_EQ(layout.cells[1].page, 1u);
    EXPECT_DOUBLE_EQ(layout.cells[1].height, 100);
}

TEST(TablePagination, OversizedRepeatedHeaderLeavesRoomForTheBody) {
    for (bool allowSplit : {false, true}) {
        Editor e;
        e.document.page = PageStyle::uniform(300, 200, 20);
        e.insertTable(2, 1);
        e.document.tables[0].headerRows = 1;
        e.document.tables[0].rowHeights = {{RowHeightRule::Exact, 145},
                                         {RowHeightRule::Auto, 0}};
        e.document.tables[0].rowCantSplit = {false, !allowSplit};
        e.selection = {{1, 0}, {1, 0}};
        e.replace(u"Body");
        Shaper shaper(systemFontFiles());
        LayoutEngine engine(shaper);
        const auto layout = engine.compose(e.document);
        ASSERT_EQ(layout.cells.size(), 2u);
        EXPECT_EQ(layout.cells[1].page, 1u);
        EXPECT_LE(layout.cells[1].y + layout.cells[1].height, 180);
    }
}

// Tables whose rows break as measured in Word 16.0.20625: see
// docs/evidence/2026-12-27-table-rows-across-pages.md.
namespace {
// `rows` rows of two columns after `before` lines of text; text(row, column) is each cell's
// text, with \n between paragraphs. Single spaced, without padding or minimum height.
Editor flowTable(std::size_t before, std::size_t rows,
                 const std::function<std::u16string(std::size_t, std::size_t)> &text,
                 double border = 0) {
    Editor e;
    for (std::size_t n = 0; n < before; ++n)
        e.replace(u"before\n");
    e.insertTable(rows, 2);
    for (std::size_t r = 0; r < rows; ++r)
        for (std::size_t c = 0; c < 2; ++c) {
            const auto content = text(r, c);
            for (std::size_t i = 0; i < e.document.paragraphs.size(); ++i)
                if (const auto &cell = e.document.paragraphs[i].cell;
                    cell && cell->row == r && cell->column == c) {
                    e.selection = {{i, 0}, {i, 0}};
                    e.replace(content);
                    break;
                }
        }
    auto &table = e.document.tables[0];
    table.border.width = border;
    table.padding = {0, 5, 0, 5};
    table.minimumRowHeight = 0;
    e.selection = {{0, 0}, {e.document.paragraphs.size() - 1, 0}};
    e.formatParagraph([](auto &p) { p.spaceBefore = p.spaceAfter = 0; p.setLineMultiple(1); });
    return e;
}
std::u16string numbered(char16_t kind, std::size_t n) {
    std::u16string text(1, kind);
    for (const char ch : std::to_string(n))
        text += static_cast<char16_t>(ch);
    return text;
}
std::u16string many(std::size_t count) {
    std::u16string text;
    for (std::size_t n = 0; n < count; ++n)
        text += (n ? u"\n" : u"") + numbered(u'm', n);
    return text;
}
// The page of the first line reading `text`, ignoring repeated headers.
std::size_t pageOf(const Document &document, const Layout &layout, const std::u16string &text) {
    for (const auto &line : layout.lines)
        if (document.paragraphs[line.paragraph].text() == text &&
            !(line.box < layout.cells.size() && layout.cells[line.box].repeatedHeader))
            return line.page;
    ADD_FAILURE() << "a line is missing";
    return ~std::size_t{0};
}
// Every line of the document once and in order, inside its page and its own cell's piece.
void expectWhole(const Document &document, const Layout &layout) {
    std::map<std::size_t, std::size_t> next; // paragraph -> end of the text placed so far
    for (const auto &line : layout.lines) {
        const bool boxed = line.box < layout.cells.size();
        if (boxed && layout.cells[line.box].repeatedHeader)
            continue;
        EXPECT_EQ(line.start, next[line.paragraph]);
        next[line.paragraph] = line.end;
        const double top = line.baseline - line.shaped.ascent;
        EXPECT_LE(top + line.height, document.page.height - document.page.marginBottom + 0.01);
        if (boxed && !document.paragraphs[line.paragraph].text().empty()) {
            const auto &cell = layout.cells[line.box];
            EXPECT_EQ(cell.page, line.page);
            EXPECT_GE(top, cell.y - 0.01);
            EXPECT_LE(top + line.height, cell.y + cell.height + 3.01);
        }
    }
    for (std::size_t n = 0; n < document.paragraphs.size(); ++n)
        EXPECT_EQ(next[n], document.paragraphs[n].text().size()) << n;
}
}
TEST(TableFlow, RowsBesideAMergedCellBreakAcrossPages) {
    // A label merged down seventy rows: longer than a page, so 0.6.27 refused the document.
    auto e = flowTable(1, 70, [](auto r, auto c) {
        return c ? numbered(u'r', r) : r ? std::u16string() : std::u16string(u"label");
    });
    e.document.tables[0].merges = {{0, 0, 70, 1}};
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    const auto layout = engine.compose(e.document);
    EXPECT_EQ(layout.pageCount, 2u);
    expectWhole(e.document, layout);
    std::size_t labels = 0, last = 0;
    for (const auto &cell : layout.cells)
        labels += cell.width > 0 && e.document.paragraphs[cell.firstParagraph].cell->column == 0;
    EXPECT_EQ(labels, 2u); // the merged cell has a piece on each page
    for (std::size_t r = 0; r < 70; ++r) {
        const auto page = pageOf(e.document, layout, numbered(u'r', r));
        EXPECT_GE(page, last);
        last = page;
    }
    // The first page is full: another row would not have fitted.
    double bottom = 0, row = 0;
    for (const auto &cell : layout.cells)
        if (cell.page == 0)
            bottom = std::max(bottom, cell.y + cell.height), row = std::min(cell.height, 20.0);
    EXPECT_GT(bottom + row, e.document.page.height - e.document.page.marginBottom);
}
TEST(TableFlow, MergedTextFlowsOnWhileKeptRowsMoveWhole) {
    Shaper shaper(systemFontFiles());
    for (const bool kept : {false, true}) {
        SCOPED_TRACE(kept);
        // Room for about ten of the merged cell's thirty lines, which two rows share.
        auto e = flowTable(42, 3, [](auto r, auto c) {
            return r == 0 && c == 0 ? many(30) : r == 1 && c == 0 ? std::u16string()
                                               : numbered(c ? u'b' : u'a', r);
        });
        e.document.tables[0].merges = {{0, 0, 2, 1}};
        if (kept)
            e.document.tables[0].rowCantSplit = {true, true, false};
        LayoutEngine engine(shaper);
        const auto layout = engine.compose(e.document);
        expectWhole(e.document, layout);
        EXPECT_EQ(pageOf(e.document, layout, u"b0"), 0u);
        // The second row holds the rest of the merged text: split, or moved whole.
        EXPECT_EQ(pageOf(e.document, layout, u"b1"), kept ? 1u : 0u);
        EXPECT_EQ(pageOf(e.document, layout, u"m0"), 0u);
        EXPECT_EQ(pageOf(e.document, layout, u"m1"), kept ? 1u : 0u);
        EXPECT_EQ(pageOf(e.document, layout, u"m29"), 1u);
        EXPECT_EQ(pageOf(e.document, layout, u"b2"), 1u);
    }
}
TEST(TableFlow, ARowMovesOnWhenACellCannotStart) {
    auto e = flowTable(50, 1, [](auto, auto c) { return c ? std::u16string(u"tall") : many(3); });
    for (std::size_t n = 0; n < e.document.paragraphs.size(); ++n)
        if (e.document.paragraphs[n].text() == u"tall") {
            e.selection = {{n, 0}, {n, 0}};
            e.formatParagraph([](auto &p) { p.setLineHeight(LineRule::Exactly, 60); });
        }
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    const auto layout = engine.compose(e.document);
    expectWhole(e.document, layout);
    EXPECT_EQ(pageOf(e.document, layout, u"before"), 0u);
    EXPECT_EQ(pageOf(e.document, layout, u"m0"), 1u);
    EXPECT_EQ(pageOf(e.document, layout, u"tall"), 1u);
}
TEST(TableFlow, HeadersStayWithTheirFirstRowUnlessTallerThanAPage) {
    Shaper shaper(systemFontFiles());
    const auto text = [](auto r, auto c) { return numbered(c ? u'b' : u'a', r); };
    const double line = [&] {
        LayoutEngine engine(shaper);
        return engine.compose(flowTable(0, 1, text).document).lines[0].height;
    }();
    const auto rows = static_cast<std::size_t>(PageStyle{}.contentHeight() / line);
    for (const std::size_t headers : {1u, 2u})
        for (const std::size_t room : {headers - 1, headers, headers + 1}) {
            SCOPED_TRACE(std::to_string(headers) + " headers, room for " + std::to_string(room));
            auto e = flowTable(rows - room, 5, text);
            e.document.tables[0].headerRows = headers;
            LayoutEngine engine(shaper);
            const auto layout = engine.compose(e.document);
            expectWhole(e.document, layout);
            EXPECT_EQ(pageOf(e.document, layout, u"a0"), room > headers ? 0u : 1u);
            EXPECT_EQ(pageOf(e.document, layout, numbered(u'a', headers)), room > headers ? 0u : 1u);
        }
    auto e = flowTable(1, 2, [&](auto r, auto c) { return r || c ? text(r, c) : many(rows + 9); });
    e.document.tables[0].headerRows = 1;
    LayoutEngine engine(shaper);
    const auto layout = engine.compose(e.document);
    expectWhole(e.document, layout);
    EXPECT_EQ(pageOf(e.document, layout, u"m0"), 1u); // on a page of its own, then split
    EXPECT_EQ(pageOf(e.document, layout, u"a1"), 2u);
    for (const auto &cell : layout.cells)
        EXPECT_FALSE(cell.repeatedHeader);
}
TEST(TableFlow, HorizontalBordersTakeTheirWidth) {
    Shaper shaper(systemFontFiles());
    const auto text = [](auto r, auto c) { return numbered(c ? u'b' : u'a', r); };
    const auto baselines = [&](const Document &document) {
        LayoutEngine engine(shaper);
        const auto layout = engine.compose(document);
        std::vector<double> result;
        for (const auto &line : layout.lines)
            if (!line.box || line.box % 2 == 0 || line.box >= layout.cells.size())
                result.push_back(line.baseline);
        return result;
    };
    const auto plain = baselines(flowTable(0, 3, text).document);
    auto e = flowTable(0, 3, text, 3);
    auto ruled = baselines(e.document);
    ASSERT_EQ(ruled.size(), plain.size());
    // One rule above each row, and the closing one before the text after the table.
    for (std::size_t n = 0; n < plain.size(); ++n)
        EXPECT_NEAR(ruled[n] - plain[n], 3.0 * static_cast<double>(n + 1), 1e-6) << n;
    // A minimum height excludes the rule and an exact one includes it.
    e.document.tables[0].rowHeights.assign(3, {RowHeightRule::AtLeast, 30});
    ruled = baselines(e.document);
    EXPECT_NEAR(ruled[1] - ruled[0], 33, 1e-6);
    e.document.tables[0].rowHeights.assign(3, {RowHeightRule::Exact, 30});
    ruled = baselines(e.document);
    EXPECT_NEAR(ruled[1] - ruled[0], 30, 1e-6);
    // The thickest edge along a row moves the whole row.
    e = flowTable(0, 3, text, 0);
    e.document.tables[0].cellBorders = {{1, 1, CellSide::Top, {6, 0xff000000, BorderStyle::Single}}};
    ruled = baselines(e.document);
    EXPECT_NEAR(ruled[0], plain[0], 1e-6);
    EXPECT_NEAR(ruled[1] - plain[1], 6, 1e-6);
    EXPECT_NEAR(ruled[2] - plain[2], 6, 1e-6);
}
TEST(TableFlow, ColumnsTallExactRowsAndFootnotes) {
    Shaper shaper(systemFontFiles());
    auto e = flowTable(1, 70, [](auto r, auto c) {
        return c ? numbered(u'r', r) : r ? std::u16string() : std::u16string(u"label");
    });
    e.document.tables[0].merges = {{0, 0, 70, 1}};
    auto columns = e.document;
    columns.page.columns = 2;
    LayoutEngine first(shaper);
    const auto layout = first.compose(columns);
    EXPECT_EQ(layout.pageCount, 1u); // the rest goes to the second column
    expectWhole(columns, layout);
    // An exact row taller than the page is cut to it instead of refusing the document.
    auto tall = e.document;
    tall.tables[0].rowHeights.assign(70, {});
    tall.tables[0].rowHeights[3] = {RowHeightRule::Exact, 1000};
    LayoutEngine second(shaper);
    EXPECT_NO_THROW(second.compose(tall));
    // A footnote stays on the page of the row that refers to it.
    for (std::size_t n = 0; n < e.document.paragraphs.size(); ++n)
        if (e.document.paragraphs[n].text() == u"r20" || e.document.paragraphs[n].text() == u"r60") {
            e.selection = {{n, 3}, {n, 3}};
            e.insertFootnote(u"note");
        }
    LayoutEngine third(shaper);
    const auto noted = third.compose(e.document);
    ASSERT_EQ(noted.noteSeparators.size(), 2u);
    EXPECT_EQ(noted.noteSeparators[0].first, 0u);
    EXPECT_EQ(noted.noteSeparators[1].first, 1u);
    for (const auto &cell : noted.cells)
        if (cell.page == 0)
            EXPECT_LE(cell.y + cell.height, noted.noteSeparators[0].second);
}
TEST(TableFlow, IncrementalLayoutAgreesWithFullLayout) {
    Shaper shaper(systemFontFiles());
    auto e = flowTable(30, 60, [](auto r, auto c) {
        return c ? numbered(u'r', r) : r % 20 ? std::u16string() : many(12);
    }, 0.5);
    e.document.tables[0].merges = {{0, 0, 20, 1}, {20, 0, 20, 1}, {40, 0, 20, 1}};
    e.document.tables[0].headerRows = 0;
    LayoutEngine engine(shaper);
    auto layout = engine.compose(e.document);
    const auto find = [&](const std::u16string &text) {
        for (std::size_t n = 0; n < e.document.paragraphs.size(); ++n)
            if (e.document.paragraphs[n].text() == text)
                return Position{n, text.size()};
        return Position{0, 0};
    };
    const std::u16string places[] = {u"before", u"r3", u"r25", u"r59"};
    for (int round = 0; round < 2; ++round)
        for (const auto &place : places) {
            const auto at = find(place);
            e.selection = {at, at};
            if (round)
                e.undo();
            else
                e.replace(std::u16string(90, u'x') + u"\nmore\nlines");
            layout = engine.compose(e.document, std::move(layout));
            LayoutEngine fresh(shaper);
            const auto full = fresh.compose(e.document);
            ASSERT_EQ(layout.lines.size(), full.lines.size());
            ASSERT_EQ(layout.cells.size(), full.cells.size());
            EXPECT_EQ(layout.pageCount, full.pageCount);
            for (std::size_t n = 0; n < full.lines.size(); ++n) {
                ASSERT_EQ(layout.lines[n].page, full.lines[n].page) << n;
                ASSERT_DOUBLE_EQ(layout.lines[n].baseline, full.lines[n].baseline) << n;
            }
            for (std::size_t n = 0; n < full.cells.size(); ++n)
                ASSERT_DOUBLE_EQ(layout.cells[n].y, full.cells[n].y) << n;
            expectWhole(e.document, layout);
        }
}

// Tables in cells: docs/evidence/2026-12-27-nested-tables.md.
namespace {
// `rows` rows of two cells, with a table of `inner` rows below the text of every left cell.
Editor nestedFlow(std::size_t before, std::size_t rows, std::size_t inner) {
    auto e = flowTable(before, rows, [](auto r, auto c) { return numbered(c ? u'r' : u'l', r); }, 0.5);
    const auto outer = e.document.tables[0].id;
    for (std::size_t r = 0; r < rows; ++r) {
        for (std::size_t i = 0; i < e.document.paragraphs.size(); ++i)
            if (e.document.paragraphs[i].cell == TableCell{outer, r, 0}) {
                const auto size = e.document.paragraphs[i].text().size();
                e.selection = {{i, size}, {i, size}};
                break;
            }
        e.insertTable(inner, 2);
        for (std::size_t n = 0; n < inner * 2; ++n) {
            e.replace(numbered(u'n', r * 1000 + n));
            if (n + 1 < inner * 2)
                e.nextCell();
        }
    }
    e.selection = {{0, 0}, {e.document.paragraphs.size() - 1, 0}};
    e.formatParagraph([](auto &p) { p.spaceBefore = p.spaceAfter = 0; p.setLineMultiple(1); });
    for (std::size_t t = 0; t < e.document.tables.size(); ++t) {
        auto &table = e.document.tables[t];
        table.border.width = 0.5;
        table.padding = {0, 5, 0, 5};
        table.minimumRowHeight = 0;
    }
    return e;
}
void expectSameLayout(const Layout &a, const Layout &b) {
    ASSERT_EQ(a.lines.size(), b.lines.size());
    ASSERT_EQ(a.cells.size(), b.cells.size());
    EXPECT_EQ(a.pageCount, b.pageCount);
    for (std::size_t n = 0; n < b.lines.size(); ++n) {
        ASSERT_EQ(a.lines[n].paragraph, b.lines[n].paragraph) << n;
        ASSERT_EQ(a.lines[n].page, b.lines[n].page) << n;
        ASSERT_DOUBLE_EQ(a.lines[n].baseline, b.lines[n].baseline) << n;
        ASSERT_DOUBLE_EQ(a.lines[n].x, b.lines[n].x) << n;
    }
    for (std::size_t n = 0; n < b.cells.size(); ++n) {
        ASSERT_DOUBLE_EQ(a.cells[n].y, b.cells[n].y) << n;
        ASSERT_DOUBLE_EQ(a.cells[n].height, b.cells[n].height) << n;
    }
}
} // namespace
TEST(NestedTables, SitInsideTheirCellAndTheClosingBlankLineTakesNoRoom) {
    auto e = nestedFlow(0, 1, 3);
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    const auto layout = engine.compose(e.document);
    expectWhole(e.document, layout);
    ASSERT_EQ(layout.cells.size(), 8u);
    const auto &outer = layout.cells[0];
    double bottom = 0;
    for (const auto &cell : layout.cells)
        if (e.document.paragraphs[cell.firstParagraph].cell->tableId == e.document.tables[1].id) {
            EXPECT_GE(cell.x, outer.x + 5 - 0.01);
            EXPECT_LE(cell.x + cell.width, outer.x + outer.width - 5 + 0.01);
            EXPECT_GE(cell.y, outer.y);
            bottom = std::max(bottom, cell.y + cell.height);
        }
    EXPECT_NEAR(bottom, outer.y + outer.height, 1.01);
}
TEST(NestedTables, BreakAcrossPagesBetweenRowsAndInsideTallOnes) {
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    for (const bool merged : {false, true}) {
        auto e = nestedFlow(20, 2, 70);
        if (merged)
            e.document.tables[0].merges = {{0, 1, 2, 1}};
        const auto layout = engine.compose(e.document);
        EXPECT_GE(layout.pageCount, 3u);
        expectWhole(e.document, layout);
    }
    // One nested row taller than a page.
    auto e = nestedFlow(3, 1, 1);
    for (std::size_t i = 0; i < e.document.paragraphs.size(); ++i)
        if (e.document.paragraphs[i].text() == u"n0") {
            e.selection = {{i, 0}, {i, 2}};
            e.replace(many(90));
            break;
        }
    const auto layout = engine.compose(e.document);
    EXPECT_GE(layout.pageCount, 2u);
    expectWhole(e.document, layout);
}
TEST(NestedTables, ClicksFindTheInnermostCell) {
    auto e = nestedFlow(1, 2, 2);
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    const auto layout = engine.compose(e.document);
    for (const auto &line : layout.lines) {
        if (line.box >= layout.cells.size() || line.start == line.end)
            continue;
        const auto at = layout.hitTest(line.x + 1, line.baseline - 2, line.page);
        EXPECT_EQ(at.paragraph, line.paragraph);
    }
}
TEST(NestedTables, FootnotesInThemStandOnTheirPage) {
    auto e = nestedFlow(2, 1, 60);
    for (std::size_t i = 0; i < e.document.paragraphs.size(); ++i)
        if (e.document.paragraphs[i].text() == u"n100") {
            e.selection = {{i, 4}, {i, 4}};
            break;
        }
    const auto holder = e.selection.focus.paragraph;
    e.insertFootnote(u"A note.");
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    const auto layout = engine.compose(e.document);
    ASSERT_EQ(layout.noteSeparators.size(), 1u);
    const auto [notePage, separator] = layout.noteSeparators.front();
    for (const auto &line : layout.lines)
        if (line.paragraph == holder) {
            EXPECT_EQ(line.page, notePage);
        }
    for (const auto &cell : layout.cells)
        if (cell.page == notePage) {
            EXPECT_LE(cell.y + cell.height, separator + 0.001);
        }
}
TEST(NestedTables, IncrementalLayoutAgreesWithFullLayout) {
    auto e = nestedFlow(30, 6, 14);
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    auto layout = engine.compose(e.document);
    const std::u16string places[] = {u"before", u"n3", u"n2005", u"r4", u"l5", u"n5027"};
    for (int round = 0; round < 2; ++round)
        for (const auto &place : places) {
            for (std::size_t n = 0; !round && n < e.document.paragraphs.size(); ++n)
                if (e.document.paragraphs[n].text() == place) {
                    e.selection = {{n, place.size()}, {n, place.size()}};
                    break;
                }
            if (round)
                e.undo();
            else
                e.replace(std::u16string(60, u'x') + u"\nmore\nlines");
            layout = engine.compose(e.document, std::move(layout));
            LayoutEngine fresh(shaper);
            expectSameLayout(layout, fresh.compose(e.document));
        }
    // A row added to, and a table removed from, a cell further down.
    for (std::size_t n = 0; n < e.document.paragraphs.size(); ++n)
        if (e.document.paragraphs[n].text() == u"n3003")
            e.selection = {{n, 0}, {n, 0}};
    e.tableRow(true);
    layout = engine.compose(e.document, std::move(layout));
    LayoutEngine first(shaper);
    expectSameLayout(layout, first.compose(e.document));
    e.removeTable();
    layout = engine.compose(e.document, std::move(layout));
    LayoutEngine second(shaper);
    expectSameLayout(layout, second.compose(e.document));
}
TEST(NestedTables, AnyMixOfEditsStaysValidAndLaysOutTheSame) {
    auto e = nestedFlow(12, 3, 6);
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    auto layout = engine.compose(e.document);
    std::mt19937 random(20261227);
    const auto below = [&](std::size_t n) { return static_cast<std::size_t>(random() % n); };
    std::size_t done = 0;
    for (int step = 0; step < 160; ++step) {
        SCOPED_TRACE(step);
        const auto paragraph = below(e.document.paragraphs.size());
        const auto size = e.document.paragraphs[paragraph].text().size();
        const Position at{paragraph, size};
        const auto near = std::min(paragraph + below(4), e.document.paragraphs.size() - 1);
        e.selection = {at, at};
        try {
            switch (below(12)) {
            case 0: e.insertTable(1 + below(3), 1 + below(3)); break;
            case 1: e.tableRow(true, below(2)); break;
            case 2: e.tableRow(false); break;
            case 3: e.tableColumn(true, below(2)); break;
            case 4: e.tableColumn(false); break;
            case 5: if (!below(3)) e.removeTable(); break;
            case 6: e.selection = {at, {near, 0}}; e.mergeCells(); break;
            case 7: e.splitCell(); break;
            case 8: e.undo(); break;
            case 9: e.eraseBackward(); break;
            case 10: e.selection = {at, {near, 0}}; e.replace(u"z"); break;
            default: e.replace(many(1 + below(9))); break;
            }
            ++done;
        } catch (const std::invalid_argument &) { // refused: nothing may have changed
        }
        ASSERT_NO_THROW(validateDocument(e.document));
        layout = engine.compose(e.document, std::move(layout));
        LayoutEngine fresh(shaper);
        expectSameLayout(layout, fresh.compose(e.document));
        if (HasFatalFailure())
            return;
    }
    EXPECT_GT(done, 80u);
}

// Word 16.0.20625's rules for sections with their own headers: see
// docs/evidence/2026-12-27-section-headers.md.
namespace {
// Sections of the given pages, one paragraph each; the last uses document.page.
Editor sections(const std::vector<int> &pages) {
    Editor e;
    std::u16string text;
    int count = 0;
    for (const int n : pages)
        count += n;
    for (int n = 0; n < count; ++n)
        text += (n ? u"\n" : u"") + numbered(u'p', static_cast<std::size_t>(n));
    e.replace(text);
    std::size_t at = 0;
    for (std::size_t s = 0; s < pages.size(); ++s)
        for (int n = 0; n < pages[s]; ++n, ++at) {
            if (n)
                e.document.paragraphs.edit(at).pageBreakBefore = true;
            if (n + 1 == pages[s] && s + 1 < pages.size())
                e.document.paragraphs.edit(at).sectionBreak = SectionBreak{e.document.page, false, true};
        }
    return e;
}
std::vector<std::u16string> headers(const Layout &layout) {
    std::vector<std::u16string> result(layout.pageCount);
    for (const auto &line : layout.furniture())
        for (const auto &run : line.shaped.runs)
            result[line.page] += run.text;
    return result;
}
}
TEST(SectionHeaders, EachPageShowsItsSectionsHeaderAndNumber) {
    Shaper shaper(systemFontFiles());
    auto e = sections({2, 3, 2});
    auto &a = e.document.paragraphs.edit(1).sectionBreak->page;
    auto &b = e.document.paragraphs.edit(4).sectionBreak->page;
    a.header.left = u"A {PAGE}";
    b.header.left = u"B {PAGE}";
    b.firstHeader.left = u"title {PAGE}";
    b.differentFirstPage = true;
    b.firstPageNumber = 5;
    b.pageNumberFormat = NumberFormat::LowerRoman;
    e.document.page.header.left = u"C {PAGE}/{NUMPAGES}";
    validateDocument(e.document);
    LayoutEngine engine(shaper);
    auto layout = engine.compose(e.document);
    using Texts = std::vector<std::u16string>;
    EXPECT_EQ(headers(layout), (Texts{u"A 1", u"A 2", u"title v", u"B vi", u"B vii", u"C 8/7", u"C 9/7"}));
    // Odd and even follow the number shown, not the page's place in the document.
    e.document.page.differentOddEven = true;
    e.document.paragraphs.edit(4).sectionBreak->page.evenHeader.left = u"even {PAGE}";
    layout = LayoutEngine(shaper).compose(e.document);
    EXPECT_EQ(headers(layout), (Texts{u"A 1", u"", u"title v", u"even vi", u"B vii", u"", u"C 9/7"}));
}
TEST(SectionHeaders, AContinuousSectionTakesOverOnItsFirstWholePage) {
    Shaper shaper(systemFontFiles());
    auto e = sections({2, 3, 1});
    e.document.paragraphs.edit(1).sectionBreak->continuous = true;
    e.document.paragraphs.edit(1).sectionBreak->page.header.left = u"A {PAGE}";
    auto &b = e.document.paragraphs.edit(4).sectionBreak->page;
    b.header.left = u"B {PAGE}";
    b.firstHeader.left = u"never shown";
    b.differentFirstPage = true;
    b.firstPageNumber = 10; // of the page it starts on, which shows A's header
    e.document.page.header.left = u"C {PAGE}";
    LayoutEngine engine(shaper);
    using Texts = std::vector<std::u16string>;
    EXPECT_EQ(headers(engine.compose(e.document)), (Texts{u"A 1", u"A 2", u"B 11", u"B 12", u"C 13"}));
}
TEST(SectionHeaders, DistancesPlaceThemAndSharedHeadersStayAsTheyWere) {
    Shaper shaper(systemFontFiles());
    auto e = sections({1, 1});
    e.document.paragraphs.edit(0).sectionBreak->ownBands = false;
    e.document.page.header.left = u"top";
    e.document.page.footer.left = u"bottom";
    e.document.page.firstHeader.left = u"title";
    e.document.page.differentFirstPage = true;
    // Shared: only the document's first page is different, not each section's.
    auto layout = LayoutEngine(shaper).compose(e.document);
    EXPECT_EQ(headers(layout), (std::vector<std::u16string>{u"title", u"topbottom"}));
    e.document.page.headerDistance = 30;
    e.document.page.footerDistance = 20;
    layout = LayoutEngine(shaper).compose(e.document);
    for (const auto &line : layout.furniture())
        if (line.page == 1) {
            const double top = line.baseline - line.shaped.ascent;
            if (line.shaped.runs[0].text == u"top")
                EXPECT_NEAR(top, 30, 1e-6);
            else
                EXPECT_NEAR(top + line.height, e.document.page.height - 20, 1e-6);
        }
}
TEST(SectionHeaders, IncrementalLayoutAgreesWithFullLayout) {
    Shaper shaper(systemFontFiles());
    auto e = sections({3, 3, 3});
    e.document.paragraphs.edit(2).sectionBreak->page.header.left = u"A {PAGE}";
    e.document.paragraphs.edit(5).sectionBreak->page.header.left = u"B {PAGE}";
    e.document.paragraphs.edit(5).sectionBreak->page.firstPageNumber = 40;
    e.document.page.header.left = u"C {PAGE} of {NUMPAGES}";
    LayoutEngine engine(shaper);
    auto layout = engine.compose(e.document);
    const auto check = [&] {
        layout = engine.compose(e.document, std::move(layout));
        EXPECT_EQ(headers(layout), headers(LayoutEngine(shaper).compose(e.document)));
    };
    e.selection = {{0, 1}, {0, 1}};
    e.replace(std::u16string(6000, u'x')); // pages added before every section
    check();
    e.selection = {{4, 1}, {4, 1}};
    auto page = e.sectionPage();
    page.header.left = u"changed {PAGE}";
    page.firstPageNumber = 7;
    e.setPage(page); // only the middle section's
    check();
    EXPECT_EQ(e.document.page.header.left, u"C {PAGE} of {NUMPAGES}");
    e.insertSectionBreak(false); // a section inside it goes on with its header and numbers
    check();
    for (int n = 0; n < 3; ++n) {
        e.undo();
        check();
    }
    e.setBandsPerSection(false);
    check();
    EXPECT_FALSE(sectionBands(e.document));
    e.undo();
    check();
    EXPECT_TRUE(sectionBands(e.document));
}

namespace {
PageBand tallBand(std::size_t lines, const std::u16string &text) {
    BandContent content;
    for (std::size_t n = 0; n < lines; ++n) {
        Paragraph p;
        p.spaceBefore = p.spaceAfter = 0;
        p.setLineHeight(LineRule::Exactly, 20);
        p.runs = {Run(text, {})};
        content.paragraphs.push_back(std::move(p));
    }
    PageBand band;
    band.left = text;
    band.content = std::make_shared<const BandContent>(std::move(content));
    return band;
}
}
TEST(FormattedHeaders, ATallOneMovesTheTextOnItsOwnPagesOnly) {
    // As Word 16.0.20625: docs/evidence/2026-12-28-formatted-headers.md.
    Shaper shaper(systemFontFiles());
    const auto tops = [&](const Document &document) {
        LayoutEngine engine(shaper);
        const auto layout = engine.compose(document);
        std::vector<double> result(layout.pageCount, -1);
        for (const auto &line : layout.lines)
            if (result[line.page] < 0)
                result[line.page] = line.baseline - line.shaped.ascent;
        return result;
    };
    auto e = sections({4});
    const double margin = e.document.page.marginTop;
    e.document.page.headerDistance = 30;
    e.document.page.footerDistance = 30;
    e.document.page.header = tallBand(1, u"short {PAGE}");
    e.document.page.firstHeader = tallBand(6, u"letterhead");
    e.document.page.differentFirstPage = true;
    EXPECT_EQ(tops(e.document), (std::vector<double>{150, margin, margin, margin}));
    e.document.page.evenHeader = tallBand(4, u"even");
    e.document.page.differentOddEven = true;
    EXPECT_EQ(tops(e.document), (std::vector<double>{150, 110, margin, 110}));
    auto fixed = e.document;
    fixed.page.fixedTop = true;
    EXPECT_EQ(tops(fixed), (std::vector<double>{margin, margin, margin, margin}));
    // A tall footer ends the text above it.
    e.document.page.footer = tallBand(10, u"foot");
    e.document.paragraphs.edit(2).runs = {wf::Run(std::u16string(9000, u'x'), {})};
    LayoutEngine engine(shaper);
    const auto layout = engine.compose(e.document);
    for (const auto &line : layout.lines)
        if (line.page == 2)
            EXPECT_LE(line.baseline + line.shaped.descent, e.document.page.height - 230 + 0.01);
    // One too tall for the page still leaves room for text.
    e.document.page.header = tallBand(100, u"endless");
    EXPECT_NO_THROW(LayoutEngine(shaper).compose(e.document));
}
TEST(FormattedHeaders, IncrementalLayoutAgreesWithFullLayout) {
    Shaper shaper(systemFontFiles());
    auto e = sections({3, 6});
    auto &first = *e.document.paragraphs.edit(2).sectionBreak;
    first.page.header = tallBand(2, u"A {PAGE}");
    e.document.page.header = tallBand(5, u"odd {PAGE}");
    e.document.page.evenHeader = tallBand(9, u"even {PAGE} of {NUMPAGES}");
    e.document.page.differentOddEven = true;
    LayoutEngine engine(shaper);
    auto layout = engine.compose(e.document);
    const auto check = [&] {
        layout = engine.compose(e.document, std::move(layout));
        const auto full = LayoutEngine(shaper).compose(e.document);
        ASSERT_EQ(layout.pageCount, full.pageCount);
        ASSERT_EQ(layout.lines.size(), full.lines.size());
        for (std::size_t n = 0; n < full.lines.size(); ++n) {
            ASSERT_EQ(layout.lines[n].page, full.lines[n].page) << n;
            ASSERT_DOUBLE_EQ(layout.lines[n].baseline, full.lines[n].baseline) << n;
        }
        EXPECT_EQ(headers(layout), headers(full));
    };
    // One page more turns every odd page after it even.
    for (const std::size_t at : {4u, 1u, 7u}) {
        e.selection = {{at, 1}, {at, 1}};
        e.replace(std::u16string(4500, u'x'));
        check();
    }
    for (int n = 0; n < 3; ++n) {
        e.undo();
        check();
    }
    auto page = e.sectionPage();
    page.evenHeader = tallBand(3, u"changed");
    e.setPage(page);
    check();
}
namespace {
// What a page's header lines show, with their places.
std::vector<std::tuple<std::u16string, double, double>> bandGlyphs(const Layout &layout, std::size_t page) {
    std::vector<std::tuple<std::u16string, double, double>> result;
    for (const auto &line : layout.bands)
        if (line.page == page) {
            double x = line.x;
            for (const auto &run : line.shaped.runs) {
                if (run.text.find_first_not_of(u"\t") != std::u16string::npos)
                    result.emplace_back(run.text, x, line.baseline);
                x += run.width;
            }
        }
    return result;
}
}
namespace {
// A two-column table: `rows` rows of `text` beside the page number, then a blank line.
PageBand tableBand(std::size_t rows, const std::u16string &text) {
    Editor header;
    header.insertTable(rows, 2);
    for (std::size_t row = 0; row < rows; ++row) {
        header.replace(text);
        header.nextCell();
        header.replace(u"Page {PAGE} of {NUMPAGES}");
        if (row + 1 < rows)
            header.nextCell();
    }
    PageBand band;
    band.left = text;
    band.content = bandContent(header.document);
    return band;
}
}
TEST(FormattedHeaders, TablesAreLaidOutOnEveryPage) {
    Shaper shaper(systemFontFiles());
    auto e = sections({3});
    e.document.page.headerDistance = e.document.page.footerDistance = 30;
    e.document.page.header = tableBand(5, u"Acme");
    e.document.page.footer = tableBand(1, u"foot");
    LayoutEngine engine(shaper);
    const auto layout = engine.compose(e.document);
    ASSERT_EQ(layout.pageCount, 3u);
    EXPECT_TRUE(layout.cells.empty()); // the body has no tables
    ASSERT_EQ(layout.bandCells.size(), 3 * 12u);
    const auto &sheet = e.document.page;
    for (std::size_t page = 0; page < 3; ++page) {
        const auto cells = layout.bandCellsOnPage(page);
        ASSERT_EQ(cells.end() - cells.begin(), 12);
        const auto &first = *cells.begin();
        EXPECT_DOUBLE_EQ(first.x, sheet.marginLeft);
        EXPECT_NEAR(first.y, 30, 0.3); // below half its top line
        EXPECT_NEAR(first.width * 2, sheet.contentWidth(), 0.01);
        // Every line is inside its own cell.
        std::size_t inCells = 0;
        std::u16string numbers;
        for (const auto &line : layout.bands) {
            if (line.page != page || line.box == noBox)
                continue;
            ++inCells;
            const auto &cell = cells.begin()[static_cast<std::ptrdiff_t>(line.box)];
            EXPECT_GE(line.x, cell.x);
            EXPECT_LE(line.x + line.shaped.width, cell.x + cell.width + 0.01);
            EXPECT_GE(line.baseline - line.shaped.ascent, cell.y - 0.01);
            EXPECT_LE(line.baseline + line.shaped.descent, cell.y + cell.height + 0.01);
            for (const auto &run : line.shaped.runs)
                numbers += run.text;
        }
        EXPECT_EQ(inCells, 12u);
        EXPECT_NE(numbers.find(u"Page " + utf16(std::to_string(page + 1)) + u" of 3"), std::u16string::npos);
        // The table pushes the text down.
        const auto &last = cells.begin()[9];
        const auto body = layout.linesOnPages(page, page);
        EXPECT_GE(body.begin()->baseline - body.begin()->shaped.ascent, last.y + last.height - 0.01);
        EXPECT_LE(cells.begin()[11].y + cells.begin()[11].height, sheet.height - 30 + 0.01);
    }
    // On a page too narrow for the columns the text is shown as lines.
    auto narrow = e.document;
    narrow.page.width = 72 + 60;
    narrow.page.marginLeft = narrow.page.marginRight = 36;
    const auto lines = LayoutEngine(shaper).compose(narrow);
    EXPECT_TRUE(lines.bandCells.empty());
    EXPECT_FALSE(lines.bands.empty());
}
TEST(FormattedHeaders, TablesAgreeBetweenIncrementalAndFullLayout) {
    Shaper shaper(systemFontFiles());
    auto e = sections({3, 6});
    e.document.page.header = tableBand(2, u"odd");
    e.document.page.evenHeader = tallBand(3, u"even {PAGE}");
    e.document.page.footer = tableBand(1, u"foot");
    e.document.page.differentOddEven = true;
    LayoutEngine engine(shaper);
    auto layout = engine.compose(e.document);
    const auto check = [&] {
        layout = engine.compose(e.document, std::move(layout));
        const auto full = LayoutEngine(shaper).compose(e.document);
        ASSERT_EQ(layout.pageCount, full.pageCount);
        EXPECT_EQ(headers(layout), headers(full));
        ASSERT_EQ(layout.bandCells.size(), full.bandCells.size());
        for (std::size_t n = 0; n < full.bandCells.size(); ++n) {
            ASSERT_EQ(layout.bandCells[n].page, full.bandCells[n].page) << n;
            ASSERT_DOUBLE_EQ(layout.bandCells[n].y, full.bandCells[n].y) << n;
            ASSERT_EQ(layout.bandCells[n].fill, full.bandCells[n].fill) << n;
            ASSERT_EQ(layout.bandCells[n].borders, full.bandCells[n].borders) << n;
        }
        ASSERT_EQ(layout.bands.size(), full.bands.size());
        for (std::size_t n = 0; n < full.bands.size(); ++n)
            ASSERT_EQ(layout.bands[n].box, full.bands[n].box) << n;
    };
    for (const std::size_t at : {4u, 1u, 7u}) {
        e.selection = {{at, 1}, {at, 1}};
        std::u16string words;
        for (int n = 0; n < 900; ++n)
            words += u"word ";
        e.replace(words);
        check();
    }
    e.undo();
    check();
    // What only the table's look changes is laid out again too.
    const BandPlace place{1, true, BandKind::Default};
    for (int n = 0; n < 2; ++n) {
        Editor draft;
        draft.reset(bandDraft(e.document, place));
        if (n)
            draft.setTableBorder({0.5, 0xff805a3b, BorderStyle::Dashed});
        else
            draft.shadeCells(0xffffeecc);
        e.setBand(place, draft.document, engine.plainBandHeight(e.document));
        check();
    }
}
TEST(BandEditing, CaretsAndClicksFindTheCells) {
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    auto e = sections({2});
    e.document.page.headerDistance = 30;
    e.document.page.header = tableBand(2, u"Acme");
    const auto shown = engine.compose(e.document);
    const auto draft = bandDraft(e.document, {0, true, BandKind::Default});
    const auto layout = engine.layoutBand(draft, shown, 1, true, e.document.page);
    ASSERT_EQ(layout.cells.size(), 4u);
    const auto cells = shown.bandCellsOnPage(1);
    for (std::size_t n = 0; n < 4; ++n) {
        const auto &cell = layout.cells[n];
        EXPECT_EQ(cell.page, 1u);
        EXPECT_DOUBLE_EQ(cell.y, cells.begin()[static_cast<std::ptrdiff_t>(n)].y);
        const auto hit = layout.hitTest(cell.x + cell.width - 2, cell.y + cell.height / 2, 1);
        EXPECT_EQ(hit.paragraph, n);
        EXPECT_EQ(hit.offset, draft.paragraphs[n].text().size());
        const auto caret = layout.caret({n, 0});
        EXPECT_EQ(caret.page, 1u);
        EXPECT_GT(caret.x, cell.x);
        EXPECT_GE(caret.y, cell.y - 0.01);
        EXPECT_LT(caret.y, cell.y + cell.height);
    }
}
TEST(BandEditing, APlainHeaderStaysWhereItWasWhenEdited) {
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    for (const double distance : {-1.0, 20.0}) {
        auto e = sections({2});
        e.document.page.header.left = u"Acme";
        e.document.page.header.center = u"Report";
        e.document.page.header.right = u"Page {PAGE} of {NUMPAGES}";
        e.document.page.footer.center = u"{PAGE}";
        e.document.page.headerDistance = e.document.page.footerDistance = distance;
        const auto before = bandGlyphs(engine.compose(e.document), 1);
        ASSERT_EQ(before.size(), 4u);
        const auto height = engine.plainBandHeight(e.document);
        for (const bool header : {true, false}) {
            const BandPlace place{0, header, BandKind::Default};
            e.setBand(place, bandDraft(e.document, place), height);
        }
        EXPECT_TRUE(e.document.page.header.content && e.document.page.footer.content);
        EXPECT_EQ(e.document.page.header.left, u"Acme");
        EXPECT_EQ(e.document.page.header.center, u"Report");
        EXPECT_EQ(e.document.page.header.right, u"Page {PAGE} of {NUMPAGES}");
        const auto after = bandGlyphs(engine.compose(e.document), 1);
        ASSERT_EQ(after.size(), before.size());
        for (std::size_t n = 0; n < before.size(); ++n) {
            EXPECT_EQ(std::get<0>(after[n]), std::get<0>(before[n]));
            EXPECT_NEAR(std::get<1>(after[n]), std::get<1>(before[n]), 0.01) << n;
            EXPECT_NEAR(std::get<2>(after[n]), std::get<2>(before[n]), 0.01) << n;
        }
    }
}
TEST(BandEditing, CaretsAreInTheDraftAroundNumbersAndPictures) {
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    auto e = sections({12});
    e.document.page.header.left = u"ab {PAGE} cd";
    const auto layout = engine.compose(e.document);
    ASSERT_GE(layout.pageCount, 11u);
    const auto place = layout.bandPlace(e.document, 10, true);
    const auto draft = bandDraft(e.document, place);
    const auto band = engine.layoutBand(draft, layout, 10, true, sectionPageAt(e.document, 0));
    ASSERT_EQ(band.lines.size(), 1u);
    EXPECT_EQ(band.lines[0].start, 0u);
    EXPECT_EQ(band.lines[0].end, 12u);
    // "11" on page 11 is one step wide, from before the field to after it.
    std::set<std::size_t> offsets;
    double last = -1;
    for (const auto &stop : band.lines[0].caretStops) {
        offsets.insert(stop.offset);
        EXPECT_GE(stop.x, last);
        last = stop.x;
    }
    EXPECT_EQ(offsets, (std::set<std::size_t>{0, 1, 2, 3, 9, 10, 11, 12}));
    const auto shown = bandGlyphs(layout, 10);
    ASSERT_FALSE(shown.empty());
    for (const std::size_t offset : offsets) {
        const auto caret = band.caret({0, offset});
        EXPECT_EQ(caret.page, 10u);
        EXPECT_EQ(band.hitTest(caret.x, caret.y + 2, 10), (Position{0, offset}));
    }
    EXPECT_NEAR(band.caret({0, 0}).x, std::get<1>(shown[0]), 0.01);
    EXPECT_NEAR(band.lines[0].baseline, std::get<2>(shown[0]), 0.01);
    EXPECT_EQ(outsideBandField(u"ab {PAGE} cd", 5, -1), 3u);
    EXPECT_EQ(outsideBandField(u"ab {PAGE} cd", 5, 1), 9u);
    EXPECT_EQ(outsideBandField(u"ab {PAGE} cd", 9, -1), 9u);
    EXPECT_EQ(bandFieldBefore(u"ab {PAGE} cd", 9), 6u);
    EXPECT_EQ(bandFieldAfter(u"ab {PAGE} cd", 3), 6u);
}
TEST(BandEditing, ChangesTheBandItsSectionShowsAndUndoes) {
    auto e = sections({3, 3, 2});
    const auto change = [&](BandPlace place, const std::u16string &text) {
        Editor draft;
        draft.reset(bandDraft(e.document, place));
        draft.selection = {{0, draft.document.paragraphs[0].text().size()},
                           {0, draft.document.paragraphs[0].text().size()}};
        draft.replace(text);
        e.setBand(place, draft.document, 12);
    };
    change({0, true, BandKind::Default}, u"one");
    change({2, false, BandKind::First}, u"three");
    const auto &first = *std::as_const(e.document.paragraphs)[2].sectionBreak;
    EXPECT_EQ(first.page.header.left, u"one");
    EXPECT_TRUE(std::as_const(e.document.paragraphs)[5].sectionBreak->page.header.empty());
    EXPECT_TRUE(e.document.page.header.empty());
    EXPECT_EQ(e.document.page.firstFooter.left, u"three");
    EXPECT_THROW(sectionPageAt(e.document, 3), std::out_of_range);
    EXPECT_EQ(sectionStart(e.document, 1), 3u);
    e.undo();
    e.undo();
    EXPECT_TRUE(std::as_const(e.document.paragraphs)[2].sectionBreak->page.header.empty());
    EXPECT_TRUE(e.document.page.firstFooter.empty());
    // Shared by every section, each keeping its own distance.
    e.setBandsPerSection(false);
    change({1, true, BandKind::Default}, u"all");
    EXPECT_EQ(e.document.page.header.left, u"all");
    EXPECT_GE(std::as_const(e.document.paragraphs)[2].sectionBreak->page.headerDistance, 0);
    // Emptied, it is no header; lists are refused and change nothing.
    Editor draft;
    draft.reset(bandDraft(e.document, {0, true, BandKind::Default}));
    draft.formatParagraph([](auto &p) { p.list = ListKind::Bullet; });
    EXPECT_THROW(e.setBand({0, true, BandKind::Default}, draft.document, 12), std::invalid_argument);
    EXPECT_EQ(e.document.page.header.left, u"all");
    draft.undo();
    draft.selection = {{0, 0}, {0, 3}};
    draft.replace(u"");
    e.setBand({0, true, BandKind::Default}, draft.document, 12);
    EXPECT_TRUE(e.document.page.header.empty());
}
TEST(LineBreaking, ATabDoesNotChangeTheLineHeight) {
    // Few fonts have a glyph for it; Word uses the text's font, not a fallback's height.
    Shaper shaper(systemFontFiles());
    for (const std::string family : {"Arial", "Liberation Sans", "Times New Roman"}) {
        CharacterStyle style;
        style.family = family;
        Paragraph plain, tabbed;
        plain.runs = {wf::Run(u"ab", style)};
        tabbed.runs = {wf::Run(u"a\tb", style)};
        const auto a = shaper.shape(plain, 0, 2), b = shaper.shape(tabbed, 0, 3);
        EXPECT_DOUBLE_EQ(a.ascent, b.ascent) << family;
        EXPECT_DOUBLE_EQ(a.descent, b.descent) << family;
    }
}
TEST(LineBreaking, ARightTabAtTheMarginStaysOnItsLine) {
    // Word's Header style: 9026 twips on A4 with 1 in margins, exactly the text's width.
    Shaper shaper(systemFontFiles());
    Editor e;
    e.replace(u"left\tcentre\tright");
    e.document.page = PageStyle::uniform(595.3, 841.9, 72);
    e.formatParagraph([](auto &p) {
        p.tabs = {{225.65, TabAlignment::Center, TabLeader::None}, {451.3, TabAlignment::Right, TabLeader::None}};
    });
    for (const double size : {8.0, 9.0, 11.0, 12.0}) {
        e.selection = {{0, 0}, {0, 17}};
        e.format([&](auto &s) { s.size = size; });
        EXPECT_EQ(LayoutEngine(shaper).compose(e.document).lines.size(), 1u) << size;
    }
}
TEST(Layout, FootnotesSitAtTheBottomOfTheirPageNumberedInOrder) {
    Editor e;
    // Enough text for several pages, with a footnote every few paragraphs.
    std::vector<std::uint64_t> notes;
    for (int i = 0; i < 120; ++i) {
        e.replace(u"Paragraph text that fills a line or so of the page.");
        if (i % 7 == 3)
            notes.push_back(e.insertFootnote(u"A footnote explaining paragraph " +
                                             std::u16string(1, char16_t(u'A' + i % 26)) +
                                             u" in some detail so that it wraps onto a second "
                                             u"line at ten points on an A4 page."));
        e.insertParagraphBreak();
    }
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    const auto layout = engine.compose(e.document);
    ASSERT_GT(layout.pageCount, 2u);
    const auto &page = e.document.page;
    const double bottom = page.height - page.marginBottom;
    // Each page with notes has one rule; note lines sit between it and the bottom margin,
    // below every body line of that page.
    std::map<std::size_t, double> rule;
    for (auto [p, y] : layout.noteSeparators)
        EXPECT_TRUE(rule.emplace(p, y).second);
    EXPECT_FALSE(rule.empty());
    std::map<std::size_t, double> lowestBody;
    for (const auto &line : layout.lines)
        lowestBody[line.page] =
            std::max(lowestBody[line.page], line.baseline - line.shaped.ascent + line.height);
    std::size_t noteLines = 0;
    for (const auto &line : layout.furniture()) {
        ASSERT_TRUE(rule.contains(line.page));
        const double top = line.baseline - line.shaped.ascent;
        EXPECT_GT(top, rule[line.page]);
        EXPECT_LE(top + line.height, bottom + 0.5);
        EXPECT_GE(top, lowestBody[line.page] - 0.5);
        ++noteLines;
    }
    EXPECT_GE(noteLines, notes.size());
    // A reference is drawn as a raised superscript number on the same page as its note.
    std::size_t index = 0;
    for (const auto &line : layout.lines) {
        const auto &paragraph = e.document.paragraphs[line.paragraph];
        std::size_t offset = 0;
        for (const auto &run : paragraph.runs) {
            if (run.note() && offset >= line.start && offset < line.end) {
                ++index;
                EXPECT_TRUE(rule.contains(line.page));
                bool raised = false;
                for (const auto &glyphs : line.shaped.runs)
                    if (glyphs.start == offset && !glyphs.glyphs.empty())
                        raised = glyphs.glyphs[0].y < 0 && glyphs.style.size < 12;
                EXPECT_TRUE(raised);
            }
            offset += run.text().size();
        }
    }
    EXPECT_EQ(index, notes.size());
}

TEST(Layout, CellsCarryTheirFillAndTableBorder) {
    Editor e;
    e.insertTable(2, 2);
    e.setTableBorder({2, 0xff336699});
    e.shadeCells(0xffffeecc); // the caret cell (0,0)
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    const auto layout = engine.compose(e.document);
    ASSERT_EQ(layout.cells.size(), 4u);
    EXPECT_EQ(layout.cells[0].fill, 0xffffeeccu);
    EXPECT_EQ(layout.cells[1].fill, 0u);
    for (const auto &cell : layout.cells)
        for (int side = 0; side < 6; ++side)
            if (side < 4)
                EXPECT_EQ(cell.borders[side], (TableBorder{2, 0xff336699}));
            else // no diagonals unless the cell sets them
                EXPECT_EQ(cell.borders[side].width, 0);
}
TEST(Layout, FirstLineHangingAndRightIndentsAndJustifiedLines) {
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    Editor e;
    std::u16string text;
    for (int n = 0; n < 40; ++n)
        text += u"justified words wrap ";
    e.replace(text);
    e.formatParagraph([](auto &p) {
        p.indentLeft = 36;
        p.indentFirstLine = -18; // hanging
        p.indentRight = 72;
        p.alignment = Alignment::Justify;
    });
    const auto layout = engine.compose(e.document);
    ASSERT_GT(layout.lines.size(), 3u);
    const double margin = e.document.page.marginLeft;
    const double right = e.document.page.width - margin - 72;
    EXPECT_DOUBLE_EQ(layout.lines[0].x, margin + 18);
    EXPECT_DOUBLE_EQ(layout.lines[1].x, margin + 36);
    for (std::size_t n = 0; n + 1 < layout.lines.size(); ++n) {
        // Justified: every line but the last reaches the right indent (its last space hangs).
        const auto &line = layout.lines[n];
        double hanging = 0;
        for (const auto &run : line.shaped.runs)
            for (const auto &glyph : run.glyphs)
                if (glyph.cluster + 1 == line.end)
                    hanging = glyph.advance;
        EXPECT_NEAR(line.x + line.shaped.width - hanging, right, 0.5) << n;
    }
    const auto &last = layout.lines.back();
    EXPECT_LT(last.x + last.shaped.width, right - 1);
    // Carets follow the widened spaces.
    const auto &second = layout.lines[1];
    EXPECT_NEAR(layout.caret({0, second.end - 1}).x, right, 0.5);
    // A first-line indent and a list's moved bullet.
    e.formatParagraph([](auto &p) {
        p.indentLeft = 0;
        p.indentFirstLine = 24;
        p.alignment = Alignment::Left;
    });
    const auto indented = engine.compose(e.document);
    EXPECT_DOUBLE_EQ(indented.lines[0].x, margin + 24);
    EXPECT_DOUBLE_EQ(indented.lines[1].x, margin);
    e.formatParagraph([](auto &p) { p.list = ListKind::Bullet; });
    const auto listed = engine.compose(e.document);
    EXPECT_GT(listed.lines[0].markerX, margin + 24);
    EXPECT_DOUBLE_EQ(listed.lines[1].x, margin + 18);
    EXPECT_THROW(e.formatParagraph([](auto &p) { p.indentFirstLine = -1; }), std::exception);
}
TEST(Layout, EndnotesFollowTheTextNumberedInRomanNumerals) {
    Editor e;
    e.replace(u"Body with a footnote");
    e.insertFootnote(u"Footnote text.");
    e.replace(u" and endnotes");
    e.insertFootnote(u"First endnote.", true);
    e.insertFootnote(u"Second endnote.", true);
    e.insertParagraphBreak();
    e.replace(u"Last paragraph.");
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    const auto layout = engine.compose(e.document);
    ASSERT_EQ(layout.pageCount, 1u);
    // One rule for the endnotes, below the text, and one above the footnote.
    ASSERT_EQ(layout.noteSeparators.size(), 2u);
    const double lastBody = layout.lines.back().baseline;
    const auto endnoteRule =
        std::min(layout.noteSeparators[0].second, layout.noteSeparators[1].second);
    EXPECT_GT(endnoteRule, lastBody);
    // Three note lines: two endnotes after the text, the footnote at the page bottom.
    ASSERT_EQ(layout.furniture().size(), 3u);
    std::vector<double> tops;
    for (const auto &line : layout.furniture())
        tops.push_back(line.baseline - line.shaped.ascent);
    std::sort(tops.begin(), tops.end());
    EXPECT_GT(tops[0], endnoteRule);
    const auto footnoteRule =
        std::max(layout.noteSeparators[0].second, layout.noteSeparators[1].second);
    EXPECT_LT(tops[1], footnoteRule);
    EXPECT_GT(tops[2], footnoteRule);
    EXPECT_EQ(romanNumeral(1), "i");
    EXPECT_EQ(romanNumeral(4), "iv");
    EXPECT_EQ(romanNumeral(1994), "mcmxciv");
}
TEST(Layout, LongEndnotesContinueOnNewPages) {
    Editor e;
    e.replace(u"Text");
    for (int i = 0; i < 60; ++i)
        e.insertFootnote(u"An endnote long enough to wrap onto a second line at ten points on "
                         u"an A4 page, repeated many times.",
                         true);
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    const auto layout = engine.compose(e.document);
    EXPECT_GE(layout.pageCount, 2u);
    const double bottom = e.document.page.height - e.document.page.marginBottom;
    for (const auto &line : layout.furniture())
        EXPECT_LE(line.baseline - line.shaped.ascent + line.height, bottom + 0.5);
    EXPECT_EQ(layout.furniture().back().page, layout.pageCount - 1);
}
TEST(Layout, SectionsChangePageSizeAndColumnsFlowLeftToRight) {
    Editor e;
    e.replace(u"Portrait text");
    e.insertSectionBreak(false);
    // The second section: landscape, two columns, enough text to fill the first column.
    auto page = e.sectionPage();
    std::swap(page.width, page.height);
    page.columns = 2;
    e.selection = {{1, 0}, {1, 0}};
    e.setPage(page);
    for (int i = 0; i < 60; ++i) {
        e.replace(u"Column text that wraps across a narrow column of the landscape page.");
        e.insertParagraphBreak();
    }
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    const auto layout = engine.compose(e.document);
    ASSERT_GE(layout.pageCount, 2u);
    EXPECT_LT(layout.pageStyle(0).width, layout.pageStyle(0).height); // portrait
    EXPECT_GT(layout.pageStyle(1).width, layout.pageStyle(1).height); // landscape
    EXPECT_EQ(layout.pageStyle(1).columns, 2u);
    // Page 2 holds lines in both columns: the second starts at the column top, to the right.
    const auto &sheet = layout.pageStyle(1);
    const double columnWidth = (sheet.contentWidth() - sheet.columnGap) / 2;
    double leftTop = 1e9, rightTop = 1e9, leftMaxX = 0;
    for (const auto &line : layout.lines) {
        if (line.page != 1)
            continue;
        const double top = line.baseline - line.shaped.ascent;
        if (line.x < sheet.marginLeft + columnWidth) {
            leftTop = std::min(leftTop, top);
            // Spaces ending a line hang past the column's edge, as in Word.
            double hanging = 0;
            const auto text = e.document.paragraphs[line.paragraph].text();
            for (const auto &run : line.shaped.runs)
                for (const auto &glyph : run.glyphs)
                    if (glyph.cluster + 1 == line.end && text[glyph.cluster] == u' ')
                        hanging += glyph.advance;
            leftMaxX = std::max(leftMaxX, line.x + line.shaped.width - hanging);
        } else
            rightTop = std::min(rightTop, top);
    }
    EXPECT_LE(leftMaxX, sheet.marginLeft + columnWidth + 0.5);
    EXPECT_LT(rightTop, 1e9);
    EXPECT_NEAR(leftTop, rightTop, 0.5);
    // A continuous break keeps the next section on the same page, below the text.
    Editor c;
    c.replace(u"Above");
    c.insertSectionBreak(true);
    c.selection = {{1, 0}, {1, 0}};
    c.replace(u"Below, same page");
    const auto same = engine.compose(c.document);
    EXPECT_EQ(same.pageCount, 1u);
    EXPECT_GT(same.lines[1].baseline, same.lines[0].baseline);
}
TEST(Spacing, ContextualSpacingDropsSpaceOnlyNextToTheSameStyle) {
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    Editor e;
    e.replace(u"one\ntwo\nthree");
    e.selection = {{0, 0}, {2, 1}};
    e.formatParagraph([](auto &p) {
        p.spaceBefore = 10;
        p.spaceAfter = 20;
        p.lineSpacing = 1;
    });
    auto gap = [&](std::size_t a) {
        engine.clear();
        const auto layout = engine.compose(e.document);
        const auto &first = layout.lines[a], &second = layout.lines[a + 1];
        return (second.baseline - second.shaped.ascent) -
               (first.baseline - first.shaped.ascent + first.height);
    };
    EXPECT_NEAR(gap(0), 20, 0.01);
    e.selection = {{0, 0}, {0, 0}};
    e.formatParagraph([](auto &p) { p.contextualSpacing = true; });
    EXPECT_NEAR(gap(0), 10, 0.01); // only the first paragraph drops its space after
    EXPECT_NEAR(gap(1), 20, 0.01);
    e.selection = {{0, 0}, {2, 1}};
    e.formatParagraph([](auto &p) { p.contextualSpacing = true; });
    EXPECT_NEAR(gap(0), 0, 0.01);
    EXPECT_NEAR(gap(1), 0, 0.01);
    e.selection = {{2, 0}, {2, 0}};
    e.applyStyle("Heading1");
    EXPECT_NEAR(gap(0), 0, 0.01);
    // Different styles keep their spacing (Heading 1 brings its own space before).
    EXPECT_GT(e.document.paragraphs[2].spaceBefore, 0);
    EXPECT_NEAR(gap(1), std::max(e.document.paragraphs[1].spaceAfter,
                               e.document.paragraphs[2].spaceBefore), 0.01);
}
TEST(Spacing, CharacterSpacingFollowsEachCharacterWithoutLigatures) {
    Shaper shaper(systemFontFiles());
    Paragraph p;
    p.runs = {{u"abc", {}}};
    const auto plain = shaper.shape(p, 0, 3);
    p.runs[0].style.spacing = 2;
    const auto spaced = shaper.shape(p, 0, 3);
    EXPECT_NEAR(spaced.width, plain.width + 6, 0.001);
    ASSERT_EQ(spaced.runs[0].glyphs.size(), 3u);
    EXPECT_NEAR(spaced.runs[0].glyphs[1].x, plain.runs[0].glyphs[1].x + 2, 0.001);
    p.runs[0].style.spacing = -1;
    EXPECT_NEAR(shaper.shape(p, 0, 3).width, plain.width - 3, 0.001);
    p.runs = {{u"office", {}}};
    p.runs[0].style.spacing = 1;
    EXPECT_EQ(shaper.shape(p, 0, 6).runs[0].glyphs.size(), 6u);
}
TEST(Lists, LayoutShowsEachLevelsLabel) {
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    Editor e;
    e.replace(u"one\nnested\ntwo");
    e.selection = {{0, 0}, {2, 1}};
    e.formatParagraph([](auto &p) { p.list = ListKind::Decimal; });
    e.selection = {{1, 0}, {1, 0}};
    e.formatParagraph([](auto &p) {
        p.listLevel = 1;
        p.indentLeft = 36;
    });
    auto layout = engine.compose(e.document);
    ASSERT_EQ(layout.lines.size(), 3u);
    EXPECT_EQ(layout.lines[0].markerText(), u"1.");
    EXPECT_EQ(layout.lines[1].markerText(), u"a.");
    EXPECT_EQ(layout.lines[2].markerText(), u"2.");
    EXPECT_GT(layout.lines[1].markerX, layout.lines[0].markerX);
    ListDefinition list{e.document.allocateId(), {}};
    list.levels[0] = {NumberFormat::Decimal, u"Step %1:", 1};
    list.levels[1] = {NumberFormat::Decimal, u"%1.%2", 1};
    e.document.lists.push_back(list);
    e.selection = {{0, 0}, {2, 1}};
    e.formatParagraph([&](auto &p) { p.listId = list.id; });
    layout = engine.compose(e.document);
    EXPECT_EQ(layout.lines[0].markerText(), u"Step 1:");
    EXPECT_EQ(layout.lines[1].markerText(), u"1.1");
    EXPECT_EQ(layout.lines[2].markerText(), u"Step 2:");
}
TEST(CellBorders, EditingMovesThemWithTheirCellsAndTheTableBorderReplacesThem) {
    Editor e;
    e.insertTable(2, 2);
    auto &table = e.document.tables[0];
    table.cellBorders.push_back({1, 1, CellSide::Left, {2, 0xffff0000}});
    validateDocument(e.document);
    e.selection = {{0, 0}, {0, 0}}; // first cell
    e.tableRow(true, true);         // a row above: the border moves down with its cell
    ASSERT_EQ(e.document.tables[0].cellBorders.size(), 1u);
    EXPECT_EQ(e.document.tables[0].cellBorders[0].row, 2u);
    e.tableColumn(false); // the first column goes; the border's cell moves left
    ASSERT_EQ(e.document.tables[0].cellBorders.size(), 1u);
    EXPECT_EQ(e.document.tables[0].cellBorders[0].column, 0u);
    // A layout draws each side.
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    const auto layout = engine.compose(e.document);
    bool found = false;
    for (const auto &cell : layout.cells)
        if (cell.borders[static_cast<int>(CellSide::Left)] == TableBorder{2, 0xffff0000})
            found = true;
    EXPECT_TRUE(found);
    e.undo();
    EXPECT_EQ(e.document.tables[0].cellBorders[0].column, 1u);
    // Choosing the table's border applies it to every side.
    e.setTableBorder({1, 0xff000000});
    EXPECT_TRUE(e.document.tables[0].cellBorders.empty());
    // Repeated, unordered or out-of-range sides are rejected.
    auto bad = e.document;
    bad.tables[0].cellBorders = {{9, 0, CellSide::Top, {}}};
    EXPECT_THROW(validateDocument(bad), std::invalid_argument);
    bad.tables[0].cellBorders = {{0, 0, CellSide::Top, {}}, {0, 0, CellSide::Top, {}}};
    EXPECT_THROW(validateDocument(bad), std::invalid_argument);
    bad.tables[0].cellBorders = {{0, 0, CellSide::Bottom, {}}, {0, 0, CellSide::Top, {}}};
    EXPECT_THROW(validateDocument(bad), std::invalid_argument); // out of order
    bad.tables[0].cellBorders = {{0, 0, CellSide::Top, {}}, {0, 0, CellSide::Bottom, {}}};
    EXPECT_NO_THROW(validateDocument(bad));
}
// Word 16.0.20625's PDFs, Arial, Aptos, Calibri and Times at 11-20 pt: see
// docs/evidence/2026-12-27-fixed-line-heights.md.
TEST(Layout, FixedLineHeightsPlaceTextAsWordDoes) {
    Shaper shaper(systemFontFiles());
    auto lines = [&](LineRule rule, double points, double size) {
        LayoutEngine engine(shaper); // its measurements belong to one document
        Editor e;
        e.replace(u"one\ntwo");
        e.selection = {{0, 0}, {1, 3}};
        e.format([&](auto &s) { s.size = size; });
        e.formatParagraph([&](auto &p) {
            p.spaceBefore = p.spaceAfter = 0;
            p.setLineMultiple(1);
            if (rule != LineRule::Multiple)
                p.setLineHeight(rule, points);
        });
        return engine.compose(e.document).lines;
    };
    const double top = PageStyle{}.marginTop;
    for (const double size : {8.0, 12.0, 30.0}) { // exact: the font doesn't matter
        const auto exact = lines(LineRule::Exactly, 20, size);
        EXPECT_NEAR(exact[0].baseline, top + 16, 1e-6) << size;
        EXPECT_NEAR(exact[1].baseline - exact[0].baseline, 20, 1e-6) << size;
        EXPECT_NEAR(exact[0].height, 20, 1e-6) << size;
    }
    const auto natural = lines(LineRule::Multiple, 0, 12);
    // A minimum below the font's own height changes nothing; above it, the room goes on top.
    const auto low = lines(LineRule::AtLeast, 8, 12);
    EXPECT_NEAR(low[0].baseline, natural[0].baseline, 1e-6);
    EXPECT_NEAR(low[0].height, natural[0].height, 1e-6);
    const auto high = lines(LineRule::AtLeast, 30, 12);
    EXPECT_NEAR(high[0].height, 30, 1e-6);
    EXPECT_NEAR(high[0].baseline, top + 30 - natural[0].shaped.descent, 1e-6);
}
namespace {
Editor fixedLines(std::u16string text, double points, LineRule rule = LineRule::Exactly) {
    Editor e;
    e.replace(text);
    e.selection = {{0, 0}, {e.document.paragraphs.size() - 1, 1}};
    e.formatParagraph([&](auto &p) {
        p.spaceBefore = p.spaceAfter = 0;
        p.setLineHeight(rule, points);
    });
    return e;
}
}
TEST(FixedLines, TallerThanThePageFillItAndKeepTheirValue) {
    Shaper shaper(systemFontFiles());
    for (const auto rule : {LineRule::Exactly, LineRule::AtLeast}) {
        LayoutEngine engine(shaper);
        const auto e = fixedLines(u"one\ntwo", 750, rule);
        const auto layout = engine.compose(e.document);
        ASSERT_EQ(layout.lines.size(), 2u);
        const auto &page = e.document.page;
        for (std::size_t n = 0; n < 2; ++n) {
            EXPECT_EQ(layout.lines[n].page, n);
            EXPECT_DOUBLE_EQ(layout.lines[n].height, page.contentHeight());
            EXPECT_LT(layout.lines[n].baseline, page.height - page.marginBottom); // still visible
        }
        // Word's 800 pt line has its baseline 640 pt down; this one 600.
        if (rule == LineRule::Exactly)
            EXPECT_NEAR(layout.lines[0].baseline, page.marginTop + 600, 1e-6);
        EXPECT_EQ(e.document.paragraphs[0].lineHeight.twips, 15000);
    }
}
TEST(FixedLines, EachSectionLimitsItsOwnLines) {
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    auto e = fixedLines(u"tall\nshort", 400);
    // The first section ends with (and owns) its last paragraph; the second is shorter.
    e.document.paragraphs.edit(0).sectionBreak = SectionBreak{e.document.page, false};
    e.document.page.height = 251 + e.document.page.marginTop + e.document.page.marginBottom;
    const auto layout = engine.compose(e.document);
    ASSERT_EQ(layout.lines.size(), 2u);
    EXPECT_DOUBLE_EQ(layout.lines[0].height, 400);
    EXPECT_NEAR(layout.lines[1].height, 251, 1e-9);
}
TEST(FixedLines, TableCellsOfEveryKindStillOpen) {
    Shaper shaper(systemFontFiles());
    auto table = [&](auto change) {
        Editor e;
        e.insertTable(3, 2);
        e.document.paragraphs.editEach([](Paragraph &p) {
            if (p.cell && p.cell->row == 1 && p.cell->column == 0) {
                p.setLineHeight(LineRule::Exactly, 750);
                p.direct |= LineSpacingField;
            }
        });
        change(e);
        validateDocument(e.document);
        LayoutEngine engine(shaper);
        const auto layout = engine.compose(e.document);
        EXPECT_EQ(layout.lines.size() > 5, true);
        for (const auto &line : layout.lines)
            EXPECT_LE(line.height, e.document.page.contentHeight());
        return layout.pageCount;
    };
    EXPECT_GE(table([](Editor &) {}), 2u); // the row fills a page of its own
    table([](Editor &e) { e.document.tables[0].headerRows = 1; });       // below a repeated header
    table([](Editor &e) { e.document.tables[0].headerRows = 2; });       // in a repeated header
    table([](Editor &e) { e.document.tables[0].rowCantSplit = {false, true, false}; });
    table([](Editor &e) { e.document.tables[0].merges = {{0, 1, 2, 1}}; }); // merged rows
    table([](Editor &e) { e.document.tables[0].padding = {60, 5, 60, 5}; });
}
TEST(FixedLines, IncrementalLayoutAgreesWhenAPageShrinks) {
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper), fresh(shaper);
    auto e = fixedLines(u"one\ntwo\nthree", 400);
    auto layout = engine.compose(e.document);
    EXPECT_DOUBLE_EQ(layout.lines[0].height, 400);
    for (const double height : {300.0, 841.89}) {
        auto page = e.document.page;
        page.height = height;
        e.setPage(page);
        layout = engine.compose(e.document, std::move(layout));
        const auto full = fresh.compose(e.document);
        ASSERT_EQ(layout.lines.size(), full.lines.size());
        for (std::size_t n = 0; n < full.lines.size(); ++n) {
            EXPECT_DOUBLE_EQ(layout.lines[n].height, full.lines[n].height) << height;
            EXPECT_DOUBLE_EQ(layout.lines[n].baseline, full.lines[n].baseline) << height;
            EXPECT_EQ(layout.lines[n].page, full.lines[n].page) << height;
        }
        fresh.clear();
    }
    EXPECT_DOUBLE_EQ(layout.lines[0].height, 400);
}
// Lines are broken from the widths of the paragraph shaped once: see
// docs/evidence/2026-12-27-line-breaking-cost.md.
TEST(LineBreaking, LinesHoldAsManyWordsAsFitInFewShapings) {
    Shaper shaper(systemFontFiles());
    std::uint32_t seed = 7;
    const auto pick = [&](std::uint32_t n) { return (seed = seed * 1103515245u + 12345u) / 65536 % n; };
    const std::u16string words[] = {u"AVATAR", u"To", u"office", u"waffle", u"of", u"committee", u"Ty",
                                    u"\u0645\u0631\u062d\u0628\u0627", u"\u05e9\u05dc\u05d5\u05dd"};
    for (int round = 0; round < 12; ++round) {
        Editor e;
        for (int n = 0; n < 12; ++n) {
            std::u16string piece;
            for (int w = 0; w < 12; ++w)
                piece += words[pick(round % 3 ? 7 : 9)] + (pick(9) ? u" " : u"   ");
            e.typingStyle.size = 8.0 + pick(14);
            e.typingStyle.bold = pick(3) == 0;
            e.typingStyle.spacing = pick(4) ? 0 : 1.5;
            e.replace(piece);
        }
        e.document.page.marginRight = 60 + 25 * round;
        const auto &paragraph = e.document.paragraphs[0];
        const auto text = paragraph.text();
        const double available = e.document.page.contentWidth();
        LayoutEngine engine(shaper);
        const auto before = shaper.shapeCount();
        const auto layout = engine.compose(e.document);
        const auto lines = layout.lines.size();
        ASSERT_GT(lines, 5u);
        // Once for the paragraph, then its line and the one a word longer.
        EXPECT_LE(shaper.shapeCount() - before, 1 + 4 * lines) << round;
        const auto visible = [&](std::size_t from, std::size_t to) {
            while (to > from && text[to - 1] == u' ')
                --to;
            return shaper.shape(paragraph, from, to, 1, 1, 0).width;
        };
        std::size_t start = 0;
        for (const auto &line : layout.lines) {
            EXPECT_EQ(line.start, start);
            EXPECT_LE(visible(line.start, line.end), available + 0.01) << round;
            if (line.end < text.size()) {
                auto next = text.find(u' ', line.end);
                next = next == std::u16string::npos ? text.size() : next;
                EXPECT_GT(visible(line.start, next), available - 0.01) << round;
            }
            start = line.end;
        }
        EXPECT_EQ(start, text.size());
    }
}
TEST(Layout, UnequalMarginsPlaceTextHeadersAndFooters) {
    auto editor = threePages();
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    auto page = editor.document.page;
    page.marginTop = 100;
    page.marginBottom = 40;
    page.marginLeft = 90;
    page.marginRight = 30;
    page.header = {u"", u"", u"Right"};
    page.footer = {u"Left", u"", u""};
    editor.setPage(page);
    const auto layout = engine.compose(editor.document);
    ASSERT_FALSE(layout.lines.empty());
    EXPECT_DOUBLE_EQ(layout.lines[0].x, 90);
    EXPECT_GT(layout.lines[0].baseline, 100);
    EXPECT_LT(layout.lines[0].baseline - layout.lines[0].shaped.ascent, 100 + 1);
    EXPECT_DOUBLE_EQ(layout.caret({0, 0}).x, 90);
    ASSERT_EQ(layout.furniture().size(), 6u);
    // The header ends at the right margin, halfway into the top margin; the footer starts
    // at the left margin, halfway into the bottom margin.
    const auto header = layout.furniture()[0];
    EXPECT_NEAR(header.x + header.shaped.width, page.width - 30, 0.01);
    EXPECT_NEAR(header.baseline - header.shaped.ascent + header.height / 2, 50, 0.01);
    const auto footer = layout.furniture()[1];
    EXPECT_DOUBLE_EQ(footer.x, 90);
    EXPECT_NEAR(footer.baseline - footer.shaped.ascent + footer.height / 2, page.height - 20,
                0.01);
}

// ---- Word fidelity: font choice, line metrics and line fitting, each measured against
// Microsoft Word 16.0.20625 with tools/fidelity (docs/evidence/2026-11-28-word-fidelity-harness.md).
namespace {
std::string fontFile(const std::vector<std::string> &files, const std::string &name) {
    for (const auto &file : files) {
        std::string lower = std::filesystem::path(file).filename().string();
        for (auto &c : lower)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (lower == name)
            return file;
    }
    return {};
}
ShapedLine shapeText(Shaper &shaper, const std::u16string &text, const std::string &family, double size) {
    Paragraph paragraph;
    CharacterStyle style;
    style.family = family;
    style.size = size;
    paragraph.runs = {wf::Run(text, style)};
    return shaper.shape(paragraph, 0, text.size());
}
} // namespace
TEST(WordFidelity, FamilyMeansItsNormalWidthFace) {
    // Arial Narrow shares the typographic family "Arial"; Word's "Arial" is the regular face.
    const auto files = systemFontFiles();
    const auto regular = fontFile(files, "arial.ttf"), narrow = fontFile(files, "arialn.ttf");
    if (regular.empty() || narrow.empty())
        GTEST_SKIP() << "needs Arial and Arial Narrow";
    Shaper shaper({narrow, regular}); // the narrow face first, as a sorted listing gives it
    EXPECT_EQ(shapeText(shaper, u"Arial", "Arial", 12).runs.at(0).fontPath, regular);
}
TEST(WordFidelity, WindowsFamilyNameWinsOverTypographicFamily) {
    // Aptos and Aptos Display share the typographic family "Aptos" (Microsoft 365 cloud fonts).
    std::string aptos, display;
    for (const auto &file : systemFontFiles()) {
        const auto folder = std::filesystem::path(file).parent_path().filename().string();
        if (folder == "Aptos" && aptos.empty())
            aptos = file;
        if (folder == "Aptos Display" && display.empty())
            display = file;
    }
    if (aptos.empty() || display.empty())
        GTEST_SKIP() << "needs the Aptos cloud fonts";
    Shaper shaper({display, aptos});
    EXPECT_EQ(shapeText(shaper, u"Aptos", "Aptos", 12).runs.at(0).fontPath, aptos);
    EXPECT_EQ(shapeText(shaper, u"Aptos", "Aptos Display", 12).runs.at(0).fontPath, display);
}
TEST(WordFidelity, LineHeightsUseWordsUnroundedFontMetrics) {
    // Word's single-spaced lines: Windows ascent + descent + GDI external leading, or the
    // typographic metrics for fonts that ask for them, never rounded to whole points. The
    // leading is above the text: Word's PDF has the first Arial baseline 11.30 pt down.
    const auto files = systemFontFiles();
    struct Case { const char *file, *family; double size, ascent, height; };
    for (const auto &c : {Case{"arial.ttf", "Arial", 12, 11.256, 13.799},
                          Case{"times.ttf", "Times New Roman", 12, 11.203, 13.799},
                          Case{"calibri.ttf", "Calibri", 11, 10.474, 13.428}}) {
        const auto file = fontFile(files, c.file);
        if (file.empty())
            continue;
        SCOPED_TRACE(c.family);
        Shaper shaper({file});
        const auto line = shapeText(shaper, u"Hamburgefonstiv", c.family, c.size);
        EXPECT_NEAR(line.ascent, c.ascent, 0.002);
        EXPECT_NEAR(line.ascent + line.descent, c.height, 0.002);
    }
}
TEST(WordFidelity, EmptyLinesAreAsTallAsTheirFontsLines) {
    Shaper shaper(systemFontFiles());
    Paragraph empty;
    empty.runs = {wf::Run(u"", CharacterStyle{})};
    const auto blank = shaper.shape(empty, 0, 0);
    const auto text = shapeText(shaper, u"x", CharacterStyle{}.family, CharacterStyle{}.size);
    EXPECT_DOUBLE_EQ(blank.ascent, text.ascent);
    EXPECT_DOUBLE_EQ(blank.descent, text.descent);
}
TEST(WordFidelity, SpacesEndingALineHangPastTheMargin) {
    // A line that fits without its trailing space is not broken early (Word's line 3 of
    // 020-indents.docx ended 0.7 pt inside the margin; Wordforge moved its last word down).
    Shaper shaper(systemFontFiles());
    const auto visible = shapeText(shaper, u"alpha beta gamma", CharacterStyle{}.family, 12).width;
    const auto spaced = shapeText(shaper, u"alpha beta gamma ", CharacterStyle{}.family, 12).width;
    ASSERT_GT(spaced, visible + 1);
    for (const auto alignment : {Alignment::Left, Alignment::Right, Alignment::Center}) {
        SCOPED_TRACE(static_cast<int>(alignment));
        Editor e;
        e.replace(u"alpha beta gamma delta");
        e.selection = {{0, 0}, {0, 0}};
        e.formatParagraph([&](auto &p) { p.alignment = alignment; });
        // The text area is wider than "alpha beta gamma" but narrower than with its space.
        const double area = std::max(36.5, visible + (spaced - visible) / 2);
        e.document.page = PageStyle::uniform(area + 40, 400, 20);
        // A fresh engine: each case's document reuses the same paragraph id and revision.
        LayoutEngine engine(shaper);
        const auto layout = engine.compose(e.document);
        ASSERT_EQ(layout.lines.size(), 2u);
        EXPECT_EQ(layout.lines[0].end, 17u); // "alpha beta gamma " on the first line
        // Right and centred lines are placed by their last visible character.
        const double right = layout.lines[0].x + visible, edge = 20 + area;
        if (alignment == Alignment::Right)
            EXPECT_NEAR(right, edge, 0.01);
        if (alignment == Alignment::Center)
            EXPECT_NEAR(layout.lines[0].x - 20, edge - right, 0.01);
    }
}
TEST(WordFidelity, InspectLayoutDescribesPagesLinesAndCells) {
    Editor e;
    e.replace(u"Heading \"quoted\"\nBody text");
    e.insertTable(2, 2);
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    const auto layout = engine.compose(e.document);
    const auto json = inspectLayoutJson(e.document, layout);
    EXPECT_EQ(json.rfind("{\"schema\":\"wordforge-layout/1\",\"units\":\"pt\"", 0), 0u);
    EXPECT_NE(json.find("\"pageCount\":1"), std::string::npos);
    EXPECT_NE(json.find("\"text\":\"Heading \\\"quoted\\\"\""), std::string::npos); // escaped
    char baseline[64];
    std::snprintf(baseline, sizeof baseline, "\"baseline\":%g", std::round(layout.lines[0].baseline * 1000) / 1000);
    EXPECT_NE(json.find(baseline), std::string::npos) << baseline;
    std::size_t cells = 0;
    for (auto at = json.find("\"row\":"); at != std::string::npos; at = json.find("\"row\":", at + 1))
        ++cells;
    EXPECT_EQ(cells, layout.cells.size());
    EXPECT_EQ(layout.cells.size(), 4u);
    EXPECT_EQ(json.back(), '}');
}
TEST(WordFidelity, GlyphRunsCarryTheTextTheyShow) {
    // The renderer gives PDF output this text with each glyph's cluster, so a ligature's
    // text extracts as its letters (Wordforge's PDFs read "ﬁgure" where Word's read "figure").
    Shaper shaper(systemFontFiles());
    Paragraph paragraph;
    CharacterStyle plain, capitals;
    capitals.caps = true;
    paragraph.runs = {wf::Run(u"office ", plain), wf::Run(u"files", capitals)};
    const auto line = shaper.shape(paragraph, 0, paragraph.text().size());
    std::u16string shown;
    for (const auto &run : line.runs) {
        EXPECT_EQ(run.text.size(), run.end - run.start);
        for (const auto &glyph : run.glyphs)
            EXPECT_TRUE(glyph.cluster >= run.start && glyph.cluster < run.end);
        shown += run.text;
    }
    EXPECT_EQ(shown, u"office FILES"); // as shown: all caps applied
}

TEST(Spacing, AdjacentBodyParagraphsUseTheLargerGap) {
    Shaper shaper(systemFontFiles());
    Editor e;
    e.replace(u"first\nsecond\nthird");
    e.selection = {{0, 0}, {2, 5}};
    e.formatParagraph([](auto &p) { p.spaceBefore = 12; p.spaceAfter = 8; p.lineSpacing = 1; });
    LayoutEngine engine(shaper);
    const auto layout = engine.compose(e.document);
    ASSERT_EQ(layout.lines.size(), 3u);
    EXPECT_NEAR(layout.lines[0].baseline - layout.lines[0].shaped.ascent,
                e.document.page.marginTop + 12, 0.01);
    for (std::size_t i = 1; i < layout.lines.size(); ++i) {
        const auto &a = layout.lines[i - 1], &b = layout.lines[i];
        EXPECT_NEAR(b.baseline - b.shaped.ascent -
                    (a.baseline - a.shaped.ascent + a.height), 12, 0.01);
    }
}
TEST(Spacing, AfterSpacingCanDominateAndPageBreakDropsBefore) {
    Shaper shaper(systemFontFiles());
    Editor e;
    e.replace(u"first\nsecond\nthird");
    e.selection = {{0, 0}, {2, 5}};
    e.formatParagraph([](auto &p) { p.spaceBefore = 12; p.spaceAfter = 20; p.lineSpacing = 1; });
    LayoutEngine engine(shaper);
    const auto layout = engine.compose(e.document);
    for (std::size_t i = 1; i < layout.lines.size(); ++i) {
        const auto &a = layout.lines[i - 1], &b = layout.lines[i];
        EXPECT_NEAR(b.baseline - b.shaped.ascent -
                    (a.baseline - a.shaped.ascent + a.height), 20, 0.01);
    }
    e.selection = {{1, 0}, {1, 0}};
    e.formatParagraph([](auto &p) { p.pageBreakBefore = true; });
    const auto broken = engine.compose(e.document);
    EXPECT_EQ(broken.lines[1].page, 1u);
    EXPECT_NEAR(broken.lines[1].baseline - broken.lines[1].shaped.ascent,
                e.document.page.marginTop, 0.01);
}
TEST(Spacing, KeepReservationUsesTheSameOverlappedSpacingAsPlacement) {
    Shaper shaper(systemFontFiles());
    Editor e;
    e.replace(u"filler\nheading\nbody");
    e.selection = {{0, 0}, {2, 4}};
    e.formatParagraph([](auto &p) { p.spaceBefore = p.spaceAfter = 0; p.lineSpacing = 1; });
    e.selection = {{1, 0}, {1, 0}};
    e.formatParagraph([](auto &p) { p.spaceBefore = 12; p.spaceAfter = 8; p.keepWithNext = true; });
    e.selection = {{2, 0}, {2, 0}};
    e.formatParagraph([](auto &p) { p.spaceBefore = 12; });
    LayoutEngine engine(shaper);
    const auto natural = engine.compose(e.document);
    const double h = natural.lines[0].height;
    e.document.page = PageStyle::uniform(300, 40 + h * 3 + 25, 20);
    const auto fitted = engine.compose(e.document);
    ASSERT_EQ(fitted.lines.size(), 3u);
    EXPECT_EQ(fitted.pageCount, 1u);
}

TEST(Spacing, CellParagraphsOverlapWithoutBorrowingFromOtherCells) {
    Shaper shaper(systemFontFiles());
    for (double after : {8.0, 20.0}) {
        Editor e;
        e.insertTable(1, 2);
        e.document.tables[0].border.width = 0; // border space is tested apart
        e.replace(u"Alpha\nBravo\nCharlie");
        e.nextCell();
        e.replace(u"Delta");
        e.selection = {{0, 0}, {3, 5}};
        e.formatParagraph([&](auto &p) {
            p.spaceBefore = 12; p.spaceAfter = after; p.lineSpacing = 1;
        });
        LayoutEngine engine(shaper);
        const auto layout = engine.compose(e.document);
        ASSERT_EQ(layout.cells.size(), 2u);
        ASSERT_GE(layout.lines.size(), 4u); // insertTable also leaves a body paragraph
        const auto top = [](const auto &line) { return line.baseline - line.shaped.ascent; };
        EXPECT_NEAR(top(layout.lines[0]), layout.cells[0].y + 4 + 12, 0.01);
        EXPECT_NEAR(top(layout.lines[3]), top(layout.lines[0]), 0.01);
        for (std::size_t i = 1; i < 3; ++i)
            EXPECT_NEAR(top(layout.lines[i]) - top(layout.lines[i - 1]) -
                        layout.lines[i - 1].height, std::max(12.0, after), 0.01);
        EXPECT_NEAR(layout.cells[0].height,
                    top(layout.lines[2]) - layout.cells[0].y +
                    layout.lines[2].height + after + 4, 0.01);
    }
}

TEST(Spacing, CellOverlapControlsRowFittingAndContextualSpacing) {
    Shaper shaper(systemFontFiles());
    Editor e;
    e.insertTable(2, 1);
    e.document.tables[0].border.width = 0; // border space is tested apart
    e.replace(u"Alpha\nBravo\nCharlie");
    e.selection = {{0, 0}, {2, 7}};
    e.formatParagraph([](auto &p) {
        p.spaceBefore = 12; p.spaceAfter = 8; p.lineSpacing = 1;
    });
    LayoutEngine engine(shaper);
    auto layout = engine.compose(e.document);
    const auto height = 4 + 12 + layout.lines[0].height + layout.lines[1].height +
                        layout.lines[2].height + 2 * 12 + 8 + 4;
    // Enough for the correctly measured rows, but not the old summed gaps.
    e.document.page = PageStyle::uniform(400, 40 + height + layout.cells[1].height + 1, 20);
    engine.clear();
    layout = engine.compose(e.document);
    EXPECT_EQ(layout.cells[0].page, layout.cells[1].page);
    e.formatParagraph([](auto &p) { p.contextualSpacing = true; });
    engine.clear();
    layout = engine.compose(e.document);
    for (std::size_t i = 1; i < 3; ++i)
        EXPECT_NEAR(layout.lines[i].baseline - layout.lines[i - 1].baseline,
                    layout.lines[i - 1].height, 0.01);
    EXPECT_NEAR(layout.lines[0].baseline - layout.lines[0].shaped.ascent,
                layout.cells[0].y + 16, 0.01); // first before remains
    EXPECT_NEAR(layout.cells[0].height,
                height - 24, 0.01); // two contextual gaps removed
}

TEST(WordFidelity, WidowControlAllowsThreePlusTwoFromAFiveLineParagraph) {
    Editor e;
    e.replace(u"Filler\nAlphabet Broadcast Chocolate Dangerous Elephant");
    e.selection = {{0, 0}, {1, e.document.paragraphs[1].text().size()}};
    e.formatParagraph([](auto &p) {
        p.spaceBefore = p.spaceAfter = 0; p.lineSpacing = 1; p.widowControl = true;
    });
    e.selection = {{0, 0}, {0, 0}};
    e.formatParagraph([](auto &p) { p.spaceAfter = 80; });
    e.setPage(PageStyle::uniform(110, 200, 20));
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    const auto layout = engine.compose(e.document);
    ASSERT_EQ(layout.lines.size(), 6u);
    EXPECT_EQ(layout.lines[1].page, 0u);
    EXPECT_EQ(layout.lines[2].page, 0u);
    EXPECT_EQ(layout.lines[3].page, 0u); // Word leaves three here, then two
    EXPECT_EQ(layout.lines[4].page, 1u);
    EXPECT_EQ(layout.lines[5].page, 1u);
}

TEST(TableGeometry, PaddingRowRulesAndVerticalAlignmentUseOneBox) {
    Shaper shaper(systemFontFiles());
    Editor e;
    e.insertTable(2, 2);
    e.document.tables[0].border.width = 0; // border space is tested apart
    e.replace(u"Alpha");
    e.formatParagraph([](auto &p) { p.spaceBefore = p.spaceAfter = 0; p.lineSpacing = 1; });
    e.setCellPadding({6, 18, 10, 12});
    e.setRowHeight({RowHeightRule::Exact, 80});
    e.setCellVerticalAlignment(CellVerticalAlignment::Center);
    LayoutEngine engine(shaper);
    auto layout = engine.compose(e.document);
    const auto &cell = layout.cells[0];
    const auto &line = layout.lines[0];
    EXPECT_NEAR(cell.height, 80, 0.01);
    EXPECT_NEAR(line.x, cell.x + 12, 0.01);
    EXPECT_NEAR(line.baseline - line.shaped.ascent,
                cell.y + 6 + (80 - 6 - 10 - line.height) / 2, 0.01);
    e.setCellVerticalAlignment(CellVerticalAlignment::Bottom);
    layout = engine.compose(e.document, std::move(layout));
    EXPECT_NEAR(layout.lines[0].baseline - layout.lines[0].shaped.ascent,
                layout.cells[0].y + 80 - 10 - layout.lines[0].height, 0.01);
    e.setRowHeight({RowHeightRule::AtLeast, 100});
    layout = engine.compose(e.document, std::move(layout));
    EXPECT_NEAR(layout.cells[0].height, 100, 0.01);
    e.setRowHeight({});
    layout = engine.compose(e.document, std::move(layout));
    EXPECT_LT(layout.cells[0].height, 80);
}

TEST(TableGeometry, ImportedDefaultsDoNotImposeNativePaddingOrMinimumHeight) {
    Shaper shaper(systemFontFiles());
    Editor e;
    e.insertTable(2, 1);
    e.document.tables[0].border.width = 0; // border space is tested apart
    auto &table = e.document.tables[0];
    table.padding = {0, 5.4, 0, 5.4};
    table.minimumRowHeight = 0;
    e.selection = {{0, 0}, {1, 0}};
    e.formatParagraph([](auto &p) { p.spaceBefore = p.spaceAfter = 0; p.lineSpacing = 1; });
    LayoutEngine engine(shaper);
    const auto layout = engine.compose(e.document);
    EXPECT_NEAR(layout.lines[0].baseline - layout.lines[0].shaped.ascent,
                layout.cells[0].y, 0.01);
    EXPECT_NEAR(layout.cells[0].height, layout.lines[0].height, 0.01);
    EXPECT_NEAR(layout.cells[1].y, layout.cells[0].y + layout.lines[0].height, 0.01);
}

TEST(TableGeometry, VerticalInsetsAlignTheRowAndFollowingBodyHasNoSyntheticGap) {
    Editor e;
    e.insertTable(1, 2);
    e.document.tables[0].border.width = 0; // border space is tested apart
    e.replace(u"Alpha");
    e.setCellPadding({6, 4, 10, 4});
    e.nextCell();
    e.replace(u"Bravo");
    e.setCellPadding({15, 4, 2, 4});
    e.selection = {{0, 0}, {2, 0}};
    e.formatParagraph([](auto &p) { p.spaceBefore = p.spaceAfter = 0; p.lineSpacing = 1; });
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    const auto layout = engine.compose(e.document);
    EXPECT_NEAR(layout.lines[0].baseline, layout.lines[1].baseline, 0.01);
    EXPECT_NEAR(layout.lines[0].baseline - layout.lines[0].shaped.ascent,
                layout.cells[0].y + 15, 0.01);
    EXPECT_NEAR(layout.lines[2].baseline - layout.lines[2].shaped.ascent,
                layout.cells[0].y + layout.cells[0].height, 0.01);
}

TEST(TableGeometry, NarrowPaddedCellsWrapInsteadOfRejectingTheDocument) {
    Editor e;
    e.insertTable(1, 2);
    e.replace(u"Alpha Bravo Charlie");
    e.setColumnWidth(44);
    e.setCellPadding({0, 5.4, 0, 5.4});
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    const auto layout = engine.compose(e.document);
    EXPECT_GT(layout.cells[0].height, layout.lines[0].height);
    for (const auto &line : layout.lines)
        if (line.box == 0)
            EXPECT_LE(line.shaped.width, 44 - 10.8 + 8); // trailing spaces can hang
}

TEST(TableGeometry, FullyClippedCellStillTargetsItsOwnText) {
    Editor e;
    e.replace(u"Before\nAfter");
    e.selection = {{1, 0}, {1, 0}};
    e.insertTable(1, 1);
    e.replace(u"Hidden text");
    e.setCellPadding({6, 4, 4, 4});
    e.setRowHeight({RowHeightRule::Exact, 5});
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    const auto layout = engine.compose(e.document);
    const auto &cell = layout.cells[0];
    ASSERT_GT(cell.firstParagraph, 0u);
    EXPECT_EQ(layout.hitTest(cell.x + 2, cell.y + 2, cell.page).paragraph, cell.firstParagraph);
    const auto caret = layout.caret({cell.firstParagraph, 5});
    EXPECT_GE(caret.y, cell.y);
    EXPECT_LE(caret.y + caret.height, cell.y + cell.height);
}

TEST(Spacing, MergedCellKeepsOverlappedGapsAndIgnoresCoveredEmptyCells) {
    Shaper shaper(systemFontFiles());
    Editor e;
    e.insertTable(2, 1);
    e.document.tables[0].border.width = 0; // border space is tested apart
    e.replace(u"Alpha\nBravo");
    e.nextCell();
    e.replace(u"Charlie");
    e.selection = {{0, 0}, {2, 7}};
    e.formatParagraph([](auto &p) {
        p.spaceBefore = 12; p.spaceAfter = 8; p.lineSpacing = 1;
    });
    e.mergeCells();
    LayoutEngine engine(shaper);
    const auto layout = engine.compose(e.document);
    ASSERT_EQ(layout.cells.size(), 1u);
    ASSERT_GE(layout.lines.size(), 3u);
    for (std::size_t i = 1; i < 3; ++i)
        EXPECT_NEAR(layout.lines[i].baseline - layout.lines[i - 1].baseline -
                    layout.lines[i - 1].height, 12, 0.01);
    const auto &last = layout.lines[2];
    EXPECT_NEAR(layout.cells[0].height,
                last.baseline - last.shaped.ascent - layout.cells[0].y +
                last.height + 8 + 4, 0.01);
}
// One of each per glyph and two caret stops per character of the whole layout: their
// size sets most of a long document's memory.
TEST(Layout, GlyphsAndCaretStopsStayCompact) {
    static_assert(sizeof(Glyph) <= 32);
    static_assert(sizeof(CaretStop) <= 8);
    SUCCEED();
}
