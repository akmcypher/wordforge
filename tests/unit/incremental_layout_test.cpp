// Incremental composition must give exactly what a fresh full composition gives.
#include "core/layout/layout.hpp"
#include <gtest/gtest.h>
#include <filesystem>
#include <fstream>
#include <map>
#include <random>
using namespace wf;
namespace {
Shaper &sharedShaper() {
    static Shaper shaper(systemFontFiles());
    return shaper;
}
void expectSameLine(const Line &a, const Line &b, const char *what, std::size_t i) {
    SCOPED_TRACE(testing::Message() << what << ' ' << i);
    EXPECT_EQ(a.paragraph, b.paragraph);
    EXPECT_EQ(a.start, b.start);
    EXPECT_EQ(a.end, b.end);
    EXPECT_EQ(a.page, b.page);
    EXPECT_EQ(a.box, b.box);
    EXPECT_DOUBLE_EQ(a.x, b.x);
    EXPECT_DOUBLE_EQ(a.baseline, b.baseline);
    EXPECT_DOUBLE_EQ(a.height, b.height);
    EXPECT_DOUBLE_EQ(a.shaped.width, b.shaped.width);
    EXPECT_EQ(a.shaped.runs.size(), b.shaped.runs.size());
    EXPECT_EQ(a.markerText, b.markerText);
    EXPECT_DOUBLE_EQ(a.markerX, b.markerX);
}
// Every observable part of two layouts matches.
void expectSame(const Layout &a, const Layout &b) {
    ASSERT_EQ(a.pageCount, b.pageCount);
    ASSERT_EQ(a.pageStyles, b.pageStyles);
    EXPECT_EQ(a.page, b.page);
    ASSERT_EQ(a.lines.size(), b.lines.size());
    for (std::size_t i = 0; i < a.lines.size(); ++i)
        expectSameLine(a.lines[i], b.lines[i], "line", i);
    ASSERT_EQ(a.furniture.size(), b.furniture.size());
    for (std::size_t i = 0; i < a.furniture.size(); ++i)
        expectSameLine(a.furniture[i], b.furniture[i], "furniture", i);
    ASSERT_EQ(a.cells.size(), b.cells.size());
    for (std::size_t i = 0; i < a.cells.size(); ++i) {
        SCOPED_TRACE(testing::Message() << "cell " << i);
        EXPECT_DOUBLE_EQ(a.cells[i].x, b.cells[i].x);
        EXPECT_DOUBLE_EQ(a.cells[i].y, b.cells[i].y);
        EXPECT_DOUBLE_EQ(a.cells[i].width, b.cells[i].width);
        EXPECT_DOUBLE_EQ(a.cells[i].height, b.cells[i].height);
        EXPECT_EQ(a.cells[i].page, b.cells[i].page);
        EXPECT_EQ(a.cells[i].firstParagraph, b.cells[i].firstParagraph);
        EXPECT_EQ(a.cells[i].lastParagraph, b.cells[i].lastParagraph);
        EXPECT_EQ(a.cells[i].fill, b.cells[i].fill);
        EXPECT_EQ(a.cells[i].clipContent, b.cells[i].clipContent);
        EXPECT_EQ(a.cells[i].repeatedHeader, b.cells[i].repeatedHeader);
    }
    EXPECT_EQ(a.noteSeparators, b.noteSeparators);
}
// What is drawn on `page`, independent of paragraph and page indices.
std::vector<double> pageContent(const Layout &layout, std::size_t page) {
    std::vector<double> content;
    const auto &style = layout.pageStyle(page);
    content.insert(content.end(), {style.width, style.height, style.marginTop, style.marginBottom,
                                    style.marginLeft, style.marginRight});
    for (const auto *lines : {&layout.lines, &layout.furniture})
        for (const auto &line : *lines)
            if (line.page == page)
                content.insert(content.end(),
                               {line.x, line.baseline, line.height, line.shaped.width,
                                static_cast<double>(line.start), static_cast<double>(line.end),
                                static_cast<double>(line.shaped.runs.size()), line.markerX});
    for (const auto &cell : layout.cells)
        if (cell.page == page)
            content.insert(content.end(), {cell.x, cell.y, cell.width, cell.height,
                                           static_cast<double>(cell.fill)});
    for (const auto &[at, y] : layout.noteSeparators)
        if (at == page)
            content.push_back(y);
    return content;
}
// An editing session that recomposes incrementally after each change and checks the
// result against a fresh engine (the full-layout oracle).
struct Session {
    Editor editor;
    LayoutEngine engine{sharedShaper()};
    Layout layout;
    explicit Session(Editor e) : editor(std::move(e)) {
        layout = engine.compose(editor.document);
    }
    std::size_t reusedPages = 0;
    std::size_t edit(const std::function<void(Editor &)> &change) {
        change(editor);
        const auto before = layout;
        layout = engine.compose(editor.document, std::move(layout));
        LayoutEngine oracle(sharedShaper());
        expectSame(layout, oracle.compose(editor.document));
        // A page keeping its stamp must look exactly as the page that had it.
        EXPECT_EQ(layout.pageStamps.size(), layout.pageCount);
        std::map<std::uint64_t, std::size_t> stamps;
        for (std::size_t page = 0; page < before.pageStamps.size(); ++page)
            stamps.emplace(before.pageStamps[page], page);
        reusedPages = 0;
        for (std::size_t page = 0; page < layout.pageCount; ++page)
            if (const auto found = stamps.find(layout.pageStamps[page]); found != stamps.end()) {
                ++reusedPages;
                EXPECT_EQ(pageContent(layout, page), pageContent(before, found->second))
                    << "page " << page << " reused from " << found->second;
            }
        return layout.composedParagraphs;
    }
};
std::u16string sentence(std::size_t n) {
    static const char16_t *words[] = {u"alpha", u"beta", u"gamma", u"delta", u"epsilon",
                                      u"zeta",  u"eta",  u"theta", u"iota",  u"kappa"};
    std::u16string text;
    for (std::size_t k = 0; k < 6 + n % 30; ++k) {
        if (k)
            text += u' ';
        text += words[(n * 7 + k * 3) % 10];
    }
    return text;
}
Editor longDocument(std::size_t paragraphs) {
    std::u16string text;
    for (std::size_t n = 0; n < paragraphs; ++n) {
        if (n)
            text += u'\n';
        text += sentence(n);
    }
    Editor e;
    e.replace(text);
    return e;
}
void caret(Editor &e, std::size_t paragraph, std::size_t offset = 0) {
    e.selection = {{paragraph, offset}, {paragraph, offset}};
}
} // namespace

TEST(IncrementalLayout, TypingEarlyMiddleAndLateMatchesFullLayout) {
    Session s(longDocument(400));
    ASSERT_GT(s.layout.pageCount, 10u);
    const auto count = s.editor.document.paragraphs.size();
    for (const auto at : {std::size_t{0}, count / 2, count - 1}) {
        SCOPED_TRACE(at);
        s.edit([&](Editor &e) {
            caret(e, at);
            e.replace(u"x");
        });
        s.edit([&](Editor &e) {
            caret(e, at);
            e.replace(u"several more words that wrap onto another line of this paragraph ");
        });
        s.edit([&](Editor &e) {
            caret(e, at, 3);
            e.eraseForward();
        });
    }
}
TEST(IncrementalLayout, MiddleEditRecomposesOnlyNearbyParagraphs) {
    Session s(longDocument(600));
    const auto middle = s.editor.document.paragraphs.size() / 2;
    const auto steps = s.edit([&](Editor &e) {
        caret(e, middle);
        e.replace(u"y");
    });
    EXPECT_LT(steps, 10u);
    EXPECT_GT(steps, 0u);
    // New stamps only for the edited page and, at most, the page where pagination converged.
    EXPECT_GE(s.reusedPages + 2, s.layout.pageCount);
    // A line more in one paragraph shifts the paragraphs after it until a page boundary
    // absorbs the difference, then converges. Whether a natural page end absorbs one line
    // depends on the font's exact line height (with some fonts this periodic document's
    // pages never do, even with lines kept together), so pages start at explicit breaks:
    // every 4 paragraphs (at most 16 lines) fit on a page, and the next break absorbs it.
    s.edit([&](Editor &e) {
        for (std::size_t n = 0; n < e.document.paragraphs.size(); n += 4) {
            caret(e, n);
            e.formatParagraph([](auto &p) { p.pageBreakBefore = true; });
        }
    });
    const auto grown = s.edit([&](Editor &e) {
        caret(e, middle);
        e.replace(u"a longer insertion that certainly needs at least one more line to fit ");
    });
    EXPECT_LT(grown, s.editor.document.paragraphs.size() / 3);
}
TEST(IncrementalLayout, ParagraphInsertionAndDeletionShiftTheReusedTail) {
    Session s(longDocument(300));
    const auto middle = s.editor.document.paragraphs.size() / 2;
    s.edit([&](Editor &e) {
        caret(e, middle, 4);
        e.insertParagraphBreak();
    });
    s.edit([&](Editor &e) {
        e.selection = {{middle - 3, 2}, {middle + 4, 1}};
        e.eraseBackward();
    });
    s.edit([](Editor &e) { e.undo(); });
    s.edit([](Editor &e) { e.undo(); });
    s.edit([](Editor &e) { e.redo(); });
    s.edit([&](Editor &e) {
        caret(e, 10);
        e.insertPageBreak();
    });
}
TEST(IncrementalLayout, KeepsWidowControlListsAndHeadingsMatchFullLayout) {
    Session s(longDocument(250));
    s.edit([](Editor &e) {
        e.selection = {{0, 0}, {e.document.paragraphs.size() - 1, 0}};
        e.formatParagraph([](ParagraphFormat &p) { p.widowControl = true; });
    });
    for (std::size_t at = 5; at < 240; at += 23)
        s.edit([&](Editor &e) {
            caret(e, at);
            e.applyPreset(ParagraphPreset::Heading1);
            e.formatParagraph([](ParagraphFormat &p) { p.keepWithNext = true; });
        });
    s.edit([](Editor &e) {
        e.selection = {{60, 0}, {75, 0}};
        e.formatParagraph([](ParagraphFormat &p) {
            p.list = ListKind::Decimal;
            p.keepLines = true;
        });
    });
    for (const auto at : {std::size_t{4}, std::size_t{61}, std::size_t{120}, std::size_t{246}})
        s.edit([&](Editor &e) {
            caret(e, at);
            e.replace(u"words added to change how this paragraph and its neighbours paginate ");
        });
}
TEST(IncrementalLayout, ContextualAndCharacterSpacingMatchFullLayout) {
    Session s(longDocument(150));
    s.edit([](Editor &e) {
        e.selection = {{0, 0}, {e.document.paragraphs.size() - 1, 0}};
        e.formatParagraph([](ParagraphFormat &p) {
            p.contextualSpacing = true;
            p.spaceBefore = 12;
            p.spaceAfter = 18;
        });
    });
    for (std::size_t at = 3; at < 145; at += 17)
        s.edit([&](Editor &e) {
            caret(e, at);
            e.applyPreset(ParagraphPreset::Heading1);
        });
    s.edit([](Editor &e) {
        caret(e, 20);
        e.applyPreset(ParagraphPreset::Normal);
    });
    s.edit([](Editor &e) {
        caret(e, 50);
        e.formatParagraph([](ParagraphFormat &p) { p.contextualSpacing = false; });
    });
    s.edit([](Editor &e) {
        e.selection = {{10, 0}, {12, 5}};
        e.format([](CharacterStyle &c) { c.spacing = 3; });
    });
}
TEST(IncrementalLayout, ListLevelsAndDefinitionsMatchFullLayout) {
    Session s(longDocument(150));
    s.edit([](Editor &e) {
        e.selection = {{10, 0}, {60, 0}};
        e.formatParagraph([](ParagraphFormat &p) { p.list = ListKind::Decimal; });
    });
    for (std::size_t at = 12; at < 60; at += 5)
        s.edit([&](Editor &e) {
            caret(e, at);
            e.formatParagraph([](ParagraphFormat &p) {
                p.listLevel = 1;
                p.indentLeft = 36;
            });
        });
    // Breaking the list early renumbers everything after it.
    s.edit([](Editor &e) {
        caret(e, 15);
        e.formatParagraph([](ParagraphFormat &p) { p.list = ListKind::None; });
    });
    s.edit([](Editor &e) {
        ListDefinition list{e.document.allocateId(), {}};
        list.levels[0] = {NumberFormat::UpperRoman, u"Part %1 -", 1};
        e.document.lists.push_back(list);
        e.selection = {{30, 0}, {70, 0}};
        e.formatParagraph([&](ParagraphFormat &p) {
            p.list = ListKind::Decimal;
            p.listId = list.id;
        });
    });
    s.edit([](Editor &e) {
        caret(e, 31);
        e.replace(u"text that changes the line breaks of this numbered paragraph ");
    });
}
TEST(IncrementalLayout, FootnotesEndnotesAndHeadersMatchFullLayout) {
    Session s(longDocument(200));
    s.edit([](Editor &e) {
        auto page = e.document.page;
        page.header.center = u"Page {PAGE} of {NUMPAGES}";
        page.footer.right = u"Draft";
        e.setPage(page);
    });
    std::vector<std::uint64_t> notes;
    for (std::size_t at = 3; at < 190; at += 31)
        s.edit([&](Editor &e) {
            caret(e, at, 2);
            notes.push_back(e.insertFootnote(u"A footnote long enough to take two lines at the "
                                             u"bottom of the page where it is referenced."));
        });
    s.edit([](Editor &e) {
        caret(e, 150, 1);
        e.insertFootnote(u"An endnote.", true);
    });
    s.edit([&](Editor &e) { e.setFootnoteText(notes[2], u"Shorter."); });
    for (const auto at : {std::size_t{1}, std::size_t{95}, std::size_t{180}})
        s.edit([&](Editor &e) {
            caret(e, at);
            e.replace(u"text that moves the following references onto other lines and pages ");
        });
}
TEST(IncrementalLayout, TablesSectionsAndColumnsMatchFullLayout) {
    Session s(longDocument(180));
    s.edit([](Editor &e) {
        caret(e, 40);
        e.insertTable(4, 3);
    });
    s.edit([](Editor &e) {
        caret(e, 90);
        e.insertSectionBreak(true);
    });
    s.edit([](Editor &e) {
        caret(e, 100);
        auto page = e.sectionPage();
        page.columns = 2;
        e.setPage(page);
    });
    s.edit([](Editor &e) {
        caret(e, 130);
        e.insertSectionBreak(false);
    });
    s.edit([](Editor &e) {
        caret(e, 150);
        auto page = e.sectionPage();
        std::swap(page.width, page.height);
        e.setPage(page);
    });
    for (const auto at : {std::size_t{2}, std::size_t{41}, std::size_t{95}, std::size_t{140}})
        s.edit([&](Editor &e) {
            caret(e, at);
            e.replace(u"inserted words inside a table cell, a column or a landscape section ");
        });
}
TEST(IncrementalLayout, SplitRowsAndRepeatedHeadersMatchFreshComposition) {
    Editor e;
    e.document.page = PageStyle::uniform(300, 200, 20);
    e.replace(u"Before\nTable follows");
    e.selection = {{1, 0}, {1, 0}};
    e.insertTable(15, 2);
    e.document.tables[0].headerRows = 2;
    Session s(std::move(e));
    s.edit([](Editor &editor) {
        editor.selection = {{5, 0}, {5, 0}};
        editor.replace(std::u16string(600, u'W'));
    });
    s.edit([](Editor &editor) {
        editor.selection = {{1, 0}, {1, 0}};
        editor.replace(u"Updated header");
    });
    s.edit([](Editor &editor) {
        editor.selection = {{0, 0}, {0, 0}};
        editor.replace(u"Inserted\n");
    });
    s.edit([](Editor &editor) { editor.undo(); });
    s.edit([](Editor &editor) { editor.redo(); });
}

TEST(IncrementalLayout, RandomEditsMatchFullLayout) {
    Session s(longDocument(220));
    s.edit([](Editor &e) {
        caret(e, 30, 1);
        e.insertFootnote(u"Random footnote.");
        caret(e, 70);
        e.insertTable(2, 2);
        caret(e, 120);
        e.formatParagraph([](ParagraphFormat &p) { p.keepWithNext = true; });
    });
    std::mt19937 random(20261123);
    for (int round = 0; round < 150; ++round) {
        SCOPED_TRACE(round);
        s.edit([&](Editor &e) {
            const auto paragraph = random() % e.document.paragraphs.size();
            const auto length = e.document.paragraphs[paragraph].text().size();
            caret(e, paragraph, length ? random() % (length + 1) : 0);
            switch (random() % 6) {
            case 0:
                e.insertParagraphBreak();
                break;
            case 1:
                e.eraseBackward();
                break;
            case 2:
                e.undo();
                break;
            case 3:
                e.formatParagraph([&](ParagraphFormat &p) { p.spaceAfter = random() % 30; });
                break;
            default:
                e.replace(sentence(random() % 40) + u" ");
            }
        });
        if (HasFatalFailure())
            return;
    }
}
TEST(IncrementalLayout, ForeignOrStaleLayoutFallsBackToFullComposition) {
    Session s(longDocument(50));
    LayoutEngine other(sharedShaper());
    auto foreign = other.compose(s.editor.document);
    s.editor.selection = {{20, 0}, {20, 0}};
    s.editor.replace(u"z");
    const auto layout = s.engine.compose(s.editor.document, std::move(foreign));
    EXPECT_EQ(layout.composedParagraphs, s.editor.document.paragraphs.size());
    LayoutEngine oracle(sharedShaper());
    expectSame(layout, oracle.compose(s.editor.document));
}
TEST(IncrementalLayout, OverlappedSpacingChangesMatchFreshComposition) {
    Session s(longDocument(60));
    s.edit([&](Editor &e) {
        e.selection = {{0, 0}, {59, 0}};
        e.formatParagraph([](auto &p) { p.spaceBefore = 12; p.spaceAfter = 8; });
    });
    for (const auto at : {0u, 10u, 30u}) {
        s.edit([&](Editor &e) {
            caret(e, at);
            e.formatParagraph([](auto &p) { p.spaceAfter = 20; });
        });
        s.edit([&](Editor &e) { e.undo(); });
    }
}

TEST(IncrementalLayout, CellSpacingChangesAndUndoMatchFreshComposition) {
    Editor e;
    e.insertTable(20, 2);
    e.replace(u"Alpha\nBravo\nCharlie");
    Session s(std::move(e));
    for (const auto at : {0u, 1u, 2u, 20u}) {
        s.edit([&](Editor &editor) {
            caret(editor, at);
            editor.formatParagraph([](auto &p) { p.spaceBefore = 12; p.spaceAfter = 20; });
        });
        s.edit([&](Editor &editor) { editor.undo(); });
    }
}

TEST(IncrementalLayout, TableGeometryChangesMatchFreshComposition) {
    Editor e;
    e.insertTable(20, 2);
    e.replace(u"Alpha\nBravo\nCharlie");
    Session s(std::move(e));
    s.edit([](Editor &editor) { editor.setCellPadding({0, 12, 8, 18}); });
    s.edit([](Editor &editor) { editor.setRowHeight({RowHeightRule::Exact, 25}); });
    s.edit([](Editor &editor) { editor.setCellVerticalAlignment(CellVerticalAlignment::Bottom); });
    for (int i = 0; i < 3; ++i)
        s.edit([](Editor &editor) { editor.undo(); });
}
namespace {
// Body lines, cells, note lines and note rules on the first `pages` pages of `partial`
// match those of the full layout `full`. Header and footer lines are left out: an
// incomplete composition does not yet know the page count they may show.
void expectSamePages(const Layout &partial, const Layout &full, std::size_t pages) {
    auto before = [&](const auto &items) {
        std::size_t n = 0;
        while (n < items.size() && items[n].page < pages)
            ++n;
        return n;
    };
    const auto lines = before(full.lines);
    ASSERT_GE(partial.lines.size(), lines);
    EXPECT_EQ(before(partial.lines), lines);
    for (std::size_t i = 0; i < lines; ++i)
        expectSameLine(partial.lines[i], full.lines[i], "line", i);
    const auto cells = before(full.cells);
    ASSERT_EQ(before(partial.cells), cells);
    for (std::size_t i = 0; i < cells; ++i) {
        EXPECT_DOUBLE_EQ(partial.cells[i].y, full.cells[i].y) << "cell " << i;
        EXPECT_DOUBLE_EQ(partial.cells[i].height, full.cells[i].height) << "cell " << i;
    }
    auto notes = [&](const Layout &layout) {
        std::vector<const Line *> found;
        for (const auto &line : layout.furniture)
            if (line.page < pages && line.paragraph != noBox)
                found.push_back(&line);
        return found;
    };
    const auto a = notes(partial), b = notes(full);
    ASSERT_EQ(a.size(), b.size());
    for (std::size_t i = 0; i < a.size(); ++i)
        expectSameLine(*a[i], *b[i], "note", i);
    for (std::size_t page = 0; page < pages; ++page)
        EXPECT_EQ(partial.pageStyle(page), full.pageStyle(page)) << "page " << page;
}
Editor annotatedLongDocument(std::size_t paragraphs) {
    auto editor = longDocument(paragraphs);
    caret(editor, 40, 2);
    editor.insertFootnote(u"An early footnote.");
    caret(editor, paragraphs / 3);
    editor.insertTable(30, 2);
    editor.setTableHeaderRows(1);
    caret(editor, paragraphs / 2, 3);
    editor.insertFootnote(u"A footnote in the middle.");
    caret(editor, paragraphs * 2 / 3);
    editor.insertSectionBreak(false);
    auto page = editor.sectionPage();
    page.footer.center = u"{PAGE} of {NUMPAGES}";
    editor.setPage(page);
    return editor;
}
} // namespace
TEST(ProgressiveLayout, LimitedCompositionsContinueToTheFullLayout) {
    const auto editor = annotatedLongDocument(1200);
    LayoutEngine oracle(sharedShaper());
    const auto full = oracle.compose(editor.document);
    ASSERT_GT(full.pageCount, 40u);
    LayoutEngine engine(sharedShaper());
    auto layout = engine.compose(editor.document, ComposeLimit{3});
    EXPECT_FALSE(layout.complete);
    EXPECT_GE(layout.completePages, 3u);
    EXPECT_LT(layout.completePages, 6u);
    expectSamePages(layout, full, layout.completePages);
    std::size_t slices = 1;
    while (!layout.complete) {
        const auto before = layout.completePages;
        const auto stamps = layout.pageStamps;
        layout = engine.compose(editor.document, std::move(layout), ComposeLimit{before + 7});
        ASSERT_GT(layout.completePages, before);
        if (!layout.complete) {
            expectSamePages(layout, full, layout.completePages);
            // Pages finished earlier are not drawn again while more are added.
            for (std::size_t page = 0; page < before; ++page)
                EXPECT_EQ(layout.pageStamps[page], stamps[page]) << "page " << page;
        }
        ASSERT_LT(++slices, 100u);
    }
    EXPECT_GT(slices, 5u);
    EXPECT_EQ(layout.completePages, layout.pageCount);
    expectSame(layout, full);
}
TEST(ProgressiveLayout, EditsAndStopsWhileIncompleteStillReachTheFullLayout) {
    auto editor = annotatedLongDocument(900);
    LayoutEngine engine(sharedShaper());
    // A predicate (a time budget or a revision check in the application) ends the
    // composition at the first paragraph boundary it allows.
    int calls = 0;
    auto layout = engine.compose(editor.document, ComposeLimit{0, [&] { return ++calls >= 40; }});
    EXPECT_FALSE(layout.complete);
    EXPECT_EQ(calls, 40);
    const auto stoppedAt = layout.completePages;
    // Edits before the stop, after it and across it, each composed only a little further.
    caret(editor, 5);
    editor.replace(u"an early edit long enough to need another line in this paragraph ");
    layout = engine.compose(editor.document, std::move(layout), ComposeLimit{2});
    EXPECT_FALSE(layout.complete);
    caret(editor, 800);
    editor.replace(u"late ");
    layout = engine.compose(editor.document, std::move(layout), ComposeLimit{stoppedAt + 3});
    editor.selection = {{10, 0}, {60, 0}};
    editor.eraseBackward();
    layout = engine.compose(editor.document, std::move(layout), ComposeLimit{4});
    LayoutEngine oracle(sharedShaper());
    const auto full = oracle.compose(editor.document);
    expectSamePages(layout, full, layout.completePages);
    // Without a limit the composition finishes, equal to a fresh full composition.
    layout = engine.compose(editor.document, std::move(layout));
    EXPECT_TRUE(layout.complete);
    expectSame(layout, full);
    // A complete layout recomposed with a limit stays complete when it converges.
    caret(editor, 400);
    editor.replace(u"z");
    layout = engine.compose(editor.document, std::move(layout), ComposeLimit{1});
    EXPECT_TRUE(layout.complete);
    expectSame(layout, oracle.compose(editor.document));
}
TEST(LayoutResources, MeasurementCacheStaysWithinItsBudgetAndLayoutIsUnchanged) {
    auto editor = annotatedLongDocument(1200);
    LayoutEngine unbounded(sharedShaper());
    const auto full = unbounded.compose(editor.document);
    const auto everything = unbounded.measurementBytes();
    constexpr std::size_t budget = 256 * 1024;
    ASSERT_GT(everything, 8 * budget);
    LayoutEngine bounded(sharedShaper(), budget);
    auto layout = bounded.compose(editor.document);
    EXPECT_LE(bounded.measurementBytes(), budget);
    expectSame(layout, full);
    // Edits early and late recompose from measurements that may have been dropped.
    for (const auto at : {std::size_t{3}, std::size_t{1100}}) {
        caret(editor, at);
        editor.replace(u"words that make this paragraph longer than it was before ");
        layout = bounded.compose(editor.document, std::move(layout));
        EXPECT_LE(bounded.measurementBytes(), budget);
        LayoutEngine oracle(sharedShaper());
        expectSame(layout, oracle.compose(editor.document));
    }
    // A zero budget keeps nothing and still composes the same layout.
    LayoutEngine none(sharedShaper(), 0);
    expectSame(none.compose(editor.document), bounded.compose(editor.document));
    EXPECT_EQ(none.measurementBytes(), 0u);
    // Clearing forgets every measurement.
    unbounded.clear();
    EXPECT_EQ(unbounded.measurementBytes(), 0u);
}
// Typing into one paragraph takes a shorter path that splices the paragraph's inputs into
// the previous composition's instead of rebuilding them for the whole document. Plain edits
// right beside every structure whose inputs depend on neighbours (tables, lists, section
// breaks, contextual spacing, notes) must still give the full layout.
TEST(IncrementalLayout, PlainEditsBesideStructuresMatchFullLayout) {
    auto editor = longDocument(160);
    caret(editor, 20);
    editor.insertTable(3, 2);
    editor.setTableHeaderRows(1);
    editor.selection = {{50, 0}, {58, 0}};
    editor.formatParagraph([](ParagraphFormat &p) { p.list = ListKind::Decimal; });
    caret(editor, 80);
    editor.insertSectionBreak(false);
    editor.selection = {{100, 0}, {106, 0}};
    editor.formatParagraph([](ParagraphFormat &p) {
        p.contextualSpacing = true;
        p.spaceBefore = 10;
        p.spaceAfter = 14;
    });
    caret(editor, 120, 2);
    editor.insertFootnote(u"A footnote.");
    Session s(std::move(editor));
    for (const std::size_t around : {20u, 27u, 50u, 58u, 80u, 100u, 106u, 120u})
        for (std::size_t at = around - 1; at <= around + 1; ++at) {
            SCOPED_TRACE(at);
            s.edit([&](Editor &e) {
                caret(e, at);
                e.replace(u"plain words typed here ");
            });
            s.edit([&](Editor &e) {
                caret(e, at, 2);
                e.eraseForward();
            });
            if (HasFatalFailure())
                return;
        }
    // Splitting and joining paragraphs changes the span's size; the splice handles that too.
    for (const std::size_t at : {19u, 49u, 59u, 101u}) {
        s.edit([&](Editor &e) {
            caret(e, at, 3);
            e.insertParagraphBreak();
        });
        s.edit([&](Editor &e) {
            caret(e, at + 1);
            e.eraseBackward();
        });
    }
    s.edit([](Editor &e) { e.undo(); });
    s.edit([](Editor &e) { e.redo(); });
}
TEST(IncrementalLayout, PlainEditsInADocumentWithAFloatingPictureMatchFullLayout) {
    std::ifstream file(std::filesystem::path(__FILE__).parent_path().parent_path() /
                           "fixtures/red-blue.png",
                       std::ios::binary);
    std::string png((std::istreambuf_iterator<char>(file)), {});
    ASSERT_FALSE(png.empty());
    auto editor = longDocument(120);
    caret(editor, 60);
    editor.insertImage(std::make_shared<const ImageResource>(ImageResource{4, 2, png}), 80, 60,
                       "float");
    editor.selection = {{60, 0}, {60, 1}};
    FloatingImage placement;
    placement.x = 20;
    placement.wrap = ImageWrap::Square;
    editor.setImagePlacement(placement);
    Session s(std::move(editor));
    ASSERT_EQ(s.layout.floatingImages.size(), 1u);
    for (const std::size_t at : {3u, 59u, 60u, 61u, 110u})
        s.edit([&](Editor &e) {
            caret(e, at, at == 60 ? 1 : 0);
            e.replace(u"words that wrap around or below the picture ");
        });
    s.edit([](Editor &e) {
        e.selection = {{60, 0}, {60, 1}};
        e.setImagePlacement(std::nullopt);
    });
    EXPECT_TRUE(s.layout.floatingImages.empty());
    s.edit([](Editor &e) {
        caret(e, 61);
        e.replace(u"typing after the picture became inline ");
    });
}
// The caret is found by binary search over body lines; it must agree with a scan of every
// line, including in table cells, repeated header rows and rows split across pages.
TEST(LayoutCaret, MatchesAScanOfEveryLine) {
    Editor editor;
    editor.document.page = PageStyle::uniform(300, 220, 20);
    editor.replace(sentence(3) + u"\n" + sentence(17) + u"\nTable follows");
    caret(editor, 2);
    editor.insertTable(12, 2);
    editor.setTableHeaderRows(1);
    caret(editor, 6);
    editor.replace(std::u16string(500, u'W'));
    const auto last = editor.document.paragraphs.size() - 1;
    caret(editor, last);
    editor.replace(u"\n" + sentence(29) + u"\n" + sentence(11));
    LayoutEngine engine(sharedShaper());
    const auto layout = engine.compose(editor.document);
    ASSERT_GT(layout.pageCount, 2u);
    ASSERT_TRUE(std::any_of(layout.cells.begin(), layout.cells.end(),
                            [](const auto &cell) { return cell.repeatedHeader; }));
    auto scan = [&](Position position) {
        const Line *match = nullptr;
        for (const auto &line : layout.lines) {
            if (line.box != noBox && layout.cells[line.box].repeatedHeader)
                continue;
            if (line.paragraph == position.paragraph && position.offset >= line.start &&
                position.offset <= line.end)
                match = &line;
            if (match && position.offset < line.end)
                break;
        }
        return match;
    };
    std::size_t checked = 0;
    for (std::size_t paragraph = 0; paragraph < editor.document.paragraphs.size(); ++paragraph)
        for (std::size_t offset = 0;
             offset <= editor.document.paragraphs[paragraph].text().size(); ++offset) {
            SCOPED_TRACE(testing::Message() << paragraph << ':' << offset);
            const auto *line = scan({paragraph, offset});
            ASSERT_NE(line, nullptr);
            const auto caret = layout.caret({paragraph, offset});
            EXPECT_EQ(caret.page, line->page);
            EXPECT_DOUBLE_EQ(caret.y, line->baseline - line->shaped.ascent);
            ++checked;
        }
    EXPECT_GT(checked, 800u);
}
