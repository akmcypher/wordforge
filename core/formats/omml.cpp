#include "core/formats/omml.hpp"

#include "core/document/document.hpp"

#include <algorithm>
#include <set>
#include <stdexcept>

namespace wf {
namespace {
std::string localName(const char *name) {
    std::string value(name);
    const auto colon = value.find(':');
    return colon == std::string::npos ? value : value.substr(colon + 1);
}
std::string namespaceUri(pugi::xml_node node, const char *qualified) {
    const std::string name(qualified);
    const auto colon = name.find(':');
    const auto key = colon == std::string::npos ? std::string("xmlns") : "xmlns:" + name.substr(0, colon);
    for (; node; node = node.parent())
        if (auto attribute = node.attribute(key.c_str()))
            return attribute.value();
    return {};
}
pugi::xml_node part(pugi::xml_node node, const char *name) {
    for (auto item : node.children())
        if (isOmml(item, name))
            return item;
    return {};
}
// m:val of a property element, by namespace.
std::string value(pugi::xml_node node) {
    for (auto attribute : node.attributes())
        if (localName(attribute.name()) == "val")
            return attribute.value();
    return {};
}
bool on(pugi::xml_node node) {
    if (!node)
        return false;
    const auto v = value(node);
    return v.empty() || v == "1" || v == "on" || v == "true";
}

MathNode row(std::vector<MathNode> children = {}) {
    MathNode node;
    node.children = std::move(children);
    return node;
}
MathNode leaf(std::u16string text, MathNode::Kind kind = MathNode::Kind::Text) {
    MathNode node;
    node.kind = kind;
    node.text = std::move(text);
    return node;
}
MathNode single(MathNode node) {
    if (node.kind == MathNode::Kind::Row && node.children.size() == 1)
        return std::move(node.children.front());
    return node;
}

class Reader {
  public:
    explicit Reader(std::vector<std::string> &warnings) : warnings_(warnings) {}

    // The content of an argument element (m:e, m:num, m:sub...): its children in order.
    MathNode argument(pugi::xml_node node, unsigned depth) {
        if (depth > 64)
            throw std::runtime_error("Excessively nested DOCX equation");
        std::vector<MathNode> items;
        for (auto item : node.children()) {
            if (item.type() != pugi::node_element)
                continue;
            auto converted = element(item, depth + 1);
            if (converted.kind == MathNode::Kind::Row)
                for (auto &c : converted.children)
                    items.push_back(std::move(c));
            else
                items.push_back(std::move(converted));
        }
        return row(std::move(items));
    }

  private:
    std::vector<std::string> &warnings_;
    std::set<std::string> warned_;
    void simplified(const std::string &what) {
        if (warned_.insert(what).second)
            warnings_.push_back("Equations: " + what + " are simplified to their content.");
    }

    MathNode arg(pugi::xml_node parent, const char *name, unsigned depth) {
        return single(argument(part(parent, name), depth));
    }

    MathNode element(pugi::xml_node item, unsigned depth) {
        if (isOmml(item, "r")) {
            std::u16string text;
            for (auto t : item.children())
                if (isOmml(t, "t"))
                    text += utf16(t.text().get());
            const auto properties = part(item, "rPr");
            const bool upright = on(part(properties, "nor")) || value(part(properties, "sty")) == "p";
            const bool letters = std::ranges::any_of(text, [](char16_t c) {
                return (c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z');
            });
            if (upright && letters && !mathFunctionName(text))
                return leaf(std::move(text), MathNode::Kind::Literal);
            return tokens(text);
        }
        if (isOmml(item, "f")) {
            MathNode node;
            node.kind = MathNode::Kind::Fraction;
            node.children = {arg(item, "num", depth), arg(item, "den", depth)};
            const auto type = value(part(part(item, "fPr"), "type"));
            if (type == "lin" || type == "skw" || type == "noBar")
                simplified("linear, skewed and bar-less fractions");
            return node;
        }
        if (isOmml(item, "sSup") || isOmml(item, "sSub") || isOmml(item, "sSubSup")) {
            MathNode node;
            node.kind = MathNode::Kind::Scripts;
            node.children = {arg(item, "e", depth), arg(item, "sub", depth), arg(item, "sup", depth)};
            return node;
        }
        if (isOmml(item, "sPre")) {
            simplified("scripts before their base");
            MathNode node;
            node.kind = MathNode::Kind::Scripts;
            node.children = {arg(item, "e", depth), arg(item, "sub", depth), arg(item, "sup", depth)};
            return node;
        }
        if (isOmml(item, "rad")) {
            MathNode node;
            node.kind = MathNode::Kind::Radical;
            const bool hidden = on(part(part(item, "radPr"), "degHide"));
            node.children = {arg(item, "e", depth), hidden ? row() : arg(item, "deg", depth)};
            return node;
        }
        if (isOmml(item, "d")) {
            const auto properties = part(item, "dPr");
            const auto character = [&](const char *name, char16_t fallback) -> std::u16string {
                const auto p = part(properties, name);
                if (!p)
                    return {fallback};
                const auto v = utf16(value(p));
                return v.empty() ? std::u16string() : v.substr(0, 1);
            };
            auto open = character("begChr", u'('), close = character("endChr", u')');
            const auto separator = character("sepChr", u'|');
            MathNode body = row();
            bool first = true;
            for (auto e : item.children()) {
                if (!isOmml(e, "e"))
                    continue;
                if (!first && !separator.empty())
                    body.children.push_back(leaf(separator));
                first = false;
                for (auto &c : argument(e, depth + 1).children)
                    body.children.push_back(std::move(c));
            }
            if (open.empty() || close.empty()) {
                // A one-sided bracket: the tree's delimiters are pairs.
                simplified("one-sided brackets");
                std::vector<MathNode> items;
                if (!open.empty())
                    items.push_back(leaf(open));
                for (auto &c : body.children)
                    items.push_back(std::move(c));
                if (!close.empty())
                    items.push_back(leaf(close));
                return row(std::move(items));
            }
            MathNode node;
            node.kind = MathNode::Kind::Delimiter;
            node.text = open + close;
            node.children = {std::move(body)};
            return node;
        }
        if (isOmml(item, "nary")) {
            const auto properties = part(item, "naryPr");
            auto op = utf16(value(part(properties, "chr")));
            if (op.empty())
                op = u"∫";
            MathNode node;
            node.kind = MathNode::Kind::Nary;
            node.text = op.substr(0, 1);
            const bool noSub = on(part(properties, "subHide")), noSup = on(part(properties, "supHide"));
            node.children = {noSub ? row() : arg(item, "sub", depth), noSup ? row() : arg(item, "sup", depth),
                             arg(item, "e", depth)};
            // The tree knows these operators only; others keep their symbol as text.
            static const std::u16string known = u"∑∏∐∫∬∭∮⋃⋂⋁⋀";
            if (known.find(node.text[0]) == std::u16string::npos) {
                simplified("unusual n-ary operators");
                MathNode scripts;
                scripts.kind = MathNode::Kind::Scripts;
                scripts.children = {leaf(node.text), std::move(node.children[0]), std::move(node.children[1])};
                return row({std::move(scripts), std::move(node.children[2])});
            }
            return node;
        }
        if (isOmml(item, "m")) {
            MathNode node;
            node.kind = MathNode::Kind::Matrix;
            std::size_t columns = 0;
            for (auto mr : item.children()) {
                if (!isOmml(mr, "mr"))
                    continue;
                MathNode cells = row();
                for (auto e : mr.children())
                    if (isOmml(e, "e"))
                        cells.children.push_back(single(argument(e, depth + 1)));
                columns = std::max(columns, cells.children.size());
                node.children.push_back(std::move(cells));
            }
            if (node.children.empty() || columns == 0)
                return row();
            for (auto &r : node.children)
                while (r.children.size() < columns)
                    r.children.push_back(row());
            return node;
        }
        if (isOmml(item, "eqArr")) {
            simplified("equation arrays");
            MathNode node;
            node.kind = MathNode::Kind::Matrix;
            for (auto e : item.children())
                if (isOmml(e, "e"))
                    node.children.push_back(row({single(argument(e, depth + 1))}));
            return node.children.empty() ? row() : node;
        }
        if (isOmml(item, "func")) {
            auto name = argument(part(item, "fName"), depth + 1);
            auto body = arg(item, "e", depth);
            // A space keeps "sin" and an unbracketed argument apart.
            if (body.kind != MathNode::Kind::Delimiter)
                name.children.push_back(leaf(u" "));
            name.children.push_back(std::move(body));
            return name;
        }
        if (isOmml(item, "limLow") || isOmml(item, "limUpp")) {
            MathNode node;
            node.kind = MathNode::Kind::Scripts;
            const bool lower = isOmml(item, "limLow");
            node.children = {arg(item, "e", depth), lower ? arg(item, "lim", depth) : row(),
                             lower ? row() : arg(item, "lim", depth)};
            simplified("limits above and below");
            return node;
        }
        if (isOmml(item, "acc") || isOmml(item, "bar") || isOmml(item, "groupChr") || isOmml(item, "box") ||
            isOmml(item, "borderBox") || isOmml(item, "phant")) {
            if (!isOmml(item, "box"))
                simplified("accents, bars, group characters, borders and phantoms");
            return argument(part(item, "e"), depth + 1);
        }
        if (isOmml(item, "rPr") || isOmml(item, "ctrlPr") || isOmml(item, "oMathParaPr") ||
            localName(item.name()) == "rPr" || localName(item.name()) == "bookmarkStart" ||
            localName(item.name()) == "bookmarkEnd" || localName(item.name()) == "proofErr")
            return row();
        if (isOmml(item, "oMath"))
            return argument(item, depth + 1);
        // Word runs (w:r) inside maths carry text too.
        if (localName(item.name()) == "r") {
            std::u16string text;
            for (auto t : item.children())
                if (localName(t.name()) == "t")
                    text += utf16(t.text().get());
            return tokens(text);
        }
        simplified("other equation structures");
        return row();
    }

    // Text as Word stores it ("x+1", "sin"): letters and digits grouped, other characters alone.
    static MathNode tokens(const std::u16string &text) {
        std::vector<MathNode> items;
        const auto letter = [](char16_t c) {
            return (c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z') || (c >= 0x391 && c <= 0x3C9 && c != 0x3A2);
        };
        const auto digit = [](char16_t c) { return c >= u'0' && c <= u'9'; };
        for (std::size_t i = 0; i < text.size();) {
            std::size_t end = i + 1;
            if (letter(text[i]))
                while (end < text.size() && letter(text[end]))
                    ++end;
            else if (digit(text[i]))
                while (end < text.size() && (digit(text[end]) || (text[end] == u'.' && end + 1 < text.size() &&
                                                                   digit(text[end + 1]))))
                    ++end;
            else if (text[i] >= 0xD800 && text[i] <= 0xDBFF && end < text.size())
                ++end;
            const auto c = text[i];
            if (c >= 0x20 && c != 0xFFFC && c != 0x7F)
                items.push_back(leaf(text.substr(i, end - i)));
            i = end;
        }
        return items.size() == 1 ? std::move(items.front()) : row(std::move(items));
    }
};

pugi::xml_node add(pugi::xml_node parent, const char *name) {
    return parent.append_child((std::string("m:") + name).c_str());
}
void property(pugi::xml_node parent, const char *name, const std::string &v) {
    add(parent, name).append_attribute("m:val") = v.c_str();
}

void write(const MathNode &node, pugi::xml_node into);

void writeArgument(const MathNode &node, pugi::xml_node into) {
    if (node.kind == MathNode::Kind::Row)
        for (const auto &child : node.children)
            write(child, into);
    else
        write(node, into);
}

void writeText(const std::u16string &text, pugi::xml_node into, bool upright) {
    auto r = add(into, "r");
    if (upright)
        property(add(r, "rPr"), "sty", "p");
    auto t = add(r, "t");
    t.append_attribute("xml:space") = "preserve";
    t.text().set(utf8(text).c_str());
}

void write(const MathNode &node, pugi::xml_node into) {
    switch (node.kind) {
    case MathNode::Kind::Row:
        writeArgument(node, into);
        return;
    case MathNode::Kind::Text:
        writeText(node.text, into, mathFunctionName(node.text));
        return;
    case MathNode::Kind::Literal:
        writeText(node.text, into, true);
        return;
    case MathNode::Kind::Fraction: {
        auto f = add(into, "f");
        writeArgument(node.children[0], add(f, "num"));
        writeArgument(node.children[1], add(f, "den"));
        return;
    }
    case MathNode::Kind::Scripts: {
        const bool sub = !node.children[1].empty(), sup = !node.children[2].empty();
        auto s = add(into, sub && sup ? "sSubSup" : sub ? "sSub" : "sSup");
        writeArgument(node.children[0], add(s, "e"));
        if (sub)
            writeArgument(node.children[1], add(s, "sub"));
        if (sup || !sub)
            writeArgument(node.children[2], add(s, "sup"));
        return;
    }
    case MathNode::Kind::Radical: {
        auto rad = add(into, "rad");
        if (node.children[1].empty())
            property(add(rad, "radPr"), "degHide", "1");
        writeArgument(node.children[1], add(rad, "deg"));
        writeArgument(node.children[0], add(rad, "e"));
        return;
    }
    case MathNode::Kind::Delimiter: {
        auto d = add(into, "d");
        auto properties = add(d, "dPr");
        property(properties, "begChr", utf8(node.text.substr(0, 1)));
        property(properties, "endChr", utf8(node.text.substr(1, 1)));
        writeArgument(node.children[0], add(d, "e"));
        return;
    }
    case MathNode::Kind::Nary: {
        auto nary = add(into, "nary");
        auto properties = add(nary, "naryPr");
        property(properties, "chr", utf8(node.text));
        const bool integral = node.text[0] >= 0x222B && node.text[0] <= 0x2233;
        property(properties, "limLoc", integral ? "subSup" : "undOvr");
        if (node.children[0].empty())
            property(properties, "subHide", "1");
        if (node.children[1].empty())
            property(properties, "supHide", "1");
        writeArgument(node.children[0], add(nary, "sub"));
        writeArgument(node.children[1], add(nary, "sup"));
        writeArgument(node.children[2], add(nary, "e"));
        return;
    }
    case MathNode::Kind::Matrix: {
        auto m = add(into, "m");
        for (const auto &r : node.children) {
            auto mr = add(m, "mr");
            for (const auto &cell : r.children)
                writeArgument(cell, add(mr, "e"));
        }
        return;
    }
    }
}
} // namespace

bool isOmml(pugi::xml_node node, const char *name) {
    return node.type() == pugi::node_element && localName(node.name()) == name &&
           namespaceUri(node, node.name()) == mathNs;
}

MathNode readOmml(pugi::xml_node oMath, std::vector<std::string> &warnings) {
    Reader reader(warnings);
    return reader.argument(oMath, 0);
}

void writeOmml(const MathNode &node, pugi::xml_node oMath) {
    writeArgument(node, oMath);
}
} // namespace wf
