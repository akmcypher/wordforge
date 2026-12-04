// Content controls, editable regions and the editing restrictions of a protected document.
#include "core/document/document.hpp"

#include <algorithm>
#include <stdexcept>

namespace wf {
namespace {
bool plainUtf8(const std::string &value, std::size_t limit) {
    return value.size() <= limit && std::none_of(value.begin(), value.end(), [](char c) {
               return static_cast<unsigned char>(c) < 0x20 || c == 0x7f;
           });
}
bool plainText(const std::u16string &value, std::size_t limit) {
    return value.size() <= limit &&
           std::none_of(value.begin(), value.end(), [](char16_t c) { return c < 0x20 || c == 0x7f || c == 0xfffc; });
}
std::pair<Position, Position> orderedRange(Selection selection) {
    return {std::min(selection.anchor, selection.focus), std::max(selection.anchor, selection.focus)};
}
template <class Range> std::optional<std::pair<Position, Position>> resolved(const Document &d, const Range &r) {
    const auto start = d.resolve(r.start), end = d.resolve(r.end);
    if (!start || !end)
        return {};
    return std::pair{*start, *end};
}
// The text Word shows in an empty control of each kind.
std::u16string placeholderText(ContentControlKind kind) {
    switch (kind) {
    case ContentControlKind::CheckBox:
        return std::u16string(1, uncheckedBox);
    case ContentControlKind::DropDownList:
    case ContentControlKind::ComboBox:
        return u"Choose an item.";
    case ContentControlKind::Date:
        return u"Click or tap to enter a date.";
    default:
        return u"Click or tap here to enter text.";
    }
}
ContentControl &findControl(Document &document, std::uint64_t id) {
    for (auto &control : document.controls)
        if (control.id == id)
            return control;
    throw std::invalid_argument("Unknown content control");
}
// Whether typing may change the text of a control of this kind (a check box or a drop-down
// list changes only through its own commands).
bool typeable(ContentControlKind kind) {
    return kind != ContentControlKind::CheckBox && kind != ContentControlKind::DropDownList;
}
} // namespace

void validateContentControl(const ContentControl &control) {
    if (static_cast<unsigned>(control.kind) > static_cast<unsigned>(ContentControlKind::Other))
        throw std::invalid_argument("Invalid content control kind");
    if (!plainUtf8(control.title, 256) || !plainUtf8(control.tag, 256))
        throw std::invalid_argument("Content control titles and tags are at most 256 bytes without controls");
    if (control.items.size() > 1000)
        throw std::invalid_argument("A content control has at most 1000 items");
    for (const auto &item : control.items)
        if (!plainText(item.text, 4096) || !plainUtf8(item.value, 4096))
            throw std::invalid_argument("Invalid content control item");
    if (!plainUtf8(control.dateFormat, 256))
        throw std::invalid_argument("Invalid content control date format");
    if (!control.date.empty()) {
        const auto &d = control.date;
        const bool iso = d.size() == 10 && d[4] == '-' && d[7] == '-' &&
                         std::all_of(d.begin(), d.end(), [](char c) { return c == '-' || (c >= '0' && c <= '9'); });
        if (!iso)
            throw std::invalid_argument("A content control date is yyyy-mm-dd");
    }
    if (control.wordProperties.size() > 64 * 1024)
        throw std::invalid_argument("Content control properties are limited to 64 KiB");
}

const ContentControl *Editor::contentControlAt() const {
    const auto [start, end] = orderedRange(selection);
    const ContentControl *best = nullptr;
    std::pair<Position, Position> bestRange;
    for (const auto &control : document.controls) {
        const auto range = resolved(document, control);
        if (!range || range->first > start || range->second < end)
            continue;
        // The innermost: the one starting last (ending first when they start together).
        if (!best || range->first > bestRange.first ||
            (range->first == bestRange.first && range->second < bestRange.second)) {
            best = &control;
            bestRange = *range;
        }
    }
    return best;
}

std::optional<Selection> Editor::contentControlRange(std::uint64_t id) const {
    for (const auto &control : document.controls)
        if (control.id == id) {
            if (const auto range = resolved(document, control))
                return Selection{range->first, range->second};
            return {};
        }
    return {};
}

std::uint64_t Editor::insertContentControl(ContentControlKind kind, bool block) {
    std::uint64_t id = 0;
    auto command = [&](Editor &editor) {
        if (editor.document.controls.size() >= 100000)
            throw std::invalid_argument("Too many content controls");
        auto [start, end] = orderedRange(editor.selection);
        bool placeholder = false;
        if (block) {
            start.offset = 0;
            end.offset = editor.document.paragraphs[end.paragraph].text().size();
        }
        if (start == end || kind == ContentControlKind::CheckBox) {
            editor.selection = {start, end};
            const auto text = placeholderText(kind);
            editor.replace(text);
            end = {start.paragraph, start.offset + text.size()};
            placeholder = kind != ContentControlKind::CheckBox;
        }
        editor.document.nextId = std::max(editor.document.nextId, editor.idHighWater_);
        ContentControl control;
        control.id = id = editor.document.allocateId();
        control.kind = kind;
        control.block = block;
        control.placeholder = placeholder;
        if (kind == ContentControlKind::Date)
            control.dateFormat = "M/d/yyyy";
        control.start = editor.document.anchorAt(start, Affinity::Before);
        control.end = editor.document.anchorAt(end, Affinity::After);
        editor.document.controls.push_back(std::move(control));
        editor.selection = {start, end};
    };
    if (inTransaction_)
        command(*this);
    else
        transact(command);
    return id;
}

void Editor::setContentControlProperties(const ContentControl &changed) {
    validateContentControl(changed);
    auto command = [&](Editor &editor) {
        auto &control = findControl(editor.document, changed.id);
        control.title = changed.title;
        control.tag = changed.tag;
        control.lockContents = changed.lockContents;
        control.lockControl = changed.lockControl;
        control.items = changed.items;
        control.dateFormat = changed.dateFormat;
    };
    if (inTransaction_)
        command(*this);
    else
        transact(command);
}

namespace {
// Replaces a control's whole text, keeping the look of its first character.
void replaceControlText(Editor &editor, std::uint64_t id, const std::u16string &text) {
    const auto range = editor.contentControlRange(id);
    if (!range)
        throw std::invalid_argument("Unknown content control");
    const auto saved = editor.typingStyle;
    editor.typingStyle = editor.document.styleAt(range->anchor);
    editor.selection = *range;
    editor.replace(text);
    editor.typingStyle = saved;
    // The control's start stays where it was; its end follows the new text.
    const Position start = range->anchor;
    editor.selection = {start, {start.paragraph, start.offset + text.size()}};
}
} // namespace

void Editor::setContentControlChecked(std::uint64_t id, bool checked) {
    auto command = [&](Editor &editor) {
        if (findControl(editor.document, id).kind != ContentControlKind::CheckBox)
            throw std::invalid_argument("The content control is not a check box");
        replaceControlText(editor, id, std::u16string(1, checked ? checkedBox : uncheckedBox));
        auto &control = findControl(editor.document, id);
        control.checked = checked;
        control.placeholder = false;
    };
    if (inTransaction_)
        command(*this);
    else
        transact(command);
}

void Editor::chooseContentControlItem(std::uint64_t id, std::size_t index) {
    auto command = [&](Editor &editor) {
        const auto &control = findControl(editor.document, id);
        if (control.kind != ContentControlKind::DropDownList && control.kind != ContentControlKind::ComboBox)
            throw std::invalid_argument("The content control has no items");
        if (index >= control.items.size())
            throw std::out_of_range("No such content control item");
        auto text = control.items[index].text;
        if (text.empty())
            text = utf16(control.items[index].value);
        if (text.empty())
            text = u" ";
        replaceControlText(editor, id, text);
        findControl(editor.document, id).placeholder = false;
    };
    if (inTransaction_)
        command(*this);
    else
        transact(command);
}

void Editor::setContentControlDate(std::uint64_t id, const std::string &date, const std::u16string &text) {
    auto command = [&](Editor &editor) {
        if (findControl(editor.document, id).kind != ContentControlKind::Date)
            throw std::invalid_argument("The content control is not a date");
        if (text.empty())
            throw std::invalid_argument("A date needs its text");
        replaceControlText(editor, id, text);
        auto &control = findControl(editor.document, id);
        control.date = date;
        control.placeholder = false;
        validateContentControl(control);
    };
    if (inTransaction_)
        command(*this);
    else
        transact(command);
}

void Editor::removeContentControl(std::uint64_t id) {
    auto command = [&](Editor &editor) {
        if (!std::erase_if(editor.document.controls, [&](const ContentControl &c) { return c.id == id; }))
            throw std::invalid_argument("Unknown content control");
    };
    if (inTransaction_)
        command(*this);
    else
        transact(command);
}

bool Editor::editable(Position start, Position end) const {
    if (end < start)
        std::swap(start, end);
    const auto mode = document.protection.mode;
    if (mode == ProtectionMode::Comments)
        return false;
    bool insideControl = false;
    for (const auto &control : document.controls) {
        const auto range = resolved(document, control);
        if (!range)
            continue;
        const auto [first, last] = *range;
        const bool inclusive = first <= start && end <= last;
        // A caret on a control's edge is outside it (typing there goes beside it), unless the
        // control is empty.
        const bool occupies = start != end ? inclusive : ((first < start && start < last) || (first == last && first == start));
        const bool usable = !control.lockContents && typeable(control.kind);
        if (occupies && !usable)
            return false;
        if (inclusive && usable)
            insideControl = true;
        const bool covers = start != end && start <= first && last <= end;
        const bool partly = !inclusive && !covers && start < last && first < end;
        if ((covers && control.lockControl) || (partly && (control.lockControl || control.lockContents)))
            return false; // the edit would delete the control or part of its locked text
    }
    if (mode == ProtectionMode::Forms)
        return insideControl;
    if (mode == ProtectionMode::ReadOnly) {
        for (const auto &region : document.editableRegions) {
            if (!region.group || region.editor != "everyone")
                continue; // Wordforge does not know who the reader is
            const auto range = resolved(document, region);
            if (range && range->first <= start && end <= range->second)
                return true;
        }
        return false;
    }
    return true;
}

bool Editor::selectionEditable() const {
    const auto [start, end] = orderedRange(selection);
    return editable(start, end);
}

bool Editor::fillable(std::uint64_t id) const {
    const ContentControl *target = nullptr;
    for (const auto &control : document.controls)
        if (control.id == id)
            target = &control;
    if (!target || target->lockContents)
        return false;
    const auto range = resolved(document, *target);
    if (!range)
        return false;
    for (const auto &control : document.controls) {
        if (&control == target)
            continue;
        const auto around = resolved(document, control);
        if (around && around->first <= range->first && range->second <= around->second &&
            (control.lockContents || !typeable(control.kind)))
            return false;
    }
    switch (document.protection.mode) {
    case ProtectionMode::None:
    case ProtectionMode::TrackedChanges:
    case ProtectionMode::Forms:
        return true;
    case ProtectionMode::ReadOnly:
        for (const auto &region : document.editableRegions)
            if (region.group && region.editor == "everyone")
                if (const auto r = resolved(document, region); r && r->first <= range->first && range->second <= r->second)
                    return true;
        return false;
    default:
        return false;
    }
}

void Editor::setProtection(Protection protection) {
    if (document.protection.password)
        throw std::invalid_argument("The editing restrictions have a password; Wordforge cannot remove it");
    if (static_cast<unsigned>(protection.mode) > static_cast<unsigned>(ProtectionMode::Forms))
        throw std::invalid_argument("Invalid protection mode");
    protection.password = false;
    auto command = [&](Editor &editor) { editor.document.protection = protection; };
    if (inTransaction_)
        command(*this);
    else
        transact(command);
}

std::uint64_t Editor::addEditableRegion() {
    std::uint64_t id = 0;
    auto command = [&](Editor &editor) {
        const auto [start, end] = orderedRange(editor.selection);
        if (start == end)
            throw std::invalid_argument("Select the text everyone may edit");
        if (editor.document.editableRegions.size() >= 100000)
            throw std::invalid_argument("Too many editable regions");
        editor.document.nextId = std::max(editor.document.nextId, editor.idHighWater_);
        id = editor.document.allocateId();
        editor.document.editableRegions.push_back({id, "everyone", true,
                                                   editor.document.anchorAt(start, Affinity::Before),
                                                   editor.document.anchorAt(end, Affinity::After)});
    };
    if (inTransaction_)
        command(*this);
    else
        transact(command);
    return id;
}

void Editor::removeEditableRegion(std::uint64_t id) {
    auto command = [&](Editor &editor) {
        if (!std::erase_if(editor.document.editableRegions, [&](const EditableRegion &r) { return r.id == id; }))
            throw std::invalid_argument("Unknown editable region");
    };
    if (inTransaction_)
        command(*this);
    else
        transact(command);
}

bool Editor::structureEditable() const {
    switch (document.protection.mode) {
    case ProtectionMode::None:
    case ProtectionMode::TrackedChanges:
        return !document.protection.formatting; // formatting restrictions: text only
    case ProtectionMode::ReadOnly:
        return !document.protection.formatting && selectionEditable();
    default:
        return false;
    }
}
} // namespace wf
