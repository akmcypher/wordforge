#include "core/document/math.hpp"

#include <algorithm>
#include <array>
#include <stdexcept>
#include <string_view>

namespace wf {
namespace {
constexpr char16_t sqrtSign = u'√', cubeRoot = u'∛', fourthRoot = u'∜';
constexpr char16_t naryBody = u'▒';  // ▒
constexpr char16_t matrixSign = u'■'; // ■

bool naryOperator(char16_t c) {
    switch (c) {
    case u'∑': // ∑
    case u'∏': // ∏
    case u'∐': // ∐
    case u'∫': // ∫
    case u'∬': // ∬
    case u'∭': // ∭
    case u'∮': // ∮
    case u'⋃': // ⋃
    case u'⋂': // ⋂
    case u'⋁': // ⋁
    case u'⋀': // ⋀
        return true;
    default:
        return false;
    }
}
// Word's invisible grouping brackets: 〖a b〗 groups without showing brackets.
constexpr char16_t groupOpen = u'〖', groupClose = u'〗';
bool opening(char16_t c) { return c == u'(' || c == u'[' || c == u'{' || c == u'⟨' || c == groupOpen; }
bool closing(char16_t c) { return c == u')' || c == u']' || c == u'}' || c == u'⟩' || c == groupClose; }
bool letter(char16_t c) {
    return (c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z') || (c >= 0x391 && c <= 0x3C9 && c != 0x3A2);
}
bool digit(char16_t c) { return (c >= u'0' && c <= u'9'); }

struct Keyword {
    std::u16string_view name;
    char16_t value;
};
constexpr std::array<Keyword, 76> keywords{{
    {u"alpha", 0x3B1},   {u"beta", 0x3B2},    {u"gamma", 0x3B3},    {u"delta", 0x3B4},   {u"epsilon", 0x3B5},
    {u"zeta", 0x3B6},    {u"eta", 0x3B7},     {u"theta", 0x3B8},    {u"iota", 0x3B9},    {u"kappa", 0x3BA},
    {u"lambda", 0x3BB},  {u"mu", 0x3BC},      {u"nu", 0x3BD},       {u"xi", 0x3BE},      {u"omicron", 0x3BF},
    {u"pi", 0x3C0},      {u"rho", 0x3C1},     {u"sigma", 0x3C3},    {u"tau", 0x3C4},     {u"upsilon", 0x3C5},
    {u"phi", 0x3C6},     {u"chi", 0x3C7},     {u"psi", 0x3C8},      {u"omega", 0x3C9},   {u"Gamma", 0x393},
    {u"Delta", 0x394},   {u"Theta", 0x398},   {u"Lambda", 0x39B},   {u"Xi", 0x39E},      {u"Pi", 0x3A0},
    {u"Sigma", 0x3A3},   {u"Upsilon", 0x3A5}, {u"Phi", 0x3A6},      {u"Psi", 0x3A8},     {u"Omega", 0x3A9},
    {u"infty", 0x221E},  {u"pm", 0xB1},       {u"mp", 0x2213},      {u"times", 0xD7},    {u"div", 0xF7},
    {u"cdot", 0x22C5},   {u"le", 0x2264},     {u"ge", 0x2265},      {u"ne", 0x2260},     {u"approx", 0x2248},
    {u"equiv", 0x2261},  {u"to", 0x2192},     {u"rightarrow", 0x2192}, {u"leftarrow", 0x2190},
    {u"in", 0x2208},     {u"notin", 0x2209},  {u"subset", 0x2282},  {u"supset", 0x2283}, {u"cup", 0x222A},
    {u"cap", 0x2229},    {u"partial", 0x2202}, {u"nabla", 0x2207},  {u"forall", 0x2200}, {u"exists", 0x2203},
    {u"sum", 0x2211},    {u"prod", 0x220F},   {u"int", 0x222B},     {u"iint", 0x222C},   {u"oint", 0x222E},
    {u"sqrt", 0x221A},   {u"cbrt", 0x221B},   {u"degree", 0xB0},    {u"ldots", 0x2026},  {u"cdots", 0x22EF},
    {u"matrix", 0x25A0}, {u"of", 0x2592},     {u"neq", 0x2260},     {u"leq", 0x2264},    {u"geq", 0x2265},
    {u"bigcup", 0x22C3}, {u"bigcap", 0x22C2},
}};

MathNode text(std::u16string value, MathNode::Kind kind = MathNode::Kind::Text) {
    MathNode node;
    node.kind = kind;
    node.text = std::move(value);
    return node;
}
MathNode row(std::vector<MathNode> children = {}) {
    MathNode node;
    node.children = std::move(children);
    return node;
}
// A parenthesised operand's content: its only element, or the row.
MathNode unwrap(MathNode node) {
    if (node.kind == MathNode::Kind::Delimiter && (node.text == u"()" || node.text == u"〖〗")) {
        auto body = std::move(node.children.front());
        if (body.kind == MathNode::Kind::Row && body.children.size() == 1)
            return std::move(body.children.front());
        return body;
    }
    return node;
}
bool allLetters(const std::u16string &s) { return !s.empty() && std::ranges::all_of(s, letter); }
// Whether `node` is part of an operand that a fraction takes whole, as Word does: "2a/b" and
// "n(n+1)/2" have the numerators 2a and n(n+1). Operators and spaces end an operand.
bool operandItem(const MathNode &node) {
    if (node.kind != MathNode::Kind::Text)
        return node.kind != MathNode::Kind::Row || !node.children.empty();
    return allLetters(node.text) ||
           (!node.text.empty() && std::ranges::all_of(node.text, [](char16_t c) { return digit(c) || c == u'.'; }));
}
MathNode rowOf(std::vector<MathNode> items) {
    if (items.size() == 1)
        return std::move(items.front());
    return row(std::move(items));
}

class Parser {
  public:
    explicit Parser(const std::u16string &source) {
        // Keywords become characters first.
        for (std::size_t i = 0; i < source.size();) {
            if (source[i] == u'\\') {
                std::size_t end = i + 1;
                while (end < source.size() && ((source[end] >= u'a' && source[end] <= u'z') ||
                                               (source[end] >= u'A' && source[end] <= u'Z')))
                    ++end;
                const std::u16string_view name(source.data() + i + 1, end - i - 1);
                const auto it = std::ranges::find(keywords, name, &Keyword::name);
                if (name.empty() || it == keywords.end())
                    throw std::invalid_argument("Unknown equation keyword");
                text_.push_back(it->value);
                i = end;
                if (i < source.size() && source[i] == u' ') // a space ends a keyword
                    ++i;
                continue;
            }
            text_.push_back(source[i++]);
        }
    }

    MathNode parse() {
        auto result = expression(0, false);
        if (at_ < text_.size())
            throw std::invalid_argument("Unbalanced brackets in equation");
        return result;
    }

  private:
    std::u16string text_;
    std::size_t at_ = 0;
    bool scriptOnGroup_ = false; // the last term's base was in brackets

    bool more() const { return at_ < text_.size(); }
    char16_t peek() const { return text_[at_]; }

    void deeper(std::size_t depth) const {
        if (depth > maxEquationDepth)
            throw std::invalid_argument("Equation is nested too deeply");
    }

    // Elements up to a closing bracket (or the end); `separators`: '&' and '@' end it too.
    MathNode expression(std::size_t depth, bool separators) {
        deeper(depth);
        std::vector<MathNode> items;
        while (more()) {
            const auto c = peek();
            if (closing(c) || (separators && (c == u'&' || c == u'@')))
                break;
            if (c == u'/') {
                ++at_;
                auto first = items.end();
                while (first != items.begin() && operandItem(*(first - 1)))
                    --first;
                if (first == items.end())
                    throw std::invalid_argument("A fraction needs a numerator");
                std::vector<MathNode> numerator(std::make_move_iterator(first), std::make_move_iterator(items.end()));
                items.erase(first, items.end());
                std::vector<MathNode> denominator{term(depth + 1)};
                while (more() && startsOperand(peek()))
                    denominator.push_back(term(depth + 1));
                MathNode fraction;
                fraction.kind = MathNode::Kind::Fraction;
                fraction.children = {unwrap(rowOf(std::move(numerator))), unwrap(rowOf(std::move(denominator)))};
                items.push_back(std::move(fraction));
                continue;
            }
            auto item = term(depth + 1);
            // As in Word, a script on a run of letters belongs to its last letter: "πr^2" is π r².
            if (item.kind == MathNode::Kind::Scripts && item.children[0].kind == MathNode::Kind::Text &&
                item.children[0].text.size() > 1 && allLetters(item.children[0].text) &&
                !mathFunctionName(item.children[0].text) && !scriptOnGroup_) {
                auto &base = item.children[0].text;
                items.push_back(text(base.substr(0, base.size() - 1)));
                base.erase(0, base.size() - 1);
            }
            scriptOnGroup_ = false;
            items.push_back(std::move(item));
        }
        return row(std::move(items));
    }

    // Whether the character begins another part of a fraction's denominator.
    static bool startsOperand(char16_t c) {
        return letter(c) || digit(c) || (opening(c)) || c == u'"' || c == sqrtSign || c == cubeRoot ||
               c == fourthRoot || c == matrixSign;
    }

    // A primary with its scripts.
    MathNode term(std::size_t depth) {
        deeper(depth);
        auto base = primary(depth + 1);
        const bool grouped = base.kind == MathNode::Kind::Delimiter;
        auto result = scripts(std::move(base), depth);
        scriptOnGroup_ = grouped;
        // Invisible brackets only group: 〖a b〗 is its content.
        if (result.kind == MathNode::Kind::Delimiter && result.text == u"〖〗")
            return unwrap(std::move(result));
        return result;
    }

    MathNode scripts(MathNode base, std::size_t depth) {
        if (!more() || (peek() != u'_' && peek() != u'^'))
            return base;
        MathNode node;
        node.kind = MathNode::Kind::Scripts;
        node.children = {unwrap(std::move(base)), row(), row()};
        bool sub = false, sup = false;
        while (more() && ((peek() == u'_' && !sub) || (peek() == u'^' && !sup))) {
            const bool lower = peek() == u'_';
            ++at_;
            (lower ? sub : sup) = true;
            auto value = operand(depth + 1);
            // A repeated script nests, as in Word: 2^3^4 is 2^(3^4).
            if (more() && peek() == (lower ? u'_' : u'^'))
                value = scripts(std::move(value), depth + 1);
            node.children[lower ? 1 : 2] = std::move(value);
        }
        return node;
    }

    // A script, root or limit: one primary, a bracketed group without its brackets.
    MathNode operand(std::size_t depth) {
        if (!more())
            throw std::invalid_argument("An equation operator needs an operand");
        return unwrap(primary(depth));
    }

    MathNode primary(std::size_t depth) {
        deeper(depth);
        if (!more())
            throw std::invalid_argument("An equation operator needs an operand");
        const auto c = peek();
        if (opening(c)) {
            ++at_;
            auto body = expression(depth + 1, false);
            if (!more())
                throw std::invalid_argument("Unbalanced brackets in equation");
            const auto close = text_[at_++];
            MathNode node;
            node.kind = MathNode::Kind::Delimiter;
            node.text = {c, close};
            node.children = {std::move(body)};
            return node;
        }
        if (closing(c))
            throw std::invalid_argument("Unbalanced brackets in equation");
        if (c == u'"') {
            const auto end = text_.find(u'"', at_ + 1);
            if (end == std::u16string::npos)
                throw std::invalid_argument("Unterminated quoted text in equation");
            auto value = text_.substr(at_ + 1, end - at_ - 1);
            at_ = end + 1;
            return text(std::move(value), MathNode::Kind::Literal);
        }
        if (c == sqrtSign || c == cubeRoot || c == fourthRoot) {
            ++at_;
            MathNode node;
            node.kind = MathNode::Kind::Radical;
            if (c == sqrtSign && more() && peek() == u'(') {
                // √(degree&body) or √(body)
                ++at_;
                auto first = expression(depth + 1, true);
                if (more() && peek() == u'&') {
                    ++at_;
                    auto body = expression(depth + 1, false);
                    expect(u')');
                    node.children = {single(std::move(body)), single(std::move(first))};
                    return node;
                }
                expect(u')');
                node.children = {single(std::move(first)), row()};
                return node;
            }
            node.children = {operand(depth + 1),
                             c == sqrtSign ? row() : text(c == cubeRoot ? u"3" : u"4")};
            return node;
        }
        if (naryOperator(c)) {
            ++at_;
            MathNode node;
            node.kind = MathNode::Kind::Nary;
            node.text = {c};
            node.children = {row(), row(), row()};
            bool lower = false, upper = false;
            while (more() && ((peek() == u'_' && !lower) || (peek() == u'^' && !upper))) {
                const bool sub = peek() == u'_';
                ++at_;
                (sub ? lower : upper) = true;
                node.children[sub ? 0 : 1] = operand(depth + 1);
            }
            if (more() && peek() == naryBody)
                ++at_;
            if (more() && !closing(peek()) && peek() != u'&' && peek() != u'@')
                node.children[2] = unwrap(term(depth + 1));
            return node;
        }
        if (c == matrixSign) {
            ++at_;
            expect(u'(');
            MathNode node;
            node.kind = MathNode::Kind::Matrix;
            MathNode current = row();
            for (;;) {
                current.children.push_back(single(expression(depth + 1, true)));
                if (more() && peek() == u'&') {
                    ++at_;
                    continue;
                }
                node.children.push_back(std::move(current));
                current = row();
                if (more() && peek() == u'@') {
                    ++at_;
                    continue;
                }
                break;
            }
            expect(u')');
            const auto columns = node.children.front().children.size();
            for (const auto &r : node.children)
                if (r.children.size() != columns)
                    throw std::invalid_argument("Matrix rows need the same number of cells");
            if (node.children.size() * columns > 400)
                throw std::invalid_argument("Matrix is too large");
            return node;
        }
        // Runs of letters or of digits are one element; anything else is one character.
        std::size_t end = at_ + 1;
        if (letter(c))
            while (end < text_.size() && letter(text_[end]))
                ++end;
        else if (digit(c))
            while (end < text_.size() && (digit(text_[end]) || (text_[end] == u'.' && end + 1 < text_.size() &&
                                                                 digit(text_[end + 1]))))
                ++end;
        else if (c >= 0xD800 && c <= 0xDBFF && end < text_.size())
            ++end; // a surrogate pair
        auto value = text_.substr(at_, end - at_);
        at_ = end;
        return text(std::move(value));
    }

    static MathNode single(MathNode node) {
        if (node.kind == MathNode::Kind::Row && node.children.size() == 1)
            return std::move(node.children.front());
        return node;
    }

    void expect(char16_t c) {
        if (!more() || peek() != c)
            throw std::invalid_argument("Unbalanced brackets in equation");
        ++at_;
    }
};

bool special(char16_t c) {
    return c == u'/' || c == u'^' || c == u'_' || c == u'"' || c == u'\\' || c == u'&' || c == u'@' ||
           opening(c) || closing(c) || c == sqrtSign || c == cubeRoot || c == fourthRoot || c == naryBody ||
           c == matrixSign || naryOperator(c);
}

std::u16string print(const MathNode &node);
std::u16string operand(const MathNode &node);

// Whether `node` reads back as one primary when printed bare.
bool atomic(const MathNode &node) {
    switch (node.kind) {
    case MathNode::Kind::Text:
        return !node.text.empty() &&
               (std::ranges::all_of(node.text, letter) || std::ranges::all_of(node.text, [](char16_t c) {
                    return digit(c) || c == u'.';
                }) || (node.text.size() == 1 && !special(node.text[0]) && node.text[0] != u' '));
    case MathNode::Kind::Literal:
    case MathNode::Kind::Radical:
    case MathNode::Kind::Matrix:
        return true;
    case MathNode::Kind::Delimiter:
        return node.text != u"()";
    default:
        return false;
    }
}
std::u16string scriptsSuffix(const MathNode &node) {
    std::u16string out;
    if (!node.children[1].empty())
        out += u"_" + operand(node.children[1]);
    if (!node.children[2].empty())
        out += u"^" + operand(node.children[2]);
    return out;
}
std::u16string operand(const MathNode &node) {
    return atomic(node) ? print(node) : u"(" + print(node) + u")";
}
// An n-ary body: a primary with its scripts.
std::u16string term(const MathNode &node) {
    if (node.kind == MathNode::Kind::Scripts)
        return print(node);
    if (node.kind == MathNode::Kind::Row && node.children.size() > 1)
        return groupOpen + print(node) + groupClose;
    return operand(node);
}
// A numerator or denominator: bare when it reads back whole ("2a", "n(n+1)", "b^2").
std::u16string fractionPart(const MathNode &node) {
    if (node.kind == MathNode::Kind::Scripts || atomic(node))
        return print(node);
    if (node.kind == MathNode::Kind::Row && node.children.size() > 1 &&
        std::ranges::all_of(node.children, [](const MathNode &child) {
            return operandItem(child) && child.kind != MathNode::Kind::Fraction && child.kind != MathNode::Kind::Row;
        }))
        return print(node);
    return u"(" + print(node) + u")";
}

std::u16string print(const MathNode &node) {
    switch (node.kind) {
    case MathNode::Kind::Row: {
        std::u16string out;
        const auto &items = node.children;
        for (std::size_t i = 0; i < items.size(); ++i) {
            const auto &child = items[i];
            auto piece = print(child);
            if (child.kind == MathNode::Kind::Row) {
                piece = groupOpen + piece + groupClose;
            } else if (child.kind == MathNode::Kind::Fraction) {
                // A fraction takes the operands beside it whole; brackets keep it apart.
                if ((i > 0 && operandItem(items[i - 1])) || (i + 1 < items.size() && operandItem(items[i + 1])))
                    piece = groupOpen + piece + groupClose;
            } else if (child.kind == MathNode::Kind::Scripts && !out.empty() && !piece.empty()) {
                // Scripts after a letter or digit would join its base to them, unless the base
                // is one letter, which a script takes from a run of letters.
                const bool letters = letter(out.back()) && letter(piece.front());
                const bool digits = digit(out.back()) && digit(piece.front());
                bool joins = digits;
                if (letters) {
                    const auto &base = child.children[0];
                    std::size_t start = out.size();
                    while (start > 0 && letter(out[start - 1]))
                        --start;
                    joins = base.kind != MathNode::Kind::Text || base.text.size() != 1 ||
                            mathFunctionName(out.substr(start) + base.text);
                }
                if (joins)
                    piece = u"(" + print(child.children[0]) + u")" + scriptsSuffix(child);
            }
            out += piece;
        }
        return out;
    }
    case MathNode::Kind::Text: {
        if (std::ranges::any_of(node.text, special))
            return u"\"" + node.text + u"\"";
        return node.text;
    }
    case MathNode::Kind::Literal: {
        std::u16string value = node.text;
        std::erase(value, u'"');
        return u"\"" + value + u"\"";
    }
    case MathNode::Kind::Fraction:
        return fractionPart(node.children[0]) + u"/" + fractionPart(node.children[1]);
    case MathNode::Kind::Scripts: {
        const auto &base = node.children[0];
        // A script on a run of letters would belong to its last letter.
        const bool letters = base.kind == MathNode::Kind::Text && base.text.size() > 1 && allLetters(base.text) &&
                             !mathFunctionName(base.text);
        return (letters ? u"(" + base.text + u")" : operand(base)) + scriptsSuffix(node);
    }
    case MathNode::Kind::Radical:
        if (node.children[1].empty())
            return std::u16string(1, sqrtSign) + u"(" + print(node.children[0]) + u")";
        return std::u16string(1, sqrtSign) + u"(" + print(node.children[1]) + u"&" + print(node.children[0]) + u")";
    case MathNode::Kind::Delimiter:
        return node.text.substr(0, 1) + print(node.children[0]) + node.text.substr(1, 1);
    case MathNode::Kind::Nary: {
        auto out = node.text;
        if (!node.children[0].empty())
            out += u"_" + operand(node.children[0]);
        if (!node.children[1].empty())
            out += u"^" + operand(node.children[1]);
        out += naryBody;
        if (!node.children[2].empty())
            out += term(node.children[2]);
        return out;
    }
    case MathNode::Kind::Matrix: {
        std::u16string out(1, matrixSign);
        out += u"(";
        for (std::size_t r = 0; r < node.children.size(); ++r) {
            if (r)
                out += u"@";
            for (std::size_t c = 0; c < node.children[r].children.size(); ++c) {
                if (c)
                    out += u"&";
                out += print(node.children[r].children[c]);
            }
        }
        return out + u")";
    }
    }
    return {};
}
} // namespace

MathNode parseLinearMath(const std::u16string &linear) {
    if (linear.empty())
        throw std::invalid_argument("An equation cannot be empty");
    if (linear.size() > maxEquationLength)
        throw std::invalid_argument("An equation is limited to 4096 characters");
    for (const auto c : linear)
        if (c < 0x20 || c == 0x7F || c == 0xFFFC)
            throw std::invalid_argument("An equation contains a control character");
    return Parser(linear).parse();
}

std::u16string linearMath(const MathNode &node) {
    return print(node);
}

void validateEquation(const std::u16string &linear) {
    parseLinearMath(linear);
}

bool mathFunctionName(const std::u16string &word) {
    static constexpr std::u16string_view names[] = {
        u"sin",  u"cos",  u"tan",  u"cot",  u"sec",    u"csc", u"sinh", u"cosh", u"tanh", u"arcsin",
        u"arccos", u"arctan", u"log", u"ln", u"lg",   u"exp", u"lim",  u"max",  u"min",  u"sup",
        u"inf",  u"det",  u"gcd",  u"deg",  u"arg",   u"dim", u"ker",  u"mod",  u"Pr"};
    return std::ranges::find(names, std::u16string_view(word)) != std::end(names);
}
} // namespace wf
