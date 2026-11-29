// Headless Wordforge for fidelity measurement. Every command opens the file the way the
// editor does (DOCX and its variants, native .wfg, or plain text in any common encoding) and,
// where it lays out or draws, uses the editor's own LayoutEngine and PageRenderer; there is no
// separate, simplified renderer.
//
//   wordforge_roundtrip input output.docx report.json     (the original form: roundtrip)
//   wordforge_roundtrip roundtrip input output.docx report.json
//   wordforge_roundtrip render-pdf input output.pdf
//   wordforge_roundtrip render-png input output-dir [--dpi 150] [--pages 1-3,5]
//   wordforge_roundtrip inspect-layout input output.json
//   wordforge_roundtrip inspect-package input output.json
//
// roundtrip saves the document back as DOCX and reports what Wordforge understood (counts,
// warnings, page count); tools/fidelity/word-fidelity.ps1 compares that file with the
// original in Microsoft Word. render-png writes page-001.png... inspect-layout writes the
// geometry described in core/layout/inspect.hpp. inspect-package lists the input's package
// parts with sizes, SHA-256 digests, content types and relationships.
#include "apps/desktop/pictures.hpp"
#include "core/formats/docx.hpp"
#include "core/formats/native.hpp"
#include "core/formats/plain_text.hpp"
#include "core/formats/zip_package.hpp"
#include "core/layout/inspect.hpp"
#include "core/layout/layout.hpp"
#include "core/rendering/page_export.hpp"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <pugixml.hpp>
#include <sstream>
#include <string>

namespace {
std::string json(const std::string &text) {
    std::string out = "\"";
    for (unsigned char c : text) {
        if (c == '"' || c == '\\')
            out += '\\', out += static_cast<char>(c);
        else if (c < 0x20) {
            char buffer[8];
            std::snprintf(buffer, sizeof buffer, "\\u%04x", c);
            out += buffer;
        } else
            out += static_cast<char>(c);
    }
    return out + "\"";
}
std::string readFile(const std::string &path) {
    std::ifstream input(std::filesystem::u8path(path), std::ios::binary);
    if (!input)
        throw std::runtime_error("cannot read " + path);
    return {(std::istreambuf_iterator<char>(input)), {}};
}
void writeFile(const std::filesystem::path &path, const std::string &bytes) {
    std::ofstream output(path, std::ios::binary);
    if (!output || !(output << bytes))
        throw std::runtime_error("cannot write " + path.string());
}
void writeFile(const std::string &path, const std::string &bytes) {
    writeFile(std::filesystem::u8path(path), bytes);
}
bool endsWith(std::string text, const std::string &suffix) {
    for (auto &c : text)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text.ends_with(suffix);
}
struct Opened {
    wf::DocxImport imported;
    std::string encoding;
};
Opened open(const std::string &path) {
    const auto bytes = readFile(path);
    Opened result;
    if (endsWith(path, ".txt")) {
        const auto decoded = wf::decodePlainText(bytes);
        result.encoding = decoded.encoding;
        wf::Editor editor;
        editor.replace(decoded.text);
        result.imported.document = std::move(editor.document);
    } else if (endsWith(path, ".wfg"))
        result.imported.document = wf::parseNative(bytes);
    else
        result.imported = wf::parseDocx(bytes, wf::pictureToPng);
    return result;
}
wf::Layout compose(const wf::Document &document) {
    static wf::Shaper shaper(wf::systemFontFiles());
    wf::LayoutEngine engine(shaper);
    return engine.compose(document);
}
std::string sha256(const std::string &bytes) {
    return QCryptographicHash::hash(QByteArrayView(bytes.data(), static_cast<qsizetype>(bytes.size())),
                                    QCryptographicHash::Sha256)
        .toHex()
        .toStdString();
}

int roundtrip(const std::string &in, const std::string &out, const std::string &reportPath) {
    std::ostringstream report;
    int status = 0;
    try {
        auto opened = open(in);
        const auto &imported = opened.imported;
        const auto &document = imported.document;
        writeFile(out, wf::serializeDocx(document));
        std::size_t images = 0, tracked = 0, cellParagraphs = 0;
        for (const auto &paragraph : document.paragraphs) {
            if (paragraph.cell)
                ++cellParagraphs;
            for (const auto &run : paragraph.runs) {
                if (run.image())
                    ++images;
                if (run.tracked())
                    ++tracked;
            }
        }
        std::size_t pages = 0;
        std::string layoutError;
        try {
            pages = compose(document).pageCount;
        } catch (const std::exception &error) {
            layoutError = error.what();
        }
        const auto count = wf::countText(document.text());
        report << "{\"ok\":true,\"paragraphs\":" << document.paragraphs.size()
               << ",\"cellParagraphs\":" << cellParagraphs << ",\"tables\":"
               << document.tables.size() << ",\"images\":" << images
               << ",\"footnotes\":" << document.footnotes.size()
               << ",\"comments\":" << document.comments.size()
               << ",\"revisions\":" << document.revisions.size() << ",\"trackedRuns\":" << tracked
               << ",\"words\":" << count.words << ",\"pages\":" << pages
               << ",\"layoutError\":" << json(layoutError) << ",\"encoding\":" << json(opened.encoding)
               << ",\"warnings\":[";
        for (std::size_t i = 0; i < imported.warnings.size(); ++i)
            report << (i ? "," : "") << json(imported.warnings[i]);
        report << "]}";
    } catch (const std::exception &error) {
        report.str("");
        report << "{\"ok\":false,\"error\":" << json(error.what()) << "}";
        status = 1;
    }
    writeFile(reportPath, report.str());
    std::cout << report.str() << "\n";
    return status;
}

// "1-3,5" -> {0, 1, 2, 4}, limited to the page count; empty means every page.
std::vector<std::size_t> pageList(const std::string &spec, std::size_t count) {
    std::vector<std::size_t> pages;
    if (spec.empty()) {
        for (std::size_t i = 0; i < count; ++i)
            pages.push_back(i);
        return pages;
    }
    std::stringstream parts(spec);
    for (std::string part; std::getline(parts, part, ',');) {
        const auto dash = part.find('-');
        const auto first = std::stoul(part.substr(0, dash));
        const auto last = dash == std::string::npos ? first : std::stoul(part.substr(dash + 1));
        if (first < 1 || last < first)
            throw std::invalid_argument("bad page range " + part);
        for (auto page = first; page <= last && page <= count; ++page)
            pages.push_back(page - 1);
    }
    return pages;
}

int inspectPackage(const std::string &in, const std::string &out) {
    const auto bytes = readFile(in);
    const auto parts = wf::opc::read(bytes);
    std::map<std::string, std::string> overrides, defaults;
    if (const auto types = parts.find("[Content_Types].xml"); types != parts.end()) {
        pugi::xml_document xml;
        if (xml.load_buffer(types->second.data(), types->second.size(), pugi::parse_default, pugi::encoding_auto))
            for (auto node : xml.document_element().children()) {
                const std::string name = node.name();
                if (name.ends_with("Override"))
                    overrides[std::string(node.attribute("PartName").value()).substr(1)] =
                        node.attribute("ContentType").value();
                else if (name.ends_with("Default")) {
                    std::string extension = node.attribute("Extension").value();
                    for (auto &c : extension)
                        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                    defaults[extension] = node.attribute("ContentType").value();
                }
            }
    }
    std::ostringstream report;
    report << "{\"schema\":\"wordforge-package/1\",\"bytes\":" << bytes.size()
           << ",\"sha256\":" << json(sha256(bytes)) << ",\"parts\":[";
    bool first = true;
    for (const auto &[name, data] : parts) {
        std::string type;
        if (const auto found = overrides.find(name); found != overrides.end())
            type = found->second;
        else if (const auto dot = name.rfind('.'); dot != std::string::npos) {
            auto extension = name.substr(dot + 1);
            for (auto &c : extension)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (const auto found = defaults.find(extension); found != defaults.end())
                type = found->second;
        }
        report << (first ? "" : ",") << "{\"name\":" << json(name) << ",\"bytes\":" << data.size()
               << ",\"sha256\":" << json(sha256(data)) << ",\"contentType\":" << json(type);
        first = false;
        if (name.ends_with(".rels")) {
            report << ",\"relationships\":[";
            pugi::xml_document xml;
            bool firstRelationship = true;
            if (xml.load_buffer(data.data(), data.size(), pugi::parse_default, pugi::encoding_auto))
                for (auto node : xml.document_element().children()) {
                    if (!std::string(node.name()).ends_with("Relationship"))
                        continue;
                    report << (firstRelationship ? "" : ",") << "{\"id\":" << json(node.attribute("Id").value())
                           << ",\"type\":" << json(node.attribute("Type").value())
                           << ",\"target\":" << json(node.attribute("Target").value())
                           << ",\"targetMode\":" << json(node.attribute("TargetMode").value()) << "}";
                    firstRelationship = false;
                }
            report << "]";
        }
        report << "}";
    }
    report << "]}";
    writeFile(out, report.str());
    return 0;
}

int usage() {
    std::cerr << "usage:\n"
                 "  wordforge_roundtrip input output.docx report.json\n"
                 "  wordforge_roundtrip roundtrip input output.docx report.json\n"
                 "  wordforge_roundtrip render-pdf input output.pdf\n"
                 "  wordforge_roundtrip render-png input output-dir [--dpi 150] [--pages 1-3,5]\n"
                 "  wordforge_roundtrip inspect-layout input output.json\n"
                 "  wordforge_roundtrip inspect-package input output.json\n";
    return 2;
}
} // namespace

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv); // image format plugins for JPEG/GIF/BMP pictures
    std::vector<std::string> args(argv + 1, argv + argc);
    if (args.empty())
        return usage();
    const auto command = args[0];
    try {
        if (command == "roundtrip" && args.size() == 4)
            return roundtrip(args[1], args[2], args[3]);
        if (command == "render-pdf" && args.size() == 3) {
            const auto opened = open(args[1]);
            writeFile(args[2], wf::renderPdf(compose(opened.imported.document)));
            return 0;
        }
        if (command == "render-png" && args.size() >= 3) {
            double dpi = 150;
            std::string pages;
            for (std::size_t i = 3; i + 1 < args.size(); i += 2) {
                if (args[i] == "--dpi")
                    dpi = std::stod(args[i + 1]);
                else if (args[i] == "--pages")
                    pages = args[i + 1];
                else
                    return usage();
            }
            if (args.size() % 2 == 0)
                return usage();
            const auto opened = open(args[1]);
            const auto layout = compose(opened.imported.document);
            std::filesystem::create_directories(std::filesystem::u8path(args[2]));
            for (const auto page : pageList(pages, layout.pageCount)) {
                char name[32];
                std::snprintf(name, sizeof name, "page-%03zu.png", page + 1);
                writeFile(std::filesystem::u8path(args[2]) / name,
                          wf::renderPagePng(layout, page, dpi));
            }
            return 0;
        }
        if (command == "inspect-layout" && args.size() == 3) {
            const auto opened = open(args[1]);
            const auto &document = opened.imported.document;
            writeFile(args[2], wf::inspectLayoutJson(document, compose(document)));
            return 0;
        }
        if (command == "inspect-package" && args.size() == 3)
            return inspectPackage(args[1], args[2]);
        if (args.size() == 3) // the original form
            return roundtrip(args[0], args[1], args[2]);
    } catch (const std::exception &error) {
        std::cerr << "wordforge_roundtrip " << command << ": " << error.what() << "\n";
        return 1;
    }
    return usage();
}
