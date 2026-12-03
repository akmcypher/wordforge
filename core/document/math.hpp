#pragma once
// Equations. An equation is stored as its linear form, a subset of the UnicodeMath linear
// format Word itself accepts when typing an equation: "a/b", "x^2", "x_(i+1)", "√(x)",
// "√(3&x)", "∑_(i=1)^n▒a_i", "(a+b)", "■(a&b@c&d)", "\"text\"". The structure is parsed from
// it for layout and for Word's OMML, so the linear text alone is the document's content.
#include <cstdint>
#include <string>
#include <vector>

namespace wf {
struct MathNode {
    enum class Kind : std::uint8_t {
        Row,       // children in order
        Text,      // text: letters (italic when single Latin letters), digits, operators
        Literal,   // text shown upright as written ("..." in the linear form)
        Fraction,  // children: numerator, denominator
        Scripts,   // children: base, subscript, superscript (an empty Row: none)
        Radical,   // children: body, degree (an empty Row: square root)
        Delimiter, // text: opening and closing characters; children: body
        Nary,      // text: the operator; children: lower limit, upper limit, body
        Matrix,    // children: rows, each a Row of cells
    };
    Kind kind = Kind::Row;
    std::u16string text;
    std::vector<MathNode> children;
    bool operator==(const MathNode &) const = default;
    bool empty() const { return kind == Kind::Row && children.empty(); }
};

// Limits on an equation's linear form and on its nesting.
constexpr std::size_t maxEquationLength = 4096;
constexpr std::size_t maxEquationDepth = 32;

// Parses the linear form; throws std::invalid_argument if it is empty, too long, too deep or
// unbalanced. "\alpha" and similar keywords become their characters.
MathNode parseLinearMath(const std::u16string &);
// The linear form of a tree; parsing it gives the same tree.
std::u16string linearMath(const MathNode &);
// Throws std::invalid_argument unless `linear` parses.
void validateEquation(const std::u16string &linear);
// Whether a multi-letter word is a function name shown upright (sin, cos, log, lim...).
bool mathFunctionName(const std::u16string &);
} // namespace wf
