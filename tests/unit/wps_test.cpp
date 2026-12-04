// Microsoft Works (.wps) documents, through libwps, and Word documents saved as .wps.
// The Works samples are LibreOffice's (writerperfect/qa/unit/data/writer/libwps/pass, MPL-2.0)
// and Apache Tika's (tika-parsers-standard-integration-tests test-documents, Apache-2.0).
#include "core/formats/doc.hpp"
#include "core/formats/document_file.hpp"
#include "core/formats/docx.hpp"
#include "core/formats/wps.hpp"

#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <iterator>
#include <vector>

namespace {
using namespace wf;

std::string fixture(const std::string &name) {
    const auto path = std::filesystem::path(__FILE__).parent_path().parent_path() / "fixtures" / name;
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

TEST(Wps, TheExtensionOpensAsAnImportOnlyCopy) {
    const auto *format = documentFormatForExtension("wps");
    ASSERT_NE(format, nullptr);
    EXPECT_EQ(format->format, DocumentFormat::Wps);
    EXPECT_FALSE(format->canSave);
    EXPECT_TRUE(format->opensAsCopy);
    EXPECT_THROW(writeDocumentFile(DocumentFormat::Wps, Document{}), std::invalid_argument);
}

TEST(Wps, WordDocumentsUnderAWpsNameAreReadAsWord) {
    Editor editor;
    editor.replace(u"Saved by WPS Office");
    const auto docx = parseWps(serializeDocx(editor.document));
    EXPECT_EQ(docx.document.text(), u"Saved by WPS Office");
    EXPECT_NE(docx.warnings.front().find("Word document"), std::string::npos);
    const auto doc = parseWps(serializeDoc(editor.document));
    EXPECT_EQ(doc.document.text(), u"Saved by WPS Office");
    EXPECT_NE(doc.warnings.front().find("Word 97-2003"), std::string::npos);
}

TEST(Wps, UnrecognisedFilesAreRefused) {
    EXPECT_THROW(parseWps("not a document"), std::runtime_error);
    EXPECT_THROW(parseWps(std::string(512, '\0')), std::runtime_error);
}

// LibreOffice's samples are nearly empty: libwps reads each as a page of empty paragraphs.
// They show every Works generation opens as a valid document with its warnings.
TEST(Wps, WorksDocumentsFromWorks2To6Open) {
    if (!worksImportAvailable())
        GTEST_SKIP() << "built without libwps";
    for (const char *name : {"Works_2.00A_DOS.wps", "Works_3.0.wps", "Works_4.5.wps", "Works_5.0.wps",
                             "Works_6.0.wps"}) {
        SCOPED_TRACE(name);
        const auto imported = readDocumentFile(DocumentFormat::Wps, fixture(std::string("wps/") + name));
        EXPECT_NO_THROW(validateDocument(imported.document));
        ASSERT_FALSE(imported.warnings.empty());
        EXPECT_NE(imported.warnings.front().find("editable copies"), std::string::npos);
    }
    // The DOS file names no character set, and its page is 8.5 x 11 in with a 1.3 in left margin.
    const auto dos = readDocumentFile(DocumentFormat::Wps, fixture("wps/Works_2.00A_DOS.wps"));
    EXPECT_DOUBLE_EQ(dos.document.page.width, 612);
    EXPECT_DOUBLE_EQ(dos.document.page.height, 792);
    EXPECT_NEAR(dos.document.page.marginLeft, 93.6, 1e-9);
    EXPECT_NE(dos.warnings[1].find("character set"), std::string::npos);
}

// Apache Tika's samples hold text, from Works 3.0, 4.0, 2000 and 7.0 (testWORKS.wps).
TEST(Wps, WorksTextAndOmittedPartsAreReported) {
    if (!worksImportAvailable())
        GTEST_SKIP() << "built without libwps";
    const std::u16string sentence = u"This is an example document made with Microsoft Works Word Processor 7.0";
    struct Sample {
        const char *name;
        std::vector<std::string> omitted;
        double marginRight;
    };
    for (const auto &[name, omitted, marginRight] :
         {Sample{"testWORKS.wps", {}, 90}, Sample{"testWORKS2000.wps", {"footers (1)", "headers (1)"}, 90},
          Sample{"testWORKSWordProcessor3.0.wps", {}, 75.6},
          Sample{"testWORKSWordProcessor4.0.wps", {"headers (1)"}, 75.6}}) {
        SCOPED_TRACE(name);
        const auto imported = readDocumentFile(DocumentFormat::Wps, fixture(std::string("wps/") + name));
        EXPECT_NO_THROW(validateDocument(imported.document));
        EXPECT_NE(imported.document.text().find(sentence), std::u16string::npos);
        EXPECT_DOUBLE_EQ(imported.document.page.width, 612);
        EXPECT_DOUBLE_EQ(imported.document.page.marginLeft, 90);
        EXPECT_NEAR(imported.document.page.marginRight, marginRight, 1e-9);
        ASSERT_EQ(imported.warnings.size(), 1 + omitted.size());
        for (std::size_t i = 0; i < omitted.size(); ++i)
            EXPECT_NE(imported.warnings[1 + i].find(omitted[i]), std::string::npos);
        // The header text stays out of the body.
        EXPECT_EQ(imported.document.paragraphs.size(), 1u);
    }
}
} // namespace
