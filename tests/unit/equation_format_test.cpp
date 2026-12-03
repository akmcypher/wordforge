// Equations in DOCX (OMML) and the native format, checked against a file Microsoft Word saved
// and the linear forms Word read back from it (tests/fixtures/equations-word.word.json, made by
// tools/fidelity/make-equation-fixture.ps1).
#include "core/formats/docx.hpp"
#include "core/formats/native.hpp"

#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <iterator>
#include <string>

namespace {
using namespace wf;

std::string fixture(const char *name) {
    const auto path = std::filesystem::path(__FILE__).parent_path().parent_path() / "fixtures" / name;
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

std::vector<Equation> equations(const Document &document) {
    std::vector<Equation> out;
    for (std::size_t i = 0; i < document.paragraphs.size(); ++i)
        for (const auto &run : document.paragraphs[i].runs)
            if (const auto *equation = run.equation())
                out.push_back(*equation);
    return out;
}

// Word's linear form with its mathematical italic letters as plain letters, U+2212 as '-' and
// the spaces Word puts between parts removed.
std::u16string plain(const std::u16string &word) {
    std::u16string out;
    for (std::size_t i = 0; i < word.size(); ++i) {
        char32_t c = word[i];
        if (c >= 0xD800 && c <= 0xDBFF && i + 1 < word.size())
            c = 0x10000 + ((c - 0xD800) << 10) + (word[++i] - 0xDC00);
        if (c >= 0x1D44E && c <= 0x1D467)
            c = U'a' + (c - 0x1D44E);
        else if (c >= 0x1D434 && c <= 0x1D44D)
            c = U'A' + (c - 0x1D434);
        else if (c >= 0x1D6FC && c <= 0x1D714)
            c = 0x3B1 + (c - 0x1D6FC);
        else if (c == 0x210E)
            c = U'h';
        else if (c == 0x2212)
            c = U'-';
        if (c != U' ')
            out.push_back(static_cast<char16_t>(c));
    }
    return out;
}

// Each equation's type and linear form as Word read them back (equations-word.word.json).
struct WordEquation {
    bool display;
    std::u16string linear;
};
const std::vector<WordEquation> &wordEquations() {
    static const std::vector<WordEquation> list{
        {true, u"\U0001D465=(−\U0001D44F±√(\U0001D44F^2−4\U0001D44E\U0001D450))/2\U0001D44E"},
        {true, u"∑_(\U0001D456=1)^\U0001D45B▒\U0001D456=\U0001D45B(\U0001D45B+1)/2"},
        {true, u"∫_0^1▒〖\U0001D465^2 \U0001D451\U0001D465〗=1/3"},
        {true, u"(■(\U0001D44E&\U0001D44F@\U0001D450&\U0001D451))"},
        {true, u"∛(\U0001D465+1)"},
        {false, u"\U0001D70B\U0001D45F^2"},
    };
    return list;
}

TEST(Equations, ImportsWordEquationsWithTheStructureWordReads) {
    const auto imported = parseDocx(fixture("equations-word.docx"));
    EXPECT_TRUE(imported.warnings.empty());
    const auto found = equations(imported.document);
    const auto &word = wordEquations();
    ASSERT_EQ(found.size(), word.size());
    for (std::size_t i = 0; i < found.size(); ++i) {
        SCOPED_TRACE(i);
        EXPECT_EQ(found[i].display, word[i].display);
        // Word's own linear form, read by Wordforge, is the structure Wordforge imported.
        EXPECT_EQ(parseLinearMath(found[i].linear), parseLinearMath(plain(word[i].linear)))
            << utf8(found[i].linear);
    }
    EXPECT_EQ(found[0].linear, u"x=(-b±√(b^2-4ac))/2a");
    EXPECT_EQ(found[5].linear, u"πr^2");
    // The inline equation sits inside its sentence.
    bool sentence = false;
    for (std::size_t i = 0; i < imported.document.paragraphs.size(); ++i)
        sentence |= imported.document.paragraphs[i].text() == u"The area is ￼ square units.";
    EXPECT_TRUE(sentence);
}

TEST(Equations, RoundTripThroughDocxAndTheNativeFormat) {
    const auto original = parseDocx(fixture("equations-word.docx")).document;
    const auto docx = parseDocx(serializeDocx(original));
    EXPECT_TRUE(docx.warnings.empty());
    EXPECT_EQ(equations(docx.document), equations(original));

    const auto native = serializeNative(original);
    EXPECT_EQ(equations(parseNative(native)), equations(original));
}

TEST(Equations, OnlyDocumentsWithEquationsNeedTheNewNativeVersion) {
    Document plainDocument;
    plainDocument.paragraphs.edit(0).runs = {wf::Run(u"no equations")};
    EXPECT_EQ(serializeNative(plainDocument).find("<equation"), std::string::npos);
}
} // namespace
