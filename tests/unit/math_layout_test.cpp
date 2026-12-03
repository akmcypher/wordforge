#include "core/layout/layout.hpp"
#include "core/typography/math_layout.hpp"

#include <gtest/gtest.h>

using namespace wf;
namespace {
CharacterStyle mathStyle() {
    CharacterStyle style;
    style.size = 12;
    return style;
}

TEST(MathLayout, FractionsAndRootsDrawRulesAndStackAroundTheAxis) {
    Shaper shaper(systemFontFiles());
    const auto flat = layoutEquation(shaper, {u"x+1", false}, mathStyle());
    EXPECT_GT(flat.width, 0);
    EXPECT_TRUE(flat.rules.empty());

    const auto fraction = layoutEquation(shaper, {u"(x+1)/2", false}, mathStyle());
    ASSERT_EQ(fraction.rules.size(), 1u); // the fraction bar
    EXPECT_GT(fraction.ascent + fraction.descent, flat.ascent + flat.descent);

    const auto root = layoutEquation(shaper, {u"√(b^2-4ac)", false}, mathStyle());
    EXPECT_FALSE(root.rules.empty()); // the radical's overbar
    EXPECT_GT(root.width, flat.width);
}

TEST(MathLayout, DisplayEquationsSetLimitsAboveAndBelow) {
    Shaper shaper(systemFontFiles());
    const auto inlineSum = layoutEquation(shaper, {u"∑_(i=1)^n▒i", false}, mathStyle());
    const auto displaySum = layoutEquation(shaper, {u"∑_(i=1)^n▒i", true}, mathStyle());
    EXPECT_GT(displaySum.ascent + displaySum.descent, inlineSum.ascent + inlineSum.descent);
}

TEST(MathLayout, AnEquationIsOneAtomOnItsLine) {
    Document document;
    document.paragraphs.edit(0).runs = {wf::Run(u"area "), wf::Run::fromEquation({u"πr^2", false}), wf::Run(u" units")};
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    const auto layout = engine.compose(document);
    ASSERT_EQ(layout.lines.size(), 1u);
    const auto &runs = layout.lines[0].shaped.runs;
    // The equation's runs cover its one character and follow each other without overlap.
    double right = 0, equationWidth = 0;
    for (const auto &run : runs) {
        EXPECT_GE(run.x + 1e-6, right);
        right = run.x + run.width;
        if (run.start == 5)
            equationWidth += run.width;
    }
    EXPECT_GT(equationWidth, 0);
    const auto box = layoutEquation(shaper, {u"πr^2", false}, document.styleAt({0, 5}));
    EXPECT_NEAR(equationWidth, box.width, 1e-6);
}
TEST(MathLayout, ADisplayEquationAloneInItsParagraphIsCentred) {
    Document document;
    document.page = PageStyle::uniform(300, 400, 30);
    document.paragraphs.edit(0).runs = {wf::Run::fromEquation({u"x=1/2", true})};
    Shaper shaper(systemFontFiles());
    const auto layout = LayoutEngine(shaper).compose(document);
    ASSERT_EQ(layout.lines.size(), 1u);
    const auto &line = layout.lines[0];
    EXPECT_NEAR(line.x + line.shaped.width / 2, 150, 1);
    // An inline equation keeps the paragraph's alignment.
    document.paragraphs.edit(0).runs = {wf::Run::fromEquation({u"x=1/2", false})};
    EXPECT_NEAR(LayoutEngine(shaper).compose(document).lines[0].x, 30, 1e-6);
}
} // namespace
