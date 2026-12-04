#include "core/formats/content_controls.hpp"

#include <algorithm>
#include <cstring>
#include <functional>
#include <sstream>
#include <vector>

namespace wf {
namespace {
constexpr const char *wordMain = "http://schemas.openxmlformats.org/wordprocessingml/2006/main";
constexpr const char *wordStrict = "http://purl.oclc.org/ooxml/wordprocessingml/main";

std::string localName(const char *name) {
    const char *colon = std::strchr(name, ':');
    return colon ? colon + 1 : name;
}
std::string prefixOf(const char *name) {
    const char *colon = std::strchr(name, ':');
    return colon ? std::string(name, colon) : std::string();
}
std::string uriOf(pugi::xml_node node, const std::string &prefix) {
    const auto key = prefix.empty() ? std::string("xmlns") : "xmlns:" + prefix;
    for (; node; node = node.parent())
        if (auto a = node.attribute(key.c_str()))
            return a.value();
    return {};
}
bool word(pugi::xml_node node) {
    const auto uri = uriOf(node, prefixOf(node.name()));
    return uri == wordMain || uri == wordStrict;
}
bool word2010(pugi::xml_node node) { return uriOf(node, prefixOf(node.name())) == word2010Ns; }
bool isWord(pugi::xml_node node, const char *name) {
    return node.type() == pugi::node_element && localName(node.name()) == name && word(node);
}
pugi::xml_node wordChild(pugi::xml_node node, const char *name) {
    for (auto item : node.children())
        if (isWord(item, name))
            return item;
    return {};
}
// An attribute by local name in the element's own namespace family (w: or w14:).
std::string attribute(pugi::xml_node node, const char *name) {
    for (auto a : node.attributes())
        if (localName(a.name()) == name && std::strncmp(a.name(), "xmlns", 5) != 0)
            return a.value();
    return {};
}
std::string value(pugi::xml_node node) { return attribute(node, "val"); }

// The type elements Wordforge writes itself.
bool ownType(pugi::xml_node node) {
    if (word2010(node))
        return localName(node.name()) == "checkbox";
    if (!word(node))
        return false;
    static const char *names[] = {"alias", "tag", "lock", "showingPlcHdr", "dropDownList", "comboBox",
                                  "date", "text", "richText"};
    const auto name = localName(node.name());
    return std::any_of(std::begin(names), std::end(names), [&](const char *n) { return name == n; });
}
// Where a w:sdtPr child goes (CT_SdtPr's order); extensions last.
int rank(pugi::xml_node node) {
    if (!word(node))
        return 100;
    static const char *order[] = {"rPr",  "alias", "tag",   "id",       "lock",     "placeholder",
                                  "temporary", "showingPlcHdr", "dataBinding", "label", "tabIndex"};
    const auto name = localName(node.name());
    for (int i = 0; i < static_cast<int>(std::size(order)); ++i)
        if (name == order[i])
            return i;
    return 50; // the type element
}
} // namespace

ContentControl readContentControl(pugi::xml_node sdtPr) {
    ContentControl control;
    control.kind = ContentControlKind::RichText; // Word's default when no type is given
    bool other = false;
    for (auto item : sdtPr.children()) {
        if (item.type() != pugi::node_element)
            continue;
        const auto name = localName(item.name());
        if (word2010(item) && name == "checkbox") {
            control.kind = ContentControlKind::CheckBox;
            for (auto part : item.children())
                if (localName(part.name()) == "checked") {
                    const auto v = value(part);
                    control.checked = v == "1" || v == "true" || v == "on";
                }
            continue;
        }
        if (!word(item))
            continue;
        if (name == "alias")
            control.title = value(item);
        else if (name == "tag")
            control.tag = value(item);
        else if (name == "lock") {
            const auto v = value(item);
            control.lockControl = v == "sdtLocked" || v == "sdtContentLocked";
            control.lockContents = v == "contentLocked" || v == "sdtContentLocked";
        } else if (name == "showingPlcHdr") {
            const auto v = value(item);
            control.placeholder = v.empty() || v == "1" || v == "true" || v == "on";
        } else if (name == "text")
            control.kind = ContentControlKind::PlainText;
        else if (name == "richText")
            control.kind = ContentControlKind::RichText;
        else if (name == "dropDownList" || name == "comboBox") {
            control.kind = name == "comboBox" ? ContentControlKind::ComboBox : ContentControlKind::DropDownList;
            for (auto entry : item.children())
                if (isWord(entry, "listItem") && control.items.size() < 1000) {
                    ContentControlItem listItem{utf16(attribute(entry, "displayText")), attribute(entry, "value")};
                    control.items.push_back(std::move(listItem));
                }
        } else if (name == "date") {
            control.kind = ContentControlKind::Date;
            const auto full = attribute(item, "fullDate");
            if (full.size() >= 10)
                control.date = full.substr(0, 10);
            if (const auto format = wordChild(item, "dateFormat"))
                control.dateFormat = value(format);
        } else if (name == "equation" || name == "docPartObj" || name == "docPartList" || name == "picture" ||
                   name == "citation" || name == "group" || name == "bibliography")
            other = true;
    }
    if (other)
        control.kind = ContentControlKind::Other;
    // Word's properties with the namespaces they use, to write back.
    pugi::xml_document kept;
    auto copy = kept.append_copy(sdtPr);
    // Only the namespaces its elements and attributes use.
    std::vector<std::string> used;
    std::function<void(pugi::xml_node)> collect = [&](pugi::xml_node node) {
        if (node.type() != pugi::node_element)
            return;
        auto note = [&](const char *name) {
            const auto prefix = prefixOf(name);
            if (prefix != "xmlns" && std::find(used.begin(), used.end(), prefix) == used.end())
                used.push_back(prefix);
        };
        note(node.name());
        for (auto a : node.attributes())
            if (std::strchr(a.name(), ':'))
                note(a.name());
        for (auto child : node.children())
            collect(child);
    };
    collect(sdtPr);
    for (const auto &prefix : used) {
        const auto key = prefix.empty() ? std::string("xmlns") : "xmlns:" + prefix;
        const auto uri = uriOf(sdtPr, prefix);
        if (!uri.empty() && !copy.attribute(key.c_str()))
            copy.append_attribute(key.c_str()) = uri.c_str();
    }
    std::ostringstream out;
    kept.save(out, "", pugi::format_raw | pugi::format_no_declaration);
    if (out.str().size() <= 64 * 1024)
        control.wordProperties = out.str();
    // Values Wordforge cannot keep are dropped rather than refused.
    auto clip = [](std::string &s) {
        if (s.size() > 256)
            s.clear();
        std::replace_if(s.begin(), s.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20; }, ' ');
    };
    clip(control.title);
    clip(control.tag);
    clip(control.dateFormat);
    for (auto &item : control.items) {
        if (item.text.size() > 4096)
            item.text.resize(4096);
        std::replace_if(item.text.begin(), item.text.end(), [](char16_t c) { return c < 0x20 || c == 0x7f || c == 0xfffc; }, u' ');
        if (item.value.size() > 4096)
            item.value.clear();
        std::replace_if(item.value.begin(), item.value.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7f; }, ' ');
    }
    if (control.date.size() != 10)
        control.date.clear();
    try {
        validateContentControl(control);
    } catch (const std::invalid_argument &) {
        control.date.clear();
    }
    return control;
}

void writeContentControl(const ContentControl &control, const std::u16string &text, pugi::xml_node sdt, int id) {
    auto properties = sdt.append_child("w:sdtPr");
    // Kept Word properties, without those written below.
    std::vector<pugi::xml_node> kept;
    pugi::xml_document source;
    pugi::xml_node keptCheckbox, keptDate;
    if (!control.wordProperties.empty() &&
        source.load_buffer(control.wordProperties.data(), control.wordProperties.size(), pugi::parse_default)) {
        const auto root = source.document_element();
        for (auto a : root.attributes()) {
            const std::string name = a.name();
            // Our own w: prefix stays ours; other prefixes keep their source namespaces.
            if (name.rfind("xmlns:", 0) == 0 && name != "xmlns:w" && name != "xmlns:r")
                properties.append_attribute(name.c_str()) = a.value();
        }
        for (auto item : root.children()) {
            if (item.type() != pugi::node_element)
                continue;
            if (word2010(item) && localName(item.name()) == "checkbox")
                keptCheckbox = item;
            else if (word(item) && localName(item.name()) == "date")
                keptDate = item;
            if (!ownType(item))
                kept.push_back(item);
        }
    }
    std::stable_sort(kept.begin(), kept.end(), [](auto a, auto b) { return rank(a) < rank(b); });
    bool hasId = std::any_of(kept.begin(), kept.end(), [](auto n) { return word(n) && localName(n.name()) == "id"; });
    auto copyKept = [&](int from, int to) {
        for (auto item : kept)
            if (rank(item) >= from && rank(item) < to) {
                auto copy = properties.append_copy(item);
                // Copies keep their prefixes; w: maps to Wordforge's own namespace.
                (void)copy;
            }
    };
    auto add = [&](const char *name) { return properties.append_child((std::string("w:") + name).c_str()); };
    auto setValue = [](pugi::xml_node node, const std::string &v) { node.append_attribute("w:val") = v.c_str(); };
    copyKept(0, 1); // rPr
    if (!control.title.empty())
        setValue(add("alias"), control.title);
    if (!control.tag.empty())
        setValue(add("tag"), control.tag);
    copyKept(3, 4); // id
    if (!hasId)
        add("id").append_attribute("w:val") = id;
    if (control.lockControl || control.lockContents)
        setValue(add("lock"), control.lockControl && control.lockContents ? "sdtContentLocked"
                              : control.lockControl                         ? "sdtLocked"
                                                                            : "contentLocked");
    copyKept(5, 7); // placeholder, temporary
    if (control.placeholder)
        add("showingPlcHdr");
    copyKept(8, 50); // data binding, label, tab index
    switch (control.kind) {
    case ContentControlKind::PlainText:
        add("text");
        break;
    case ContentControlKind::DropDownList:
    case ContentControlKind::ComboBox: {
        auto list = add(control.kind == ContentControlKind::ComboBox ? "comboBox" : "dropDownList");
        for (const auto &item : control.items)
            if (item.text == text) {
                list.append_attribute("w:lastValue") = item.value.c_str();
                break;
            }
        for (const auto &item : control.items) {
            auto entry = list.append_child("w:listItem");
            entry.append_attribute("w:displayText") = utf8(item.text).c_str();
            entry.append_attribute("w:value") = item.value.c_str();
        }
        break;
    }
    case ContentControlKind::Date: {
        auto date = add("date");
        if (!control.date.empty())
            date.append_attribute("w:fullDate") = (control.date + "T00:00:00Z").c_str();
        bool format = false;
        if (keptDate)
            for (auto item : keptDate.children()) {
                if (item.type() != pugi::node_element)
                    continue;
                if (word(item) && localName(item.name()) == "dateFormat") {
                    setValue(date.append_child("w:dateFormat"), control.dateFormat);
                    format = true;
                } else
                    date.append_copy(item);
            }
        if (!format) {
            auto f = date.append_child("w:dateFormat");
            setValue(f, control.dateFormat.empty() ? "M/d/yyyy" : control.dateFormat);
            date.prepend_move(f);
            setValue(date.append_child("w:lid"), "en-US");
            setValue(date.append_child("w:storeMappedDataAs"), "dateTime");
            setValue(date.append_child("w:calendar"), "gregorian");
        }
        break;
    }
    default:
        break;
    }
    copyKept(50, 51); // other type elements (building blocks, pictures...)
    copyKept(51, 1000); // extensions
    if (control.kind == ContentControlKind::CheckBox) {
        if (!properties.attribute("xmlns:w14"))
            properties.append_attribute("xmlns:w14") = word2010Ns;
        auto box = properties.append_child("w14:checkbox");
        box.append_child("w14:checked").append_attribute("w14:val") = control.checked ? "1" : "0";
        bool states = false;
        if (keptCheckbox)
            for (auto item : keptCheckbox.children())
                if (item.type() == pugi::node_element && localName(item.name()) != "checked") {
                    // Kept states use the source's w14 prefix: rename to ours.
                    auto copy = box.append_copy(item);
                    copy.set_name(("w14:" + localName(item.name())).c_str());
                    for (auto a : copy.attributes())
                        if (std::strchr(a.name(), ':'))
                            a.set_name(("w14:" + localName(a.name())).c_str());
                    states = true;
                }
        if (!states) {
            auto on = box.append_child("w14:checkedState");
            on.append_attribute("w14:val") = "2612";
            on.append_attribute("w14:font") = "MS Gothic";
            auto off = box.append_child("w14:uncheckedState");
            off.append_attribute("w14:val") = "2610";
            off.append_attribute("w14:font") = "MS Gothic";
        }
    }
}
} // namespace wf
