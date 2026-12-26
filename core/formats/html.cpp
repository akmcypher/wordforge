#include "core/formats/html.hpp"
#include <QColor>
#include <QTextBlock>
#include <QTextDocument>
#include <QTextFragment>
#include <QTextCursor>
#include <QTextList>
#include <QTextTable>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>
#include <set>
#include <stdexcept>
namespace wf {
namespace {
constexpr std::size_t maxHtmlBytes = 4 * 1024 * 1024;
constexpr std::size_t maxHtmlParagraphs = 50000;
// Qt's HTML reader takes time quadratic in element nesting (about 4 s at 16,000 levels).
constexpr std::size_t maxHtmlDepth = 256;

// The deepest element nesting in `html`, counting elements that need a closing tag.
// Elements HTML closes implicitly or that never close (p, li, td, br, img...) are not
// counted, so ordinary pages with unclosed paragraphs or list items are not refused.
std::size_t htmlNesting(std::string_view html) {
    static constexpr std::string_view implicit[]{
        "p",     "li",    "dt",   "dd",     "tr",    "td",    "th",     "option",
        "br",    "hr",    "img",  "meta",   "link",  "input", "col",    "area",
        "base",  "wbr",   "source", "embed", "param", "track", "colgroup", "thead",
        "tbody", "tfoot", "rt",   "rp"};
    std::size_t depth = 0, deepest = 0, close = 0; // close: the next '>' (linear overall)
    for (auto at = html.find('<'); at != std::string_view::npos; at = html.find('<', at + 1)) {
        const bool closing = at + 1 < html.size() && html[at + 1] == '/';
        const auto start = at + 1 + closing;
        auto end = start;
        while (end < html.size() && (std::isalnum(static_cast<unsigned char>(html[end])) ||
                                     html[end] == '-' || html[end] == ':'))
            ++end;
        if (end == start)
            continue; // comments, doctypes, processing instructions, a stray '<'
        std::string name(html.substr(start, end - start));
        std::ranges::transform(name, name.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
        if (std::ranges::find(implicit, name) != std::end(implicit))
            continue;
        if (close != std::string_view::npos && close < end)
            close = html.find('>', end);
        if (!closing && close != std::string_view::npos && html[close - 1] == '/')
            continue; // self-closing
        if (closing)
            depth -= depth > 0;
        else
            deepest = std::max(deepest, ++depth);
    }
    return deepest;
}

class HtmlTextDocument : public QTextDocument {
  protected:
    QVariant loadResource(int, const QUrl &) override {
        // Return a valid empty resource so the application-wide provider is bypassed too.
        return QByteArray{};
    }
};

QString cssColor(std::uint32_t argb) {
    return QColor::fromRgba(argb).name(QColor::HexRgb);
}
QString runCss(const CharacterStyle &s, bool standalone) {
    QString css = "font-family:'" + QString::fromStdString(s.family).toHtmlEscaped() +
                  "';font-size:" + QString::number(s.size) + "pt;color:" + cssColor(s.color) + ";";
    if (s.bold)
        css += "font-weight:bold;";
    else if (standalone)
        css += "font-weight:normal;";
    if (s.italic)
        css += "font-style:italic;";
    else if (standalone)
        css += "font-style:normal;";
    if (s.baseline != TextBaseline::Normal)
        css += s.baseline == TextBaseline::Superscript ? "vertical-align:super;" : "vertical-align:sub;";
    if (s.underline || s.strike)
        css += QString("text-decoration:%1%2;")
                   .arg(s.underline ? "underline " : "")
                   .arg(s.strike ? "line-through" : "");
    if (s.underline && s.underlineStyle != UnderlineStyle::Single)
        css += s.underlineStyle == UnderlineStyle::Thick
                   ? QString("text-decoration-thickness:2px;")
                   : QString("text-decoration-style:%1;")
                         .arg(s.underlineStyle == UnderlineStyle::Double   ? "double"
                              : s.underlineStyle == UnderlineStyle::Dotted ? "dotted"
                              : s.underlineStyle == UnderlineStyle::Dashed ? "dashed"
                                                                           : "wavy");
    if (s.caps)
        css += "text-transform:uppercase;";
    else if (s.smallCaps)
        css += "font-variant:small-caps;";
    if (s.highlight)
        css += "background-color:" + cssColor(s.highlight) + ";";
    return css;
}
double clamp(double value, double low, double high) {
    return std::isfinite(value) ? std::clamp(value, low, high) : low;
}
// Very light text is usually a dark web theme; on a white page it would be invisible.
bool tooLight(const QColor &color) {
    return color.lightnessF() > 0.92;
}
template <class Paragraphs>
QString renderHtml(const Paragraphs &fragment, bool standalone, const Document *document = nullptr) {
    QString html = standalone ? "<!doctype html><html><head><meta charset=\"utf-8\"></head><body>"
                              : "<html><body>";
    QString openList;
    const auto closeList = [&] {
        if (!openList.isEmpty())
            html += "</" + openList + ">";
        openList.clear();
    };
    // The table being written, and its current row and cell.
    const Table *table = nullptr;
    std::size_t row = 0, column = 0;
    bool rowOpen = false, cellOpen = false, covered = false;
    const auto closeTable = [&] {
        if (!table)
            return;
        closeList();
        if (cellOpen)
            html += "</td>";
        html += QString("</tr>") + (row < table->headerRows ? "</thead>" : "</tbody>") + "</table>";
        table = nullptr;
        rowOpen = cellOpen = covered = false;
    };
    for (const auto &p : fragment) {
        if (document) {
            const Table *current = nullptr;
            if (p.cell)
                for (const auto &candidate : document->tables)
                    if (candidate.id == p.cell->tableId)
                        current = &candidate;
            if (current != table) {
                closeTable();
                if (current) {
                    closeList();
                    html += "<table border=\"1\" cellspacing=\"0\" cellpadding=\"4\" width=\"100%\">";
                    table = current;
                }
            }
            if (table && (!rowOpen || p.cell->row != row || p.cell->column != column)) {
                closeList();
                if (cellOpen)
                    html += "</td>";
                cellOpen = false;
                if (!rowOpen || p.cell->row != row) {
                    const auto header = table->headerRows;
                    if (rowOpen)
                        html += "</tr>";
                    if (!rowOpen)
                        html += header ? "<thead>" : "<tbody>";
                    else if (row < header && p.cell->row >= header)
                        html += "</thead><tbody>";
                    html += "<tr>";
                    rowOpen = true;
                }
                row = p.cell->row;
                column = p.cell->column;
                const auto *merge = table->mergeAt(row, column);
                covered = merge && (merge->row != row || merge->column != column);
                if (!covered) {
                    html += "<td";
                    if (merge && merge->rows > 1)
                        html += QString(" rowspan=\"%1\"").arg(merge->rows);
                    if (merge && merge->columns > 1)
                        html += QString(" colspan=\"%1\"").arg(merge->columns);
                    if (!table->widths.empty() && row == 0) {
                        double total = 0, width = 0;
                        for (std::size_t c = 0; c < table->columns; ++c) {
                            total += table->widths[c];
                            if (c >= column && c < column + (merge ? merge->columns : 1))
                                width += table->widths[c];
                        }
                        html += " width=\"" + QString::number(width * 100 / total, 'f', 2) + "%\"";
                    }
                    html += ">";
                    cellOpen = true;
                }
            }
            if (table && covered)
                continue; // a covered cell's (empty) paragraph is part of the merged cell
        }
        const QString list = p.list == ListKind::Bullet    ? "ul"
                             : p.list == ListKind::Decimal ? "ol"
                                                           : "";
        if (list != openList) {
            if (!openList.isEmpty())
                html += "</" + openList + ">";
            if (!list.isEmpty())
                html += "<" + list + ">";
            openList = list;
        }
        const QString tag = !list.isEmpty()                             ? "li"
                            : p.style == "Heading1"                       ? "h1"
                            : p.style == "Heading2"                       ? "h2"
                                                                     : "p";
        const char *align[] = {"left", "center", "right", "justify"};
        const auto length = [standalone](double points) {
            return standalone ? QString::number(points * 4 / 3, 'g', 16) + "px"
                              : QString::number(points) + "pt";
        };
        html += QString("<%1 style=\"text-align:%2;margin-top:%3;margin-bottom:%4;"
                        "margin-left:%5;margin-right:%6;text-indent:%7;line-height:%8%;%9\">")
                    .arg(tag)
                    .arg(align[static_cast<int>(p.alignment)])
                    .arg(length(p.spaceBefore))
                    .arg(length(p.spaceAfter))
                    .arg(length(p.indentLeft))
                    .arg(length(p.indentRight))
                    .arg(length(p.indentFirstLine))
                    .arg(std::lround(p.lineSpacing * 100))
                    .arg(standalone ? "white-space:pre-wrap;" : "");
        for (const auto &run : p.runs)
            if (!run.atom() && !run.text().empty()) {
                if (standalone && run.text().size() > maxHtmlBytes)
                    throw std::invalid_argument("HTML export exceeds the 4 MiB limit");
                auto span = "<span style=\"" + runCss(run.style, standalone) + "\">" +
                            QString::fromStdU16String(run.text()).toHtmlEscaped().replace(
                                '\t', "&#9;") +
                            "</span>";
                if (!run.link.empty())
                    span = "<a href=\"" + QString::fromStdString(run.link).toHtmlEscaped() +
                           "\">" + span + "</a>";
                html += span;
                if (standalone && static_cast<std::size_t>(html.size()) > maxHtmlBytes)
                    throw std::invalid_argument("HTML export exceeds the 4 MiB limit");
            }
        html += "</" + tag + ">";
    }
    closeTable();
    closeList();
    return html + "</body></html>";
}

struct StyledText {
    CharacterStyle style;
    std::string link;
    std::u16string text;
    bool operator==(const StyledText &) const = default;
};

std::vector<StyledText> styledText(const Paragraph &paragraph) {
    std::vector<StyledText> result;
    for (const auto &run : paragraph.runs) {
        if (!result.empty() && result.back().style == run.style && result.back().link == run.link)
            result.back().text += run.text();
        else
            result.push_back({run.style, run.link, run.text()});
    }
    return result;
}

bool equivalentParagraphFormat(ParagraphFormat source, const ParagraphFormat &restored) {
    // Qt reads HTML margins and indents as whole CSS pixels. The file still stores the
    // original dimensions. Compare the reopened values within half a CSS pixel.
    for (const auto member : {&ParagraphFormat::spaceBefore, &ParagraphFormat::spaceAfter,
                              &ParagraphFormat::indentLeft, &ParagraphFormat::indentRight,
                              &ParagraphFormat::indentFirstLine})
        if (std::abs(source.*member - restored.*member) <= 0.375 + 1e-9)
            source.*member = restored.*member;
    if (std::abs(source.lineSpacing - restored.lineSpacing) <= 0.005 + 1e-9)
        source.lineSpacing = restored.lineSpacing;
    return source == restored;
}
} // namespace

QString fragmentToHtml(const std::vector<Paragraph> &fragment) {
    return renderHtml(fragment, false);
}

namespace {
// One QTextDocument block as a paragraph (its runs may still hold line breaks).
Paragraph blockParagraph(const QTextBlock &block, const CharacterStyle &base) {
    Paragraph p;
    p.runs.clear();
    const auto format = block.blockFormat();
    const auto horizontal = format.alignment() & Qt::AlignHorizontal_Mask;
    p.alignment = (horizontal & Qt::AlignJustify) == Qt::AlignJustify ? Alignment::Justify
                  : horizontal & Qt::AlignHCenter                    ? Alignment::Center
                  : horizontal & Qt::AlignRight                      ? Alignment::Right
                                                                     : Alignment::Left;
    if (auto *list = block.textList()) {
        const auto style = list->format().style();
        p.list = style == QTextListFormat::ListDecimal ||
                         style == QTextListFormat::ListLowerAlpha ||
                         style == QTextListFormat::ListUpperAlpha ||
                         style == QTextListFormat::ListLowerRoman ||
                         style == QTextListFormat::ListUpperRoman
                     ? ListKind::Decimal
                     : ListKind::Bullet;
    }
    if (format.headingLevel() == 1)
        p.style = "Heading1";
    else if (format.headingLevel() >= 2)
        p.style = "Heading2";
    // Qt reports CSS margins in pixels at 96 dpi; Wordforge uses points.
    p.spaceBefore = clamp(format.topMargin() * 0.75, 0, 200);
    p.spaceAfter = clamp(format.bottomMargin() * 0.75, 0, 200);
    p.indentLeft = clamp(format.leftMargin() * 0.75, 0, 144);
    p.indentRight = clamp(format.rightMargin() * 0.75, 0, 144);
    p.indentFirstLine = clamp(format.textIndent() * 0.75, -p.indentLeft, 144);
    if (format.lineHeightType() == QTextBlockFormat::ProportionalHeight)
        p.lineSpacing = clamp(format.lineHeight() / 100.0, 1, 3);
    for (auto it = block.begin(); !it.atEnd(); ++it) {
        const auto piece = it.fragment();
        if (!piece.isValid())
            continue;
        std::u16string text;
        for (const auto ch : piece.text()) {
            if (ch == QChar::LineSeparator || ch == QChar::ParagraphSeparator)
                text += u'\n';
            else if (ch == u'\t' || (ch.unicode() >= 32 && ch != QChar::ObjectReplacementCharacter &&
                                      ch.unicode() != 0x7f))
                text += ch.unicode();
        }
        if (text.empty())
            continue;
        const auto f = piece.charFormat();
        CharacterStyle style = base;
        const auto families = f.fontFamilies().toStringList();
        if (!families.isEmpty()) {
            const auto family = families.front().trimmed().toUtf8();
            if (!family.isEmpty() && family.size() <= 256 &&
                std::none_of(family.begin(), family.end(), [](unsigned char ch) { return ch < 32; }))
                style.family = family.toStdString();
        }
        if (f.fontPointSize() > 0)
            style.size = clamp(f.fontPointSize(), 1, 200);
        else if (f.hasProperty(QTextFormat::FontPixelSize))
            style.size = clamp(f.intProperty(QTextFormat::FontPixelSize) * 0.75, 1, 200);
        style.size = std::round(style.size * 2) / 2;
        style.bold = f.fontWeight() >= QFont::DemiBold;
        style.italic = f.fontItalic();
        style.underline = f.fontUnderline();
        if (style.underline)
            style.underlineStyle =
                f.underlineStyle() == QTextCharFormat::DashUnderline ? UnderlineStyle::Dashed
                : f.underlineStyle() == QTextCharFormat::DotLine     ? UnderlineStyle::Dotted
                : f.underlineStyle() == QTextCharFormat::WaveUnderline ? UnderlineStyle::Wavy
                                                                       : UnderlineStyle::Single;
        style.strike = f.fontStrikeOut();
        style.caps = f.fontCapitalization() == QFont::AllUppercase;
        style.smallCaps = f.fontCapitalization() == QFont::SmallCaps;
        style.baseline = f.verticalAlignment() == QTextCharFormat::AlignSuperScript ? TextBaseline::Superscript :
                         f.verticalAlignment() == QTextCharFormat::AlignSubScript ? TextBaseline::Subscript : TextBaseline::Normal;
        if (f.foreground().style() != Qt::NoBrush) {
            const auto color = f.foreground().color();
            if (color.alpha() > 0 && !tooLight(color))
                style.color = color.rgba();
        }
        if (f.background().style() != Qt::NoBrush) {
            const auto color = f.background().color();
            style.highlight = color.alpha() > 0 && !tooLight(color) ? color.rgba() : 0;
        }
        p.runs.push_back({std::move(text), style});
        if (f.isAnchor() && !f.anchorHref().isEmpty()) {
            try {
                const auto target = f.anchorHref().trimmed().toStdString();
                validateLink(target);
                p.runs.back().link = target;
            } catch (const std::exception &) {
                // Unusable or unsafe targets (javascript:...) paste as plain text.
            }
        }
    }
    if (p.runs.empty())
        p.runs.push_back({u"", base});
    return p;
}
} // namespace

std::vector<Paragraph> fragmentFromHtml(const QString &html, const CharacterStyle &base) {
    HtmlTextDocument document;
    document.setHtml(html);
    std::vector<Paragraph> fragment;
    for (auto block = document.begin(); block.isValid(); block = block.next())
        fragment.push_back(blockParagraph(block, base));
    // Qt adds an empty final block after closing tags; do not paste a stray paragraph.
    while (fragment.size() > 1 && fragment.back().text().empty())
        fragment.pop_back();
    return fragment;
}

Document parseHtml(std::string_view bytes) {
    if (bytes.size() > maxHtmlBytes)
        throw std::invalid_argument("HTML exceeds the 4 MiB import limit");
    if (bytes.starts_with("\xef\xbb\xbf"))
        bytes.remove_prefix(3);
    if (bytes.find('\0') != std::string_view::npos)
        throw std::invalid_argument("HTML must use UTF-8 encoding");
    if (htmlNesting(bytes) > maxHtmlDepth)
        throw std::invalid_argument("HTML nests elements more than 256 levels deep");
    const auto html = QString::fromStdU16String(utf16(std::string(bytes)));
    HtmlTextDocument source;
    source.setHtml(html);
    // Tables that open as Wordforge tables: not nested in or holding another table, and
    // within Wordforge's limits. The others keep their cells' text as body paragraphs.
    std::set<const QTextTable *> refused;
    struct Block {
        Paragraph paragraph;
        const QTextTable *table;
        int row, column;
    };
    std::vector<Block> blocks;
    for (auto block = source.begin(); block.isValid(); block = block.next()) {
        std::vector<const QTextTable *> chain;
        for (auto *frame = QTextCursor(block).currentFrame(); frame; frame = frame->parentFrame())
            if (const auto *table = qobject_cast<const QTextTable *>(frame))
                chain.push_back(table);
        if (chain.size() > 1)
            refused.insert(chain.begin(), chain.end());
        for (const auto *table : chain)
            if (table->rows() > 1000 || table->columns() > 10)
                refused.insert(table);
        Block item{blockParagraph(block, {}), chain.empty() ? nullptr : chain.front(), 0, 0};
        if (item.table) {
            const auto cell = item.table->cellAt(block.position());
            item.row = cell.row();
            item.column = cell.column();
        }
        blocks.push_back(std::move(item));
    }
    for (auto &block : blocks)
        if (refused.contains(block.table))
            block.table = nullptr;
    // Qt adds an empty block after every table. Keep it only where Wordforge needs a body
    // paragraph: between two tables and after a final table.
    for (std::size_t i = blocks.size(); i-- > 1;)
        if (!blocks[i].table && blocks[i - 1].table && blocks[i].paragraph.text().empty() &&
            i + 1 < blocks.size() && !blocks[i + 1].table)
            blocks.erase(blocks.begin() + static_cast<std::ptrdiff_t>(i));
    // Qt adds an empty final block after closing tags; do not open a stray paragraph.
    while (blocks.size() > 1 && !blocks.back().table && blocks.back().paragraph.text().empty() &&
           !blocks[blocks.size() - 2].table)
        blocks.pop_back();

    Document document;
    document.paragraphs.clear();
    const auto add = [&](Paragraph paragraph) {
        if (document.paragraphs.size() == maxHtmlParagraphs)
            throw std::invalid_argument("HTML exceeds the paragraph import limit");
        if (paragraph.runs.empty())
            paragraph.runs.push_back({u"", {}});
        paragraph.id = document.allocateId();
        document.paragraphs.push_back(std::move(paragraph));
    };
    // A block's paragraphs: one per line break.
    const auto lines = [](const Paragraph &block) {
        std::vector<Paragraph> result;
        Paragraph paragraph;
        static_cast<ParagraphFormat &>(paragraph) = block;
        paragraph.style = block.style;
        paragraph.runs.clear();
        for (const auto &run : block.runs) {
            const auto &text = run.text();
            const auto link = externalLink(run.link) ? run.link : std::string{};
            for (std::size_t start = 0; start < text.size();) {
                const auto lineBreak = text.find(u'\n', start);
                if (lineBreak != start) {
                    paragraph.runs.push_back({text.substr(start, lineBreak - start), run.style});
                    paragraph.runs.back().link = link;
                }
                if (lineBreak == std::u16string::npos)
                    break;
                result.push_back(paragraph);
                paragraph.runs.clear();
                start = lineBreak + 1;
            }
        }
        result.push_back(std::move(paragraph));
        return result;
    };
    const QTextTable *open = nullptr;
    std::map<std::pair<int, int>, std::vector<Paragraph>> cells;
    const auto closeTable = [&] {
        if (!open)
            return;
        Table grid;
        grid.id = document.allocateId();
        grid.rows = static_cast<std::size_t>(open->rows());
        grid.columns = static_cast<std::size_t>(open->columns());
        grid.headerRows = static_cast<std::size_t>(std::clamp(open->format().headerRowCount(), 0, open->rows()));
        // Column widths given as lengths or percentages are kept as relative widths.
        const auto constraints = open->format().columnWidthConstraints();
        if (constraints.size() == open->columns() &&
            std::ranges::all_of(constraints, [&](const QTextLength &length) {
                return length.type() != QTextLength::VariableLength &&
                       length.type() == constraints.front().type() && length.rawValue() > 0;
            }))
            for (const auto &length : constraints)
                grid.widths.push_back(std::clamp(length.rawValue() *
                                                     (length.type() == QTextLength::FixedLength ? 0.75 : 4.68),
                                                 1.0, 2880.0));
        for (int r = 0; r < open->rows(); ++r)
            for (int c = 0; c < open->columns(); ++c) {
                const auto cell = open->cellAt(r, c);
                if (cell.row() == r && cell.column() == c && (cell.rowSpan() > 1 || cell.columnSpan() > 1))
                    grid.merges.push_back({static_cast<std::size_t>(r), static_cast<std::size_t>(c),
                                           static_cast<std::size_t>(std::min(cell.rowSpan(), open->rows() - r)),
                                           static_cast<std::size_t>(std::min(cell.columnSpan(), open->columns() - c))});
                auto &paragraphs = cells[{r, c}];
                if (paragraphs.empty())
                    paragraphs.emplace_back().runs = {{u"", {}}};
                for (auto &paragraph : paragraphs) {
                    paragraph.cell = TableCell{grid.id, static_cast<std::size_t>(r), static_cast<std::size_t>(c)};
                    add(std::move(paragraph));
                }
            }
        std::erase_if(grid.merges, [](const CellMerge &merge) { return merge.rows * merge.columns < 2; });
        document.tables.push_back(std::move(grid));
        cells.clear();
        open = nullptr;
    };
    for (const auto &block : blocks) {
        if (block.table != open) {
            closeTable();
            if (block.table && !document.paragraphs.empty() && document.paragraphs.back().cell)
                add({}); // tables need a body paragraph between them
            open = block.table;
        }
        for (auto &paragraph : lines(block.paragraph)) {
            if (open)
                cells[{block.row, block.column}].push_back(std::move(paragraph));
            else
                add(std::move(paragraph));
        }
    }
    closeTable();
    if (document.paragraphs.empty() || document.paragraphs.back().cell)
        add({});
    adoptStyles(document);
    validateDocument(document);
    return document;
}

std::string serializeHtml(const Document &document) {
    validateDocument(document);
    if (!document.images.empty() || !document.footnotes.empty() ||
        !document.comments.empty() || !document.bookmarks.empty() || !document.fields.empty() ||
        !document.controls.empty() || !document.editableRegions.empty() || document.protection != Protection{} ||
        !document.revisions.empty() || document.trackChanges || !document.lists.empty() ||
        document.preserved || document.docxSource || document.page != PageStyle{} ||
        document.styles != builtinStyles())
        throw std::invalid_argument("HTML export would omit document structures or settings");
    if (document.paragraphs.size() > maxHtmlParagraphs)
        throw std::invalid_argument("HTML export exceeds the paragraph limit");
    for (const auto &table : document.tables) {
        if (table.parent)
            throw std::invalid_argument("HTML export does not support tables inside table cells");
        // HTML keeps a table's grid, merged cells, header rows and column widths only.
        Table plain;
        plain.id = table.id;
        plain.rows = table.rows;
        plain.columns = table.columns;
        plain.widths = table.widths;
        plain.merges = table.merges;
        plain.headerRows = table.headerRows;
        if (table != plain)
            throw std::invalid_argument("HTML export does not preserve table borders, shading or cell formatting");
    }
    for (const auto &paragraph : document.paragraphs) {
        if (paragraph.sectionBreak)
            throw std::invalid_argument("HTML export does not preserve section breaks");
        for (const auto &run : paragraph.runs)
            if (run.atom() || run.tracked() || !run.characterStyle.empty() ||
                run.style.family.find_first_of("'\\") != std::string::npos ||
                (!run.link.empty() && !externalLink(run.link)))
                throw std::invalid_argument("HTML export cannot represent a text run");
    }
    const auto bytes = renderHtml(document.paragraphs, true, &document).toUtf8().toStdString();
    const auto restored = parseHtml(bytes);
    if (document.paragraphs.size() != restored.paragraphs.size())
        throw std::invalid_argument("HTML export would change the document's paragraphs");
    for (std::size_t i = 0; i < document.paragraphs.size(); ++i) {
        const auto &original = document.paragraphs[i];
        const auto &result = restored.paragraphs[i];
        if (original.style != result.style || !equivalentParagraphFormat(original, result))
            throw std::invalid_argument("HTML export would change paragraph formatting at paragraph " +
                                        std::to_string(i + 1));
        if (styledText(original) != styledText(result))
            throw std::invalid_argument("HTML export would change text or character formatting at paragraph " +
                                        std::to_string(i + 1));
        if (original.cell.has_value() != result.cell.has_value() ||
            (original.cell && (original.cell->row != result.cell->row ||
                               original.cell->column != result.cell->column)))
            throw std::invalid_argument("HTML export would change table cells at paragraph " +
                                        std::to_string(i + 1));
    }
    if (document.tables.size() != restored.tables.size())
        throw std::invalid_argument("HTML export would change the document's tables");
    for (std::size_t i = 0; i < document.tables.size(); ++i) {
        const auto &original = document.tables[i];
        const auto &result = restored.tables[i];
        bool widths = original.widths.size() == result.widths.size();
        if (widths && !original.widths.empty()) {
            double a = 0, b = 0;
            for (std::size_t c = 0; c < original.widths.size(); ++c)
                a += original.widths[c], b += result.widths[c];
            for (std::size_t c = 0; c < original.widths.size(); ++c)
                widths = widths && std::abs(original.widths[c] / a - result.widths[c] / b) < 0.001;
        }
        if (original.rows != result.rows || original.columns != result.columns ||
            original.merges != result.merges || original.headerRows != result.headerRows || !widths)
            throw std::invalid_argument("HTML export would change table " + std::to_string(i + 1));
    }
    return bytes;
}
} // namespace wf
