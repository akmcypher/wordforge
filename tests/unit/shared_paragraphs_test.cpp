#include "core/document/document.hpp"
#include <gtest/gtest.h>
#include <algorithm>
#include <functional>
#include <string>
#include <utility>
using namespace wf;
namespace {
// How many paragraphs of `after` are not shared with `before`: everything between the
// longest shared prefix and the longest shared suffix.
std::size_t unshared(const Document &before, const Document &after) {
    const auto &a = before.paragraphs;
    const auto &b = after.paragraphs;
    std::size_t prefix = 0, suffix = 0;
    while (prefix < a.size() && prefix < b.size() && b.shares(prefix, a, prefix))
        ++prefix;
    while (suffix < a.size() - prefix && suffix < b.size() - prefix &&
           b.shares(b.size() - 1 - suffix, a, a.size() - 1 - suffix))
        ++suffix;
    return b.size() - prefix - suffix;
}
Editor longEditor() {
    Document document;
    document.paragraphs.clear();
    for (int i = 0; i < 300; ++i) {
        Paragraph paragraph(document.allocateId());
        paragraph.runs = {{u"Paragraph number " + std::u16string(1, u'a' + i % 26), {}}};
        document.paragraphs.push_back(std::move(paragraph));
    }
    Editor editor;
    editor.reset(std::move(document));
    editor.selection = {{150, 3}, {150, 3}};
    return editor;
}
} // namespace
TEST(SharedParagraphs, CopiesShareAndAnEditClonesOnlyItsParagraph) {
    ParagraphList list{Paragraph{1}, Paragraph{2}, Paragraph{3}};
    const auto copy = list;
    EXPECT_TRUE(list.shares(1, copy, 1));
    list.edit(1).revision = 7;
    EXPECT_FALSE(list.shares(1, copy, 1));
    EXPECT_TRUE(list.shares(0, copy, 0));
    EXPECT_TRUE(list.shares(2, copy, 2));
    EXPECT_EQ(copy[1].revision, 0u);
    EXPECT_NE(list, copy);
    list.erase(list.begin() + 1);
    list.insert(list.begin() + 1, copy[1]);
    EXPECT_EQ(list, copy);
    list.push_back(Paragraph{4});
    EXPECT_EQ(copy.size(), 3u);
    EXPECT_EQ(std::as_const(list).back().id, 4u);
}
TEST(SharedParagraphs, EditsLeaveTheRestOfTheDocumentShared) {
    struct Case {
        const char *name;
        std::function<void(Editor &)> edit;
        std::size_t allowed;
    };
    const std::vector<Case> cases = {
        {"type", [](Editor &e) { e.replace(u"x"); }, 1},
        {"erase backward", [](Editor &e) { e.eraseBackward(); }, 1},
        {"erase forward", [](Editor &e) { e.eraseForward(); }, 1},
        {"select and type across paragraphs",
         [](Editor &e) {
             e.selection = {{150, 2}, {152, 2}};
             e.replace(u"joined");
         },
         3}, // undo brings back the two joined paragraphs
        {"paragraph break", [](Editor &e) { e.insertParagraphBreak(); }, 2},
        {"page break", [](Editor &e) { e.insertPageBreak(); }, 2},
        {"character format",
         [](Editor &e) {
             e.selection = {{150, 0}, {150, 5}};
             e.format([](auto &s) { s.bold = true; });
         },
         1},
        {"paragraph format", [](Editor &e) { e.formatParagraph([](auto &p) { p.spaceAfter = 4; }); },
         1},
        {"alignment", [](Editor &e) { e.align(Alignment::Center); }, 1},
        {"heading", [](Editor &e) { e.applyPreset(ParagraphPreset::Heading1); }, 1},
        {"link",
         [](Editor &e) {
             e.selection = {{150, 0}, {150, 5}};
             e.setLink("https://example.com");
         },
         1},
        {"bookmark", [](Editor &e) { e.addBookmark("here"); }, 0},
        {"comment", [](Editor &e) { e.addComment(u"note", "Reviewer", ""); }, 0},
        {"footnote", [](Editor &e) { e.insertFootnote(u"note text"); }, 1},
        {"tracked typing",
         [](Editor &e) {
             e.setTrackChanges(true);
             e.replace(u"x");
         },
         1},
        {"table", [](Editor &e) { e.insertTable(2, 2); }, 6},
        {"section break", [](Editor &e) { e.insertSectionBreak(false); }, 2},
        {"page header",
         [](Editor &e) {
             auto page = e.sectionPage();
             page.header.left = u"Header";
             e.setPage(page);
         },
         0},
    };
    for (const auto &test : cases) {
        auto editor = longEditor();
        const auto before = editor.document;
        test.edit(editor);
        EXPECT_LE(unshared(before, editor.document), test.allowed) << test.name;
        const auto edited = editor.document;
        ASSERT_TRUE(editor.undo()) << test.name;
        EXPECT_LE(unshared(edited, editor.document), test.allowed) << test.name << " undo";
        const auto undone = editor.document;
        ASSERT_TRUE(editor.redo()) << test.name;
        EXPECT_LE(unshared(undone, editor.document), test.allowed) << test.name << " redo";
        EXPECT_EQ(editor.document.paragraphs, edited.paragraphs) << test.name;
    }
}
TEST(SharedParagraphs, UndoRestoresContentEvenWhenEditsReachSharedParagraphs) {
    auto editor = longEditor();
    const auto original = editor.document.paragraphs;
    for (int i = 0; i < 20; ++i) {
        editor.selection = {{static_cast<std::size_t>(i * 7), 1}, {static_cast<std::size_t>(i * 7), 1}};
        editor.replace(u"z");
        if (i % 3 == 0)
            editor.insertParagraphBreak();
    }
    while (editor.undo()) {
    }
    EXPECT_EQ(editor.document.paragraphs, original);
}
TEST(SharedParagraphs, DocumentCounterMatchesAFullCountAcrossEdits) {
    auto editor = longEditor();
    DocumentCounter counter;
    EXPECT_EQ(counter.uncounted(editor.document), editor.document.paragraphs.size());
    EXPECT_EQ(counter.count(editor.document), countText(editor.document.text()));
    EXPECT_EQ(counter.uncounted(editor.document), 0u);
    {
        // One edit leaves one paragraph to count again.
        auto edited = editor;
        edited.selection = {{5, 0}, {5, 0}};
        edited.replace(u"x");
        EXPECT_EQ(counter.uncounted(edited.document), 1u);
    }
    std::uint32_t seed = 7;
    auto next = [&](std::size_t bound) {
        seed = seed * 1103515245u + 12345u;
        return static_cast<std::size_t>((seed >> 8) % bound);
    };
    for (int step = 0; step < 200; ++step) {
        const auto paragraph = next(editor.document.paragraphs.size());
        const auto length = editor.document.paragraphs[paragraph].text().size();
        editor.selection = {{paragraph, next(length + 1)}, {paragraph, next(length + 1)}};
        if (editor.selection.anchor > editor.selection.focus)
            std::swap(editor.selection.anchor, editor.selection.focus);
        switch (next(7)) {
        case 0:
            editor.replace(u"two words");
            break;
        case 1:
            editor.replace(u"\nnew paragraph\n");
            break;
        case 2:
            editor.eraseBackward();
            break;
        case 3:
            editor.insertParagraphBreak();
            break;
        case 4:
            editor.undo();
            break;
        case 5:
            editor.redo();
            break;
        default:
            if (paragraph + 3 < editor.document.paragraphs.size()) {
                editor.selection = {{paragraph, 0}, {paragraph + 3, 0}};
                editor.replace(u"");
            }
        }
        ASSERT_EQ(counter.count(editor.document), countText(editor.document.text()))
            << "step " << step;
    }
    Editor other;
    other.replace(u"An unrelated document\nwith two paragraphs");
    EXPECT_EQ(counter.count(other.document), countText(other.document.text()));
}
TEST(SharedParagraphs, ChunkedListMatchesAVectorModel) {
    struct Item {
        std::uint64_t id, revision;
        bool operator==(const Item &) const = default;
    };
    auto contents = [](const ParagraphList &list) {
        std::vector<Item> items;
        for (const auto &paragraph : list)
            items.push_back({paragraph.id, paragraph.revision});
        return items;
    };
    std::uint32_t seed = 11;
    auto next = [&](std::size_t bound) {
        seed = seed * 1103515245u + 12345u;
        return bound ? static_cast<std::size_t>((seed >> 8) % bound) : 0;
    };
    ParagraphList list;
    std::vector<Item> model;
    std::uint64_t id = 1;
    for (int i = 0; i < 2000; ++i) {
        list.push_back(Paragraph{id});
        model.push_back({id++, 0});
    }
    std::vector<std::pair<ParagraphList, std::vector<Item>>> snapshots;
    for (std::uint64_t step = 1; step <= 3000; ++step) {
        const auto previous = list;
        switch (next(6)) {
        case 0: { // insert a block
            const auto at = next(model.size() + 1), count = 1 + next(600);
            std::vector<Paragraph> block;
            for (std::size_t i = 0; i < count; ++i) {
                block.emplace_back(id);
                model.insert(model.begin() + static_cast<std::ptrdiff_t>(at + i), {id++, 0});
            }
            list.insert(list.begin() + static_cast<std::ptrdiff_t>(at), block.begin(), block.end());
            break;
        }
        case 1: { // erase a range
            const auto at = next(model.size()), count = std::min(model.size() - at, 1 + next(700));
            if (count == model.size())
                break;
            list.erase(list.begin() + static_cast<std::ptrdiff_t>(at),
                       list.begin() + static_cast<std::ptrdiff_t>(at + count));
            model.erase(model.begin() + static_cast<std::ptrdiff_t>(at),
                        model.begin() + static_cast<std::ptrdiff_t>(at + count));
            break;
        }
        case 2: { // edit one paragraph
            const auto at = next(model.size());
            list.edit(at).revision = step;
            model[at].revision = step;
            break;
        }
        case 3:
            list.push_back(Paragraph{id});
            model.push_back({id++, 0});
            break;
        case 4:
            if (model.size() > 1) {
                list.pop_back();
                model.pop_back();
            }
            break;
        default:
            if (snapshots.size() < 20)
                snapshots.emplace_back(list, model);
        }
        ASSERT_EQ(list.size(), model.size()) << step;
        const auto probe = next(model.size());
        ASSERT_EQ(list[probe].id, model[probe].id) << step;
        if (step % 100 == 0)
            ASSERT_EQ(contents(list), model) << step;
        // The shared span agrees with a paragraph-by-paragraph comparison.
        std::size_t prefix = 0, suffix = 0;
        while (prefix < list.size() && prefix < previous.size() && list.shares(prefix, previous, prefix))
            ++prefix;
        while (suffix < list.size() - prefix && suffix < previous.size() - prefix &&
               list.shares(list.size() - 1 - suffix, previous, previous.size() - 1 - suffix))
            ++suffix;
        ASSERT_EQ(list.sharedSpan(previous), std::make_pair(prefix, suffix)) << step;
    }
    for (const auto &[copy, items] : snapshots)
        EXPECT_EQ(contents(copy), items);
}
namespace {
Document annotatedDocument() {
    auto editor = longEditor();
    editor.selection = {{40, 0}, {40, 5}};
    editor.addComment(u"far comment", "Reviewer", "");
    editor.selection = {{150, 0}, {150, 5}};
    editor.addComment(u"near comment", "Reviewer", "");
    editor.selection = {{20, 2}, {20, 2}};
    editor.addBookmark("far");
    editor.selection = {{30, 1}, {30, 1}};
    editor.insertFootnote(u"far note");
    editor.selection = {{250, 0}, {250, 0}};
    editor.insertTable(2, 2);
    editor.setTrackChanges(true);
    editor.selection = {{60, 1}, {60, 1}};
    editor.replace(u"tracked");
    editor.setTrackChanges(false);
    auto document = editor.document;
    const auto at = document.paragraphs[10].id, to = document.paragraphs[12].id;
    document.fields.push_back({document.allocateId(), "PAGE", {at, 0, Affinity::Before},
                               {to, 3, Affinity::After}});
    validateDocument(document);
    return document;
}
std::size_t findParagraph(const Document &document, std::uint64_t id) {
    for (std::size_t i = 0; i < document.paragraphs.size(); ++i)
        if (document.paragraphs[i].id == id)
            return i;
    return std::string::npos;
}
} // namespace
TEST(SharedParagraphs, IncrementalValidationAgreesWithAFullCheck) {
    const auto base = annotatedDocument();
    std::size_t cell = 0;
    while (!base.paragraphs[cell].cell)
        ++cell;
    const auto noteParagraph = [&] {
        for (std::size_t i = 0; i < base.paragraphs.size(); ++i)
            for (const auto &run : base.paragraphs[i].runs)
                if (run.note())
                    return i;
        return std::string::npos;
    }();
    ASSERT_NE(noteParagraph, std::string::npos);
    struct Case {
        const char *name;
        std::function<void(Document &)> change;
        bool valid;
    };
    const std::vector<Case> cases = {
        {"type in the middle", [](Document &d) { d.paragraphs.edit(150).runs[0].appendText(u"x"); },
         true},
        {"insert a new paragraph",
         [](Document &d) {
             d.paragraphs.insert(d.paragraphs.begin() + 100, Paragraph{d.allocateId()});
         },
         true},
        {"reuse a distant paragraph's identifier",
         [](Document &d) {
             d.paragraphs.insert(d.paragraphs.begin() + 100, Paragraph{d.paragraphs[5].id});
         },
         false},
        {"reuse a distant paragraph's identifier for a table",
         [](Document &d) { d.tables.front().id = d.paragraphs[5].id; }, false},
        {"remove a footnote referenced elsewhere", [](Document &d) { d.footnotes.clear(); },
         false},
        {"repeat a footnote reference",
         [&](Document &d) {
             for (const auto &run : d.paragraphs[noteParagraph].runs)
                 if (run.note())
                     d.paragraphs.edit(150).runs.push_back(run);
         },
         false},
        {"remove the revision of tracked text", [](Document &d) { d.revisions.clear(); }, false},
        {"break a table with a body paragraph",
         [&](Document &d) {
             d.paragraphs.insert(d.paragraphs.begin() + static_cast<std::ptrdiff_t>(cell + 1),
                                 Paragraph{d.allocateId()});
         },
         false},
        {"remove the paragraphs after a table",
         [&](Document &d) {
             auto after = cell;
             while (d.paragraphs[after].cell)
                 ++after;
             d.paragraphs.erase(d.paragraphs.begin() + static_cast<std::ptrdiff_t>(after),
                                d.paragraphs.end());
         },
         false},
        {"remove a commented paragraph",
         [](Document &d) {
             const auto at = findParagraph(d, d.comments.front().start.paragraphId);
             d.paragraphs.erase(d.paragraphs.begin() + static_cast<std::ptrdiff_t>(at));
         },
         false},
        {"remove a bookmarked paragraph",
         [](Document &d) {
             const auto at = findParagraph(d, d.bookmarks.front().anchor.paragraphId);
             d.paragraphs.erase(d.paragraphs.begin() + static_cast<std::ptrdiff_t>(at));
         },
         false},
        {"reverse a distant comment",
         [](Document &d) { std::swap(d.comments.front().start, d.comments.front().end); }, false},
        {"cross a field",
         [](Document &d) {
             const auto at = d.paragraphs[11].id, to = d.paragraphs[14].id;
             d.fields.push_back({d.allocateId(), "PAGE", {at, 0, Affinity::Before},
                                 {to, 0, Affinity::After}});
         },
         false},
        {"nest a field",
         [](Document &d) {
             const auto at = d.paragraphs[11].id;
             d.fields.push_back({d.allocateId(), "PAGE", {at, 0, Affinity::Before},
                                 {at, 2, Affinity::After}});
         },
         true},
        {"shrink the allocator", [](Document &d) { d.nextId = 3; }, false},
    };
    auto outcome = [](const Document &document, const Document *validated) {
        try {
            validateDocument(document, validated);
            return true;
        } catch (const std::invalid_argument &) {
            return false;
        }
    };
    for (const auto &test : cases) {
        auto document = base;
        test.change(document);
        EXPECT_EQ(outcome(document, nullptr), test.valid) << test.name;
        EXPECT_EQ(outcome(document, &base), test.valid) << test.name << " (incremental)";
    }
}
