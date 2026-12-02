#include <algorithm>
#include <limits>
#include "core/formats/docx.hpp"
#include "core/formats/native.hpp"
#include "core/formats/zip_package.hpp"
#include <gtest/gtest.h>
#include <pugixml.hpp>
#include <filesystem>
#include <fstream>
#include <sstream>
using namespace wf;
namespace {
Document pictureDocument() {
    std::ifstream file(std::filesystem::path(__FILE__).parent_path().parent_path() / "fixtures/red-blue.png", std::ios::binary);
    std::string png((std::istreambuf_iterator<char>(file)), {});
    Document d;
    d.images.emplace(2, std::make_shared<const ImageResource>(ImageResource{4, 2, png}));
    d.nextId = 3;
    d.paragraphs.edit(0).runs = {Run::fromImage({2, 72, 36, "float"})};
    return d;
}
std::string anchoredPicture(const std::string &extra = "") {
    auto parts = opc::read(serializeDocx(pictureDocument()));
    pugi::xml_document xml;
    xml.load_string(parts.at("word/document.xml").c_str());
    auto frame = xml.select_node("//wp:inline").node();
    frame.set_name("wp:anchor");
    frame.append_attribute("simplePos") = "0";
    frame.append_attribute("relativeHeight") = "7";
    frame.append_attribute("behindDoc") = "1";
    frame.append_attribute("locked") = "0";
    frame.append_attribute("layoutInCell") = "1";
    frame.append_attribute("allowOverlap") = "1";
    frame.attribute("distL") = "127000";
    auto horizontal = frame.prepend_child("wp:positionH");
    horizontal.append_attribute("relativeFrom") = "column";
    horizontal.append_child("wp:posOffset").text() = "-25400";
    auto vertical = frame.prepend_child("wp:positionV");
    vertical.append_attribute("relativeFrom") = "paragraph";
    vertical.append_child("wp:posOffset").text() = "38100";
    frame.append_child("wp:wrapSquare").append_attribute("wrapText") = "bothSides";
    if (!extra.empty()) frame.append_buffer(extra.data(), extra.size());
    std::ostringstream out; xml.save(out); parts["word/document.xml"] = out.str();
    return opc::write(parts);
}
}
TEST(FloatingImages, DocxAnchorSurvivesNativeSaveAndDocxExport) {
    auto imported = parseDocx(anchoredPicture());
    ASSERT_TRUE(imported.warnings.empty()) << testing::PrintToString(imported.warnings);
    auto restored = parseNative(serializeNative(imported.document));
    auto parts = opc::read(serializeDocx(restored));
    pugi::xml_document xml;
    ASSERT_TRUE(xml.load_string(parts.at("word/document.xml").c_str()));
    auto frame = xml.select_node("//wp:anchor").node();
    ASSERT_TRUE(frame);
    EXPECT_FALSE(xml.select_node("//wp:inline"));
    EXPECT_STREQ(frame.child("wp:positionH").attribute("relativeFrom").value(), "column");
    EXPECT_EQ(frame.child("wp:positionH").child("wp:posOffset").text().as_int(), -25400);
    EXPECT_STREQ(frame.child("wp:positionV").attribute("relativeFrom").value(), "paragraph");
    EXPECT_EQ(frame.child("wp:positionV").child("wp:posOffset").text().as_int(), 38100);
    EXPECT_EQ(frame.attribute("distL").as_int(), 127000);
    EXPECT_TRUE(frame.attribute("behindDoc").as_bool());
    EXPECT_TRUE(frame.child("wp:wrapSquare"));
}
TEST(FloatingImages, EverySupportedOriginAndWrapRoundTripsWithoutNormalizingOffsets) {
    for (auto h : {ImageHorizontalOrigin::Page, ImageHorizontalOrigin::Margin, ImageHorizontalOrigin::Column})
    for (auto v : {ImageVerticalOrigin::Page, ImageVerticalOrigin::Margin, ImageVerticalOrigin::Paragraph})
    for (auto w : {ImageWrap::None, ImageWrap::TopBottom, ImageWrap::Square}) {
        auto d = pictureDocument();
        FloatingImage f;
        f.horizontal = h; f.vertical = v; f.wrap = w;
        f.x = -12.25; f.y = 25.5; f.behindText = true;
        f.distanceTop = 1; f.distanceBottom = 2; f.distanceLeft = 3; f.distanceRight = 4;
        f.relativeHeight = 4294967295u; f.allowOverlap = false; f.layoutInCell = false; f.locked = true;
        auto image = *d.paragraphs[0].runs[0].image(); image.floating = f;
        d.paragraphs.edit(0).runs[0] = Run::fromImage(image);
        const auto native = serializeNative(d);
        EXPECT_NE(opc::read(native).at("document.xml").find("version=\"23\""), std::string::npos);
        EXPECT_EQ(parseNative(native).paragraphs[0].runs[0].image()->floating, f);
        auto imported = parseDocx(serializeDocx(d));
        ASSERT_TRUE(imported.document.paragraphs[0].runs[0].image()->floating);
        EXPECT_EQ(imported.document.paragraphs[0].runs[0].image()->floating, f);
    }
    EXPECT_EQ(opc::read(serializeNative(pictureDocument())).at("document.xml").find("version=\"23\""), std::string::npos);
}
TEST(FloatingImages, UnsupportedWrapAndAlignmentWarnAndFallBackInline) {
    for (const auto &replacement : {std::string("<wp:wrapTight/>"), std::string("<wp:wrapSquare wrapText='largest'/>"), std::string("<wp:wrapThrough/>")}) {
        auto parts = opc::read(anchoredPicture());
        auto &body = parts["word/document.xml"];
        auto start = body.find("<wp:wrapSquare"); auto end = body.find("/>", start);
        body.replace(start, end + 2 - start, replacement);
        const auto source = opc::write(parts);
        auto imported = parseDocx(source);
        ASSERT_TRUE(imported.document.paragraphs[0].runs[0].image());
        EXPECT_FALSE(imported.document.paragraphs[0].runs[0].image()->floating);
        EXPECT_TRUE(std::any_of(imported.warnings.begin(), imported.warnings.end(), [](const auto &w) {
            return w.find("displayed inline") != std::string::npos;
        }));
        EXPECT_EQ(serializeDocx(imported.document), source);
    }
    auto parts = opc::read(anchoredPicture());
    auto &body = parts["word/document.xml"];
    auto start = body.find("<wp:posOffset>"); auto end = body.find("</wp:posOffset>", start);
    body.replace(start, end + 15 - start, "<wp:align>center</wp:align>");
    auto imported = parseDocx(opc::write(parts));
    EXPECT_FALSE(imported.document.paragraphs[0].runs[0].image()->floating);
}
TEST(FloatingImages, NativeRejectsIncompleteAndInvalidPlacement) {
    auto imported = parseDocx(anchoredPicture());
    ASSERT_TRUE(imported.warnings.empty()) << testing::PrintToString(imported.warnings);
    auto d = std::move(imported.document);
    auto parts = opc::read(serializeNative(d));
    for (auto value : {"nan", "-1", "2881"}) {
        auto changed = parts;
        auto &body = changed["document.xml"];
        const auto start = body.find("distL=\""); const auto end = body.find('"', start + 7);
        body.replace(start + 7, end - start - 7, value);
        EXPECT_THROW(parseNative(opc::write(changed)), std::exception);
    }
    pugi::xml_document xml; xml.load_string(parts.at("document.xml").c_str());
    xml.select_node("//image[@resource]").node().remove_attribute("floatH");
    std::ostringstream out; xml.save(out); parts["document.xml"] = out.str();
    EXPECT_THROW(parseNative(opc::write(parts)), std::exception);
}
TEST(FloatingImages, PlacementEditingIsUndoableAndKeepsRunMetadata) {
    Editor e; e.reset(pictureDocument()); e.selection = {{0,0},{0,1}};
    e.document.paragraphs.edit(0).runs[0].link = "https://example.com/";
    FloatingImage f; f.x = 18; f.wrap = ImageWrap::TopBottom;
    const auto before = e.document;
    e.setImagePlacement(f);
    EXPECT_EQ(e.selectedImage()->floating, f);
    EXPECT_EQ(e.document.paragraphs[0].runs[0].link, "https://example.com/");
    EXPECT_TRUE(e.undo()); EXPECT_EQ(e.document.paragraphs, before.paragraphs);
    EXPECT_TRUE(e.redo()); EXPECT_EQ(e.selectedImage()->floating, f);
    e.resizeImage(90, 45);
    EXPECT_EQ(e.selectedImage()->floating, f);
    EXPECT_EQ(e.document.paragraphs[0].runs[0].link, "https://example.com/");
    e.setImagePlacement(std::nullopt); EXPECT_FALSE(e.selectedImage()->floating);
    f.x = std::numeric_limits<double>::infinity();
    auto unchanged = e.document;
    EXPECT_THROW(e.setImagePlacement(f), std::invalid_argument);
    EXPECT_EQ(e.document.paragraphs, unchanged.paragraphs);
}
