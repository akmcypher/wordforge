// Content controls, editable regions and document protection in DOCX and the native format,
// checked against a form Microsoft Word saved and what Word read back from it
// (tests/fixtures/forms-word.word.json, made by tools/fidelity/make-forms-fixture.ps1).
#include "core/formats/docx.hpp"
#include "core/formats/native.hpp"
#include "core/formats/zip_package.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <iterator>

namespace {
using namespace wf;
using Kind = ContentControlKind;

std::string fixture(const char *name) {
    const auto path = std::filesystem::path(__FILE__).parent_path().parent_path() / "fixtures" / name;
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

std::u16string rangeText(const Document &document, Anchor startAnchor, Anchor endAnchor) {
    const auto start = document.resolve(startAnchor), end = document.resolve(endAnchor);
    if (!start || !end)
        return u"<unresolved>";
    std::u16string text;
    for (auto p = start->paragraph; p <= end->paragraph; ++p) {
        const auto &paragraph = document.paragraphs[p].text();
        const auto from = p == start->paragraph ? start->offset : 0;
        const auto to = p == end->paragraph ? end->offset : paragraph.size();
        if (p != start->paragraph)
            text += u'\r';
        text += paragraph.substr(from, to - from);
    }
    return text;
}

// What Word read back from forms-word.docx (forms-word.word.json): kind, title, tag, text,
// placeholder, checked, locks and list items, in document order.
struct WordControl {
    Kind kind;
    const char *title;
    std::u16string text;
    bool placeholder, checked, lockControl;
    std::size_t items;
};
const std::vector<WordControl> wordControls{
    {Kind::PlainText, "Name", u"Click or tap here to enter text.", true, false, false, 0},
    {Kind::CheckBox, "Agree", u"☒", false, true, false, 0},
    {Kind::DropDownList, "Colour", u"Green", false, false, false, 3},
    {Kind::Date, "Date", u"2026-12-03", false, false, false, 0},
    {Kind::ComboBox, "Size", u"Medium", false, false, false, 2},
    {Kind::RichText, "Notes", u"First block paragraph.\rSecond block paragraph.", false, false, true, 0},
};

void expectWordForm(const Document &document) {
    ASSERT_EQ(document.controls.size(), wordControls.size());
    for (std::size_t i = 0; i < wordControls.size(); ++i) {
        SCOPED_TRACE(i);
        const auto &control = document.controls[i];
        const auto &word = wordControls[i];
        EXPECT_EQ(control.kind, word.kind);
        EXPECT_EQ(control.title, word.title);
        std::string tag = word.title;
        tag[0] = static_cast<char>(tag[0] - 'A' + 'a');
        EXPECT_EQ(control.tag, tag);
        EXPECT_EQ(rangeText(document, control.start, control.end), word.text);
        EXPECT_EQ(control.placeholder, word.placeholder);
        EXPECT_EQ(control.checked, word.checked);
        EXPECT_EQ(control.lockControl, word.lockControl);
        EXPECT_FALSE(control.lockContents);
        EXPECT_EQ(control.items.size(), word.items);
    }
    EXPECT_TRUE(document.controls[5].block);
    EXPECT_EQ(document.controls[2].items[1].text, u"Green");
    EXPECT_EQ(document.controls[2].items[1].value, "green");
    EXPECT_EQ(document.controls[3].date, "2026-12-03");
    EXPECT_EQ(document.controls[3].dateFormat, "yyyy-MM-dd");
    // Word protects the form read-only (ProtectionType 3) with an editable range that Word
    // extended over the next paragraph's text.
    EXPECT_EQ(document.protection.mode, ProtectionMode::ReadOnly);
    ASSERT_EQ(document.editableRegions.size(), 1u);
    EXPECT_EQ(document.editableRegions[0].editor, "everyone");
    EXPECT_EQ(rangeText(document, document.editableRegions[0].start, document.editableRegions[0].end),
              u"Comments: anyone may edit this paragraph.\rThe end.");
}

TEST(Forms, ImportsAWordFormWithItsControlsRegionsAndProtection) {
    const auto imported = parseDocx(fixture("forms-word.docx"));
    EXPECT_TRUE(imported.warnings.empty()) << imported.warnings.front();
    expectWordForm(imported.document);
    EXPECT_FALSE(imported.document.docxSource); // nothing unsupported: saved like any document
    // Editing follows Word's protection: the region, not the rest.
    Editor editor;
    editor.reset(imported.document);
    EXPECT_FALSE(editor.editable({0, 3}, {0, 3}));
    const auto region = imported.document.resolve(imported.document.editableRegions[0].start);
    EXPECT_TRUE(editor.editable(*region, *region));
}

TEST(Forms, RoundTripThroughDocxAndTheNativeFormat) {
    const auto original = parseDocx(fixture("forms-word.docx")).document;
    const auto again = parseDocx(serializeDocx(original));
    EXPECT_TRUE(again.warnings.empty());
    expectWordForm(again.document);
    const auto native = parseNative(serializeNative(original));
    EXPECT_EQ(native.controls, original.controls);
    EXPECT_EQ(native.editableRegions, original.editableRegions);
    EXPECT_EQ(native.protection, original.protection);
}

TEST(Forms, FilledInFormsSaveTheirValues) {
    auto document = parseDocx(fixture("forms-word.docx")).document;
    document.protection = {};
    Editor editor;
    editor.reset(document);
    const auto id = [&](std::size_t i) { return editor.document.controls[i].id; };
    editor.selection = *editor.contentControlRange(id(0));
    editor.replace(u"Ada Lovelace");
    editor.setContentControlChecked(id(1), false);
    editor.chooseContentControlItem(id(2), 2);
    editor.setContentControlDate(id(3), "2027-01-15", u"2027-01-15");
    editor.selection = *editor.contentControlRange(id(4));
    editor.replace(u"Large");
    auto filled = editor.document;
    filled.protection.mode = ProtectionMode::Forms;
    const auto bytes = serializeDocx(filled);
    if (const char *out = std::getenv("WORDFORGE_FORMS_EDITED")) {
        std::ofstream file(out, std::ios::binary);
        file << bytes;
    }
    const auto saved = parseDocx(bytes).document;
    ASSERT_EQ(saved.controls.size(), 6u);
    auto text = [&](std::size_t i) { return rangeText(saved, saved.controls[i].start, saved.controls[i].end); };
    EXPECT_EQ(text(0), u"Ada Lovelace");
    EXPECT_FALSE(saved.controls[0].placeholder);
    EXPECT_EQ(text(1), u"☐");
    EXPECT_FALSE(saved.controls[1].checked);
    EXPECT_EQ(text(2), u"Blue");
    EXPECT_EQ(text(3), u"2027-01-15");
    EXPECT_EQ(saved.controls[3].date, "2027-01-15");
    EXPECT_EQ(text(4), u"Large");
    EXPECT_EQ(saved.protection.mode, ProtectionMode::Forms);
    // The list names the chosen item as its last value.
    const auto parts = opc::read(bytes);
    EXPECT_NE(parts.at("word/document.xml").find("w:lastValue=\"blue\""), std::string::npos);
}

TEST(Forms, ControlsInAndAroundTablesRoundTrip) {
    Editor editor;
    editor.replace(u"Before");
    editor.insertParagraphBreak();
    editor.insertTable(1, 2);
    editor.replace(u"cell one");
    editor.insertParagraphBreak();
    editor.replace(u"cell two");
    // A block control around the two paragraphs of the first cell.
    editor.selection = {{1, 0}, {2, 8}};
    editor.insertContentControl(Kind::RichText, true);
    // A block control around the whole table and the paragraph before it.
    const auto last = editor.document.paragraphs.size() - 2; // the table's last paragraph
    editor.selection = {{0, 0}, {last, editor.document.paragraphs[last].text().size()}};
    editor.insertContentControl(Kind::RichText, true);
    const auto original = editor.document;
    const auto saved = parseDocx(serializeDocx(original));
    EXPECT_TRUE(saved.warnings.empty());
    ASSERT_EQ(saved.document.controls.size(), 2u);
    std::vector<std::u16string> texts;
    for (const auto &control : saved.document.controls)
        texts.push_back(rangeText(saved.document, control.start, control.end));
    std::sort(texts.begin(), texts.end());
    std::vector<std::u16string> expected;
    for (const auto &control : original.controls)
        expected.push_back(rangeText(original, control.start, control.end));
    std::sort(expected.begin(), expected.end());
    EXPECT_EQ(texts, expected);
}

TEST(Forms, ProtectionIsWrittenOnlyWhenItChanges) {
    // Word's own settings element is kept while the protection is the same.
    auto document = parseDocx(fixture("forms-word.docx")).document;
    auto settingsOf = [](const std::string &docx) { return opc::read(docx).at("word/settings.xml"); };
    const auto kept = settingsOf(serializeDocx(document));
    EXPECT_NE(kept.find("w:edit=\"readOnly\""), std::string::npos);
    document.protection.mode = ProtectionMode::Forms;
    const auto changed = settingsOf(serializeDocx(document));
    EXPECT_NE(changed.find("w:edit=\"forms\""), std::string::npos);
    EXPECT_EQ(changed.find("readOnly"), std::string::npos);
    EXPECT_EQ(parseDocx(serializeDocx(document)).document.protection.mode, ProtectionMode::Forms);
    document.protection = {};
    EXPECT_EQ(settingsOf(serializeDocx(document)).find("documentProtection"), std::string::npos);

    // A password hash marks the protection as Word's to remove, and is kept.
    auto parts = opc::read(fixture("forms-word.docx"));
    auto &settings = parts.at("word/settings.xml");
    const auto at = settings.find("w:enforcement=\"1\"");
    ASSERT_NE(at, std::string::npos);
    settings.insert(at, "w:cryptAlgorithmSid=\"14\" w:cryptSpinCount=\"100000\" w:hash=\"abc=\" w:salt=\"def=\" ");
    const auto locked = parseDocx(opc::write(parts)).document;
    EXPECT_TRUE(locked.protection.password);
    EXPECT_NE(settingsOf(serializeDocx(locked)).find("w:hash=\"abc=\""), std::string::npos);
    EXPECT_EQ(parseNative(serializeNative(locked)).protection, locked.protection);

    Document fresh;
    fresh.paragraphs.edit(0).runs = {wf::Run(u"protected")};
    fresh.protection.mode = ProtectionMode::Comments;
    EXPECT_EQ(parseDocx(serializeDocx(fresh)).document.protection.mode, ProtectionMode::Comments);
}
} // namespace
