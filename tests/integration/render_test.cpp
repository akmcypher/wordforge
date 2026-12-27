#include "core/formats/document_file.hpp"
#include "core/rendering/page_export.hpp"
#include "core/rendering/page_renderer.hpp"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <gtest/gtest.h>
#include <include/core/SkMilestone.h>
#include <string>
#include <include/core/SkSurface.h>
#include <include/core/SkBitmap.h>
#include <include/core/SkGraphics.h>
#include <include/core/SkStream.h>
#include <include/encode/SkPngEncoder.h>
#include <vector>
using namespace wf;
// Every platform builds the tested Skia (docs/compat/skia-matrix.md); the version names it.
TEST(Rendering, BuiltWithTheTestedSkia) {
    const std::string version = wf::skiaVersion();
    EXPECT_TRUE(version.starts_with("143")) << version;
    EXPECT_EQ(SK_MILESTONE, 143);
}
TEST(Rendering, PdfCarriesWebLinksButSkipsLocalTargets) {
    Editor editor;
    editor.replace(u"Web link\nLocal");
    editor.selection = {{0, 0}, {0, 8}};
    editor.setLink("https://example.com/?a=1&b=2");
    editor.selection = {{1, 0}, {1, 5}};
    editor.setLink("file:///private-local-test.txt");
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    const auto layout = engine.compose(editor.document);
    const auto bytes = renderPdf(layout, editor.document);
    EXPECT_NE(bytes.find("/Subtype /Link"), std::string::npos);
    EXPECT_NE(bytes.find("https://example.com/?a=1&b=2"), std::string::npos);
    EXPECT_EQ(bytes.find("private-local-test.txt"), std::string::npos);
}

TEST(Rendering, PdfJumpLinksUseNamedBookmarksAndOmitMissingDestinations) {
    Editor editor;
    editor.replace(u"Jump and Missing");
    editor.insertPageBreak();
    editor.replace(u"Target page");
    editor.selection = {{1, 3}, {1, 3}};
    editor.addBookmark("target");
    editor.selection = {{0, 0}, {0, 4}};
    editor.setLink("#target");
    editor.selection = {{0, 9}, {0, 16}};
    editor.setLink("#absent");
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    const auto layout = engine.compose(editor.document);
    ASSERT_EQ(layout.pageCount, 2u);
    const auto bytes = renderPdf(layout, editor.document);
    EXPECT_NE(bytes.find("/Dests"), std::string::npos);
    const auto firstLink = bytes.find("/Subtype /Link");
    ASSERT_NE(firstLink, std::string::npos);
    EXPECT_EQ(bytes.find("/Subtype /Link", firstLink + 1), std::string::npos);
    EXPECT_EQ(bytes.find("/URI"), std::string::npos);
}

TEST(Rendering, PdfOutlineListsVisibleBookmarksInDocumentOrder) {
    Editor editor;
    editor.replace(u"Jump to the second page");
    editor.insertPageBreak();
    editor.replace(u"Second page target");
    editor.selection = {{1, 5}, {1, 5}};
    const auto second = editor.addBookmark("Deuxi\xc3\xa8me (2)");
    editor.addBookmark("_TocHidden");
    editor.selection = {{0, 0}, {0, 0}};
    const auto first = editor.addBookmark("First");
    editor.selection = {{0, 0}, {0, 4}};
    editor.setLink("#_TocHidden");

    Shaper shaper(systemFontFiles());
    const auto layout = LayoutEngine(shaper).compose(editor.document);
    ASSERT_EQ(layout.pageCount, 2u);
    const auto pdf = renderPdf(layout, editor.document);
    ASSERT_NE(pdf.find("/Type /Outlines"), std::string::npos);
    // Bookmark titles are PDF text strings in UTF-16BE with a byte-order mark.
    const auto firstTitle = pdf.find("/Title <FEFF00460069007200730074>");
    const auto secondTitle = pdf.find("/Title <FEFF0044006500750078006900E8006D00650020002800320029>");
    ASSERT_NE(firstTitle, std::string::npos);
    ASSERT_NE(secondTitle, std::string::npos);
    EXPECT_LT(firstTitle, secondTitle);
    EXPECT_NE(pdf.find("/Dest /WordforgeBookmark" + std::to_string(first), firstTitle),
              std::string::npos);
    EXPECT_NE(pdf.find("/Dest /WordforgeBookmark" + std::to_string(second), secondTitle),
              std::string::npos);
    EXPECT_EQ(pdf.find("/Title ", pdf.find("\nendobj", secondTitle)), std::string::npos);
    EXPECT_NE(pdf.find("/Subtype /Link"), std::string::npos);
    EXPECT_EQ(renderPdf(layout).find("/Outlines"), std::string::npos);
}

TEST(Rendering, HeadersAndFootersArePaintedAndInvalidatePages) {
    Editor editor;
    editor.replace(u"body");
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    PageRenderer renderer;
    auto inked = [&](double top, double bottom) {
        auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(600, 850));
        renderer.drawPage(*surface->getCanvas(), 0);
        SkPixmap pixels;
        surface->peekPixels(&pixels);
        int count = 0;
        for (int y = static_cast<int>(top); y < static_cast<int>(bottom); ++y)
            for (int x = 0; x < 595; ++x)
                if ((pixels.getColor(x, y) & 0xffffff) != 0xffffff)
                    ++count;
        return count;
    };
    renderer.synchronize(engine.compose(editor.document));
    const double margin = editor.document.page.marginTop, height = editor.document.page.height;
    EXPECT_EQ(inked(0, margin - 2), 0);
    EXPECT_EQ(inked(height - margin + 2, height), 0);
    auto page = editor.document.page;
    page.header.left = u"Header text";
    page.footer.right = u"Page {PAGE}";
    editor.setPage(page);
    EXPECT_EQ(renderer.synchronize(engine.compose(editor.document)), 1u);
    EXPECT_GT(inked(0, margin - 2), 20);
    EXPECT_GT(inked(height - margin + 2, height), 20);
}
TEST(Rendering, FootnoteRuleAndTextArePainted) {
    Editor editor;
    editor.replace(u"body");
    editor.insertFootnote(u"The footnote text");
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    const auto layout = engine.compose(editor.document);
    ASSERT_EQ(layout.noteSeparators.size(), 1u);
    PageRenderer renderer;
    renderer.synchronize(layout);
    auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(600, 850));
    renderer.drawPage(*surface->getCanvas(), 0);
    SkPixmap pixels;
    surface->peekPixels(&pixels);
    const auto ruleY = static_cast<int>(std::lround(layout.noteSeparators[0].second));
    int ink = 0;
    for (int dy = -1; dy <= 1; ++dy)
        if ((pixels.getColor(100, ruleY + dy) & 0xffffff) != 0xffffff)
            ++ink;
    EXPECT_GT(ink, 0);
    int text = 0;
    for (int y = ruleY + 3; y < 841 - 56; ++y)
        for (int x = 57; x < 300; ++x)
            if ((pixels.getColor(x, y) & 0xffffff) != 0xffffff)
                ++text;
    EXPECT_GT(text, 30);
}
TEST(Rendering, InlinePicturesUseResourcesAndProduceActualPixels) {
    std::ifstream file(std::filesystem::path(__FILE__).parent_path().parent_path() /
                           "fixtures/red-blue.png",
                       std::ios::binary);
    ASSERT_TRUE(file.good());
    auto resource = std::make_shared<ImageResource>(
        ImageResource{4, 2, std::string((std::istreambuf_iterator<char>(file)), {})});
    Editor editor;
    editor.insertImage(resource, 72, 36, "red and blue");
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    const auto layout = engine.compose(editor.document);
    ASSERT_EQ(layout.lines.size(), 1);
    EXPECT_GE(layout.lines[0].height, 36);
    PageRenderer renderer;
    renderer.synchronize(layout);
    auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(600, 850));
    ASSERT_TRUE(surface);
    renderer.drawPage(*surface->getCanvas(), 0);
    SkPixmap pixels;
    ASSERT_TRUE(surface->peekPixels(&pixels));
    EXPECT_EQ(pixels.getColor(65, 65) & 0xffffff, 0xff0000);
    EXPECT_EQ(pixels.getColor(120, 65) & 0xffffff, 0x0000ff);
}
TEST(Rendering, DecorationsAndListMarkersAreRenderedAndInvalidatePictures) {
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    PageRenderer renderer;
    Editor e;
    e.replace(u"marked");
    e.selection = {{0, 0}, {0, 6}};
    renderer.synchronize(engine.compose(e.document));
    e.format([](auto &s) { s.highlight = 0xffffff00; });
    EXPECT_EQ(renderer.synchronize(engine.compose(e.document)), 1u);
    auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(600, 850));
    ASSERT_TRUE(surface);
    renderer.drawPage(*surface->getCanvas(), 0);
    SkPixmap pixels;
    ASSERT_TRUE(surface->peekPixels(&pixels));
    int yellow = 0;
    for (int y = 55; y < 90; ++y)
        for (int x = 55; x < 150; ++x)
            if ((pixels.getColor(x, y) & 0xffffff) == 0xffff00)
                ++yellow;
    EXPECT_GT(yellow, 50);
    e.format([](auto &s) { s.strike = true; });
    EXPECT_EQ(renderer.synchronize(engine.compose(e.document)), 1u);
    e.formatParagraph([](auto &p) { p.list = ListKind::Bullet; });
    EXPECT_EQ(renderer.synchronize(engine.compose(e.document)), 1u);
    renderer.drawPage(*surface->getCanvas(), 0);
    int markerInk = 0;
    for (int y = 55; y < 90; ++y)
        for (int x = 56; x < 73; ++x)
            if ((pixels.getColor(x, y) & 0xffffff) < 0x909090)
                ++markerInk;
    EXPECT_GT(markerInk, 1);
}
TEST(Rendering, PaintsShapedGlyphsAndInvalidatesEditedPages) {
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    PageRenderer renderer;
    Editor e;
    e.replace(u"Native glyphs नमस्ते مرحبا");
    auto layout = engine.compose(e.document);
    EXPECT_EQ(renderer.synchronize(layout), 1u);
    EXPECT_EQ(renderer.synchronize(layout), 0u);
    auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(600, 850));
    ASSERT_TRUE(surface);
    surface->getCanvas()->clear(SK_ColorWHITE);
    renderer.drawPage(*surface->getCanvas(), 0);
    SkPixmap pixels;
    ASSERT_TRUE(surface->peekPixels(&pixels));
    int ink = 0;
    for (int y = 55; y < 90; ++y)
        for (int x = 55; x < 450; ++x)
            if ((pixels.getColor(x, y) & 0xffffff) < 0x909090)
                ++ink;
    EXPECT_GT(ink, 100);
    e.replace(u" edited");
    EXPECT_EQ(renderer.synchronize(engine.compose(e.document)), 1u);
}
TEST(Rendering, RetainedPagesInvalidateWhenPdfTextOrClustersChange) {
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    PageRenderer renderer;
    Editor editor;
    editor.replace(u"abc");
    auto layout = engine.compose(editor.document);
    // Fall back to the content key, as on a full recomposition with a fresh page stamp.
    layout.pageStamps.clear();
    ASSERT_EQ(layout.lines.size(), 1u);
    ASSERT_EQ(layout.lines.front().shaped.runs.size(), 1u);
    auto &run = layout.lines.edit(0).shaped.runs.front();
    ASSERT_EQ(run.glyphs.size(), 3u);

    EXPECT_EQ(renderer.synchronize(layout), 1u);
    EXPECT_EQ(renderer.synchronize(layout), 0u);
    run.text[1] = u'x';
    EXPECT_EQ(renderer.synchronize(layout), 1u);
    EXPECT_EQ(renderer.synchronize(layout), 0u);
    run.glyphs[1].cluster = run.glyphs.front().cluster;
    EXPECT_EQ(renderer.synchronize(layout), 1u);
    EXPECT_EQ(renderer.synchronize(layout), 0u);
}

TEST(Rendering, TableBordersProducePixelsAndInvalidateAfterStructuralEdit) {
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    PageRenderer renderer;
    Editor e;
    e.insertTable(2, 2);
    auto layout = engine.compose(e.document);
    ASSERT_EQ(layout.cells.size(), 4);
    renderer.synchronize(layout);
    auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(600, 850));
    renderer.drawPage(*surface->getCanvas(), 0);
    SkPixmap pixels;
    ASSERT_TRUE(surface->peekPixels(&pixels));
    const auto &cell = layout.cells.front();
    int border = 0;
    for (int y = static_cast<int>(cell.y) - 1; y <= static_cast<int>(cell.y) + 1; ++y)
        for (int x = static_cast<int>(cell.x) + 10; x < static_cast<int>(cell.x + cell.width) - 10;
             ++x)
            if ((pixels.getColor(x, y) & 0xffffff) != 0xffffff)
                ++border;
    EXPECT_GT(border, 100);
    EXPECT_EQ(renderer.synchronize(layout), 0);
    e.tableColumn(true);
    EXPECT_EQ(renderer.synchronize(engine.compose(e.document)), 1);
}
TEST(Rendering, DashedAndDoubleBordersLeaveGaps) {
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    Editor e;
    e.document.page.setMargins(57); // rules start on whole pixels
    e.insertTable(1, 1);
    // Pixels along the cell's top line (across it when `across`), inked or not.
    auto ink = [&](TableBorder border, bool across) {
        e.setTableBorder(border);
        const auto layout = engine.compose(e.document);
        PageRenderer renderer;
        renderer.synchronize(layout);
        auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(600, 850));
        renderer.drawPage(*surface->getCanvas(), 0);
        SkPixmap pixels;
        surface->peekPixels(&pixels);
        const auto &cell = layout.cells.front();
        std::vector<bool> inked;
        const int x = static_cast<int>(cell.x + cell.width / 2), y = static_cast<int>(cell.y);
        for (int i = -40; i < 40; ++i) {
            const auto color = across ? pixels.getColor(x, y + i / 8) : pixels.getColor(x + i, y);
            inked.push_back((color & 0xffffff) < 0x808080);
        }
        return inked;
    };
    auto runs = [](const std::vector<bool> &inked) { // inked runs
        int count = 0;
        for (std::size_t i = 0; i < inked.size(); ++i)
            count += inked[i] && (i == 0 || !inked[i - 1]);
        return count;
    };
    EXPECT_EQ(runs(ink({1, 0xff000000}, false)), 1);
    EXPECT_GE(runs(ink({1, 0xff000000, BorderStyle::Dashed}, false)), 10);
    EXPECT_GE(runs(ink({1, 0xff000000, BorderStyle::Dotted}, false)), 30);
    // Across a 6-point double line: two lines with a gap between.
    EXPECT_EQ(runs(ink({6, 0xff000000, BorderStyle::Double}, true)), 2);
    EXPECT_EQ(runs(ink({6, 0xff000000}, true)), 1);
}
TEST(Rendering, DiagonalCellBordersCrossTheCell) {
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    Editor e;
    e.insertTable(1, 1);
    e.setTableBorder({0, 0xff000000});
    auto document = e.document;
    document.tables[0].cellBorders = {{0, 0, CellSide::DiagonalDown, {2, 0xff000000}}};
    const auto layout = engine.compose(document);
    PageRenderer renderer;
    renderer.synchronize(layout);
    auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(600, 850));
    renderer.drawPage(*surface->getCanvas(), 0);
    SkPixmap pixels;
    ASSERT_TRUE(surface->peekPixels(&pixels));
    const auto &cell = layout.cells.front();
    auto inked = [&](double fx, double fy) {
        return (pixels.getColor(static_cast<int>(cell.x + fx * cell.width),
                                static_cast<int>(cell.y + fy * cell.height)) &
                0xffffff) < 0x808080;
    };
    EXPECT_TRUE(inked(0.5, 0.5));    // through the middle
    EXPECT_FALSE(inked(0.25, 0.75)); // not the other diagonal
    EXPECT_FALSE(inked(0.75, 0.25));
}
TEST(Rendering, IncrementalEditsRerecordOnlyChangedPagesAndMatchAFreshRenderer) {
    std::u16string text;
    for (int n = 0; n < 300; ++n)
        text += (n ? u"\n" : u"") + std::u16string(u"Paragraph text that fills a line or so of the page.");
    Editor editor;
    editor.replace(text);
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    PageRenderer renderer;
    auto layout = engine.compose(editor.document);
    renderer.synchronize(layout);
    ASSERT_GT(layout.pageCount, 5u);
    auto pixels = [](const PageRenderer &source, const Layout &from, std::size_t page) {
        const auto &style = from.pageStyle(page);
        auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(
            static_cast<int>(style.width), static_cast<int>(style.height)));
        source.drawPage(*surface->getCanvas(), page);
        SkPixmap map;
        surface->peekPixels(&map);
        const auto *bytes = static_cast<const char *>(map.addr());
        return std::string(bytes, map.computeByteSize());
    };
    auto check = [&](std::size_t expectedMaximum) {
        layout = engine.compose(editor.document, std::move(layout));
        EXPECT_LE(renderer.synchronize(layout), expectedMaximum);
        LayoutEngine freshEngine(shaper);
        const auto fresh = freshEngine.compose(editor.document);
        PageRenderer freshRenderer;
        freshRenderer.synchronize(fresh);
        for (std::size_t page = 0; page < layout.pageCount; ++page)
            EXPECT_EQ(pixels(renderer, layout, page), pixels(freshRenderer, fresh, page))
                << "page " << page;
    };
    editor.selection = {{150, 0}, {150, 0}};
    editor.replace(u"x");
    check(1);
    // A new paragraph near the start moves every later page by a line; pages reflow.
    editor.selection = {{3, 5}, {3, 5}};
    editor.insertParagraphBreak();
    check(layout.pageCount);
    editor.undo();
    check(layout.pageCount);
}

TEST(FixedLineFiles, EveryFormatOpensALineTallerThanThePage) {
    wf::Editor e;
    e.replace(u"before\nhuge\nafter");
    e.selection = {{1, 0}, {1, 0}};
    e.formatParagraph([](auto &p) { p.setLineHeight(wf::LineRule::Exactly, 750); });
    wf::Shaper shaper(wf::systemFontFiles());
    for (const auto format : {wf::DocumentFormat::Native, wf::DocumentFormat::Docx, wf::DocumentFormat::Rtf,
                              wf::DocumentFormat::Odt, wf::DocumentFormat::Doc}) {
        SCOPED_TRACE(static_cast<int>(format));
        const auto opened = wf::readDocumentFile(format, wf::writeDocumentFile(format, e.document));
        EXPECT_EQ(opened.document.paragraphs[1].lineHeight, (wf::LineHeight{wf::LineRule::Exactly, 15000}));
        wf::LayoutEngine engine(shaper);
        EXPECT_EQ(engine.compose(opened.document).pageCount, 3u);
        // A native file is itself; an imported copy says what it shows differently.
        EXPECT_EQ(std::ranges::count(opened.warnings, std::string(wf::tallLineWarning)),
                  format == wf::DocumentFormat::Native ? 0 : 1);
    }
}
TEST(FixedLines, PicturesTallerThanAnExactLineAreCutOffAtItsTop) {
    std::ifstream file(std::filesystem::path(__FILE__).parent_path().parent_path() /
                           "fixtures/red-blue.png",
                       std::ios::binary);
    auto resource = std::make_shared<const ImageResource>(
        ImageResource{4, 2, std::string((std::istreambuf_iterator<char>(file)), {})});
    Shaper shaper(systemFontFiles());
    // Whether the page is inked `up` points above the picture's baseline.
    auto inked = [&](LineRule rule, double up) {
        Editor e;
        e.replace(u"above\n\n");
        e.selection = {{1, 0}, {1, 0}};
        e.insertImage(resource, 100, 80, "");
        e.formatParagraph([&](auto &p) {
            p.setLineMultiple(1);
            if (rule != LineRule::Multiple)
                p.setLineHeight(rule, 20);
        });
        LayoutEngine engine(shaper);
        const auto layout = engine.compose(e.document);
        PageRenderer renderer;
        renderer.synchronize(layout);
        auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(600, 850));
        renderer.drawPage(*surface->getCanvas(), 0);
        SkPixmap pixels;
        surface->peekPixels(&pixels);
        const auto &line = layout.lines[1];
        return (pixels.getColor(static_cast<int>(line.x + 90), static_cast<int>(line.baseline - up)) &
                0xffffff) != 0xffffff;
    };
    // An exact 20 pt line has 16 pt above its baseline, as Word's PDF shows of the picture.
    EXPECT_TRUE(inked(LineRule::Exactly, 14));
    EXPECT_FALSE(inked(LineRule::Exactly, 19));
    for (const auto rule : {LineRule::Multiple, LineRule::AtLeast}) // the line grows instead
        EXPECT_TRUE(inked(rule, 70));
}
TEST(Rendering, UnderlineStylesDrawTheirPatterns) {
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    Editor e;
    e.replace(u"MMMMMMMMMMMMMMMMMMMM");
    e.selection = {{0, 0}, {0, 20}};
    // Inked runs along the underline (across it when `across`), below the text.
    auto ink = [&](UnderlineStyle style, bool across) {
        e.format([style](CharacterStyle &s) {
            s.size = 24;
            s.underline = true;
            s.underlineStyle = style;
        });
        const auto layout = engine.compose(e.document);
        PageRenderer renderer;
        renderer.synchronize(layout);
        auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(600, 850));
        renderer.drawPage(*surface->getCanvas(), 0);
        SkPixmap pixels;
        surface->peekPixels(&pixels);
        const auto &line = layout.lines.front();
        const int x = static_cast<int>(line.x + line.shaped.width / 2);
        const int y = static_cast<int>(line.baseline + 2);
        std::vector<bool> inked;
        if (across)
            for (int i = -2; i < 10; ++i) // from just below the glyphs' baseline down
                inked.push_back((pixels.getColor(x, y + i) & 0xffffff) < 0xa0a0a0);
        else
            for (int i = -100; i < 100; ++i)
                inked.push_back((pixels.getColor(x + i, y) & 0xffffff) < 0xa0a0a0);
        return inked;
    };
    auto runs = [](const std::vector<bool> &inked) {
        int count = 0;
        for (std::size_t i = 0; i < inked.size(); ++i)
            count += inked[i] && (i == 0 || !inked[i - 1]);
        return count;
    };
    auto count = [](const std::vector<bool> &inked) {
        return static_cast<int>(std::count(inked.begin(), inked.end(), true));
    };
    EXPECT_EQ(runs(ink(UnderlineStyle::Single, false)), 1);
    EXPECT_GE(runs(ink(UnderlineStyle::Dashed, false)), 6);
    EXPECT_GE(runs(ink(UnderlineStyle::Dotted, false)), 20);
    EXPECT_GE(runs(ink(UnderlineStyle::Wavy, false)), 4); // crosses the line now and then
    EXPECT_EQ(runs(ink(UnderlineStyle::Double, true)), 2);
    EXPECT_GT(count(ink(UnderlineStyle::Thick, true)), count(ink(UnderlineStyle::Single, true)));
}
TEST(Rendering, ExactRowsClipOverflowWithoutDiscardingEditableText) {
    Editor e;
    e.insertTable(1, 1);
    e.setTableBorder({0, 0xff000000});
    e.replace(u"Alpha\nBravo\nCharlie\nDelta\nEcho\nFoxtrot");
    e.selection = {{0, 0}, {5, 7}};
    e.formatParagraph([](auto &p) { p.spaceBefore = p.spaceAfter = 0; p.lineSpacing = 1; });
    e.setRowHeight({RowHeightRule::Exact, 30});
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    auto layout = engine.compose(e.document);
    ASSERT_TRUE(layout.cells[0].clipContent);
    const auto cell = layout.cells[0];
    auto inkBelow = [&](const Layout &scene) {
        PageRenderer renderer;
        renderer.synchronize(scene);
        auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(600, 850));
        renderer.drawPage(*surface->getCanvas(), 0);
        SkPixmap pixels;
        surface->peekPixels(&pixels);
        int ink = 0;
        for (int y = std::ceil(cell.y + cell.height + 1); y < cell.y + cell.height + 35; ++y)
            for (int x = std::ceil(cell.x + 3); x < cell.x + 100; ++x)
                ink += (pixels.getColor(x, y) & 0xffffff) != 0xffffff;
        return ink;
    };
    EXPECT_EQ(inkBelow(layout), 0);
    layout.cells.edit(0).clipContent = false;
    EXPECT_GT(inkBelow(layout), 20);
    EXPECT_EQ(e.document.paragraphs[5].text(), u"Foxtrot");
}

TEST(Rendering, ExportsPdfAndPagePngsFromTheSameScene) {
    Editor editor;
    editor.replace(u"First page");
    editor.insertPageBreak();
    editor.replace(u"Second page");
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    const auto layout = engine.compose(editor.document);
    ASSERT_EQ(layout.pageCount, 2u);
    const auto pdf = renderPdf(layout, "test");
    ASSERT_GT(pdf.size(), 200u);
    EXPECT_EQ(pdf.substr(0, 5), "%PDF-");
    std::size_t pages = 0;
    for (auto at = pdf.find("/Type /Page"); at != std::string::npos; at = pdf.find("/Type /Page", at + 1))
        if (pdf.compare(at, 12, "/Type /Pages") != 0)
            ++pages;
    EXPECT_EQ(pages, 2u);
    const auto png = renderPagePng(layout, 1, 72);
    ASSERT_GT(png.size(), 100u);
    EXPECT_EQ(png.substr(1, 3), "PNG");
    // Width and height (big-endian at bytes 16-23): the page at 72 dpi, rounded up.
    auto be32 = [&](std::size_t at) {
        return (std::uint32_t(std::uint8_t(png[at])) << 24) | (std::uint32_t(std::uint8_t(png[at + 1])) << 16) |
               (std::uint32_t(std::uint8_t(png[at + 2])) << 8) | std::uint8_t(png[at + 3]);
    };
    EXPECT_EQ(be32(16), static_cast<std::uint32_t>(std::ceil(layout.pageStyle(1).width)));
    EXPECT_EQ(be32(20), static_cast<std::uint32_t>(std::ceil(layout.pageStyle(1).height)));
    EXPECT_THROW(renderPagePng(layout, 2, 72), std::out_of_range);
    EXPECT_THROW(renderPagePng(layout, 0, 5), std::invalid_argument);
}
TEST(Rendering, FloatingPicturesUseExplicitPageCoordinatesAndInvalidateWithoutStamps) {
    std::ifstream file(std::filesystem::path(__FILE__).parent_path().parent_path()/"fixtures/red-blue.png", std::ios::binary);
    auto resource = std::make_shared<const ImageResource>(ImageResource{4,2,std::string((std::istreambuf_iterator<char>(file)), {})});
    Editor e; e.insertImage(resource, 72, 36, "floating");
    FloatingImage f; f.horizontal = ImageHorizontalOrigin::Page; f.vertical = ImageVerticalOrigin::Page;
    f.x = 10; f.y = 15;
    e.setImagePlacement(f);
    Shaper shaper(systemFontFiles()); LayoutEngine engine(shaper); PageRenderer renderer;
    auto layout = engine.compose(e.document);
    ASSERT_EQ(layout.floatingImages.size(), 1u);
    renderer.synchronize(layout);
    auto color = [&](int x, int y) {
        auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(600,850));
        renderer.drawPage(*surface->getCanvas(), 0);
        SkPixmap pixels; surface->peekPixels(&pixels);
        return pixels.getColor(x,y) & 0xffffff;
    };
    EXPECT_EQ(color(15,20), 0xff0000);
    EXPECT_EQ(color(70,20), 0x0000ff);
    EXPECT_EQ(color(100,20), 0xffffff);
    layout.pageStamps.clear();
    layout.floatingImages[0].x = 100;
    EXPECT_EQ(renderer.synchronize(layout), 1u);
    EXPECT_EQ(color(15,20), 0xffffff);
    EXPECT_EQ(color(105,20), 0xff0000);
}
TEST(Rendering, HeaderPicturesAreBehindThePage) {
    std::ifstream file(std::filesystem::path(__FILE__).parent_path().parent_path()/"fixtures/red-blue.png", std::ios::binary);
    auto resource = std::make_shared<const ImageResource>(ImageResource{4,2,std::string((std::istreambuf_iterator<char>(file)), {})});
    Editor e; e.insertImage(resource, 72, 36, "body");
    FloatingImage f; f.horizontal = ImageHorizontalOrigin::Page; f.vertical = ImageVerticalOrigin::Page;
    f.x = 46; f.y = 10;
    e.setImagePlacement(f);
    // The same picture placed by the header, further left: its blue half meets the body's red.
    auto logo = *e.document.paragraphs[0].runs[0].image();
    logo.floating->x = 10;
    BandContent content;
    content.paragraphs.emplace_back();
    content.paragraphs[0].runs = {Run::fromImage(logo, {})};
    e.document.page.header.content = std::make_shared<const BandContent>(std::move(content));
    Shaper shaper(systemFontFiles()); const auto layout = LayoutEngine(shaper).compose(e.document);
    PageRenderer renderer; renderer.synchronize(layout);
    auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(600,850));
    renderer.drawPage(*surface->getCanvas(),0);
    SkPixmap pixels; surface->peekPixels(&pixels);
    EXPECT_EQ(pixels.getColor(20,20) & 0xffffff, 0xff0000); // the header's
    EXPECT_EQ(pixels.getColor(60,20) & 0xffffff, 0xff0000); // the body's covers its blue half
}
TEST(Rendering, HeaderTablesShowTheirFillsAndLines) {
    Editor e, header;
    header.insertTable(1, 2);
    header.setTableBorder({2, 0xff00ff00});
    header.shadeCells(0xff0000ff);
    e.setBand({0, true, BandKind::Default}, header.document, 12);
    Shaper shaper(systemFontFiles()); const auto layout = LayoutEngine(shaper).compose(e.document);
    PageRenderer renderer; renderer.synchronize(layout);
    auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(700,900));
    renderer.drawPage(*surface->getCanvas(),0);
    SkPixmap pixels; surface->peekPixels(&pixels);
    ASSERT_EQ(layout.bandCells.size(), 2u);
    const auto at = [&](double x, double y) { return pixels.getColor(static_cast<int>(x), static_cast<int>(y)) & 0xffffff; };
    const auto &left = layout.bandCells[0], &right = layout.bandCells[1];
    EXPECT_EQ(at(left.x + left.width / 2, left.y + left.height / 2), 0x0000ffu);
    EXPECT_EQ(at(right.x + right.width / 2, right.y + right.height / 2), 0xffffffu);
    // A two-point line on the cells' shared side.
    int green = 0;
    for (int n = -3; n < 3; ++n)
        green += at(right.x + n, right.y + right.height / 2) == 0x00ff00u;
    EXPECT_GE(green, 1);
    // A changed fill is drawn again.
    auto other = layout;
    other.pageStamps.clear();
    other.bandCells.edit(0).fill = 0xffff0000;
    EXPECT_EQ(renderer.synchronize(other), 1u);
}
TEST(Rendering, FloatingBehindTextLayerIsBelowForegroundImage) {
    std::ifstream file(std::filesystem::path(__FILE__).parent_path().parent_path()/"fixtures/red-blue.png", std::ios::binary);
    auto resource = std::make_shared<const ImageResource>(ImageResource{4,2,std::string((std::istreambuf_iterator<char>(file)), {})});
    Editor e; e.insertImage(resource,72,36,"back");
    FloatingImage f; f.horizontal = ImageHorizontalOrigin::Page; f.vertical = ImageVerticalOrigin::Page;
    f.x = 10; f.y = 10; f.behindText = true; f.relativeHeight = 100;
    e.setImagePlacement(f);
    e.selection = {{0,1},{0,1}}; e.insertImage(resource,72,36,"front");
    f.x = 46; f.behindText = false; f.relativeHeight = 0; e.setImagePlacement(f);
    Shaper shaper(systemFontFiles()); auto layout = LayoutEngine(shaper).compose(e.document);
    PageRenderer renderer; renderer.synchronize(layout);
    auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(600,850));
    renderer.drawPage(*surface->getCanvas(),0);
    SkPixmap pixels; surface->peekPixels(&pixels);
    EXPECT_EQ(pixels.getColor(60,20) & 0xffffff, 0xff0000); // front red covers back blue
}
TEST(Rendering, PicturesStayWithinTheirBudgetAndEvictedPagesRenderTheSame) {
    std::u16string text;
    for (int n = 0; n < 400; ++n)
        text += (n ? u"\n" : u"") + std::u16string(u"Paragraph text that fills a line or so of the page.");
    Editor editor;
    editor.replace(text);
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    auto layout = engine.compose(editor.document);
    ASSERT_GT(layout.pageCount, 6u);
    PageRenderer unbounded;
    unbounded.synchronize(layout);
    // A budget of about two pages' pictures.
    const auto budget = 2 * unbounded.pictureBytes() / layout.pageCount;
    PageRenderer bounded(budget);
    EXPECT_LT(bounded.synchronize(layout), layout.pageCount);
    auto pixels = [&](const PageRenderer &source, std::size_t page) {
        const auto &style = layout.pageStyle(page);
        auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(
            static_cast<int>(style.width), static_cast<int>(style.height)));
        source.drawPage(*surface->getCanvas(), layout, page);
        SkPixmap map;
        surface->peekPixels(&map);
        const auto *bytes = static_cast<const char *>(map.addr());
        return std::string(bytes, map.computeByteSize());
    };
    // Every page, twice over in both directions, is recorded on demand and evicted again.
    for (int pass = 0; pass < 2; ++pass)
        for (std::size_t i = 0; i < layout.pageCount; ++i) {
            const auto page = pass ? layout.pageCount - 1 - i : i;
            EXPECT_EQ(pixels(bounded, page), pixels(unbounded, page)) << "page " << page;
            EXPECT_LE(bounded.pictureBytes(), 2 * budget); // the budget plus the page drawn
        }
    // A page whose picture was dropped is recorded again rather than drawn stale.
    auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(
        static_cast<int>(layout.pageStyle(0).width), static_cast<int>(layout.pageStyle(0).height)));
    EXPECT_THROW(bounded.drawPage(*surface->getCanvas(), layout.pageCount - 1), std::logic_error);
    // An edit re-records only within the budget; dropped pages keep their identity.
    editor.selection = {{200, 0}, {200, 0}};
    editor.replace(u"x");
    layout = engine.compose(editor.document, std::move(layout));
    EXPECT_LE(bounded.synchronize(layout), 1u);
    unbounded.synchronize(layout);
    for (std::size_t page = 0; page < layout.pageCount; ++page)
        EXPECT_EQ(pixels(bounded, page), pixels(unbounded, page)) << "page " << page;
    EXPECT_LE(bounded.pictureBytes(), 2 * budget);
}
// A text page's picture refers to text blobs that SkPicture::approximateBytesUsed leaves
// out; the reported size includes them, or the picture budget would not hold for text.
TEST(Rendering, TextPictureSizesIncludeTheirGlyphs) {
    std::u16string text;
    for (int n = 0; n < 200; ++n)
        text += (n ? u"\n" : u"") + std::u16string(u"Paragraph text that fills a line or so of the page.");
    Editor editor;
    editor.replace(text);
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    const auto layout = engine.compose(editor.document);
    std::size_t glyphs = 0;
    for (const auto &line : layout.lines)
        for (const auto &run : line.shaped.runs)
            glyphs += run.glyphs.size();
    PageRenderer renderer;
    renderer.synchronize(layout);
    // At least each glyph's id, position and cluster.
    EXPECT_GE(renderer.pictureBytes(), glyphs * 14);
}
// Pagination slices synchronize without recording: new pages are recorded when first
// drawn and look the same as eagerly recorded ones, unchanged leading pages keep their
// pictures, and a drawn page's picture is reused after a recomposition that leaves it
// as it was.
TEST(Rendering, DeferredRecordingDrawsTheSamePagesAndReusesDrawnOnes) {
    std::u16string text;
    for (int n = 0; n < 400; ++n)
        text += (n ? u"\n" : u"") + std::u16string(u"Paragraph text that fills a line or so of the page.");
    Editor editor;
    editor.replace(text);
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    auto layout = engine.compose(editor.document, ComposeLimit{2});
    ASSERT_FALSE(layout.complete);
    PageRenderer deferred;
    EXPECT_EQ(deferred.synchronize(layout, false), 0u);
    EXPECT_EQ(deferred.pictureBytes(), 0u);
    auto pixels = [&](const PageRenderer &source, std::size_t page) {
        const auto &style = layout.pageStyle(page);
        auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(
            static_cast<int>(style.width), static_cast<int>(style.height)));
        source.drawPage(*surface->getCanvas(), layout, page);
        SkPixmap map;
        surface->peekPixels(&map);
        const auto *bytes = static_cast<const char *>(map.addr());
        return std::string(bytes, map.computeByteSize());
    };
    const auto first = pixels(deferred, 0);
    const auto drawn = deferred.pictureBytes();
    EXPECT_GT(drawn, 0u);
    // Continuing in slices adds pages without recording or dropping the drawn one.
    while (!layout.complete) {
        layout = engine.compose(editor.document, std::move(layout),
                                ComposeLimit{layout.completePages + 3});
        EXPECT_EQ(deferred.synchronize(layout, false), 0u);
        EXPECT_EQ(deferred.pictureBytes(), drawn);
    }
    PageRenderer eager;
    eager.synchronize(layout);
    for (std::size_t page = 0; page < layout.pageCount; ++page)
        EXPECT_EQ(pixels(deferred, page), pixels(eager, page)) << "page " << page;
    EXPECT_EQ(pixels(deferred, 0), first);
    // A fresh engine gives every page a new stamp; drawn pages match by content and are
    // not recorded again.
    const auto kept = deferred.pictureBytes();
    ASSERT_GT(kept, drawn);
    LayoutEngine other(shaper);
    layout = other.compose(editor.document);
    EXPECT_EQ(deferred.synchronize(layout, false), 0u);
    EXPECT_EQ(deferred.pictureBytes(), kept);
    EXPECT_EQ(pixels(deferred, 0), first);
}
// A PDF drawn from released lines, one page restored at a time, equals the one drawn from a
// composition that kept every line: text, pictures of each page, links and bookmarks.
TEST(Rendering, PdfFromReleasedLinesEqualsTheFullComposition) {
    Editor editor;
    std::u16string text;
    for (int i = 0; i < 240; ++i)
        text += u"Paragraph " + std::u16string(1, u'a' + i % 26) +
                u" with enough words to wrap across the measure of one line at least once.\n";
    text += u"Last";
    editor.replace(text);
    editor.selection = {{200, 4}, {200, 4}};
    editor.addBookmark("LateTarget");
    editor.selection = {{3, 0}, {3, 9}};
    editor.setLink("#LateTarget");
    // A web link that wraps onto the next line.
    editor.selection = {{120, 30}, {120, 70}};
    editor.setLink("https://example.com/released");
    editor.selection = {{240, 4}, {240, 4}};
    editor.insertTable(2, 2);
    editor.replace(u"In a cell");
    editor.addBookmark("Cell");

    Shaper shaper(systemFontFiles());
    LayoutEngine full(shaper), released(shaper);
    const auto kept = full.compose(editor.document);
    auto layout = released.compose(
        editor.document, ComposeLimit{std::numeric_limits<std::size_t>::max(), {}, 0,
                                      [](std::size_t, std::size_t) { return false; }});
    ASSERT_GT(kept.pageCount, 4u);
    ASSERT_EQ(layout.pageCount, kept.pageCount);
    const auto last = layout.pageCount - 1;
    ASSERT_TRUE(layout.released(0, last));

    const auto expected = renderPdf(kept, editor.document);
    ASSERT_NE(expected.find("https://example.com/released"), std::string::npos);
    ASSERT_NE(expected.find("WordforgeBookmark"), std::string::npos);
    EXPECT_EQ(renderPdf(released, editor.document, layout), expected);
    // Every page is released again afterwards.
    for (std::size_t page = 0; page <= last; ++page)
        EXPECT_TRUE(layout.released(page, page)) << page;

    // A layout of another document is refused rather than drawn wrongly.
    Editor other;
    other.replace(u"Something else entirely");
    EXPECT_THROW(renderPdf(released, other.document, layout), std::runtime_error);
}
// Pictures are decoded when drawn into Skia's resource cache, which is bounded: drawing far
// more decoded pixels than its limit leaves it within the limit, and the pictures are still
// drawn with their own pixels.
TEST(Rendering, DecodedPicturesStayWithinSkiasResourceCache) {
    const auto limit = SkGraphics::GetResourceCacheTotalByteLimit();
    ASSERT_GT(limit, 0u);
    constexpr int side = 1500; // 9 MB decoded each
    const auto pictures = static_cast<int>(limit / (side * side * 4)) + 4;
    Editor editor;
    std::vector<SkColor> colours;
    for (int i = 0; i < pictures; ++i) {
        SkBitmap bitmap;
        ASSERT_TRUE(bitmap.tryAllocN32Pixels(side, side));
        colours.push_back(SkColorSetRGB(static_cast<U8CPU>(20 + i * 9), 40, 200));
        bitmap.eraseColor(colours.back());
        SkDynamicMemoryWStream png;
        ASSERT_TRUE(SkPngEncoder::Encode(&png, bitmap.pixmap(), {}));
        const auto bytes = png.detachAsData();
        editor.insertImage(std::make_shared<const ImageResource>(ImageResource{
                               side, side, std::string(static_cast<const char *>(bytes->data()),
                                                       bytes->size())}),
                           300, 300, "picture");
        editor.selection.anchor = editor.selection.focus; // after the picture, not over it
        editor.insertPageBreak();
    }
    Shaper shaper(systemFontFiles());
    LayoutEngine engine(shaper);
    const auto layout = engine.compose(editor.document);
    ASSERT_GE(layout.pageCount, static_cast<std::size_t>(pictures));
    PageRenderer renderer;
    renderer.synchronize(layout);
    auto surface = SkSurfaces::Raster(SkImageInfo::MakeN32Premul(612, 792));
    ASSERT_TRUE(surface);
    for (int page = 0; page < pictures; ++page) {
        surface->getCanvas()->clear(SK_ColorWHITE);
        renderer.drawPage(*surface->getCanvas(), layout, static_cast<std::size_t>(page));
        SkPixmap pixels;
        ASSERT_TRUE(surface->peekPixels(&pixels));
        EXPECT_EQ(pixels.getColor(200, 200), colours[static_cast<std::size_t>(page)]) << page;
        EXPECT_LE(SkGraphics::GetResourceCacheTotalBytesUsed(), limit) << page;
    }
}
