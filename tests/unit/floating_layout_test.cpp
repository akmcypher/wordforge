#include "core/layout/layout.hpp"
#include <gtest/gtest.h>
#include <filesystem>
#include <fstream>
using namespace wf;
namespace {
Document floatingDocument(ImageWrap wrap = ImageWrap::None) {
    Document d; d.page = PageStyle::uniform(300, 400, 30);
    std::ifstream file(std::filesystem::path(__FILE__).parent_path().parent_path()/"fixtures/red-blue.png", std::ios::binary);
    std::string png((std::istreambuf_iterator<char>(file)), {});
    d.images.emplace(2, std::make_shared<const ImageResource>(ImageResource{4,2,png}));
    d.nextId = 3;
    InlineImage image{2, 60, 40, "float"};
    FloatingImage f; f.x = 10; f.y = 0; f.wrap = wrap; image.floating = f;
    d.paragraphs.edit(0).runs = {Run::fromImage(image), Run(u"one two three four five six seven eight nine ten eleven twelve thirteen fourteen fifteen sixteen seventeen eighteen nineteen twenty.")};
    d.paragraphs.edit(0).spaceBefore = d.paragraphs.edit(0).spaceAfter = 0;
    d.paragraphs.edit(0).direct |= SpaceBeforeField | SpaceAfterField;
    return d;
}
}
TEST(FloatingLayout, AnchorDoesNotConsumeInlineWidthOrHeight) {
    Shaper shaper(systemFontFiles());
    const auto d = floatingDocument();
    auto shaped = shaper.shape(d.paragraphs[0], 0, 1);
    EXPECT_DOUBLE_EQ(shaped.width, 0);
    EXPECT_LT(shaped.ascent, 40);
    auto layout = LayoutEngine(shaper).compose(d);
    ASSERT_FALSE(layout.lines.empty());
    EXPECT_DOUBLE_EQ(layout.lines.front().x, 30);
    EXPECT_EQ(layout.lines.front().start, 0u);
}
TEST(FloatingLayout, ExplicitOriginsAreResolvedWithoutChangingModelOffsets) {
    Shaper shaper(systemFontFiles());
    for (auto h : {ImageHorizontalOrigin::Page, ImageHorizontalOrigin::Margin, ImageHorizontalOrigin::Column})
    for (auto v : {ImageVerticalOrigin::Page, ImageVerticalOrigin::Margin, ImageVerticalOrigin::Paragraph}) {
        auto d = floatingDocument();
        auto image = *d.paragraphs[0].runs[0].image();
        image.floating->horizontal = h; image.floating->vertical = v;
        image.floating->x = -10; image.floating->y = -5;
        d.paragraphs.edit(0).runs[0] = Run::fromImage(image);
        auto layout = LayoutEngine(shaper).compose(d);
        ASSERT_EQ(layout.floatingImages.size(), 1u);
        const auto &box = layout.floatingImages[0];
        EXPECT_DOUBLE_EQ(box.x, h == ImageHorizontalOrigin::Page ? -10 : 20);
        EXPECT_DOUBLE_EQ(box.y, v == ImageVerticalOrigin::Page ? -5 : 25);
        EXPECT_DOUBLE_EQ(box.image.floating->x, -10);
        EXPECT_DOUBLE_EQ(box.image.floating->y, -5);
        EXPECT_EQ(box.anchor.paragraphId, 1u);
        EXPECT_TRUE(layout.unresolvedImages.empty());
    }
}
TEST(FloatingLayout, TopBottomMovesTextBelowExpandedBoxAndBehindTextDoesNotExclude) {
    Shaper shaper(systemFontFiles());
    auto d = floatingDocument(ImageWrap::TopBottom);
    auto image = *d.paragraphs[0].runs[0].image(); image.floating->distanceBottom = 7;
    d.paragraphs.edit(0).runs[0] = Run::fromImage(image);
    auto layout = LayoutEngine(shaper).compose(d);
    ASSERT_FALSE(layout.lines.empty());
    EXPECT_DOUBLE_EQ(layout.lines[0].baseline - layout.lines[0].shaped.ascent, 77);
    EXPECT_DOUBLE_EQ(layout.floatingImages[0].y, 30);
    image.floating->behindText = true;
    d.paragraphs.edit(0).runs[0] = Run::fromImage(image);
    layout = LayoutEngine(shaper).compose(d);
    EXPECT_DOUBLE_EQ(layout.lines[0].baseline - layout.lines[0].shaped.ascent, 30);
}
TEST(FloatingLayout, SquareNarrowsIntersectingLinesAndRestoresColumnWidthBelow) {
    Shaper shaper(systemFontFiles());
    auto d = floatingDocument(ImageWrap::Square);
    std::u16string text;
    for (int i = 0; i < 30; ++i) text += u"one two three four five six ";
    d.paragraphs.edit(0).runs[1] = wf::Run(text);
    auto layout = LayoutEngine(shaper).compose(d);
    ASSERT_GT(layout.lines.size(), 4u);
    bool below = false;
    for (const auto &line : layout.lines) {
        const auto top = line.baseline - line.shaped.ascent;
        if (line.page == 0 && top < 70) {
            EXPECT_GE(line.x, 100);
            EXPECT_LE(line.x + line.shaped.width, 280); // hanging final space is allowed
        }
        if (line.page == 0 && top >= 70) { EXPECT_DOUBLE_EQ(line.x, 30); below = true; }
    }
    EXPECT_TRUE(below);
}
TEST(FloatingLayout, IncrementalPlacementAndRemovalMatchFreshCompositionAndChangeStamps) {
    Shaper shaper(systemFontFiles()); LayoutEngine engine(shaper);
    Editor e; e.reset(floatingDocument(ImageWrap::Square)); e.selection = {{0,0},{0,1}};
    auto layout = engine.compose(e.document); const auto stamp = layout.pageStamps[0];
    auto f = *e.selectedImage()->floating; f.x = 100;
    e.setImagePlacement(f);
    layout = engine.compose(e.document, std::move(layout));
    auto fresh = LayoutEngine(shaper).compose(e.document);
    ASSERT_EQ(layout.lines.size(), fresh.lines.size());
    ASSERT_EQ(layout.floatingImages.size(), 1u);
    EXPECT_NE(layout.pageStamps[0], stamp);
    EXPECT_DOUBLE_EQ(layout.floatingImages[0].x, 130);
    for (std::size_t i = 0; i < layout.lines.size(); ++i) {
        EXPECT_EQ(layout.lines[i].start, fresh.lines[i].start);
        EXPECT_EQ(layout.lines[i].end, fresh.lines[i].end);
        EXPECT_DOUBLE_EQ(layout.lines[i].x, fresh.lines[i].x);
        EXPECT_DOUBLE_EQ(layout.lines[i].baseline, fresh.lines[i].baseline);
    }
    e.setImagePlacement(std::nullopt);
    layout = engine.compose(e.document, std::move(layout));
    EXPECT_TRUE(layout.floatingImages.empty());
    EXPECT_TRUE(layout.unresolvedImages.empty());
    EXPECT_GE(layout.lines[0].height, 40);
}
