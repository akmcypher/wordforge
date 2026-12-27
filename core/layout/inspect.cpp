#include "core/layout/inspect.hpp"
#include <cmath>
#include <cstdio>
#include <sstream>
namespace wf {
namespace {
class Json {
  public:
    std::ostringstream out;
    void string(const std::string &text) {
        out << '"';
        for (unsigned char c : text) {
            if (c == '"' || c == '\\')
                out << '\\' << static_cast<char>(c);
            else if (c < 0x20) {
                char buffer[8];
                std::snprintf(buffer, sizeof buffer, "\\u%04x", c);
                out << buffer;
            } else
                out << static_cast<char>(c);
        }
        out << '"';
    }
    // Points rounded to 1/1000, enough for sub-pixel comparison at 1200 dpi.
    void number(double value) {
        if (!std::isfinite(value)) {
            out << "null";
            return;
        }
        char buffer[32];
        std::snprintf(buffer, sizeof buffer, "%.3f", value);
        std::string text = buffer;
        while (text.back() == '0')
            text.pop_back();
        if (text.back() == '.')
            text.pop_back();
        out << (text == "-0" ? "0" : text);
    }
    void key(const char *name) {
        string(name);
        out << ':';
    }
};
// Header and footer lines sit in the top and bottom margins; note lines (footnotes at the
// page foot, endnotes after the text) inside the text area.
const char *bandKind(const Line &line, const PageStyle &page) {
    if (line.baseline < page.marginTop)
        return "header";
    if (line.baseline - line.shaped.ascent > page.height - page.marginBottom)
        return "footer";
    return "note";
}
void runs(Json &json, const Line &line) {
    json.out << '[';
    bool first = true;
    auto emit = [&](const GlyphRun &run, double origin, bool marker) {
        json.out << (first ? "" : ",") << '{';
        first = false;
        json.key("start");
        json.out << run.start << ',';
        json.key("end");
        json.out << run.end << ',';
        json.key("x");
        json.number(origin + run.x);
        json.out << ',';
        json.key("width");
        json.number(run.width);
        json.out << ',';
        json.key("ascent");
        json.number(run.ascent);
        json.out << ',';
        json.key("descent");
        json.number(run.descent);
        json.out << ',';
        json.key("baselineOffset");
        json.number(run.baselineOffset);
        json.out << ',';
        json.key("family");
        json.string(run.style.family);
        json.out << ',';
        json.key("fontFile");
        json.string(run.fontPath);
        json.out << ',';
        json.key("size");
        json.number(run.style.size);
        json.out << ',';
        json.key("bold");
        json.out << (run.style.bold ? "true" : "false") << ',';
        json.key("italic");
        json.out << (run.style.italic ? "true" : "false") << ',';
        json.key("glyphs");
        json.out << run.glyphs.size();
        if (run.rtl)
            json.out << ",\"rtl\":true";
        if (run.tab)
            json.out << ",\"tab\":true";
        if (marker)
            json.out << ",\"marker\":true";
        if (run.image) {
            json.out << ',';
            json.key("image");
            json.out << '{';
            json.key("resource");
            json.out << run.image->resourceId << ',';
            json.key("width");
            json.number(run.image->width);
            json.out << ',';
            json.key("height");
            json.number(run.image->height);
            json.out << '}';
        }
        json.out << '}';
    };
    for (const auto &run : line.marker().runs)
        emit(run, line.markerX, true);
    for (const auto &run : line.shaped.runs)
        emit(run, line.x, false);
    json.out << ']';
}
void lineFields(Json &json, const Line &line) {
    json.key("page");
    json.out << line.page << ',';
    json.key("x");
    json.number(line.x);
    json.out << ',';
    json.key("top");
    json.number(line.baseline - line.shaped.ascent);
    json.out << ',';
    json.key("baseline");
    json.number(line.baseline);
    json.out << ',';
    json.key("height");
    json.number(line.height);
    json.out << ',';
    json.key("width");
    json.number(line.shaped.width);
    json.out << ',';
    json.key("ascent");
    json.number(line.shaped.ascent);
    json.out << ',';
    json.key("descent");
    json.number(line.shaped.descent);
    json.out << ',';
    json.key("start");
    json.out << line.start << ',';
    json.key("end");
    json.out << line.end << ',';
    if (!line.markerText().empty()) {
        json.key("marker");
        json.string(utf8(line.markerText()));
        json.out << ',';
    }
    json.key("runs");
    runs(json, line);
}
} // namespace
std::string inspectLayoutJson(const Document &document, const Layout &layout) {
    Json json;
    json.out << '{';
    json.key("schema");
    json.string("wordforge-layout/1");
    json.out << ',';
    json.key("units");
    json.string("pt");
    json.out << ',';
    json.key("pageCount");
    json.out << layout.pageCount << ',';
    json.key("pages");
    json.out << '[';
    for (std::size_t i = 0; i < layout.pageCount; ++i) {
        const auto &page = layout.pageStyle(i);
        json.out << (i ? "," : "") << '{';
        json.key("index");
        json.out << i << ',';
        json.key("width");
        json.number(page.width);
        json.out << ',';
        json.key("height");
        json.number(page.height);
        json.out << ',';
        json.key("margins");
        json.out << '{';
        json.key("top");
        json.number(page.marginTop);
        json.out << ',';
        json.key("bottom");
        json.number(page.marginBottom);
        json.out << ',';
        json.key("left");
        json.number(page.marginLeft);
        json.out << ',';
        json.key("right");
        json.number(page.marginRight);
        json.out << "},";
        json.key("columns");
        json.out << page.columns << ',';
        json.key("columnGap");
        json.number(page.columnGap);
        json.out << '}';
    }
    json.out << "],";
    // Sections: the paragraph each starts at and the page of its first line.
    json.key("sections");
    json.out << '[';
    {
        std::size_t firstParagraph = 0, count = 0;
        auto emit = [&](std::size_t last, const PageStyle &page, bool continuous) {
            std::size_t firstPage = noBox;
            for (const auto &line : layout.lines)
                if (line.paragraph >= firstParagraph && line.paragraph <= last) {
                    firstPage = line.page;
                    break;
                }
            json.out << (count++ ? "," : "") << '{';
            json.key("firstParagraph");
            json.out << firstParagraph << ',';
            json.key("lastParagraph");
            json.out << last << ',';
            json.key("firstPage");
            if (firstPage == noBox)
                json.out << "null";
            else
                json.out << firstPage;
            json.out << ',';
            json.key("continuous");
            json.out << (continuous ? "true" : "false") << ',';
            json.key("width");
            json.number(page.width);
            json.out << ',';
            json.key("height");
            json.number(page.height);
            json.out << ',';
            json.key("columns");
            json.out << page.columns << '}';
        };
        bool continuous = false;
        for (std::size_t i = 0; i < document.paragraphs.size(); ++i)
            if (const auto &section = document.paragraphs[i].sectionBreak) {
                emit(i, section->page, continuous);
                continuous = section->continuous;
                firstParagraph = i + 1;
            }
        if (firstParagraph < document.paragraphs.size())
            emit(document.paragraphs.size() - 1, document.page, continuous);
    }
    json.out << "],";
    json.key("lines");
    json.out << '[';
    for (std::size_t i = 0; i < layout.lines.size(); ++i) {
        const auto &line = layout.lines[i];
        json.out << (i ? "," : "") << '{';
        json.key("paragraph");
        json.out << line.paragraph << ',';
        if (line.box != noBox) {
            json.key("cell");
            json.out << line.box << ',';
        }
        if (line.paragraph < document.paragraphs.size()) {
            const auto text = document.paragraphs[line.paragraph].text();
            const auto end = std::min(line.end, text.size());
            json.key("text");
            json.string(utf8(text.substr(std::min(line.start, end), end - std::min(line.start, end))));
            json.out << ',';
        }
        lineFields(json, line);
        json.out << '}';
    }
    json.out << "],";
    json.key("cells");
    json.out << '[';
    for (std::size_t i = 0; i < layout.cells.size(); ++i) {
        const auto &cell = layout.cells[i];
        json.out << (i ? "," : "") << '{';
        json.key("index");
        json.out << i << ',';
        json.key("page");
        json.out << cell.page << ',';
        json.key("x");
        json.number(cell.x);
        json.out << ',';
        json.key("y");
        json.number(cell.y);
        json.out << ',';
        json.key("width");
        json.number(cell.width);
        json.out << ',';
        json.key("height");
        json.number(cell.height);
        json.out << ',';
        json.key("clipContent");
        json.out << (cell.clipContent ? "true" : "false") << ',';
        json.key("repeatedHeader");
        json.out << (cell.repeatedHeader ? "true" : "false") << ',';
        json.key("firstParagraph");
        json.out << cell.firstParagraph << ',';
        json.key("lastParagraph");
        json.out << cell.lastParagraph;
        // The last paragraph is the cell's own; the first can be in a table inside it.
        if (cell.lastParagraph < document.paragraphs.size() &&
            document.paragraphs[cell.lastParagraph].cell)
            if (const auto where = cellWithin(document, document.paragraphs[cell.firstParagraph],
                                              document.paragraphs[cell.lastParagraph].cell->tableId)) {
                json.out << ',';
                json.key("table");
                json.out << where->tableId << ',';
                json.key("row");
                json.out << where->row << ',';
                json.key("column");
                json.out << where->column;
            }
        json.out << '}';
    }
    json.out << "],";
    json.key("images");
    json.out << '[';
    {
        std::size_t count = 0;
        for (const auto &line : layout.lines)
            for (const auto &run : line.shaped.runs)
                if (run.image) {
                    json.out << (count++ ? "," : "") << '{';
                    json.key("page");
                    json.out << line.page << ',';
                    json.key("paragraph");
                    json.out << line.paragraph << ',';
                    json.key("x");
                    json.number(line.x + run.x);
                    json.out << ',';
                    json.key("y");
                    json.number(line.baseline - run.image->height);
                    json.out << ',';
                    json.key("width");
                    json.number(run.image->width);
                    json.out << ',';
                    json.key("height");
                    json.number(run.image->height);
                    json.out << '}';
                }
        for (const auto &box : layout.floatingImages) {
            json.out << (count++ ? "," : "") << '{';
            json.key("page");
            json.out << box.page << ',';
            json.key("paragraph");
            const auto position = document.resolve(box.anchor);
            if (position) json.out << position->paragraph;
            else json.out << "null";
            json.out << ',';
            json.key("x");
            json.number(box.x);
            json.out << ',';
            json.key("y");
            json.number(box.y);
            json.out << ',';
            json.key("width");
            json.number(box.image.width);
            json.out << ',';
            json.key("height");
            json.number(box.image.height);
            json.out << ',';
            json.key("floating");
            json.out << "true}";
        }
    }
    json.out << "],";
    json.key("unresolvedImages");
    json.out << '[';
    for (std::size_t i = 0; i < layout.unresolvedImages.size(); ++i) {
        const auto &issue = layout.unresolvedImages[i];
        json.out << (i ? "," : "") << '{';
        json.key("paragraphId");
        json.out << issue.anchor.paragraphId << ',';
        json.key("offset");
        json.out << issue.anchor.offset << ',';
        json.key("reason");
        json.string(issue.reason);
        json.out << '}';
    }
    json.out << "],";
    json.key("furniture");
    json.out << '[';
    const auto furniture = layout.furniture();
    for (std::size_t i = 0; i < furniture.size(); ++i) {
        const auto &line = furniture[i];
        json.out << (i ? "," : "") << '{';
        json.key("kind");
        json.string(bandKind(line, layout.pageStyle(line.page)));
        json.out << ',';
        lineFields(json, line);
        json.out << '}';
    }
    json.out << "],";
    json.key("furnitureCells");
    json.out << '[';
    for (std::size_t i = 0; i < layout.bandCells.size(); ++i) {
        const auto &cell = layout.bandCells[i];
        json.out << (i ? "," : "") << '{';
        json.key("page");
        json.out << cell.page;
        for (const auto &[name, value] : {std::pair{"x", cell.x}, {"y", cell.y},
                                          {"width", cell.width}, {"height", cell.height}}) {
            json.out << ',';
            json.key(name);
            json.number(value);
        }
        json.out << '}';
    }
    json.out << "],";
    json.key("noteSeparators");
    json.out << '[';
    for (std::size_t i = 0; i < layout.noteSeparators.size(); ++i) {
        json.out << (i ? "," : "") << '{';
        json.key("page");
        json.out << layout.noteSeparators[i].first << ',';
        json.key("y");
        json.number(layout.noteSeparators[i].second);
        json.out << '}';
    }
    json.out << "]}";
    return json.out.str();
}
} // namespace wf
