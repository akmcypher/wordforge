// Native documents of every version WFG1-28 keep opening the same way. Each version has a
// frozen file in tests/fixtures/native (written once by the version's own rules and never
// regenerated), and the current serialization of what it opens as is kept beside it. A
// change to how an old version is read changes that serialization and fails here.
//
// To add version N: set WF_WRITE_NATIVE_FIXTURES to a directory, run
// NativeMigration.WritesFixtures, and copy wfgN.wfg from it. To accept an intended change in
// what old files open as (a new writer version, say), set WF_WRITE_NATIVE_EXPECTED=1 and
// review the changed wfgN.expected.xml files.
#include "core/formats/native.hpp"
#include "core/formats/zip_package.hpp"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <gtest/gtest.h>
#include <iterator>
#include <map>
#include <memory>
#include <regex>
#include <string>
#include <zip.h>
using namespace wf;
namespace {
const std::filesystem::path fixtures = std::filesystem::path(WORDFORGE_FIXTURES) / "native";
constexpr int newest = 31;
std::string readFile(const std::filesystem::path &path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}
void writeFile(const std::filesystem::path &path, const std::string &bytes) {
    std::ofstream file(path, std::ios::binary);
    file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}
// The XML of a native file in either transport.
std::string xml(const std::string &bytes) {
    // A native package may expand to 256 MiB.
    return bytes.starts_with("PK") ? opc::read(bytes, {16u << 20, 256u << 20}).at("document.xml")
                                   : bytes;
}
// pugixml versions differ in how they close an empty element (Ubuntu's writes <r ...></r>
// where the MSYS2 build writes <r ... />); both are the same document.
std::string canonical(const std::string &text) {
    static const std::regex empty(R"(<([A-Za-z][\w:]*)([^<>]*?)\s*></\1>)");
    return std::regex_replace(text, empty, "<$1$2 />");
}
int version(const std::string &bytes) {
    const auto text = xml(bytes);
    const auto root = text.find("<wordforge");
    const auto at = root == std::string::npos ? root : text.find("version=\"", root);
    return at == std::string::npos ? 0 : std::stoi(text.substr(at + 9));
}
std::filesystem::path fixture(int n) {
    // WFG1 predates this suite; its fixture is the one the v1 migration test uses.
    return n == 1 ? fixtures.parent_path() / "legacy-v1.wfg"
                  : fixtures / ("wfg" + std::to_string(n) + ".wfg");
}
Editor text(const std::u16string &content) {
    Editor e;
    e.replace(content);
    return e;
}
// A document that needs exactly WFG version N (2-25): the feature that version added, and
// nothing newer.
std::map<int, std::function<Document()>> builders() {
    std::map<int, std::function<Document()>> b;
    b[2] = [] { return text(u"Plain text\nin two paragraphs").document; };
    b[3] = [] {
        auto e = text(u"A bookmarked place\nand more");
        e.selection = {{1, 3}, {1, 3}};
        e.addBookmark("place");
        return e.document;
    };
    b[4] = [] {
        Document d;
        d.images.emplace(2, std::make_shared<const ImageResource>(ImageResource{
                                4, 2, readFile(fixtures.parent_path() / "red-blue.png")}));
        d.paragraphs.edit(0).runs = {{u"before ", {}}, Run::fromImage({2, 72, 36, "red and blue"}, {}),
                                     {u" after", {}}};
        d.nextId = 3;
        return d;
    };
    b[5] = [] {
        auto e = text(u"Before the table");
        e.insertTable(2, 2);
        return e.document;
    };
    b[6] = [] {
        auto e = text(u"Styled text");
        e.document.styles.find("Heading1")->character.size = 21;
        return e.document;
    };
    b[7] = [] {
        auto e = text(u"Character styled");
        NamedCharacterStyle emphasis;
        emphasis.id = "Strong";
        emphasis.name = "Strong";
        emphasis.character.bold = true;
        e.document.styles.characterStyles.push_back(emphasis);
        return e.document;
    };
    b[8] = [] {
        auto e = text(u"With a header");
        e.document.page.header = {u"Left", u"", u"Draft"};
        e.document.page.footer = {u"", u"Page {PAGE} of {NUMPAGES}", u""};
        return e.document;
    };
    b[9] = [] {
        auto e = text(u"Noted text");
        e.insertFootnote(u"A footnote");
        return e.document;
    };
    b[10] = [] {
        auto e = text(u"keep old text");
        e.reviewer = "Reviewer";
        e.reviewDate = "2026-12-04T10:00:00Z";
        e.setTrackChanges(true);
        e.selection = {{0, 5}, {0, 8}};
        e.replace(u"new");
        return e.document;
    };
    b[11] = [] {
        auto e = text(u"Justified and indented text");
        e.formatParagraph([](auto &p) {
            p.indentFirstLine = 18;
            p.alignment = Alignment::Justify;
        });
        return e.document;
    };
    b[12] = [] {
        auto e = text(u"A link");
        e.document.paragraphs.edit(0).runs.front().link = "https://example.com/";
        return e.document;
    };
    b[13] = [] {
        auto e = text(u"one two");
        e.selection = {{0, 3}, {0, 3}};
        e.insertSectionBreak(true);
        return e.document;
    };
    b[14] = [] {
        auto e = text(u"Name\tValue");
        e.formatParagraph([](auto &p) { p.tabs = std::vector<TabStop>{{144, TabAlignment::Right}}; });
        return e.document;
    };
    b[15] = [] {
        auto e = text(u"Kept with the next\nNext");
        e.selection = {{0, 0}, {0, 0}};
        e.formatParagraph([](auto &p) { p.keepWithNext = true; });
        return e.document;
    };
    b[16] = [] {
        auto e = text(u"Widow controlled");
        e.formatParagraph([](auto &p) { p.widowControl = true; });
        return e.document;
    };
    b[17] = [] {
        auto e = text(u"E=mc2");
        e.selection = {{0, 4}, {0, 5}};
        e.format([](auto &s) { s.baseline = TextBaseline::Superscript; });
        return e.document;
    };
    b[18] = [] {
        auto e = text(u"Contextual spacing");
        e.formatParagraph([](auto &p) { p.contextualSpacing = true; });
        return e.document;
    };
    b[19] = [] {
        auto e = text(u"Odd and even");
        e.document.page.differentOddEven = true;
        e.document.page.evenHeader = {u"Even", u"", u""};
        return e.document;
    };
    b[20] = [] {
        auto e = text(u"Title page");
        e.document.page.differentFirstPage = true;
        e.document.page.firstHeader = {u"", u"Title", u""};
        return e.document;
    };
    b[21] = [] {
        auto e = text(u"Unequal margins");
        e.document.page.marginLeft = 90;
        return e.document;
    };
    b[22] = [] {
        auto e = text(u"Table geometry");
        e.insertTable(2, 2);
        e.document.tables[0].minimumRowHeight = 30;
        return e.document;
    };
    b[23] = [] {
        auto e = text(u"Repeated header row");
        e.insertTable(3, 2);
        e.setTableHeaderRows(1);
        return e.document;
    };
    b[24] = [] {
        Document d;
        d.paragraphs.edit(0).runs = {Run(u"area "), Run::fromEquation({u"πr^2", false}),
                                     Run(u" units")};
        return d;
    };
    b[25] = [] {
        auto e = text(u"Read only");
        e.document.protection = {ProtectionMode::ReadOnly, false, true};
        return e.document;
    };
    b[26] = [] {
        auto e = text(u"Body font from the theme");
        e.selection = {{0, 0}, {0, 24}};
        e.format([](auto &s) {
            s.family = "Aptos";
            s.themeFont = makeThemeFont(ThemeFontSlot::Minor, s.family);
        });
        return e.document;
    };
    b[27] = [] {
        auto e = text(u"Exact line height");
        e.formatParagraph([](auto &p) { p.setLineHeight(LineRule::Exactly, 14.35); });
        return e.document;
    };
    b[28] = [] {
        auto e = text(u"Formatted header");
        Paragraph paragraph;
        CharacterStyle bold;
        bold.bold = true;
        paragraph.alignment = Alignment::Center;
        paragraph.runs = {Run(u"Page ", bold), Run(u"{PAGE}", {})};
        for (auto &run : paragraph.runs)
            run.direct = AllCharacterFields;
        paragraph.direct = AllParagraphFields;
        e.document.page.header.center = u"Page {PAGE}";
        e.document.page.header.content =
            std::make_shared<const BandContent>(BandContent{{paragraph}});
        return e.document;
    };
    b[29] = [] {
        auto e = text(u"Tables in tables");
        e.selection = {{0, 16}, {0, 16}};
        e.insertTable(1, 2);
        e.replace(u"outer");
        e.insertTable(2, 1);
        e.replace(u"inner");
        return e.document;
    };
    b[30] = [] {
        auto e = text(u"Plain then bold text");
        e.reviewer = "Reviewer";
        e.reviewDate = "2026-12-27T10:00:00Z";
        e.setTrackChanges(true);
        e.selection = {{0, 11}, {0, 15}};
        e.format([](auto &s) { s.bold = true; });
        e.align(Alignment::Center);
        return e.document;
    };
    b[31] = [] {
        auto e = text(u"Body");
        Editor header;
        header.insertTable(1, 2);
        header.replace(u"Acme");
        header.nextCell();
        header.replace(u"Page {PAGE}");
        header.insertTable(1, 1);
        header.replace(u"inner");
        e.setBand({0, true, BandKind::Default}, header.document, 12);
        return e.document;
    };
    return b;
}
} // namespace
TEST(NativeMigration, WritesFixtures) {
    const char *directory = std::getenv("WF_WRITE_NATIVE_FIXTURES");
    if (!directory)
        GTEST_SKIP() << "set WF_WRITE_NATIVE_FIXTURES to write new fixtures";
    for (const auto &[n, build] : builders()) {
        SCOPED_TRACE(testing::Message() << "WFG" << n);
        const auto bytes = serializeNative(build());
        ASSERT_EQ(version(bytes), n);
        writeFile(std::filesystem::path(directory) / ("wfg" + std::to_string(n) + ".wfg"), bytes);
    }
}
TEST(NativeMigration, EveryVersionOpensAsItAlwaysHas) {
    const bool accept = std::getenv("WF_WRITE_NATIVE_EXPECTED") != nullptr;
    for (int n = 1; n <= newest; ++n) {
        SCOPED_TRACE(testing::Message() << "WFG" << n);
        const auto bytes = readFile(fixture(n));
        ASSERT_FALSE(bytes.empty()) << fixture(n);
        ASSERT_EQ(version(bytes), n);
        const auto document = parseNative(bytes);
        EXPECT_NO_THROW(validateDocument(document));
        // What it opens as, in the current format.
        const auto saved = serializeNative(document);
        const auto current = xml(saved);
        const auto expectedPath = fixtures / ("wfg" + std::to_string(n) + ".expected.xml");
        if (accept)
            writeFile(expectedPath, current);
        EXPECT_EQ(canonical(current), canonical(readFile(expectedPath)));
        // Saving keeps the oldest version that holds it (WFG1 becomes WFG2), and reopening
        // the saved file changes nothing.
        EXPECT_EQ(version(saved), std::max(n, 2));
        EXPECT_EQ(xml(serializeNative(parseNative(saved))), current);
    }
}
TEST(NativeMigration, NewerVersionsAreRefused) {
    auto bytes = readFile(fixture(2));
    bytes.replace(bytes.find("version=\"2\""), 11, "version=\"" + std::to_string(newest + 1) + "\"");
    EXPECT_THROW(parseNative(bytes), std::runtime_error);
}
namespace {
Document longDocument(std::size_t paragraphs,
                      std::u16string text = u"A long document paragraph, saved natively.") {
    Document d;
    d.paragraphs.clear();
    for (std::size_t i = 0; i < paragraphs; ++i) {
        Paragraph paragraph(d.allocateId());
        paragraph.runs = {Run(text)};
        d.paragraphs.push_back(std::move(paragraph));
    }
    return d;
}
} // namespace
TEST(NativeLongDocuments, AreSavedPackagedAndOpenAgain) {
    // About 3,000 pages: more than 16 MiB of XML, which was refused before 0.6.24.
    const auto document = longDocument(90000);
    const auto bytes = serializeNative(document);
    ASSERT_TRUE(bytes.starts_with("PK"));
    EXPECT_LT(bytes.size(), 16u * 1024 * 1024); // within the file limit
    const auto text = xml(bytes);
    EXPECT_GT(text.size(), 16u * 1024 * 1024);
    EXPECT_EQ(version(bytes), 2); // still the oldest version that holds it
    const auto reopened = parseNative(bytes);
    ASSERT_EQ(reopened.paragraphs.size(), document.paragraphs.size());
    EXPECT_EQ(reopened.paragraphs, document.paragraphs);
    // The same XML as plain text is over the plain limit and refused.
    EXPECT_THROW(parseNative(text), std::runtime_error);
}
TEST(NativeLongDocuments, PastSixtyFourMiBAreSavedAndOpenAgain) {
    // More than 64 MiB of XML, which was refused before 0.6.26: 70,000 paragraphs of about
    // 1,000 characters (as much XML as about 400,000 short paragraphs).
    std::u16string text;
    while (text.size() < 1000)
        text += u"A long paragraph in a document past the former limit. ";
    const auto document = longDocument(70000, text);
    const auto bytes = serializeNative(document);
    ASSERT_TRUE(bytes.starts_with("PK"));
    EXPECT_LT(bytes.size(), 16u * 1024 * 1024);
    EXPECT_GT(xml(bytes).size(), 64u * 1024 * 1024);
    EXPECT_EQ(version(bytes), 2);
    const auto reopened = parseNative(bytes);
    ASSERT_EQ(reopened.paragraphs.size(), document.paragraphs.size());
    EXPECT_EQ(reopened.paragraphs, document.paragraphs);
    // Other packages keep the 64 MiB expanded limit.
    EXPECT_THROW(opc::read(bytes), std::runtime_error);
}
// A ZIP package of one part, written with libzip directly so that it can break the limits
// opc::write enforces.
std::string zipOf(const char *name, const std::string &bytes) {
    using Source = std::unique_ptr<zip_source_t, decltype(&zip_source_free)>;
    Source source(zip_source_buffer_create(nullptr, 0, 0, nullptr), zip_source_free);
    auto *archive = zip_open_from_source(source.get(), ZIP_CREATE | ZIP_TRUNCATE, nullptr);
    if (!archive)
        throw std::runtime_error("ZIP open failed");
    zip_source_keep(source.get());
    Source entry(zip_source_buffer(archive, bytes.data(), bytes.size(), 0), zip_source_free);
    if (!entry || zip_file_add(archive, name, entry.get(), ZIP_FL_ENC_UTF_8) < 0)
        throw std::runtime_error("ZIP entry failed");
    entry.release();
    if (zip_close(archive))
        throw std::runtime_error("ZIP close failed");
    zip_stat_t stat;
    zip_stat_init(&stat);
    if (zip_source_stat(source.get(), &stat) || zip_source_open(source.get()))
        throw std::runtime_error("ZIP source failed");
    std::string result(static_cast<std::size_t>(stat.size), '\0');
    if (zip_source_read(source.get(), result.data(), result.size()) !=
        static_cast<zip_int64_t>(result.size()))
        throw std::runtime_error("ZIP read failed");
    zip_source_close(source.get());
    return result;
}
TEST(NativeLongDocuments, LimitsStillHold) {
    const auto wfg2 = xml(readFile(fixture(2)));
    // A package expanding beyond 64 MiB is refused, even though it compresses to almost
    // nothing; writing one is refused too.
    auto huge = wfg2;
    huge.insert(huge.find("</wordforge>"), std::string(65u * 1024 * 1024, ' '));
    const auto bomb = zipOf("document.xml", huge);
    EXPECT_LT(bomb.size(), 1024u * 1024);
    EXPECT_THROW(opc::read(bomb), std::runtime_error);
    EXPECT_THROW(opc::write({{"document.xml", huge}}), std::runtime_error);
    // A native document may expand to 256 MiB, and no further.
    EXPECT_NO_THROW(parseNative(bomb));
    huge.insert(huge.find("</wordforge>"), std::string(192u * 1024 * 1024, ' '));
    const auto nativeBomb = zipOf("document.xml", huge);
    EXPECT_LT(nativeBomb.size(), 1024u * 1024);
    EXPECT_THROW(parseNative(nativeBomb), std::runtime_error);
    // A short WFG2 document in a package is refused as before: only XML too long to store
    // plainly may be packaged at that version.
    EXPECT_THROW(parseNative(zipOf("document.xml", wfg2)), std::runtime_error);
}
