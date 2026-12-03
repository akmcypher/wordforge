#include "core/document/document.hpp"
#include "core/document/math.hpp"

#include <gtest/gtest.h>

namespace {
using namespace wf;
using Kind = MathNode::Kind;

TEST(Math, ParsesFractionsScriptsRootsAndDelimiters) {
    const auto tree = parseLinearMath(u"(a+b)/c=x^2+y_i");
    ASSERT_EQ(tree.children.size(), 5u);
    const auto &fraction = tree.children[0];
    EXPECT_EQ(fraction.kind, Kind::Fraction);
    EXPECT_EQ(fraction.children[0].kind, Kind::Row); // the brackets group the numerator
    EXPECT_EQ(fraction.children[0].children.size(), 3u);
    EXPECT_EQ(fraction.children[1].text, u"c");
    EXPECT_EQ(tree.children[2].kind, Kind::Scripts);
    EXPECT_EQ(tree.children[2].children[2].text, u"2");
    EXPECT_TRUE(tree.children[2].children[1].empty());
    EXPECT_EQ(tree.children[4].children[1].text, u"i");

    const auto root = parseLinearMath(u"\u221A(3&x+1)");
    ASSERT_EQ(root.children.size(), 1u);
    EXPECT_EQ(root.children[0].kind, Kind::Radical);
    EXPECT_EQ(root.children[0].children[1].text, u"3");
    const auto bracket = parseLinearMath(u"[0,1)");
    EXPECT_EQ(bracket.children[0].kind, Kind::Delimiter);
    EXPECT_EQ(bracket.children[0].text, u"[)");
}

TEST(Math, ParsesNaryOperatorsMatricesKeywordsAndLiterals) {
    const auto sum = parseLinearMath(u"\\sum_(i=1)^n\u2592a_i+1");
    ASSERT_EQ(sum.children.size(), 3u) << utf8(linearMath(sum));
    const auto &nary = sum.children[0];
    EXPECT_EQ(nary.kind, Kind::Nary);
    EXPECT_EQ(nary.text, u"\u2211");
    EXPECT_EQ(nary.children[0].children.size(), 3u); // i = 1
    EXPECT_EQ(nary.children[1].text, u"n");
    EXPECT_EQ(nary.children[2].kind, Kind::Scripts);

    const auto matrix = parseLinearMath(u"\u25A0(a&b@c&d)");
    EXPECT_EQ(matrix.children[0].kind, Kind::Matrix);
    EXPECT_EQ(matrix.children[0].children.size(), 2u);
    EXPECT_EQ(matrix.children[0].children[1].children[0].text, u"c");

    const auto words = parseLinearMath(u"\\alpha \\le \"if \"x");
    EXPECT_EQ(words.children[0].text, u"\u03B1");
    EXPECT_EQ(words.children[1].text, u"\u2264");
    EXPECT_EQ(words.children[2].kind, Kind::Literal);
    EXPECT_EQ(words.children[2].text, u"if ");
}

TEST(Math, PrintsALinearFormThatParsesToTheSameTree) {
    for (const auto *source :
         {u"(a+b)/c=x^2+y_i", u"x_i^2", u"(x^2)/(y_1+1)", u"\u221A(3&x+1)", u"\u221A(x)", u"[0,1)",
          u"\u2211_(i=1)^n\u2592a_i", u"\u222B_0^1\u2592f(x)", u"\u25A0(1&0@0&1)", u"\"area \"=\u03C0r^2",
          u"a/b/c", u"e^(-x^2)", u"sin x+cos(y)", u"ab^2", u"2x/3", u"((a))", u"f(x)=(x+1)/(x-1)", u"n(n+1)/2", u"x=(-b±√(b^2-4ac))/2a", u"a(b/c)d",
          u"∫▒〖x dx〗", u"πr^2", u"(ab)^2", u"sin^2 x", u"2^3^4"}) {
        SCOPED_TRACE(utf8(source));
        const auto tree = parseLinearMath(source);
        const auto printed = linearMath(tree);
        EXPECT_EQ(parseLinearMath(printed), tree) << utf8(printed);
    }
}

TEST(Math, RejectsInvalidEquations) {
    for (const auto *bad : {u"", u"(a", u"a)", u"/b", u"x^", u"\\nosuch", u"\"open", u"\u25A0(a&b@c)",
                            u"\u221A", u"a\nb"})
        EXPECT_THROW(parseLinearMath(bad), std::invalid_argument) << utf8(bad);
    std::u16string deep(40, u'(');
    deep += u"x" + std::u16string(40, u')');
    EXPECT_THROW(parseLinearMath(deep), std::invalid_argument);
    EXPECT_THROW(parseLinearMath(std::u16string(5000, u'x')), std::invalid_argument);
}

TEST(Math, EquationRunsAreAtomsValidatedWithTheDocument) {
    Document document;
    auto &paragraph = document.paragraphs.edit(0);
    paragraph.runs.push_back(Run::fromEquation({u"x^2", false}));
    EXPECT_TRUE(paragraph.runs.back().atom());
    EXPECT_EQ(paragraph.text(), u"\uFFFC");
    ASSERT_NE(paragraph.runs.back().equation(), nullptr);
    EXPECT_NO_THROW(validateDocument(document));
    EXPECT_THROW(Run::fromEquation({u"(x", false}), std::invalid_argument);
}
TEST(Math, EditorInsertsEditsAndUndoesEquations) {
    Editor editor;
    editor.replace(u"area  units");
    editor.selection = {{0, 5}, {0, 5}};
    editor.insertEquation({u"πr^2", false});
    EXPECT_EQ(editor.document.text(), u"area ￼ units");
    auto selected = editor.selectedEquation();
    ASSERT_TRUE(selected);
    EXPECT_EQ(selected->linear, u"πr^2");
    editor.setEquation({u"πr^2/2", true});
    ASSERT_TRUE(editor.selectedEquation());
    EXPECT_EQ(editor.selectedEquation()->linear, u"πr^2/2");
    EXPECT_TRUE(editor.selectedEquation()->display);
    EXPECT_THROW(editor.setEquation({u"(", false}), std::invalid_argument);
    ASSERT_TRUE(editor.undo());
    EXPECT_EQ(editor.selectedEquation()->linear, u"πr^2");
    ASSERT_TRUE(editor.undo());
    EXPECT_EQ(editor.document.text(), u"area  units");
}

TEST(Math, ReadsWordsLinearFormsTheWayWordDoes) {
    // A script on a run of letters takes its last letter; a fraction takes the operands beside it.
    const auto area = parseLinearMath(u"πr^2");
    ASSERT_EQ(area.children.size(), 2u);
    EXPECT_EQ(area.children[0].text, u"π");
    EXPECT_EQ(area.children[1].children[0].text, u"r");
    EXPECT_EQ(parseLinearMath(u"sin^2").children[0].children[0].text, u"sin");
    EXPECT_EQ(parseLinearMath(u"(ab)^2").children[0].children[0].text, u"ab");
    const auto half = parseLinearMath(u"n(n+1)/2a+1");
    ASSERT_EQ(half.children.size(), 3u);
    EXPECT_EQ(half.children[0].kind, Kind::Fraction);
    EXPECT_EQ(half.children[0].children[0].children.size(), 2u); // n (n+1)
    EXPECT_EQ(half.children[0].children[1].children.size(), 2u); // 2 a
    // Word's invisible brackets group without a delimiter.
    const auto integral = parseLinearMath(u"∫_0^1▒〖x^2 dx〗=1/3");
    EXPECT_EQ(integral.children[0].children[2].kind, Kind::Row);
    EXPECT_EQ(integral.children[1].text, u"=");
}
} // namespace
