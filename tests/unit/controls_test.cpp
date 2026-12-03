// Content controls, editable regions and the editing restrictions of protected documents.
#include "core/document/document.hpp"

#include <gtest/gtest.h>

namespace {
using namespace wf;

std::u16string controlText(const Editor &editor, std::uint64_t id) {
    const auto range = editor.contentControlRange(id);
    if (!range)
        return u"<none>";
    const auto &paragraph = editor.document.paragraphs[range->anchor.paragraph];
    if (range->anchor.paragraph != range->focus.paragraph)
        return u"<several>";
    return paragraph.text().substr(range->anchor.offset, range->focus.offset - range->anchor.offset);
}

TEST(Controls, TypingReplacesPlaceholderTextAndUndoRestoresIt) {
    Editor editor;
    editor.replace(u"Name: ");
    const auto id = editor.insertContentControl(ContentControlKind::PlainText);
    ASSERT_NE(editor.contentControlAt(), nullptr);
    EXPECT_TRUE(editor.contentControlAt()->placeholder);
    EXPECT_EQ(controlText(editor, id), u"Click or tap here to enter text.");
    // A caret anywhere in the placeholder: typing replaces all of it.
    editor.selection = {{0, 9}, {0, 9}};
    editor.replace(u"Ada");
    EXPECT_EQ(editor.document.text(), u"Name: Ada");
    EXPECT_EQ(controlText(editor, id), u"Ada");
    EXPECT_FALSE(editor.document.controls[0].placeholder);
    editor.replace(u" Lovelace");
    EXPECT_EQ(controlText(editor, id), u"Ada Lovelace");
    ASSERT_TRUE(editor.undo());
    ASSERT_TRUE(editor.undo());
    EXPECT_EQ(controlText(editor, id), u"Click or tap here to enter text.");
    EXPECT_TRUE(editor.document.controls[0].placeholder);
}

TEST(Controls, CheckBoxesToggleAndTextTypedBesideThemStaysOutside) {
    Editor editor;
    editor.replace(u"Agree ");
    const auto id = editor.insertContentControl(ContentControlKind::CheckBox);
    EXPECT_EQ(controlText(editor, id), u"☐");
    editor.setContentControlChecked(id, true);
    EXPECT_EQ(controlText(editor, id), u"☒");
    EXPECT_TRUE(editor.document.controls[0].checked);
    // Inside the box, typing is not allowed; on its edges it goes beside it.
    EXPECT_FALSE(editor.editable({0, 6}, {0, 7}));
    EXPECT_TRUE(editor.editable({0, 7}, {0, 7}));
    editor.selection = {{0, 7}, {0, 7}};
    editor.replace(u" yes");
    editor.selection = {{0, 6}, {0, 6}};
    editor.replace(u"[");
    EXPECT_EQ(editor.document.text(), u"Agree [☒ yes");
    EXPECT_EQ(controlText(editor, id), u"☒");
    ASSERT_TRUE(editor.undo());
    ASSERT_TRUE(editor.undo());
    ASSERT_TRUE(editor.undo());
    EXPECT_EQ(controlText(editor, id), u"☐");
}

TEST(Controls, ListsChooseTheirItemsAndLocksRefuseEdits) {
    Editor editor;
    editor.replace(u"Colour: ");
    const auto id = editor.insertContentControl(ContentControlKind::DropDownList);
    auto control = editor.document.controls[0];
    control.title = "Colour";
    control.tag = "colour";
    control.items = {{u"Red", "red"}, {u"Green", "green"}};
    editor.setContentControlProperties(control);
    editor.chooseContentControlItem(id, 1);
    EXPECT_EQ(controlText(editor, id), u"Green");
    EXPECT_EQ(editor.document.controls[0].title, "Colour");
    EXPECT_FALSE(editor.document.controls[0].placeholder);
    EXPECT_THROW(editor.chooseContentControlItem(id, 5), std::out_of_range);
    EXPECT_FALSE(editor.editable({0, 9}, {0, 10})); // typed lists change only by choosing

    Editor locked;
    locked.replace(u"Fixed text here");
    locked.selection = {{0, 6}, {0, 10}};
    const auto fixed = locked.insertContentControl(ContentControlKind::RichText);
    auto lockedControl = locked.document.controls[0];
    lockedControl.lockContents = true;
    lockedControl.lockControl = true;
    locked.setContentControlProperties(lockedControl);
    EXPECT_FALSE(locked.editable({0, 7}, {0, 8}));  // its text
    EXPECT_FALSE(locked.editable({0, 0}, {0, 15})); // deleting it
    EXPECT_FALSE(locked.editable({0, 4}, {0, 8}));  // part of it
    EXPECT_TRUE(locked.editable({0, 0}, {0, 5}));   // beside it
    EXPECT_EQ(controlText(locked, fixed), u"text");
}

TEST(Controls, ProtectionLimitsEditingToRegionsOrControls) {
    Editor editor;
    editor.replace(u"Read only. Anyone edits this. Name: ");
    editor.selection = {{0, 11}, {0, 29}};
    Document document = editor.document;
    document.editableRegions.push_back({document.allocateId(), "everyone", true,
                                        document.anchorAt({0, 11}, Affinity::Before),
                                        document.anchorAt({0, 29}, Affinity::After)});
    document.protection.mode = ProtectionMode::ReadOnly;
    editor.reset(document);
    EXPECT_FALSE(editor.editable({0, 2}, {0, 2}));
    EXPECT_TRUE(editor.editable({0, 12}, {0, 20}));
    EXPECT_FALSE(editor.editable({0, 5}, {0, 15})); // reaches outside the region
    editor.selection = {{0, 12}, {0, 12}};
    EXPECT_TRUE(editor.structureEditable());
    editor.selection = {{0, 2}, {0, 2}};
    EXPECT_FALSE(editor.structureEditable());

    // A region for one named person is not editable: Wordforge does not know the reader.
    document.editableRegions[0].group = false;
    document.editableRegions[0].editor = "someone@example.com";
    editor.reset(document);
    EXPECT_FALSE(editor.editable({0, 12}, {0, 20}));

    // Filling in forms: only inside controls.
    document.editableRegions.clear();
    document.protection.mode = ProtectionMode::None;
    editor.reset(document);
    editor.selection = {{0, 36}, {0, 36}};
    editor.insertContentControl(ContentControlKind::PlainText);
    document = editor.document;
    document.protection.mode = ProtectionMode::Forms;
    editor.reset(document);
    EXPECT_FALSE(editor.editable({0, 2}, {0, 2}));
    EXPECT_TRUE(editor.editable({0, 40}, {0, 40}));
    EXPECT_FALSE(editor.structureEditable());

    document.protection.mode = ProtectionMode::Comments;
    editor.reset(document);
    EXPECT_FALSE(editor.editable({0, 40}, {0, 40}));
}

TEST(Controls, FillingInFollowsProtectionAndRegionsAreUndoable) {
    Editor editor;
    editor.replace(u"Agree ");
    const auto box = editor.insertContentControl(ContentControlKind::CheckBox);
    editor.setProtection({ProtectionMode::Forms, false});
    EXPECT_TRUE(editor.fillable(box));
    editor.setProtection({ProtectionMode::Comments, false});
    EXPECT_FALSE(editor.fillable(box));
    editor.setProtection({ProtectionMode::ReadOnly, false});
    EXPECT_FALSE(editor.fillable(box));
    editor.selection = {{0, 0}, {0, 7}};
    const auto region = editor.addEditableRegion();
    EXPECT_TRUE(editor.fillable(box)); // inside a region everyone may edit
    editor.removeEditableRegion(region);
    EXPECT_FALSE(editor.fillable(box));
    ASSERT_TRUE(editor.undo());
    EXPECT_EQ(editor.document.editableRegions.size(), 1u);
    // A locked box can't be ticked.
    editor.setProtection({});
    auto control = editor.document.controls[0];
    control.lockContents = true;
    editor.setContentControlProperties(control);
    EXPECT_FALSE(editor.fillable(box));
    // A password set in Word can't be removed.
    Document passworded = editor.document;
    passworded.protection = {ProtectionMode::Forms, false, true};
    editor.reset(passworded);
    EXPECT_THROW(editor.setProtection({}), std::invalid_argument);
    // Limited formatting: text only.
    passworded.protection = {ProtectionMode::None, true, false};
    editor.reset(passworded);
    EXPECT_FALSE(editor.structureEditable());
}

TEST(Controls, ControlsMustNestAndHaveValidProperties) {
    Editor editor;
    editor.replace(u"abcdefghij");
    Document document = editor.document;
    auto add = [&](std::size_t from, std::size_t to) {
        ContentControl control;
        control.id = document.allocateId();
        control.start = document.anchorAt({0, from}, Affinity::Before);
        control.end = document.anchorAt({0, to}, Affinity::After);
        document.controls.push_back(control);
    };
    add(0, 6);
    add(2, 4);
    EXPECT_NO_THROW(validateDocument(document));
    add(5, 8);
    EXPECT_THROW(validateDocument(document), std::invalid_argument);
    document.controls.pop_back();
    document.controls[0].title = std::string(300, 'x');
    EXPECT_THROW(validateDocument(document), std::invalid_argument);
    document.controls[0].title.clear();
    document.controls[0].date = "03/12/2026";
    EXPECT_THROW(validateDocument(document), std::invalid_argument);
}
} // namespace
