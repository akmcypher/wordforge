#include "core/layout/layout.hpp"
#include <atomic>
#include <bit>
#include <algorithm>
#include <cmath>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <unicode/ubrk.h>
#include <unordered_set>
namespace wf {
namespace {
// The width of a line of text[start, end) without the spaces that end it. Word lets those
// hang past the right edge: they never push a word onto the next line, and centred and
// right-aligned lines are placed by their last visible character.
double visibleWidth(const ShapedLine &line, const std::u16string &text, std::size_t end) {
    auto trailing = end;
    while (trailing > 0 && text[trailing - 1] == u' ')
        --trailing;
    double hanging = 0;
    for (const auto &run : line.runs)
        for (const auto &glyph : run.glyphs)
            if (glyph.cluster >= trailing && glyph.cluster < end && text[glyph.cluster] == u' ')
                hanging += glyph.advance;
    return line.width - hanging;
}
// Justified lines: spreads `extra` points over the line's spaces before `end` (trailing
// spaces excluded), moving every glyph, picture and run right of each widened space.
void justify(ShapedLine &line, const std::u16string &text, std::size_t end, double extra) {
    auto trailing = end;
    while (trailing > 0 && text[trailing - 1] == u' ')
        --trailing;
    auto stretches = [&](const Glyph &glyph) {
        return glyph.cluster < trailing && text[glyph.cluster] == u' ';
    };
    std::vector<double> spaces; // left edges of the stretchable spaces, in line coordinates
    for (const auto &run : line.runs)
        for (const auto &glyph : run.glyphs)
            if (stretches(glyph))
                spaces.push_back(run.x + glyph.x);
    if (spaces.empty() || extra <= 0)
        return;
    std::sort(spaces.begin(), spaces.end());
    const double each = extra / static_cast<double>(spaces.size());
    auto shift = [&](double x) { // total widening of the spaces that start left of x
        const auto count =
            std::lower_bound(spaces.begin(), spaces.end(), x - 1e-6) - spaces.begin();
        return each * static_cast<double>(count);
    };
    for (auto &run : line.runs) {
        const double oldX = run.x;
        run.x = oldX + shift(oldX + 1e-6);
        for (auto &glyph : run.glyphs) {
            const double at = oldX + glyph.x;
            glyph.x = at + shift(at) - run.x;
            if (stretches(glyph)) {
                glyph.advance += each;
                run.width += each;
            }
        }
    }
    line.width += extra;
}
// Drops a line's glyphs and caret stops, keeping its geometry (see Line::released).
void releaseLine(Line &line) {
    std::vector<GlyphRun>().swap(line.shaped.runs);
    if (line.listLabel && line.listLabel->released)
        line.listLabel = line.listLabel->released;
    std::vector<CaretStop>().swap(line.caretStops);
    line.released = true;
}
void addStop(Line &line, std::size_t offset, double x) {
    line.caretStops.push_back({static_cast<std::uint32_t>(offset), static_cast<float>(x)});
}
void stops(Line &line, const std::vector<std::size_t> &paragraphBoundaries) {
    struct Cluster {
        double left = std::numeric_limits<double>::max(), right = 0;
    };
    for (const auto &run : line.shaped.runs) {
        if (run.glyphs.empty() || run.tab) {
            addStop(line, run.start, run.x + (run.rtl ? run.width : 0));
            addStop(line, run.end, run.x + (run.rtl ? 0 : run.width));
            continue;
        }
        std::map<std::size_t, Cluster> clusters;
        for (const auto &glyph : run.glyphs) {
            auto &cluster = clusters[glyph.cluster];
            cluster.left = std::min(cluster.left, run.x + glyph.x);
            cluster.right = std::max(cluster.right, run.x + glyph.x + glyph.advance);
        }
        for (auto it = clusters.begin(); it != clusters.end(); ++it) {
            const auto next = std::next(it);
            const auto end = next == clusters.end() ? run.end : next->first;
            std::vector<std::size_t> boundaries{it->first};
            for (auto p = std::upper_bound(paragraphBoundaries.begin(), paragraphBoundaries.end(),
                                           it->first);
                 p != paragraphBoundaries.end() && *p < end; ++p)
                boundaries.push_back(*p);
            boundaries.push_back(end);
            for (std::size_t n = 0; n < boundaries.size(); ++n) {
                auto fraction = static_cast<double>(n) / (boundaries.size() - 1);
                if (run.rtl)
                    fraction = 1 - fraction;
                addStop(line, boundaries[n],
                        it->second.left + fraction * (it->second.right - it->second.left));
            }
        }
    }
    if (line.caretStops.empty())
        addStop(line, line.start, 0);
}
} // namespace
namespace {
// Order-sensitive 64-bit hash of pagination inputs; equal keys mean equal inputs.
struct Key {
    std::uint64_t value = 0xcbf29ce484222325ull;
    Key &add(std::uint64_t x) {
        value ^= x + 0x9e3779b97f4a7c15ull + (value << 6) + (value >> 2);
        return *this;
    }
    Key &add(double x) {
        return add(std::bit_cast<std::uint64_t>(x));
    }
    Key &add(bool x) {
        return add(static_cast<std::uint64_t>(x));
    }
    Key &add(const std::u16string &x) {
        return add(static_cast<std::uint64_t>(std::hash<std::u16string>{}(x)));
    }
    Key &add(const std::string &x) {
        return add(static_cast<std::uint64_t>(std::hash<std::string>{}(x)));
    }
    Key &add(const CharacterStyle &s) {
        return add(static_cast<std::uint64_t>(s.baseline)).add(s.family).add(s.size).add(s.bold)
            .add(s.italic).add(s.underline)
            .add(static_cast<std::uint64_t>(s.underlineStyle)).add(s.strike).add(s.caps).add(s.smallCaps)
            .add(static_cast<std::uint64_t>(s.color)).add(static_cast<std::uint64_t>(s.highlight))
            .add(s.spacing);
    }
    Key &geometry(const PageStyle &page) {
        return add(page.width).add(page.height).add(page.marginTop).add(page.marginBottom)
            .add(page.marginLeft).add(page.marginRight)
            .add(static_cast<std::uint64_t>(page.columns)).add(page.columnGap);
    }
};
std::uint64_t tableKey(const Table &table);
// What a header or footer shows, formatted or plain.
void addBand(Key &key, const PageBand &band) {
    key.add(band.left).add(band.center).add(band.right).add(bool(band.content));
    if (!band.content)
        return;
    for (const auto &table : band.content->tables) {
        key.add(tableKey(table)).add(static_cast<std::uint64_t>(table.border.style));
        for (const auto &side : table.cellBorders)
            key.add(static_cast<std::uint64_t>(side.border.style));
        if (const auto &cell = table.parent)
            key.add(cell->tableId).add(static_cast<std::uint64_t>(cell->row))
                .add(static_cast<std::uint64_t>(cell->column));
    }
    for (const auto &p : band.content->paragraphs) {
        key.add(static_cast<std::uint64_t>(p.alignment)).add(p.indentLeft).add(p.indentRight)
            .add(p.indentFirstLine).add(p.spaceBefore).add(p.spaceAfter).add(p.lineSpacing)
            .add(static_cast<std::uint64_t>(p.lineHeight.rule))
            .add(static_cast<std::uint64_t>(p.lineHeight.twips));
        if (p.cell)
            key.add(p.cell->tableId).add(static_cast<std::uint64_t>(p.cell->row))
                .add(static_cast<std::uint64_t>(p.cell->column));
        for (const auto &tab : p.tabs)
            key.add(tab.position).add(static_cast<std::uint64_t>(tab.alignment))
                .add(static_cast<std::uint64_t>(tab.leader));
        for (const auto &run : p.runs) {
            key.add(run.text()).add(run.style);
            if (const auto *image = run.image()) {
                key.add(image->resourceId).add(image->width).add(image->height)
                    .add(image->floating.has_value());
                if (const auto &f = image->floating)
                    key.add(f->x).add(f->y).add(static_cast<std::uint64_t>(f->horizontal))
                        .add(static_cast<std::uint64_t>(f->vertical)).add(f->behindText);
            }
        }
    }
}
std::uint64_t tableKey(const Table &table) {
    Key key;
    key.add(table.id).add(static_cast<std::uint64_t>(table.rows))
        .add(static_cast<std::uint64_t>(table.columns)).add(table.border.width)
        .add(static_cast<std::uint64_t>(table.border.color));
    for (auto width : table.widths)
        key.add(width);
    for (const auto &merge : table.merges)
        key.add(static_cast<std::uint64_t>(merge.row)).add(static_cast<std::uint64_t>(merge.column))
            .add(static_cast<std::uint64_t>(merge.rows))
            .add(static_cast<std::uint64_t>(merge.columns));
    for (const auto &shade : table.shading)
        key.add(static_cast<std::uint64_t>(shade.row)).add(static_cast<std::uint64_t>(shade.column))
            .add(static_cast<std::uint64_t>(shade.color));
    for (const auto &item : table.cellBorders)
        key.add(static_cast<std::uint64_t>(item.row)).add(static_cast<std::uint64_t>(item.column))
            .add(static_cast<std::uint64_t>(item.side)).add(item.border.width)
            .add(static_cast<std::uint64_t>(item.border.color));
    auto padding = [&](CellPadding p) { key.add(p.top).add(p.right).add(p.bottom).add(p.left); };
    padding(table.padding);
    key.add(table.minimumRowHeight);
    for (const auto &height : table.rowHeights)
        key.add(static_cast<std::uint64_t>(height.rule)).add(height.points);
    key.add(static_cast<std::uint64_t>(table.headerRows));
    for (bool flag : table.rowCantSplit)
        key.add(static_cast<std::uint64_t>(flag));
    for (const auto &format : table.cellFormats) {
        key.add(static_cast<std::uint64_t>(format.row)).add(static_cast<std::uint64_t>(format.column))
            .add(static_cast<std::uint64_t>(format.alignment));
        padding(format.padding);
    }
    return key.value;
}
// Header and footer lines are marked so incremental composition can tell them apart from
// footnote and endnote lines (Layout::bands and Layout::notes).
constexpr std::size_t bandLine = noBox;
// The padding of the cell a band paragraph is in.
CellPadding cellPadding(const BandContent &content, const Paragraph &paragraph) {
    for (const auto &table : content.tables)
        if (paragraph.cell && table.id == paragraph.cell->tableId) {
            const auto *merge = table.mergeAt(paragraph.cell->row, paragraph.cell->column);
            return merge ? table.paddingAt(merge->row, merge->column)
                         : table.paddingAt(paragraph.cell->row, paragraph.cell->column);
        }
    return {};
}
// A band paragraph's runs as shown: page numbers in place, without the pictures placed on the
// page, and with those in the line no wider than `width` allows.
std::vector<Run> bandRuns(const Paragraph &paragraph, double width, const std::u16string &number,
                          const std::u16string &pages) {
    std::vector<Run> runs;
    for (const auto &run : paragraph.runs) {
        if (run.image()) {
            if (!run.image()->floating) {
                auto fitted = *run.image();
                const double room = width - paragraph.indentLeft - paragraph.indentRight -
                                    std::max(0.0, paragraph.indentFirstLine);
                if (room >= 1 && fitted.width > room) {
                    fitted.height = std::max(1.0, fitted.height * room / fitted.width);
                    fitted.width = room;
                }
                runs.push_back(Run::fromImage(std::move(fitted), run.style));
            }
            continue;
        }
        runs.push_back(Run(bandText(run.text(), number, pages), run.style));
    }
    if (runs.empty())
        runs.push_back(Run(u"", paragraph.runs.front().style));
    return runs;
}
std::atomic<std::uint64_t> generations{0}, stamps{0};
} // namespace
namespace {
std::size_t approximateBytes(const ShapedLine &shaped) {
    std::size_t bytes = shaped.runs.capacity() * sizeof(GlyphRun);
    for (const auto &run : shaped.runs)
        bytes += run.fontPath.capacity() + run.style.family.capacity() +
                 run.glyphs.capacity() * sizeof(Glyph) + run.text.capacity() * sizeof(char16_t);
    return bytes;
}
std::size_t approximateBytes(const std::vector<Line> &lines) {
    std::size_t bytes = lines.capacity() * sizeof(Line);
    for (const auto &line : lines)
        bytes += approximateBytes(line.shaped) +
                 line.caretStops.capacity() * sizeof(line.caretStops.front());
    // The lines of one measurement share a label.
    if (!lines.empty() && lines.front().listLabel) {
        const auto &label = *lines.front().listLabel;
        bytes += 2 * sizeof(LineLabel) + 2 * label.text.capacity() * sizeof(char16_t) +
                 approximateBytes(label.marker);
    }
    return bytes;
}
} // namespace
void LayoutEngine::forget(std::uint64_t id) {
    if (const auto found = cache_.find(id); found != cache_.end()) {
        cacheBytes_ -= found->second.bytes;
        cache_.erase(found);
    }
}
// A band with tables is laid out as a document of its own, on one page without margins.
LayoutEngine::BandLines LayoutEngine::composeBandTables(const BandContent &content, double width,
                                                        const std::u16string &number,
                                                        const std::u16string &pages) {
    auto document = bandDocument(content);
    // The tallest page there is; what does not fit (it fits no real page) goes on below it.
    constexpr double tallest = 2880;
    document.page = PageStyle::uniform(std::max(width, 72.0), tallest, 0);
    document.page.marginRight = document.page.width - width;
    for (std::size_t i = 0; i < document.paragraphs.size(); ++i) {
        const auto &source = content.paragraphs[i];
        double room = width;
        if (const auto &cell = source.cell) {
            const auto &table = *std::find_if(document.tables.begin(), document.tables.end(),
                                              [&](const Table &t) { return t.id == cell->tableId; });
            const auto edges = columnEdges(table, tableWidth(document, table.id, width));
            const auto *merge = table.mergeAt(cell->row, cell->column);
            const auto row = merge ? merge->row : cell->row, column = merge ? merge->column : cell->column;
            const auto padding = table.paddingAt(row, column);
            room = edges[column + (merge ? merge->columns : 1)] - edges[column] - padding.left -
                   padding.right;
        }
        document.paragraphs.edit(i).runs = bandRuns(source, room, number, pages);
    }
    LayoutEngine engine(shaper_, 0);
    const auto layout = engine.compose(document);
    BandLines result;
    result.lines.assign(layout.lines.begin(), layout.lines.end());
    result.cells.assign(layout.cells.begin(), layout.cells.end());
    for (auto &line : result.lines)
        line.baseline += tallest * static_cast<double>(line.page);
    for (auto &cell : result.cells)
        cell.y += tallest * static_cast<double>(cell.page);
    for (const auto &cell : result.cells)
        result.height = std::max(result.height, cell.y + cell.height);
    for (const auto &line : result.lines)
        if (line.box == noBox)
            result.height = std::max(result.height, line.baseline - line.shaped.ascent + line.height);
    if (!content.paragraphs.back().cell)
        result.height += content.paragraphs.back().spaceAfter;
    return result;
}
LayoutEngine::BandLines LayoutEngine::composeBand(const BandContent &band, double width,
                                                  const std::u16string &number,
                                                  const std::u16string &pages) {
    if (!band.tables.empty())
        try {
            return composeBandTables(band, width, number, pages);
        } catch (const std::runtime_error &) {
            // Too many columns for this section's page: its text is shown as lines.
        }
    const auto &content = band.paragraphs;
    BandLines result;
    double after = 0;
    for (const auto &source : content) {
        // An id no document paragraph has, forgotten again below.
        constexpr auto id = std::numeric_limits<std::uint64_t>::max();
        auto paragraph = source;
        paragraph.id = id;
        paragraph.runs = bandRuns(source, width, number, pages);
        result.height += result.lines.empty() && !result.height
                             ? paragraph.spaceBefore
                             : std::max(0.0, paragraph.spaceBefore - after);
        std::size_t measured = 0;
        forget(id);
        for (auto line : measure(paragraph, width, {}, 1, 1, 0, measured)) {
            line.baseline = result.height + line.shaped.ascent;
            result.height += line.height;
            line.paragraph = static_cast<std::size_t>(&source - content.data());
            line.listLabel.reset();
            result.lines.push_back(std::move(line));
        }
        forget(id);
        after = paragraph.spaceAfter;
        result.height += after;
    }
    return result;
}
double LayoutEngine::plainBandHeight(const Document &document) {
    Paragraph line;
    line.runs = {Run(u"0", plainBandStyle(document))};
    const auto shaped = shaper_.shape(line, 0, 1);
    return shaped.ascent + shaped.descent;
}
Layout LayoutEngine::layoutBand(const Document &draft, const Layout &shown, std::size_t page,
                                bool header, const PageStyle &section) {
    const BandContent content{{draft.paragraphs.begin(), draft.paragraphs.end()}, draft.tables};
    const auto &paragraphs = content.paragraphs;
    const auto &sheet = shown.pageStyle(page);
    const auto number = page < shown.pageBands.size() ? shown.pageBands[page].number : page + 1;
    const auto numberText =
        formatListNumber(static_cast<std::uint32_t>(number), section.pageNumberFormat);
    const auto pages = shown.complete ? utf16(std::to_string(shown.pageCount)) : std::u16string();
    auto band = composeBand(content, sheet.contentWidth(), numberText, pages);
    const double distance = bandDistance(section, header, plainBandHeight(draft));
    const double top = header ? distance : sheet.height - distance - band.height;
    Layout result;
    result.page = shown.page;
    result.pageStyles = shown.pageStyles;
    result.pageCount = result.completePages = shown.pageCount;
    // Offsets in what is shown and the draft's own at the same places: they differ after a
    // page number, and at a placed picture, which takes no room in the line.
    std::vector<std::vector<std::pair<std::size_t, std::size_t>>> places(paragraphs.size());
    for (std::size_t p = 0; p < paragraphs.size(); ++p) {
        std::size_t from = 0, to = 0; // shown, draft
        auto &map = places[p];
        map.emplace_back(0, 0);
        for (const auto &run : paragraphs[p].runs) {
            if (run.atom()) {
                const bool placed = run.image() && run.image()->floating;
                map.emplace_back(from += placed ? 0 : 1, ++to);
                continue;
            }
            const auto text = run.text();
            for (std::size_t i = 0; i < text.size();) {
                if (const auto field = bandFieldAfter(text, i)) {
                    from += bandText(text.substr(i, field), numberText, pages).size();
                    i += field;
                    to += field;
                } else
                    ++i, ++from, ++to;
                map.emplace_back(from, to);
            }
        }
    }
    for (auto &line : band.lines) {
        const auto &map = places[line.paragraph];
        const auto at = [&](std::size_t offset) {
            return std::lower_bound(map.begin(), map.end(), std::pair{offset, std::size_t{0}});
        };
        std::vector<CaretStop> stops;
        for (const auto &[offset, x] : line.caretStops)
            for (auto place = at(offset); place != map.end() && place->first == offset; ++place)
                stops.push_back({static_cast<std::uint32_t>(place->second), x});
        const auto start = at(line.start);
        line.start = line.start && start != map.begin() && start != map.end() &&
                             start->first != line.start
                         ? std::prev(start)->second
                         : start == map.end() ? map.back().second : start->second;
        auto end = std::upper_bound(map.begin(), map.end(),
                                    std::pair{line.end, std::numeric_limits<std::size_t>::max()});
        line.end = end == map.begin() ? 0 : std::prev(end)->second;
        line.caretStops = std::move(stops);
        line.page = page;
        line.x += sheet.marginLeft;
        line.markerX += sheet.marginLeft;
        line.baseline += top;
        result.lines.push_back(std::move(line));
    }
    for (auto &cell : band.cells) {
        cell.page = page;
        cell.x += sheet.marginLeft;
        cell.y += top;
        result.cells.push_back(std::move(cell));
    }
    return result;
}
BandPlace Layout::bandPlace(const Document &document, std::size_t index, bool header) const {
    const auto &shown = pageBands.at(index);
    const auto sheet = sectionPageAt(document, shown.section);
    return {shown.section, header,
            shown.title && sheet.differentFirstPage              ? BandKind::First
            : sheet.differentOddEven && shown.number % 2 == 0 ? BandKind::Even
                                                              : BandKind::Default};
}
void LayoutEngine::trimCache(std::size_t target) {
    if (cacheBytes_ <= target)
        return;
    std::vector<std::pair<std::uint64_t, std::uint64_t>> byUse; // (used, id)
    byUse.reserve(cache_.size());
    for (const auto &[id, entry] : cache_)
        byUse.emplace_back(entry.used, id);
    std::sort(byUse.begin(), byUse.end());
    for (const auto &[used, id] : byUse) {
        if (cacheBytes_ <= target)
            break;
        forget(id);
    }
}
Layout LayoutEngine::compose(const Document &document) {
    return paginate(document, nullptr, nullptr);
}
Layout LayoutEngine::compose(const Document &document, Layout &&previous) {
    return paginate(document, &previous, nullptr);
}
Layout LayoutEngine::compose(const Document &document, const ComposeLimit &limit) {
    return paginate(document, nullptr, &limit);
}
Layout LayoutEngine::compose(const Document &document, Layout &&previous,
                             const ComposeLimit &limit) {
    return paginate(document, &previous, &limit);
}
const std::vector<Line> &LayoutEngine::measure(const Paragraph &paragraph, double width,
                                                const std::u16string &label,
                                                std::size_t firstNote, std::size_t firstEndnote,
                                                std::size_t from, std::size_t &measured,
                                                double room) {
    const double fixedHeight = paragraph.lineHeight.rule == LineRule::Multiple || room < 0
                                   ? 0
                                   : std::min(paragraph.lineHeight.points(), std::max(1.0, room));
    auto found = cache_.find(paragraph.id);
    if (found == cache_.end() || found->second.revision != paragraph.revision ||
        found->second.fixedHeight != fixedHeight ||
        found->second.width != width || found->second.start != from || found->second.label != label ||
        found->second.firstNote != firstNote || found->second.firstEndnote != firstEndnote) {
        ++measured;
        std::vector<Line> lines;
        const auto text = paragraph.text();
        const auto paragraphBoundaries = paragraph.boundaries();
        std::u16string markerText;
        ShapedLine marker;
        std::shared_ptr<const LineLabel> listLabel;
        if (paragraph.list != ListKind::None && !label.empty()) {
            markerText = label;
            Paragraph label;
            auto style =
                paragraph.runs.empty() ? CharacterStyle{} : paragraph.runs.front().style;
            style.highlight = 0;
            style.strike = false;
            style.underline = false;
            style.spacing = 0;
            label.runs = {{markerText, style}};
            marker = shaper_.shape(label, 0, markerText.size());
        }
        if (!label.empty()) {
            auto shared = std::make_shared<LineLabel>(LineLabel{label, marker, {}});
            if (!marker.runs.empty())
                shared->released = std::make_shared<const LineLabel>(LineLabel{
                    label, ShapedLine{{}, marker.width, marker.ascent, marker.descent}, {}});
            listLabel = std::move(shared);
        }
        const double markerWidth = markerText.empty() ? 0 : std::max(18.0, marker.width + 4);
        // A list's first-line indent moves its bullet or number (and the text after it);
        // otherwise it moves the first line's text. Negative values hang.
        const double first = paragraph.indentFirstLine;
        const double markerLeft = paragraph.indentLeft + first;
        const double firstLeft =
            markerText.empty() ? paragraph.indentLeft + first
                               : paragraph.indentLeft + std::max(0.0, first) + markerWidth;
        const double otherLeft = paragraph.indentLeft + markerWidth;
        const double right = width - paragraph.indentRight;
        auto lineLeft = [&](std::size_t from) { return from == 0 ? firstLeft : otherLeft; };
        auto shapeRange = [&](std::size_t from, std::size_t to) {
            return shaper_.shape(paragraph, from, to, firstNote, firstEndnote, lineLeft(from));
        };
        // Text ending exactly at the edge, as after a right tab there, fits: rounding in the
        // sums must not push it to the next line.
        constexpr double rounding = 1e-6;
        auto lineWidth = [&](std::size_t from) { return right - lineLeft(from) + rounding; };
        const double textWidth = std::min(right - firstLeft, right - otherLeft);
        for (const auto &run : paragraph.runs)
            if (run.image() && !run.image()->floating && run.image()->width > textWidth)
                throw std::runtime_error("Picture is wider than this paragraph's writing area");
        // Cells can legitimately have less than half an inch after their
        // padding and paragraph indents; Word wraps inside that remaining width.
        if (textWidth < (paragraph.cell ? 1 : 36))
            throw std::runtime_error("Paragraph indent leaves insufficient writing space");
        UErrorCode error = U_ZERO_ERROR;
        std::unique_ptr<UBreakIterator, decltype(&ubrk_close)> breaks(
            ubrk_open(UBRK_LINE, "und", reinterpret_cast<const UChar *>(text.data()),
                      static_cast<int32_t>(text.size()), &error),
            ubrk_close);
        if (U_FAILURE(error))
            throw std::runtime_error(u_errorName(error));
        std::size_t start = from;
        auto complete = shapeRange(from, text.size());
        const bool singleLine = visibleWidth(complete, text, text.size()) <= lineWidth(from);
        // Shaping is by far the slowest step, so a line's end is looked up in the widths of
        // the paragraph shaped once and only then shaped to make sure, instead of shaping the
        // line anew for every place it could break. Tabs depend on where the line starts, so
        // lines with them are still tried one by one.
        const bool estimates = !singleLine && std::none_of(complete.runs.begin(), complete.runs.end(),
                                                           [](const GlyphRun &run) { return run.tab; });
        std::vector<int32_t> places;      // where a line may end, in order
        std::vector<double> widths;       // the width of text[from, i), for each i
        if (estimates) {
            for (auto at = ubrk_following(breaks.get(), static_cast<int32_t>(from)); at != UBRK_DONE;
                 at = ubrk_next(breaks.get()))
                places.push_back(at);
            widths.assign(text.size() + 1, 0);
            for (const auto &run : complete.runs) {
                double rest = run.width; // a picture, note or equation counts at its start
                for (const auto &glyph : run.glyphs) {
                    widths[glyph.cluster + 1] += glyph.advance;
                    rest -= glyph.advance;
                }
                widths[run.start + 1] += rest;
            }
            for (std::size_t i = 1; i < widths.size(); ++i)
                widths[i] += widths[i - 1];
        }
        do {
            const double available = lineWidth(start);
            std::size_t fit = start;
            // Shaping an empty range measures a space for the line height, so it is done
            // only for a line that ends up empty, not as every line's starting value.
            ShapedLine fitted;
            if (singleLine) {
                fit = text.size();
                fitted = std::move(complete);
            }
            if (!singleLine) {
                for (const auto &run : complete.runs) {
                    if (!run.tab || run.tabAlignment == TabAlignment::Left || run.start <= start) continue;
                    auto prefix = shapeRange(start, run.start);
                    if (prefix.width <= available && run.start > fit) {
                        fit = run.start; fitted = std::move(prefix);
                    }
                }
            }
            if (estimates) {
                const auto fits = [&](const ShapedLine &line, int32_t end) {
                    return visibleWidth(line, text, static_cast<std::size_t>(end)) <= available;
                };
                const auto estimate = [&](int32_t end) {
                    auto last = static_cast<std::size_t>(end); // spaces ending a line hang
                    while (last > start && text[last - 1] == u' ')
                        --last;
                    return widths[last] - widths[start];
                };
                const auto first = std::upper_bound(places.begin(), places.end(),
                                                    static_cast<int32_t>(start));
                auto next = std::partition_point(first, places.end(), [&](int32_t end) {
                    return estimate(end) <= available;
                });
                // The last place that seems to fit; back from it while it does not.
                while (next != first && fit == start) {
                    auto candidate = shapeRange(start, static_cast<std::size_t>(*(next - 1)));
                    if (fits(candidate, *(next - 1))) {
                        fit = static_cast<std::size_t>(*(next - 1));
                        fitted = std::move(candidate);
                    } else
                        --next;
                }
                // And on from it while the next one does, unless that is clearly too wide:
                // a line shaped on its own differs from the estimate by a little kerning.
                constexpr double certain = 4;
                for (; next != places.end() && estimate(*next) <= available + certain; ++next) {
                    auto candidate = shapeRange(start, static_cast<std::size_t>(*next));
                    if (!fits(candidate, *next))
                        break;
                    fit = static_cast<std::size_t>(*next);
                    fitted = std::move(candidate);
                }
            }
            for (auto boundary =
                     singleLine || estimates ? UBRK_DONE
                                : ubrk_following(breaks.get(), static_cast<int32_t>(start));
                 boundary != UBRK_DONE; boundary = ubrk_next(breaks.get())) {
                if (!paragraph.tabs.empty() && boundary < static_cast<int32_t>(text.size()) &&
                    text[boundary - 1] == u'\t')
                    continue;
                if (boundary < static_cast<int32_t>(text.size())) {
                    const auto tab = text.rfind(u'\t', boundary - 1);
                    const bool aligned = std::any_of(complete.runs.begin(), complete.runs.end(), [&](const auto &r) {
                        return r.tab && r.start == tab && r.tabAlignment != TabAlignment::Left;
                    });
                    if (tab != std::u16string::npos && tab >= start && aligned) {
                        const auto next = text.find(u'\t', tab + 1);
                        if (next == std::u16string::npos || static_cast<std::size_t>(boundary) < next) continue;
                    }
                }
                auto candidate = shapeRange(start, static_cast<std::size_t>(boundary));
                if (visibleWidth(candidate, text, static_cast<std::size_t>(boundary)) > available)
                    break;
                if (static_cast<std::size_t>(boundary) > fit) {
                    fit = static_cast<std::size_t>(boundary);
                    fitted = std::move(candidate);
                }
            }
            if (fit == start && start < text.size()) {
                for (auto boundary = nextGrapheme(paragraph, start); boundary <= text.size();) {
                    auto candidate = shapeRange(start, boundary);
                    if (candidate.width > available && fit != start)
                        break;
                    fit = boundary;
                    fitted = std::move(candidate);
                    if (boundary == text.size() || fitted.width > available)
                        break;
                    boundary = nextGrapheme(paragraph, boundary);
                }
            }
            if (fit == start)
                fitted = shapeRange(start, start);
            Line line;
            line.start = start;
            line.end = fit;
            line.shaped = std::move(fitted);
            // Fixed heights as Word 16 lays them out (measured from its PDFs): an exact line
            // has its baseline four fifths down whatever its font, and a minimum height adds
            // its extra room above the text. A line taller than its writing area fills it; the
            // baseline stays where Word has it as long as the text is still inside.
            line.height = (line.shaped.ascent + line.shaped.descent) * paragraph.lineSpacing;
            if (fixedHeight > 0 && paragraph.lineHeight.rule == LineRule::Exactly) {
                const double wanted = paragraph.lineHeight.points() * 0.8;
                line.shaped.ascent =
                    fixedHeight == paragraph.lineHeight.points()
                        ? wanted
                        : std::max(fixedHeight * 0.8,
                                   std::min(wanted, fixedHeight - line.shaped.descent));
                line.shaped.descent = fixedHeight - line.shaped.ascent;
                line.height = fixedHeight;
            } else if (fixedHeight > line.height) {
                line.shaped.ascent = fixedHeight - line.shaped.descent;
                line.height = fixedHeight;
            }
            const double remaining = std::max(0.0, available - visibleWidth(line.shaped, text, fit));
            if (paragraph.alignment == Alignment::Justify && fit < text.size()) {
                // The space ending the line hangs past the right edge (visibleWidth).
                justify(line.shaped, text, fit, remaining);
            }
            // Word centres a display equation alone in its paragraph (left alignment is
            // the default, which the equation's own justification overrides).
            const bool displayEquation = paragraph.alignment == Alignment::Left &&
                                         paragraph.runs.size() == 1 && paragraph.runs[0].equation() &&
                                         paragraph.runs[0].equation()->display;
            line.x = lineLeft(start) +
                     (paragraph.alignment == Alignment::Center || displayEquation ? remaining / 2
                      : paragraph.alignment == Alignment::Right                   ? remaining
                                                                                  : 0);
            if (start == 0 && !markerText.empty()) {
                line.marked = true;
                line.markerX = markerLeft + markerWidth - 4 - marker.width;
            }
            line.listLabel = listLabel;
            line.measuredWidth = width;
            line.measuredFrom = static_cast<std::uint32_t>(from);
            line.firstNote = static_cast<std::uint32_t>(firstNote);
            line.firstEndnote = static_cast<std::uint32_t>(firstEndnote);
            stops(line, paragraphBoundaries);
            line.changed = paragraph.formatChange.has_value();
            std::size_t at = 0;
            for (const auto &run : paragraph.runs) {
                if (line.changed || at >= std::max(fit, start + 1))
                    break;
                const auto next = at + run.text().size();
                line.changed = (run.tracked() || run.formatChange) && (next > start || next == at);
                at = next;
            }
            lines.push_back(std::move(line));
            start = fit;
        } while (start < text.size());
        forget(paragraph.id);
        const auto bytes = approximateBytes(lines);
        found = cache_.emplace(paragraph.id, Cached{paragraph.revision, width, from,
                                                    fixedHeight, std::move(lines), label, firstNote,
                                                    firstEndnote, bytes})
                    .first;
        cacheBytes_ += bytes;
    }
    found->second.used = ++uses_;
    return found->second.lines;
}
// Each paragraph's own pagination inputs.
LayoutEngine::Local LayoutEngine::localOf(const Paragraph &p) {
    Local local;
    local.paragraph = &p;
    Key key;
    key.add(p.id).add(p.revision)
        .add(static_cast<std::uint64_t>(p.list)).add(static_cast<std::uint64_t>(p.alignment))
        .add(p.indentLeft).add(p.indentRight).add(p.indentFirstLine).add(p.spaceBefore)
        .add(p.spaceAfter).add(p.lineSpacing).add(static_cast<std::uint64_t>(p.lineHeight.rule))
        .add(static_cast<std::uint64_t>(p.lineHeight.twips)).add(p.pageBreakBefore).add(p.keepWithNext)
        .add(p.keepLines).add(p.widowControl).add(p.contextualSpacing).add(p.listId)
        .add(static_cast<std::uint64_t>(p.listLevel));
    for (const auto &tab : p.tabs)
        key.add(tab.position).add(static_cast<std::uint64_t>(tab.alignment))
            .add(static_cast<std::uint64_t>(tab.leader));
    key.add(p.cell.has_value()).add(p.sectionBreak.has_value());
    if (p.sectionBreak)
        key.add(p.sectionBreak->continuous);
    if (p.cell) {
        key.add(p.cell->tableId).add(static_cast<std::uint64_t>(p.cell->row))
            .add(static_cast<std::uint64_t>(p.cell->column));
        local.tableId = p.cell->tableId;
    }
    for (const auto &run : p.runs)
        if (const auto *note = run.note()) {
            key.add(note->id).add(note->endnote);
            local.notes = true;
        }
    local.key = key.value;
    local.id = p.id;
    local.contextual = p.contextualSpacing;
    // Paragraphs "of the same style" for contextual spacing: one style, one container.
    Key container;
    container.add(p.cell.has_value());
    if (p.cell)
        container.add(p.cell->tableId).add(static_cast<std::uint64_t>(p.cell->row))
            .add(static_cast<std::uint64_t>(p.cell->column));
    local.container = container.value;
    local.group = Key{}.add(p.style).add(local.container).value;
    local.list = p.list;
    local.listId = p.listId;
    local.listLevel = p.listLevel;
    local.sectionBreak = p.sectionBreak.has_value();
    local.cell = p.cell.has_value();
    local.floating = std::any_of(p.runs.begin(), p.runs.end(), [](const Run &r) {
        return r.image() && r.image()->floating.has_value();
    });
    return local;
}
// What every paragraph's pagination key shares: the note style, headers and footers, and
// the pictures.
std::uint64_t LayoutEngine::globalKeyOf(const Document &document) {
    auto noteStyle = resolveStyle(document.styles, "Normal").character;
    noteStyle.size = 10;
    noteStyle.bold = noteStyle.italic = noteStyle.underline = noteStyle.strike = false;
    noteStyle.highlight = 0;
    // Page styles carry the header and footer, so changing them recomposes everything.
    Key global;
    global.add(noteStyle).add(sectionBands(document));
    // Formatted headers and footers can move the text, so every section's count.
    const auto section = [&](const PageStyle &page) {
        global.add(page.differentFirstPage).add(page.differentOddEven).add(page.headerDistance)
            .add(page.footerDistance).add(page.fixedTop).add(page.fixedBottom)
            .add(static_cast<std::uint64_t>(page.firstPageNumber.value_or(0)))
            .add(page.firstPageNumber.has_value());
        for (const auto *band : {&page.header, &page.footer, &page.evenHeader, &page.evenFooter,
                                 &page.firstHeader, &page.firstFooter})
            addBand(global, *band);
    };
    section(document.page);
    for (const auto &paragraph : document.paragraphs)
        if (paragraph.sectionBreak)
            section(paragraph.sectionBreak->page);
    // Pictures are drawn from their resources, so page stamps depend on them too.
    for (const auto &[id, resource] : document.images)
        global.add(id).add(static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(resource.get())));
    return global.value;
}
// Contextual spacing of paragraphs [from, to): which drop their space before or after
// because a neighbour has the same style.
void LayoutEngine::contextualSpacing(const std::vector<Local> &locals,
                                     std::vector<char> &dropBefore, std::vector<char> &dropAfter,
                                     std::size_t from, std::size_t to) {
    const auto count = locals.size();
    for (auto i = from; i < to; ++i) {
        dropBefore[i] = locals[i].contextual && i > 0 && locals[i - 1].group == locals[i].group;
        dropAfter[i] = locals[i].contextual && i + 1 < count && locals[i + 1].group == locals[i].group;
    }
}
// Each paragraph's section settings (from the section break that ends its section), its
// contextual spacing and its list label.
void LayoutEngine::deriveInputs(const Document &document, const std::vector<Local> &locals,
                                std::vector<PageStyle> &sectionPages,
                                std::vector<std::size_t> &sectionOf, std::vector<char> &dropBefore,
                                std::vector<char> &dropAfter, std::vector<std::u16string> &labels) {
    const auto count = locals.size();
    sectionPages.assign(1, document.page);
    sectionOf.assign(count, 0);
    for (auto i = count; i-- > 0;) {
        if (locals[i].sectionBreak)
            sectionPages.push_back(sectionPage(document, i));
        sectionOf[i] = sectionPages.size() - 1;
    }
    dropBefore.assign(count, 0);
    dropAfter.assign(count, 0);
    contextualSpacing(locals, dropBefore, dropAfter, 0, count);
    labels.assign(count, {});
    if (std::any_of(locals.begin(), locals.end(),
                    [](const Local &local) { return local.list != ListKind::None; })) {
        ListNumbering numbering(document.lists);
        for (std::size_t i = 0; i < count; ++i) {
            const auto &local = locals[i];
            labels[i] = numbering.next(local.list, local.listId, local.listLevel, local.container);
        }
    }
}
void LayoutEngine::keysOf(const Document &document, const std::vector<Local> &locals,
                          const std::vector<PageStyle> &sectionPages,
                          const std::vector<std::size_t> &sectionOf,
                          const std::vector<char> &dropBefore, const std::vector<char> &dropAfter,
                          const std::vector<std::u16string> &labels, std::size_t from,
                          std::size_t to, bool withTables, std::vector<std::uint64_t> &keys,
                          std::vector<std::uint64_t> &ids) {
    const auto spaceBefore = [&](std::size_t i) {
        return dropBefore[i] ? 0.0 : locals[i].paragraph->spaceBefore;
    };
    const auto spaceAfter = [&](std::size_t i) {
        return dropAfter[i] ? 0.0 : locals[i].paragraph->spaceAfter;
    };
    // As paginate's: y already includes the preceding paragraph's space after.
    const auto bodySpaceBefore = [&](std::size_t i) {
        if (!i || locals[i - 1].paragraph->cell || locals[i - 1].paragraph->sectionBreak ||
            locals[i].paragraph->pageBreakBefore)
            return spaceBefore(i);
        return std::max(0.0, spaceBefore(i) - spaceAfter(i - 1));
    };
    std::vector<std::uint64_t> sectionKeys;
    for (const auto &section : sectionPages)
        sectionKeys.push_back(Key{}.geometry(section).value);
    std::unordered_map<std::uint64_t, std::uint64_t> notes, tables;
    std::unordered_map<std::uint64_t, std::size_t> headerRows;
    for (const auto &note : document.footnotes)
        notes.emplace(note.id, Key{}.add(note.text).value);
    const auto keyOf = [&](std::size_t i) {
        const auto &local = locals[i];
        Key key;
        key.add(local.key).add(sectionKeys[sectionOf[i]]).add(dropBefore[i] != 0)
            .add(dropAfter[i] != 0).add(bodySpaceBefore(i));
        if (!labels[i].empty())
            key.add(labels[i]);
        if (local.cell) {
            const auto found = tables.find(local.tableId);
            key.add(found == tables.end() ? std::uint64_t{0} : found->second);
        }
        if (local.notes)
            for (const auto &run : locals[i].paragraph->runs)
                if (const auto *note = run.note()) {
                    const auto found = notes.find(note->id);
                    key.add(found == notes.end() ? std::uint64_t{0} : found->second);
                }
        return key.value;
    };
    if (withTables) {
        std::unordered_map<std::uint64_t, TableCell> parents;
        for (const auto &table : document.tables) {
            auto key = tableKey(table);
            if (table.parent) { // laid out inside that table, which comes before it
                parents.emplace(table.id, *table.parent);
                key = Key{}.add(key).add(tables.at(table.parent->tableId))
                          .add(static_cast<std::uint64_t>(table.parent->row))
                          .add(static_cast<std::uint64_t>(table.parent->column)).value;
            }
            tables.emplace(table.id, key);
            if (table.headerRows)
                headerRows.emplace(table.id, table.headerRows);
        }
        // A body row renders its leading headers again on continuation pages.
        // Editing a header must therefore invalidate the entire table suffix.
        if (!headerRows.empty())
            for (std::size_t i = 0; i < locals.size(); ++i)
                for (auto cell = locals[i].paragraph->cell; cell;) {
                    const auto header = headerRows.find(cell->tableId);
                    if (header != headerRows.end() && cell->row < header->second) {
                        auto &key = tables.at(cell->tableId);
                        key = Key{}.add(key).add(locals[i].key).value;
                    }
                    const auto outer = parents.find(cell->tableId);
                    cell = outer == parents.end() ? std::nullopt : std::optional(outer->second);
                }
    }
    for (auto i = from; i < to; ++i) {
        keys[i] = keyOf(i);
        ids[i] = locals[i].id;
    }
}
struct LayoutEngine::Prepared::Data {
    ParagraphList paragraphs;
    std::vector<Local> locals;
    std::size_t floating = 0;
    std::uint64_t globalKey = 0;
    PageStyle page;
    std::vector<Table> tables;
    std::vector<Footnote> footnotes;
    std::vector<ListDefinition> lists;
    std::vector<PageStyle> sectionPages;
    std::vector<std::size_t> sectionOf;
    std::vector<char> dropBefore, dropAfter;
    std::vector<std::u16string> labels;
    std::vector<std::uint64_t> keys, ids;
    std::vector<Checkpoint> checkpoints; // count + 1, unrecorded
};
LayoutEngine::Prepared::Prepared() = default;
LayoutEngine::Prepared::Prepared(Prepared &&) noexcept = default;
LayoutEngine::Prepared &LayoutEngine::Prepared::operator=(Prepared &&) noexcept = default;
LayoutEngine::Prepared::~Prepared() = default;
LayoutEngine::Prepared LayoutEngine::prepare(const Document &document) {
    Prepared result;
    auto data = std::make_unique<Prepared::Data>();
    const auto count = document.paragraphs.size();
    data->paragraphs = document.paragraphs;
    data->locals.reserve(count);
    // Locals point into the paragraphs' shared chunks, which `paragraphs` keeps alive.
    for (const auto &paragraph : data->paragraphs)
        data->locals.push_back(localOf(paragraph));
    data->floating = static_cast<std::size_t>(std::count_if(
        data->locals.begin(), data->locals.end(), [](const Local &local) { return local.floating; }));
    data->globalKey = globalKeyOf(document);
    data->page = document.page;
    data->tables = document.tables;
    data->footnotes = document.footnotes;
    data->lists = document.lists;
    deriveInputs(document, data->locals, data->sectionPages, data->sectionOf, data->dropBefore,
                 data->dropAfter, data->labels);
    data->keys.resize(count);
    data->ids.resize(count);
    keysOf(document, data->locals, data->sectionPages, data->sectionOf, data->dropBefore,
           data->dropAfter, data->labels, 0, count, true, data->keys, data->ids);
    data->checkpoints.assign(count + 1, Checkpoint{});
    result.data_ = std::move(data);
    return result;
}
void LayoutEngine::adopt(Prepared &&prepared) {
    prepared_ = std::move(prepared);
    tookPrepared_ = false;
}
LayoutEngine::SavedState::SavedState(const State &state)
    : y(state.y), sectionTop(state.sectionTop), sectionBottom(state.sectionBottom),
      notesHeight(state.notesHeight), pageIndex(static_cast<std::uint32_t>(state.pageIndex)),
      column(static_cast<std::uint32_t>(state.column) & 0x3fffffffu), title(state.title),
      even(state.even),
      notesSoFar(static_cast<std::uint32_t>(state.notesSoFar)),
      endnotes(static_cast<std::uint32_t>(state.endnotes)) {
    // One checkpoint per paragraph of a long document: 80 bytes on 64-bit builds (128 when
    // it kept a State as it is, with size_t counts and its footnotes inline).
    static_assert(sizeof(Checkpoint) <= 80);
    if (!state.pageNotes.empty())
        pageNotes = state.pageNotes;
}
LayoutEngine::SavedState::operator State() const {
    State state;
    state.pageIndex = pageIndex;
    state.column = column;
    state.title = title;
    state.even = even;
    state.notesSoFar = notesSoFar;
    state.endnotes = endnotes;
    state.y = y;
    state.sectionTop = sectionTop;
    state.sectionBottom = sectionBottom;
    state.notesHeight = notesHeight;
    if (pageNotes)
        state.pageNotes = *pageNotes;
    return state;
}
bool LayoutEngine::takePrepared(const Document &document, std::vector<Checkpoint> &checkpoints) {
    const auto data = std::move(prepared_.data_);
    const auto count = document.paragraphs.size();
    if (!data || data->paragraphs.size() != count ||
        document.paragraphs.sharedSpan(data->paragraphs).first != count ||
        data->page != document.page || data->tables != document.tables ||
        data->footnotes != document.footnotes || data->lists != document.lists ||
        data->globalKey != globalKeyOf(document))
        return false;
    // As if the latest composition had been of this document, without any of its output:
    // nothing is reused, but nothing is derived again.
    paragraphs_ = std::move(data->paragraphs);
    locals_ = std::move(data->locals);
    floatingLocals_ = data->floating;
    globalKey_ = data->globalKey;
    page_ = std::move(data->page);
    tables_ = std::move(data->tables);
    footnotes_ = std::move(data->footnotes);
    lists_ = std::move(data->lists);
    sectionPages_ = std::move(data->sectionPages);
    sectionOf_ = std::move(data->sectionOf);
    dropBefore_ = std::move(data->dropBefore);
    dropAfter_ = std::move(data->dropAfter);
    labels_ = std::move(data->labels);
    keys_ = std::move(data->keys);
    ids_ = std::move(data->ids);
    checkpoints = std::move(data->checkpoints);
    generation_ = 0;
    composedUntil_ = 0;
    checkpoints_.clear();
    endnoteIds_.clear();
    pageBands_.clear();
    return true;
}
Layout LayoutEngine::paginate(const Document &document, Layout *previous,
                              const ComposeLimit *limit) {
    validatePage(document.page);
    const auto count = document.paragraphs.size();
    // Inputs prepared ahead for this document (see prepare) stand in for a previous
    // composition's, with room for the checkpoints.
    std::vector<Checkpoint> preparedCheckpoints;
    const bool adopted = takePrepared(document, preparedCheckpoints);
    tookPrepared_ = tookPrepared_ || adopted;
    // Whether every paragraph is the previous composition's (as when a long document is
    // paginated in slices).
    bool sameParagraphs = false;
    // The edited range: paragraphs [spanStart, spanEnd) replaced the previous composition's
    // [spanStart, oldSpanEnd). `plainSpan`: both ranges are non-empty and hold only body
    // paragraphs outside lists, tables and section ends, so the sections, list labels and
    // table keys of the other paragraphs are unchanged by the edit.
    std::size_t spanStart = 0, spanEnd = 0, oldSpanEnd = 0;
    bool plainSpan = false;
    // Each paragraph's own inputs, recomputed only where the paragraphs aren't shared with
    // the previous composition's.
    {
        const auto &now = document.paragraphs;
        const auto [prefix, suffix] = now.sharedSpan(paragraphs_);
        sameParagraphs = prefix == count && paragraphs_.size() == count;
        std::vector<Local> changed;
        changed.reserve(count - suffix - prefix);
        for (auto i = prefix; i < count - suffix; ++i) {
            changed.push_back(localOf(now[i]));
        }
        const auto plain = [](const Local &local) {
            return local.list == ListKind::None && !local.cell && !local.sectionBreak;
        };
        spanStart = prefix;
        spanEnd = count - suffix;
        oldSpanEnd = locals_.size() - suffix;
        plainSpan = spanStart < spanEnd && spanStart < oldSpanEnd &&
                    std::all_of(changed.begin(), changed.end(), plain) &&
                    std::all_of(locals_.begin() + static_cast<std::ptrdiff_t>(spanStart),
                                locals_.begin() + static_cast<std::ptrdiff_t>(oldSpanEnd), plain);
        const auto floatingIn = [](auto first, auto last) {
            return static_cast<std::size_t>(
                std::count_if(first, last, [](const Local &local) { return local.floating; }));
        };
        floatingLocals_ -= floatingIn(locals_.begin() + static_cast<std::ptrdiff_t>(spanStart),
                                      locals_.begin() + static_cast<std::ptrdiff_t>(oldSpanEnd));
        floatingLocals_ += floatingIn(changed.begin(), changed.end());
        const auto at = locals_.begin() + static_cast<std::ptrdiff_t>(prefix);
        if (spanEnd == oldSpanEnd) {
            std::copy(changed.begin(), changed.end(), at);
        } else {
            locals_.erase(at, locals_.end() - static_cast<std::ptrdiff_t>(suffix));
            locals_.insert(locals_.begin() + static_cast<std::ptrdiff_t>(prefix), changed.begin(),
                           changed.end());
        }
        paragraphs_ = now;
    }
    auto noteStyle = resolveStyle(document.styles, "Normal").character;
    noteStyle.size = 10;
    noteStyle.bold = noteStyle.italic = noteStyle.underline = noteStyle.strike = false;
    noteStyle.highlight = 0;
    // Pagination keys: everything a paragraph's placement reads besides the state where it
    // starts and its neighbours (text and character formatting through its revision).
    const auto globalKey = globalKeyOf(document);
    // With the same paragraphs and the same parts they refer to, the sections, spacing,
    // labels, pagination keys (and the table structure validated last time) are the
    // previous composition's.
    const bool sameInputs = sameParagraphs && (generation_ || adopted) && globalKey == globalKey_ &&
                            document.page == page_ && document.tables == tables_ &&
                            document.footnotes == footnotes_ && document.lists == lists_;
    // Each paragraph's section settings, from the section break that ends its section.
    auto &sectionPages = sectionPages_;
    auto &sectionOf = sectionOf_;
    // Contextual spacing: which paragraphs drop their space before or after because a
    // neighbour has the same style.
    auto &dropBefore = dropBefore_, &dropAfter = dropAfter_;
    // List labels depend only on the paragraphs before, never on pagination.
    auto &labels = labels_;
    // A plain edit with the other inputs unchanged: splice the derived vectors around the
    // edited range instead of recomputing them for every paragraph.
    const auto oldCount = keys_.size();
    const bool splice = !sameInputs && plainSpan && generation_ && globalKey == globalKey_ &&
                        document.page == page_ && document.tables == tables_ &&
                        document.footnotes == footnotes_ && document.lists == lists_ &&
                        count - spanEnd == oldCount - oldSpanEnd && sectionOf.size() == oldCount &&
                        dropBefore.size() == oldCount && labels.size() == oldCount &&
                        ids_.size() == oldCount &&
                        // Neighbours are keyed afresh without the table keys.
                        (!spanStart || !locals_[spanStart - 1].cell) &&
                        (spanEnd == count || !locals_[spanEnd].cell);
    // Replaces [spanStart, oldSpanEnd) of `values` with spanEnd - spanStart copies of `fill`.
    const auto spliceVector = [&](auto &values, const auto &fill) {
        const auto first = values.begin() + static_cast<std::ptrdiff_t>(spanStart);
        if (spanEnd == oldSpanEnd) { // the same length, as when typing: no shifting
            std::fill(first, values.begin() + static_cast<std::ptrdiff_t>(spanEnd), fill);
            return;
        }
        values.erase(first, values.begin() + static_cast<std::ptrdiff_t>(oldSpanEnd));
        values.insert(values.begin() + static_cast<std::ptrdiff_t>(spanStart), spanEnd - spanStart,
                      fill);
    };
    // Contextual spacing of paragraphs [from, to).
    if (splice) {
        // No section ends in either range: the edited paragraphs belong to the section of the
        // paragraph after them (the last section at the end of the document).
        const auto section = oldSpanEnd < oldCount ? sectionOf[oldSpanEnd] : std::size_t{0};
        spliceVector(sectionOf, section);
        spliceVector(dropBefore, char{0});
        spliceVector(dropAfter, char{0});
        contextualSpacing(locals_, dropBefore, dropAfter, spanStart ? spanStart - 1 : 0,
                          std::min(count, spanEnd + 1));
        spliceVector(labels, std::u16string{});
    } else if (!sameInputs) {
        deriveInputs(document, locals_, sectionPages, sectionOf, dropBefore, dropAfter, labels);
    }
    auto sectionAt = [&](std::size_t i) -> const PageStyle & {
        return sectionPages[sectionOf[i]];
    };
    auto spaceBefore = [&](std::size_t i) {
        return dropBefore[i] ? 0.0 : locals_[i].paragraph->spaceBefore;
    };
    auto spaceAfter = [&](std::size_t i) {
        return dropAfter[i] ? 0.0 : locals_[i].paragraph->spaceAfter;
    };
    // y already includes the preceding paragraph's space after. Word overlaps the
    // two margins, so only the excess of space before remains to be added.
    auto bodySpaceBefore = [&](std::size_t i) {
        if (!i || locals_[i - 1].paragraph->cell ||
            locals_[i - 1].paragraph->sectionBreak || locals_[i].paragraph->pageBreakBefore)
            return spaceBefore(i);
        return std::max(0.0, spaceBefore(i) - spaceAfter(i - 1));
    };
    // The keys and ids are taken over (not copied) when the inputs are the same; the old
    // ones are then these.
    std::vector<std::uint64_t> keys, ids;
    if (sameInputs) {
        keys = std::move(keys_);
        ids = std::move(ids_);
    } else if (splice) {
        // The edited paragraphs and their neighbours (spacing) are keyed afresh. No edited
        // paragraph is in a table, so the table keys are not needed.
        keys = keys_;
        ids = ids_;
        spliceVector(keys, std::uint64_t{0});
        spliceVector(ids, std::uint64_t{0});
        keysOf(document, locals_, sectionPages, sectionOf, dropBefore, dropAfter, labels,
               spanStart ? spanStart - 1 : 0, std::min(count, spanEnd + 1), false, keys, ids);
    } else {
        keys.resize(count);
        ids.resize(count);
        keysOf(document, locals_, sectionPages, sectionOf, dropBefore, dropAfter, labels, 0,
               count, true, keys, ids);
    }
    // Incremental composition: resume at the checkpoint before the first changed paragraph
    // (and before any keep-with-next chain running into it); after the changed range, stop
    // when the state matches the previous composition's at the same paragraph.
    const bool floating = floatingLocals_ > 0;
    // Exclusion geometry reaches across paragraph checkpoints. Until it is part of State,
    // recompose floating documents (and removal of their final float) with fresh stamps.
    const bool incremental = !floating && (!previous || previous->floatingImages.empty()) && previous && generation_ && previous->generation == generation_ &&
                             globalKey == globalKey_ &&
                             checkpoints_.size() == (sameInputs ? keys : keys_).size() + 1;
    const auto &oldKeys = sameInputs ? keys : keys_;
    const auto &oldIds = sameInputs ? ids : ids_;
    std::size_t resume = 0, firstChanged = 0, suffixStart = count, oldSuffixStart = oldCount;
    if (incremental) {
        // The same inputs give the same keys throughout.
        if (sameInputs)
            firstChanged = count;
        while (firstChanged < count && firstChanged < oldCount &&
               keys[firstChanged] == oldKeys[firstChanged])
            ++firstChanged;
        std::size_t same = 0;
        while (same < count - firstChanged && same < oldCount - firstChanged &&
               keys[count - 1 - same] == oldKeys[oldCount - 1 - same])
            ++same;
        // After an incomplete composition only its composed paragraphs can be reused, and
        // nothing converges with an old suffix it never reached.
        if (composedUntil_ < oldCount) {
            firstChanged = std::min(firstChanged, composedUntil_);
            same = 0;
        }
        suffixStart = count - same;
        oldSuffixStart = oldCount - same;
        resume = std::min(firstChanged, oldCount);
        auto stepBack = [&] {
            while (resume > 0 && !checkpoints_[resume].valid)
                --resume;
        };
        stepBack();
        while (resume > 0 && locals_[resume - 1].paragraph->keepWithNext) {
            --resume;
            stepBack();
        }
    }
    generation_ = 0; // until this composition succeeds
    // The current section's page: text width, column width and height of the writing area.
    PageStyle page;
    double width = 0, columnWidth = 0, availableHeight = 0;
    State state;
    // The section in use, and the page: its size and margins, with the top and bottom moved
    // where a formatted header or footer of this very page needs more room (as in Word).
    PageStyle sheet;
    const bool bandsPerSection = sectionBands(document);
    bool movable = false; // whether that happens on any page
    const auto bandHeight = [&](const PageBand &band) {
        if (!band.content)
            return 0.0;
        const auto key = std::pair{band.content, sheet.contentWidth()};
        if (const auto known = bandHeights_.find(key); known != bandHeights_.end())
            return known->second;
        if (bandHeights_.size() >= 256)
            bandHeights_.clear();
        return bandHeights_[key] = composeBand(*band.content, key.second, u"1", u"1").height;
    };
    const auto fitPage = [&] {
        page = sheet;
        const auto &header = *sheet.band(true, state.title, state.even ? 2 : 1);
        const auto &footer = *sheet.band(false, state.title, state.even ? 2 : 1);
        if (!sheet.fixedTop && header.content)
            page.marginTop = std::max(page.marginTop,
                                      std::max(0.0, sheet.headerDistance) + bandHeight(header));
        if (!sheet.fixedBottom && footer.content)
            page.marginBottom = std::max(page.marginBottom,
                                         std::max(0.0, sheet.footerDistance) + bandHeight(footer));
        // Always leave some room for the text.
        constexpr double least = 72;
        if (page.contentHeight() < least && sheet.contentHeight() >= least) {
            page.marginTop = std::max(sheet.marginTop,
                                      std::min(page.marginTop, page.height - sheet.marginBottom - least));
            page.marginBottom = std::max(sheet.marginBottom, page.height - page.marginTop - least);
        }
        availableHeight = page.contentHeight();
    };
    for (const auto &section : sectionPages)
        for (const auto *band : {&section.header, &section.footer, &section.evenHeader,
                                 &section.evenFooter, &section.firstHeader, &section.firstFooter})
            movable = movable || band->content;
    auto useSection = [&](const PageStyle &style) {
        validatePage(style);
        sheet = style;
        fitPage();
        width = page.contentWidth();
        columnWidth = (width - static_cast<double>(page.columns - 1) * page.columnGap) /
                      static_cast<double>(page.columns);
        if (!std::isfinite(width) || !std::isfinite(availableHeight) || columnWidth < 36 ||
            availableHeight < 36)
            throw std::runtime_error("Page margins leave insufficient writing space");
    };
    const auto evenStart = [](const PageStyle &style, bool otherwise) {
        return style.firstPageNumber ? *style.firstPageNumber % 2 == 0 : otherwise;
    };
    state.even = evenStart(count ? sectionAt(0) : document.page, false);
    useSection(count ? sectionAt(resume ? resume - 1 : 0) : document.page);
    Layout result;
    result.page = count ? sectionAt(0) : document.page;
    result.images = document.images;
    std::vector<std::uint64_t> endnoteIds;
    std::vector<Checkpoint> checkpoints;
    // The previous composition's output after the resume point, for reuse on convergence,
    // at its old indices (split off the result, which keeps what comes before).
    struct Tail {
        ChunkedVector<Line> lines, notes;
        ChunkedVector<CellRectangle> cells;
        std::vector<std::pair<std::size_t, double>> separators;
        ChunkedVector<PageStyle, 64> pageStyles;
    } tail;
    ChunkedVector<Line> oldBands;
    ChunkedVector<CellRectangle> oldBandCells;
    std::vector<std::uint64_t> oldEndnotes, oldStamps;
    // Old pages reused unchanged: [0, keptPrefix) at the same index, and old pages
    // (tailFirst, tailEnd) moved by tailShift.
    std::size_t keptPrefix = 0, tailFirst = 0, tailEnd = 0;
    std::ptrdiff_t tailShift = 0;
    Checkpoint base;
    if (incremental) {
        // The previous checkpoints stay where they are: those before the change keep their
        // index and those after it move to their paragraphs' new index (their values are
        // shifted on convergence). The changed range is recorded afresh.
        checkpoints = std::move(checkpoints_);
        base = checkpoints[resume];
        const auto at = checkpoints.begin() + static_cast<std::ptrdiff_t>(firstChanged);
        if (suffixStart > oldSuffixStart)
            checkpoints.insert(at, suffixStart - oldSuffixStart, Checkpoint{});
        else
            checkpoints.erase(at, at + static_cast<std::ptrdiff_t>(oldSuffixStart - suffixStart));
        oldEndnotes = std::move(endnoteIds_);
        state = base.state;
        keptPrefix = state.pageIndex;
        auto split = [](auto &from, auto &to, std::size_t at) {
            to.assign(std::make_move_iterator(from.begin() + static_cast<std::ptrdiff_t>(at)),
                      std::make_move_iterator(from.end()));
            from.resize(at);
        };
        // Chunks `previous` shares with another layout (one still shown) stay shared: only
        // the chunk at each split point and the chunks changed later are copied.
        oldStamps = std::move(previous->pageStamps);
        result.lines = std::move(previous->lines);
        tail.lines = result.lines.splitAt(base.lines);
        result.cells = std::move(previous->cells);
        tail.cells = result.cells.splitAt(base.cells);
        result.notes = std::move(previous->notes);
        tail.notes = result.notes.splitAt(base.notes);
        oldBands = std::move(previous->bands);
        oldBandCells = std::move(previous->bandCells);
        result.noteSeparators = std::move(previous->noteSeparators);
        split(result.noteSeparators, tail.separators, base.separators);
        result.pageStyles = std::move(previous->pageStyles);
        tail.pageStyles = result.pageStyles.splitAt(state.pageIndex);
        if (movable && !tail.pageStyles.empty()) {
            // The page resumed on keeps the room it had between its header and footer.
            const auto &old = tail.pageStyles[0];
            page.marginTop = old.marginTop;
            page.marginBottom = old.marginBottom;
            availableHeight = page.contentHeight();
        }
        result.pageStyles.push_back(page);
        endnoteIds.assign(oldEndnotes.begin(),
                          oldEndnotes.begin() + static_cast<std::ptrdiff_t>(state.endnotes));
        // Paragraphs removed by the edit leave the measurement cache. Paragraphs at the same
        // place at either end of the range are kept, so only the rest is hashed (an
        // incomplete layout's range runs to the end of the document).
        if (!sameInputs) {
            auto low = firstChanged, newHigh = suffixStart, oldHigh = oldSuffixStart;
            while (low < newHigh && low < oldHigh && ids[low] == oldIds[low])
                ++low;
            while (newHigh > low && oldHigh > low && ids[newHigh - 1] == oldIds[oldHigh - 1])
                --newHigh, --oldHigh;
            std::unordered_set<std::uint64_t> kept(ids.begin() + static_cast<std::ptrdiff_t>(low),
                                                   ids.begin() + static_cast<std::ptrdiff_t>(newHigh));
            for (auto i = low; i < oldHigh; ++i)
                if (!kept.contains(oldIds[i]))
                    forget(oldIds[i]);
        }
    } else {
        if (preparedCheckpoints.size() == count + 1)
            checkpoints = std::move(preparedCheckpoints);
        else
            checkpoints.assign(count + 1, Checkpoint{});
        result.pageStyles = {page};
        state.y = state.sectionTop = state.sectionBottom = page.marginTop;
    }
    auto &y = state.y;
    auto &pageIndex = state.pageIndex;
    // Columns: text fills `column` from `sectionTop` down, then the next column, then the
    // next page. `sectionBottom` is the lowest text of the section on this page.
    auto &column = state.column;
    auto &sectionTop = state.sectionTop;
    auto &sectionBottom = state.sectionBottom;
    auto columnLeft = [&] {
        return page.marginLeft + static_cast<double>(column) * (columnWidth + page.columnGap);
    };
    std::unordered_set<std::uint64_t> liveIds;
    // Table membership is unchanged when the inputs are, or when a plain edit (no table
    // paragraph on either side) left the tables equal.
    if (!sameInputs && !splice)
        validateTables(document);
    auto measure = [&](const Paragraph &paragraph, double width, const std::u16string &label,
                       std::size_t firstNote,
                       std::size_t firstEndnote = 1, std::size_t from = 0,
                       std::optional<double> room = {}) -> const std::vector<Line> & {
        validateParagraphFormat(paragraph);
        liveIds.insert(paragraph.id);
        return this->measure(paragraph, width, label, firstNote, firstEndnote, from,
                             result.measuredParagraphs, room.value_or(availableHeight));
    };
    // Footnotes: numbered in reference order, laid out at the bottom of the page holding
    // their reference, below a short rule. Pagination keeps room for them.
    constexpr double noteGap = 10;
    auto noteBlock = [&](std::uint64_t id, std::size_t number, bool endnote = false) {
        const auto *note = document.footnote(id);
        Paragraph text(id);
        text.revision = std::hash<std::u16string>{}(note->text);
        text.spaceBefore = text.spaceAfter = 0;
        text.lineSpacing = 1;
        text.runs = {Run::fromNote({id, endnote}, noteStyle), Run(u" " + note->text, noteStyle)};
        NoteBlock block;
        block.id = id;
        block.text = text.revision;
        block.number = number;
        for (const auto &line :
             measure(text, width, {}, endnote ? 1 : number, endnote ? number : 1)) {
            block.height += line.height;
            block.lines.push_back(line);
        }
        return block;
    };
    // Footnotes referenced in [from, to) of a paragraph whose first note is `firstNote`.
    auto notesIn = [&](const Paragraph &p, std::size_t firstNote, std::size_t from,
                       std::size_t to) {
        std::vector<NoteBlock> blocks;
        std::size_t offset = 0, number = firstNote;
        for (const auto &run : p.runs) {
            if (const auto *note = run.note(); note && !note->endnote) {
                if (offset >= from && offset < to)
                    blocks.push_back(noteBlock(note->id, number));
                ++number;
            }
            offset += run.text().size();
        }
        return blocks;
    };
    auto countNotes = [](const Paragraph &p, bool endnotes = false) {
        return static_cast<std::size_t>(
            std::count_if(p.runs.begin(), p.runs.end(),
                          [&](const Run &r) { return r.note() && r.note()->endnote == endnotes; }));
    };
    // Endnotes: numbered in reference order, listed after the last paragraph.
    auto collectEndnotes = [&](const Paragraph &p) {
        for (const auto &run : p.runs)
            if (const auto *note = run.note(); note && note->endnote)
                endnoteIds.push_back(note->id);
    };
    auto &pageNotes = state.pageNotes;
    auto &notesHeight = state.notesHeight;
    auto &notesSoFar = state.notesSoFar;
    auto notesNeed = [&](const std::vector<NoteBlock> &blocks) {
        double needed = 0;
        for (const auto &block : blocks)
            needed += block.height;
        return needed > 0 && pageNotes.empty() ? needed + noteGap : needed;
    };
    // Footnotes span every column, so protect the deepest body content already placed.
    auto fitsWritingArea = [&](double bodyHeight, double newNotes, double before = 0) {
        const double rule = newNotes > 0 && pageNotes.empty() ? noteGap : 0;
        return std::max(y + before + bodyHeight, sectionBottom) + notesHeight + newNotes + rule <=
               page.height - page.marginBottom;
    };
    auto addNotes = [&](std::vector<NoteBlock> &blocks) {
        notesHeight += notesNeed(blocks);
        for (auto &block : blocks)
            pageNotes.push_back(std::move(block));
    };
    auto flushNotes = [&] {
        if (pageNotes.empty())
            return;
        const double top = page.height - page.marginBottom - notesHeight;
        result.noteSeparators.emplace_back(pageIndex, top + noteGap / 2);
        double cursor = top + noteGap;
        for (auto &block : pageNotes)
            for (auto &line : block.lines) {
                line.page = pageIndex;
                line.x += page.marginLeft;
                line.markerX += page.marginLeft;
                line.baseline = cursor + line.shaped.ascent;
                cursor += line.height;
                result.notes.push_back(std::move(line));
            }
        pageNotes.clear();
        notesHeight = 0;
    };
    auto newPage = [&] {
        flushNotes();
        ++pageIndex;
        state.title = false;
        state.even = !state.even;
        if (movable)
            fitPage();
        result.pageStyles.push_back(page);
        y = sectionTop = sectionBottom = page.marginTop;
        column = 0;
    };
    // Where text that does not fit goes: the next column, else the next page.
    auto advance = [&] {
        if (column + 1 < page.columns) {
            ++column;
            y = sectionTop;
        } else
            newPage();
    };
    auto record = [&](Checkpoint &checkpoint) {
        checkpoint.valid = true;
        checkpoint.state = state;
        checkpoint.state.endnotes = static_cast<std::uint32_t>(endnoteIds.size());
        checkpoint.lines = static_cast<std::uint32_t>(result.lines.size());
        checkpoint.cells = static_cast<std::uint32_t>(result.cells.size());
        checkpoint.notes = static_cast<std::uint32_t>(result.notes.size());
        checkpoint.separators = static_cast<std::uint32_t>(result.noteSeparators.size());
    };
    auto sameState = [&movable](const State &a, const SavedState &b) {
        static const std::vector<NoteBlock> none;
        const auto &notes = b.pageNotes ? *b.pageNotes : none;
        if (movable && (a.title != b.title || a.even != b.even))
            return false; // later pages would have other headers
        if (a.y != b.y || a.column != b.column || a.sectionTop != b.sectionTop ||
            a.sectionBottom != b.sectionBottom ||
            a.notesSoFar != b.notesSoFar || a.endnotes != b.endnotes ||
            a.notesHeight != b.notesHeight || a.pageNotes.size() != notes.size())
            return false;
        for (std::size_t i = 0; i < a.pageNotes.size(); ++i) {
            const auto &x = a.pageNotes[i], &z = notes[i];
            if (x.id != z.id || x.text != z.text || x.number != z.number || x.height != z.height)
                return false;
        }
        return true;
    };
    const auto delta = static_cast<std::ptrdiff_t>(count) - static_cast<std::ptrdiff_t>(oldCount);
    // Splices the previous composition's output from old paragraph `j` to its end.
    auto converge = [&](std::size_t index) {
        const auto j = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(index) - delta);
        if (!incremental || index <= resume || index < suffixStart + 1 || j > oldCount ||
            j < oldSuffixStart + 1 || !checkpoints[index].valid)
            return false;
        auto current = state;
        current.endnotes = endnoteIds.size();
        if (!sameState(current, checkpoints[index].state))
            return false;
        const auto from = checkpoints[index];
        const auto end = checkpoints[count];
        tailFirst = from.state.pageIndex;
        tailEnd = end.state.pageIndex;
        tailShift = static_cast<std::ptrdiff_t>(pageIndex) -
                    static_cast<std::ptrdiff_t>(from.state.pageIndex);
        const auto pageDelta = static_cast<std::ptrdiff_t>(pageIndex) -
                               static_cast<std::ptrdiff_t>(from.state.pageIndex);
        const auto lineShift = static_cast<std::ptrdiff_t>(result.lines.size()) -
                               static_cast<std::ptrdiff_t>(from.lines);
        const auto cellShift = static_cast<std::ptrdiff_t>(result.cells.size()) -
                               static_cast<std::ptrdiff_t>(from.cells);
        const auto noteShift = static_cast<std::ptrdiff_t>(result.notes.size()) -
                               static_cast<std::ptrdiff_t>(from.notes);
        const auto ruleShift = static_cast<std::ptrdiff_t>(result.noteSeparators.size()) -
                               static_cast<std::ptrdiff_t>(from.separators);
        auto shift = [](auto &value, std::ptrdiff_t by) {
            value = static_cast<std::remove_reference_t<decltype(value)>>(
                static_cast<std::ptrdiff_t>(value) + by);
        };
        const auto headerParagraph = [&](std::size_t old) {
            const auto id = oldIds.at(old);
            const auto found = std::find(ids.begin(), ids.end(), id);
            if (found == ids.end())
                throw std::logic_error("Reused table header no longer exists");
            return static_cast<std::size_t>(found - ids.begin());
        };
        // Where nothing after the change moves (a change within a line), the old output is
        // taken over in whole chunks, shared with a layout still shown instead of copied.
        bool headersStay = !delta;
        for (auto k = from.cells; k < end.cells && headersStay; ++k) {
            const auto &cell = tail.cells[k];
            headersStay = !cell.repeatedHeader ||
                          (headerParagraph(cell.firstParagraph) == cell.firstParagraph &&
                           headerParagraph(cell.lastParagraph) == cell.lastParagraph);
        }
        const bool cellsStay = headersStay && !pageDelta && !cellShift;
        if (cellsStay && !lineShift)
            result.lines.appendFrom(tail.lines, from.lines, end.lines);
        else
            for (auto k = from.lines; k < end.lines; ++k) {
                auto line = tail.lines.take(k);
                const auto oldBox = line.box;
                if (oldBox != noBox && tail.cells[oldBox].repeatedHeader)
                    line.paragraph = headerParagraph(line.paragraph);
                else
                    shift(line.paragraph, delta);
                shift(line.page, pageDelta);
                if (line.box != noBox)
                    shift(line.box, cellShift);
                result.lines.push_back(std::move(line));
            }
        if (cellsStay)
            result.cells.appendFrom(tail.cells, from.cells, end.cells);
        else
            for (auto k = from.cells; k < end.cells; ++k) {
                auto cell = tail.cells[k];
                shift(cell.page, pageDelta);
                if (cell.repeatedHeader) {
                    cell.firstParagraph = headerParagraph(cell.firstParagraph);
                    cell.lastParagraph = headerParagraph(cell.lastParagraph);
                } else {
                    shift(cell.firstParagraph, delta);
                    shift(cell.lastParagraph, delta);
                }
                result.cells.push_back(cell);
            }
        if (!pageDelta && !noteShift)
            result.notes.appendFrom(tail.notes, from.notes, end.notes);
        else
            for (auto k = from.notes; k < end.notes; ++k) {
                auto line = tail.notes.take(k);
                shift(line.page, pageDelta);
                result.notes.push_back(std::move(line));
            }
        for (auto k = from.separators - base.separators; k < end.separators - base.separators; ++k) {
            auto separator = tail.separators[k];
            shift(separator.first, pageDelta);
            result.noteSeparators.push_back(separator);
        }
        // The current page's settings as the rest of the old composition left them.
        result.pageStyles.pop_back();
        result.pageStyles.appendFrom(tail.pageStyles, from.state.pageIndex,
                                     end.state.pageIndex + 1);
        endnoteIds.insert(endnoteIds.end(),
                          oldEndnotes.begin() + static_cast<std::ptrdiff_t>(from.state.endnotes),
                          oldEndnotes.begin() + static_cast<std::ptrdiff_t>(end.state.endnotes));
        if (pageDelta || lineShift || cellShift || noteShift || ruleShift)
            for (auto k = index; k <= count; ++k) {
                auto &checkpoint = checkpoints[k];
                if (checkpoint.valid) {
                    shift(checkpoint.state.pageIndex, pageDelta);
                    shift(checkpoint.lines, lineShift);
                    shift(checkpoint.cells, cellShift);
                    shift(checkpoint.notes, noteShift);
                    shift(checkpoint.separators, ruleShift);
                }
            }
        state = checkpoints[count].state;
        useSection(sectionAt(count - 1));
        return true;
    };
    bool converged = false;
    // A limited composition stops at a paragraph whose checkpoint is valid (not inside a
    // table row group) once enough pages are complete. While it can still converge with the
    // previous composition's later pages it continues up to `convergencePages` pages past
    // both the limit and the page it resumed on: a local edit usually converges within a page or two, and reusing those
    // pages keeps the layout complete. An edit that moves every later line (a new paragraph
    // near the start of a long document) never converges; it stops there instead of
    // composing the rest of the document at once, and the rest is composed as an
    // incomplete layout is. Floating pictures can be placed on pages before their anchors,
    // so those documents are always composed in full.
    const bool stoppable = limit && !floating;
    const std::size_t stopPages =
        !limit ? 0
        : incremental && suffixStart < count
            ? std::max(limit->pages, pageIndex) + convergencePages
            : limit->pages;
    std::optional<std::size_t> stoppedAt;
    // With `keep`, the lines of each finished page that it does not keep are released as the
    // page is finished, so a long composition never holds more than about a page of glyphs
    // it will not keep. Lines taken over from the previous composition stay as they were.
    const auto *keep = limit && limit->keep ? &limit->keep : nullptr;
    std::size_t releaseFrom = result.lines.size();
    auto releaseBefore = [&](std::size_t endPage, std::size_t to) {
        if (!keep)
            return;
        for (; releaseFrom < to && result.lines[releaseFrom].page < endPage; ++releaseFrom) {
            const auto &line = result.lines[releaseFrom];
            if (!line.released && !(*keep)(line.page, line.paragraph))
                releaseLine(result.lines.edit(releaseFrom));
        }
    };
    std::size_t composedLines = 0; // where lines taken over on convergence start
    // Tables inside cells. A row of one is laid out on its own first (its cells and lines
    // from its top left corner), then stands in its cell as one or more "lines": the pieces
    // it can be cut into at the end of a page. Pieces that stay together are drawn as one.
    struct NestedRow {
        std::vector<CellRectangle> cells;
        std::vector<Line> lines; // `box` indexes `cells`
        double height = 0;
        double inset = 0; // above the text where the row goes on from an earlier page
        double rule = 0;  // the part of it that is the line over the row
    };
    struct CellLine : Line {
        std::shared_ptr<const NestedRow> nested; // null for a line of text
        double from = 0, to = 0;                 // the piece of it
        double below = 0; // for the row's lower rule, if a page ends here
    };
    // One box per visible cell; covered cells' paragraphs go into their merged cell,
    // and empty ones overlay its last line so they add no height.
    struct Box {
        std::size_t row, column, rows = 1, columns = 1;
        std::vector<CellLine> lines;
        double height = 0;
        CellPadding padding;
        std::size_t first = 0, last = 0;
        bool seen = false, afterTable = false;
        std::optional<double> previousAfter;
        std::size_t nextLine = 0, fragmentLast = 0;
        double from = 0, fragmentEnd = 0;
        // Room above the first line of a piece that starts inside a nested row.
        double carry(std::size_t next) const {
            return next < lines.size() && lines[next].nested && lines[next].from > 0
                       ? lines[next].nested->inset : 0;
        }
    };
    // Rows tied together by vertical merges, laid out from the group's top left corner.
    struct RowGroup {
        std::vector<double> rowTop, rowBottom, rules, heights;
        std::map<std::pair<std::size_t, std::size_t>, Box> boxes;
        std::vector<NoteBlock> notes;
        std::size_t end = 0; // the first paragraph after it
        double height = 0;
        bool fixedHeights = false;
    };
    std::unordered_map<std::uint64_t, const Table *> tablesById;
    for (const auto &table : document.tables)
        tablesById.emplace(table.id, &table);
    // The cell of table `id` holding paragraph `i`, directly or in a table inside it.
    const auto cellOf = [&](std::size_t i, std::uint64_t id) {
        auto cell = locals_[i].paragraph->cell;
        while (cell && cell->tableId != id)
            cell = tablesById.at(cell->tableId)->parent;
        return cell;
    };
    const auto groupEndOf = [](const Table &table, std::size_t row) {
        auto groupEnd = row + 1;
        for (bool grown = true; grown;) {
            grown = false;
            for (const auto &merge : table.merges)
                if (merge.row >= row && merge.row < groupEnd && merge.row + merge.rows > groupEnd) {
                    groupEnd = merge.row + merge.rows;
                    grown = true;
                }
        }
        return groupEnd;
    };
    // A horizontal rule takes up its width above its row (and one ends the table), the
    // thickest along the row counting for all of it, as measured in Word.
    const auto ruleAboveRow = [](const Table &table, std::size_t r) {
        double width = 0;
        for (std::size_t c = 0; c < table.columns; ++c) {
            const auto edge = r < table.rows ? r : table.rows - 1;
            const auto *merge = table.mergeAt(edge, c);
            if (merge && r < table.rows && merge->row != r)
                continue; // inside a merged cell
            width = std::max(width, table.borderAt(merge ? merge->row : edge,
                                                   merge ? merge->column : c,
                                                   r < table.rows ? CellSide::Top
                                                                  : CellSide::Bottom).width);
        }
        return width;
    };
    const auto bordersOf = [](const Table &table, const Box &box) {
        return std::array<TableBorder, 6>{
            table.borderAt(box.row, box.column, CellSide::Top),
            table.borderAt(box.row, box.column, CellSide::Right),
            table.borderAt(box.row, box.column, CellSide::Bottom),
            table.borderAt(box.row, box.column, CellSide::Left),
            table.borderAt(box.row, box.column, CellSide::DiagonalDown),
            table.borderAt(box.row, box.column, CellSide::DiagonalUp)};
    };
    // Adds lines [first, last) of a box, whose rectangle is cells[fragment], moved by dx, dy.
    const auto placeLines = [](auto &cells, auto &lines, const Box &box, std::size_t first,
                               std::size_t last, std::size_t fragment, double dx, double dy) {
        const CellRectangle outer = cells[fragment];
        for (auto i = first; i < last; ++i) {
            const auto &source = box.lines[i];
            if (!source.nested) {
                Line line = source;
                line.page = outer.page;
                line.box = fragment;
                line.x += dx;
                line.markerX += dx;
                line.baseline += dy;
                lines.push_back(std::move(line));
                continue;
            }
            const auto &row = *source.nested;
            const double from = source.from;
            while (i + 1 < last && box.lines[i + 1].nested == source.nested)
                ++i;
            const double to = box.lines[i].to;
            const double left = source.x + dx, top = source.baseline + dy - from;
            const auto base = cells.size();
            for (auto cell : row.cells) {
                double upper = cell.y, lower = cell.y + cell.height;
                if (from > 0)
                    upper = std::max(upper, from - row.inset + row.rule / 2);
                if (to < row.height)
                    lower = std::min(lower, to);
                upper += top, lower += top;
                if (outer.clipContent && lower > outer.y + outer.height) {
                    lower = outer.y + outer.height;
                    cell.clipContent = true;
                }
                if (lower <= upper) { // on another page, or cut off
                    lower = upper = std::min(upper, outer.y + outer.height);
                    cell.fill = 0;
                    for (auto &border : cell.borders)
                        border.width = 0;
                }
                cell.x += left;
                cell.y = upper;
                cell.height = lower - upper;
                cell.page = outer.page;
                cells.push_back(cell);
            }
            for (const auto &inner : row.lines) {
                const double at = inner.baseline - inner.shaped.ascent;
                if (at < from - 1e-7 || (to < row.height && at >= to - 1e-7))
                    continue;
                auto line = inner;
                line.page = outer.page;
                line.box += base;
                line.x += left;
                line.markerX += left;
                line.baseline += top;
                lines.push_back(std::move(line));
            }
        }
    };
    std::map<std::size_t, std::size_t> firstNotes; // of the row group's paragraphs
    // Footnotes referred to by a cell's line.
    const auto lineNotes = [&](const CellLine &line) {
        if (!line.nested)
            return notesIn(*locals_[line.paragraph].paragraph, firstNotes.at(line.paragraph),
                           line.start, line.end);
        std::vector<NoteBlock> blocks;
        for (const auto &inner : line.nested->lines) {
            const double at = inner.baseline - inner.shaped.ascent;
            if (at < line.from - 1e-7 || (line.to < line.nested->height && at >= line.to - 1e-7))
                continue;
            for (auto &block : notesIn(*locals_[inner.paragraph].paragraph,
                                       firstNotes.at(inner.paragraph), inner.start, inner.end))
                blocks.push_back(std::move(block));
        }
        return blocks;
    };
    // Lays out table `table`, which starts at paragraph `start` inside a cell, `width` wide:
    // its rows as lines from the top, none taller than `room`. Returns the paragraph after it.
    std::function<std::size_t(const Table &, std::size_t, double, bool, double,
                              std::vector<CellLine> &, bool &)> composeNested;
    // Lays out the rows [cell.row, groupEnd) of a table, whose first paragraph is `start`.
    // With `natural`, fixed line heights give way to the font's own. `room`: the height a
    // page has for the group.
    const auto composeGroup = [&](const Table &table, const std::vector<double> &edges,
                                  std::size_t start, std::size_t firstRow, std::size_t groupEnd,
                                  bool natural, double room) {
        RowGroup group;
        auto &[rowTop, rowBottom, rules, heights, boxes, groupNotes, end, groupHeight, fixedHeights] = group;
        // Word shares the largest vertical insets across a row. Spanning cells
        // contribute at their opening and closing row only.
        rowTop.resize(groupEnd - firstRow);
        rowBottom.resize(groupEnd - firstRow);
        for (auto r = firstRow; r < groupEnd; ++r)
            for (std::size_t c = 0; c < table.columns; ++c) {
                const auto *merge = table.mergeAt(r, c);
                if (merge && (merge->row != r || merge->column != c))
                    continue;
                const auto padding = table.paddingAt(r, c);
                rowTop[r - firstRow] = std::max(rowTop[r - firstRow], padding.top);
                const auto last = merge ? r + merge->rows - 1 : r;
                rowBottom[last - firstRow] = std::max(rowBottom[last - firstRow], padding.bottom);
            }
        rules.resize(groupEnd - firstRow + 1);
        for (auto r = firstRow; r <= groupEnd; ++r)
            rules[r - firstRow] = ruleAboveRow(table, r);
        for (auto r = firstRow; r < groupEnd; ++r)
            rowTop[r - firstRow] += rules[r - firstRow];
        for (end = start; end < document.paragraphs.size(); ++end) {
            const auto &p = *locals_[end].paragraph;
            const auto own = cellOf(end, table.id);
            if (!own || own->row >= groupEnd)
                break;
            const auto *merge = table.mergeAt(own->row, own->column);
            const auto row = merge ? merge->row : own->row;
            const auto column = merge ? merge->column : own->column;
            auto &box = boxes[{row, column}];
            if (!box.seen) {
                box.row = row;
                box.column = column;
                box.rows = merge ? merge->rows : 1;
                box.columns = merge ? merge->columns : 1;
                box.first = end;
                box.padding = table.paddingAt(row, column);
                box.padding.top = rowTop[row - firstRow];
                box.padding.bottom = rowBottom[row + box.rows - 1 - firstRow];
                box.height = box.padding.top;
                box.seen = true;
            }
            box.first = std::min(box.first, end);
            const double boxWidth = edges[column + box.columns] - edges[column];
            double writingWidth = boxWidth - box.padding.left - box.padding.right;
            const double inside = std::max(1.0, room - box.padding.top - box.padding.bottom);
            if (p.cell->tableId != table.id) {
                auto id = p.cell->tableId;
                while (tablesById.at(id)->parent->tableId != table.id)
                    id = tablesById.at(id)->parent->tableId;
                std::vector<CellLine> rows;
                end = composeNested(*tablesById.at(id), end, std::max(1.0, writingWidth), natural,
                                    inside, rows, fixedHeights) - 1;
                box.last = std::max(box.last, end);
                for (auto &line : rows) {
                    line.x += box.padding.left + edges[column];
                    line.baseline += box.height;
                    box.lines.push_back(std::move(line));
                }
                if (!rows.empty())
                    box.height = box.lines.back().baseline + box.lines.back().height;
                box.previousAfter.reset();
                box.afterTable = true;
                continue;
            }
            box.last = std::max(box.last, end);
            // An empty paragraph after a nested table takes no height where it ends the cell.
            const bool closing = box.afterTable && p.text().empty() && p.list == ListKind::None &&
                                 end + 1 < document.paragraphs.size() &&
                                 cellOf(end + 1, table.id) != own;
            box.afterTable = false;
            const bool ghost =
                closing || ((row != own->row || column != own->column) && p.text().empty());
            if (!ghost)
                // Each visible cell has its own spacing predecessor. The cursor
                // already includes its after spacing; overlap adjacent margins.
                box.height += box.previousAfter
                                  ? std::max(0.0, spaceBefore(end) - *box.previousAfter)
                                  : spaceBefore(end);
            const auto firstNote = notesSoFar + 1;
            firstNotes[end] = firstNote;
            for (auto &block : notesIn(p, firstNote, 0, p.text().size()))
                groupNotes.push_back(std::move(block));
            notesSoFar += countNotes(p);
            const auto firstEndnote = endnoteIds.size() + 1;
            collectEndnotes(p);
            if (table.parent) {
                // Text in a very narrow nested cell sticks out rather than refuse the document.
                double picture = 0;
                for (const auto &run : p.runs)
                    if (run.image() && !run.image()->floating)
                        picture = std::max(picture, run.image()->width + 1);
                writingWidth = std::max(writingWidth,
                                        std::max(0.0, p.indentLeft) + std::max(0.0, p.indentRight) +
                                            std::abs(p.indentFirstLine) + std::max(12.0, picture) +
                                            (p.list == ListKind::None ? 0 : 40));
            }
            if (writingWidth < 1)
                throw std::runtime_error("Cell padding leaves no writing space");
            const double lineRoom =
                natural ? -1.0 : std::max(1.0, inside - spaceBefore(end));
            fixedHeights = fixedHeights || p.lineHeight.rule != LineRule::Multiple;
            for (auto &measured :
                 measure(p, writingWidth, labels[end], firstNote, firstEndnote, 0, lineRoom)) {
                CellLine line{measured};
                line.paragraph = end;
                line.x += box.padding.left + edges[column];
                line.markerX += box.padding.left + edges[column];
                if (ghost) {
                    line.baseline =
                        std::max(box.padding.top, box.height - line.height) + line.shaped.ascent;
                } else {
                    line.baseline = box.height + line.shaped.ascent;
                    box.height += line.height;
                }
                box.lines.push_back(std::move(line));
            }
            if (!ghost) {
                box.height += spaceAfter(end);
                box.previousAfter = spaceAfter(end);
            }
        }
        // Row heights: single-row cells first, then spanning cells stretch their last row.
        const auto rowHeight = [&](std::size_t row) {
            return table.rowHeights.empty() ? RowHeight{} : table.rowHeights[row];
        };
        heights.assign(groupEnd - firstRow, 0);
        for (auto r = firstRow; r < groupEnd; ++r)
            heights[r - firstRow] = table.minimumRowHeight + rules[r - firstRow];
        for (auto r = firstRow; r < groupEnd; ++r) {
            const auto rule = rowHeight(r);
            if (rule.rule == RowHeightRule::Exact)
                heights[r - firstRow] = std::min(rule.points, room);
            else if (rule.rule == RowHeightRule::AtLeast)
                heights[r - firstRow] =
                    std::max(heights[r - firstRow], rule.points + rules[r - firstRow]);
        }
        for (const auto &[key, box] : boxes)
            if (box.rows == 1 && rowHeight(box.row).rule != RowHeightRule::Exact)
                heights[box.row - firstRow] =
                    std::max(heights[box.row - firstRow], box.height + box.padding.bottom);
        for (const auto &[key, box] : boxes) {
            if (box.rows == 1)
                continue;
            double spanned = 0;
            for (auto r = box.row; r < box.row + box.rows; ++r)
                spanned += heights[r - firstRow];
            // Exact rows never grow. A spanning cell stretches the last flexible row.
            if (box.height + box.padding.bottom > spanned)
                for (auto r = box.row + box.rows; r-- > box.row;)
                    if (rowHeight(r).rule != RowHeightRule::Exact) {
                        heights[r - firstRow] += box.height + box.padding.bottom - spanned;
                        break;
                    }
        }
        for (auto h : heights)
            groupHeight += h;
        return group;
    };
    // Places a whole row group's cells and lines from (left, top).
    const auto placeGroup = [&](auto &cells, auto &lines, const Table &table,
                                const std::vector<double> &edges, const RowGroup &group,
                                std::size_t firstRow, double left, double top, std::size_t onPage) {
        for (const auto &[key, box] : group.boxes) {
            double at = top, height = 0;
            for (auto r = firstRow; r < box.row; ++r)
                at += group.heights[r - firstRow];
            for (auto r = box.row; r < box.row + box.rows; ++r)
                height += group.heights[r - firstRow];
            // Half a rule lies on each side of the rectangle edge it is drawn on.
            const double inset = group.rules[box.row - firstRow] / 2;
            CellRectangle rectangle{left + edges[box.column], at + inset,
                                    edges[box.column + box.columns] - edges[box.column],
                                    height + group.rules[box.row + box.rows - firstRow] / 2 - inset,
                                    onPage, box.first, box.last, table.fillAt(box.row, box.column),
                                    bordersOf(table, box)};
            rectangle.clipContent = box.height + box.padding.bottom > height;
            const double spare = std::max(0.0, height - box.height - box.padding.bottom);
            const auto alignment = table.alignmentAt(box.row, box.column);
            const double offset = alignment == CellVerticalAlignment::Bottom ? spare
                                  : alignment == CellVerticalAlignment::Center ? spare / 2 : 0;
            cells.push_back(std::move(rectangle));
            placeLines(cells, lines, box, 0, box.lines.size(), cells.size() - 1, left, at + offset);
        }
    };
    composeNested = [&](const Table &table, std::size_t start, double width, bool natural,
                        double room, std::vector<CellLine> &out, bool &fixedHeights) {
        const auto edges = columnEdges(table, width);
        double top = 0;
        while (start < document.paragraphs.size()) {
            const auto own = cellOf(start, table.id);
            if (!own)
                break;
            const auto groupEnd = groupEndOf(table, own->row);
            const auto group =
                composeGroup(table, edges, start, own->row, groupEnd, natural, room);
            fixedHeights = fixedHeights || group.fixedHeights;
            auto row = std::make_shared<NestedRow>();
            placeGroup(row->cells, row->lines, table, edges, group, own->row, 0, 0, 0);
            row->height = group.height + (groupEnd == table.rows ? group.rules.back() : 0);
            row->inset = group.rowTop.front();
            row->rule = group.rules.front();
            // Where a page may end: between lines, in every cell at once, with each of the
            // first row's cells begun.
            struct Extent {
                double top, bottom;
            };
            std::vector<Extent> extents;
            double begun = 0, tallest = 0;
            for (const auto &[key, box] : group.boxes)
                if (box.row == own->row && !box.lines.empty()) {
                    const auto &line = box.lines.front();
                    begun = std::max(begun, line.baseline - line.shaped.ascent + line.height);
                }
            for (const auto &line : row->lines) {
                const double at = line.baseline - line.shaped.ascent;
                extents.push_back({at, at + line.height});
                tallest = std::max(tallest, line.height);
            }
            std::sort(extents.begin(), extents.end(),
                      [](const Extent &a, const Extent &b) { return a.top < b.top; });
            bool kept = false;
            for (auto r = own->row; r < groupEnd; ++r)
                kept = kept || table.rowKept(r);
            std::vector<double> cuts{0};
            constexpr double epsilon = 1e-7;
            double bottom = 0;
            for (const auto &extent : extents) {
                if (!kept && extent.top > cuts.back() + epsilon && extent.top >= begun - epsilon &&
                    bottom <= extent.top + epsilon)
                    cuts.push_back(extent.top);
                bottom = std::max(bottom, extent.bottom);
            }
            cuts.push_back(row->height);
            // A piece taller than a page is cut at the line that sticks out least.
            const double most = std::max(1.0, room - row->inset);
            for (std::size_t i = 0; i + 1 < cuts.size(); ++i)
                while (cuts[i + 1] - cuts[i] > most + epsilon) {
                    const double latest = cuts[i] + std::max(most / 2, most - tallest);
                    double best = cuts[i] + most, over = std::numeric_limits<double>::max(), low = 0;
                    for (const auto &extent : extents) {
                        if (extent.top > cuts[i] + most / 3 && extent.top <= latest &&
                            low - extent.top <= over) {
                            over = low - extent.top;
                            best = extent.top;
                        }
                        low = std::max(low, extent.bottom);
                    }
                    cuts.insert(cuts.begin() + static_cast<std::ptrdiff_t>(i) + 1, best);
                    ++i;
                }
            for (std::size_t i = 0; i + 1 < cuts.size(); ++i) {
                CellLine piece;
                piece.paragraph = start;
                piece.baseline = top + cuts[i]; // no ascent: this is its top
                piece.height = cuts[i + 1] - cuts[i];
                piece.nested = row;
                piece.from = cuts[i];
                piece.to = cuts[i + 1];
                piece.below = piece.to < row->height || groupEnd < table.rows ? row->rule : 0;
                out.push_back(std::move(piece));
            }
            top += row->height;
            start = group.end;
        }
        return start;
    };
    for (std::size_t index = resume; index < count; ++index) {
        composedLines = result.lines.size();
        if (converge(index)) {
            converged = true;
            break;
        }
        releaseBefore(pageIndex, result.lines.size());
        record(checkpoints[index]);
        // No measured lines are referenced between paragraphs, so the cache can shrink
        // here; it is trimmed to three quarters of its budget to do so rarely.
        if (cacheBytes_ > budget_ + budget_ / 4)
            trimCache(budget_ - budget_ / 4);
        if (stoppable && index > resume && index > limit->through && checkpoints[index].valid &&
            pageIndex >= stopPages && (!limit->stop || limit->stop())) {
            stoppedAt = index;
            break;
        }
        ++result.composedParagraphs;
        const auto &paragraph = *locals_[index].paragraph;
        if (index && locals_[index - 1].paragraph->sectionBreak) {
            const auto &next = sectionAt(index);
            const bool sameSheet = next.width == sheet.width && next.height == sheet.height &&
                                   next.marginTop == sheet.marginTop &&
                                   next.marginBottom == sheet.marginBottom &&
                                   next.marginLeft == sheet.marginLeft &&
                                   next.marginRight == sheet.marginRight;
            if (locals_[index - 1].paragraph->sectionBreak->continuous && sameSheet) {
                // Continues on this page below the previous section's text.
                // The page keeps the header it has, and with it the room for the text.
                y = std::max(y, sectionBottom);
                const double top = page.marginTop, bottom = page.marginBottom;
                state.even = evenStart(next, state.even);
                useSection(next);
                page.marginTop = top;
                page.marginBottom = bottom;
                availableHeight = page.contentHeight();
                result.pageStyles.edit(result.pageStyles.size() - 1) = page;
                column = 0;
                sectionTop = sectionBottom = y;
            } else {
                flushNotes(); // with the previous section's page
                state.title = bandsPerSection;
                state.even = evenStart(next, !state.even);
                useSection(next);
                ++pageIndex;
                result.pageStyles.push_back(page);
                y = sectionTop = sectionBottom = page.marginTop;
                column = 0;
            }
        }
        if (paragraph.cell) {
            auto cell = *paragraph.cell; // of the outermost table
            while (const auto &outer = tablesById.at(cell.tableId)->parent)
                cell = *outer;
            const auto &table = *tablesById.at(cell.tableId);
            const auto edges = columnEdges(table, columnWidth);
            const auto repeatHeaders = [&](double bodyRoom) {
                if (!table.headerRows || cell.row < table.headerRows)
                    return;
                std::vector<std::pair<std::size_t, CellRectangle>> originals;
                std::vector<Line> lines;
                double top = std::numeric_limits<double>::max(), bottom = 0;
                std::optional<std::size_t> sourcePage;
                for (std::size_t i = 0; i < result.cells.size(); ++i) {
                    const auto &rectangle = result.cells[i];
                    if (rectangle.repeatedHeader)
                        continue;
                    const auto source = cellOf(rectangle.firstParagraph, table.id);
                    if (!source || source->row >= table.headerRows)
                        continue;
                    const auto *merge = table.mergeAt(source->row, source->column);
                    if ((sourcePage && *sourcePage != rectangle.page) ||
                        (merge && merge->row + merge->rows > table.headerRows))
                        return; // no coherent repeatable block
                    sourcePage = rectangle.page;
                    originals.emplace_back(i, rectangle);
                    top = std::min(top, rectangle.y);
                    bottom = std::max(bottom, rectangle.y + rectangle.height);
                }
                const double height = bottom - top;
                // Oversized header blocks cannot repeat without consuming the
                // entire writing area; leave room for a body line to progress.
                if (originals.empty() || y + height + bodyRoom + notesHeight >
                    page.height - page.marginBottom)
                    return;
                for (const auto &line : result.lines)
                    if (std::any_of(originals.begin(), originals.end(),
                            [&](const auto &entry) { return line.box == entry.first; }))
                        lines.push_back(line);
                const double sourceLeft = originals.front().second.x;
                const double dx = columnLeft() + edges.front() - sourceLeft;
                for (auto [oldIndex, rectangle] : originals) {
                    const auto newIndex = result.cells.size();
                    rectangle.x += dx;
                    rectangle.y += y - top;
                    rectangle.page = pageIndex;
                    rectangle.repeatedHeader = true;
                    result.cells.push_back(rectangle);
                    for (auto line : lines)
                        if (line.box == oldIndex) {
                            line.box = newIndex;
                            line.page = pageIndex;
                            line.x += dx;
                            line.markerX += dx;
                            line.baseline += y - top;
                            result.lines.push_back(std::move(line));
                        }
                }
                y += height;
                sectionBottom = std::max(sectionBottom, y);
            };
            struct HeaderPlacement {
                std::size_t cells, lines;
                double y, sectionBottom;
            };
            std::optional<HeaderPlacement> pendingHeader;
            const auto advanceTable = [&](double bodyRoom = 1) {
                advance();
                const HeaderPlacement before{result.cells.size(), result.lines.size(), y,
                                             sectionBottom};
                repeatHeaders(bodyRoom);
                pendingHeader = result.cells.size() == before.cells
                    ? std::nullopt : std::optional{before};
            };
            // Rows tied together by a vertical merge are laid out (and paginated) together.
            const auto groupEnd = groupEndOf(table, cell.row);
            // Word keeps a table's header rows together and with the start of the row below.
            if (table.headerRows && !cell.row && !cell.column && y > sectionTop) {
                std::vector<double> need(std::min(table.headerRows + 1, table.rows));
                std::map<std::pair<std::size_t, std::size_t>, double> contents;
                const auto body = table.headerRows; // its index, if there is one
                const auto notesBefore = notesSoFar;
                const auto endnotesBefore = endnoteIds.size();
                for (auto k = index; k < document.paragraphs.size(); ++k) {
                    const auto &p = *locals_[k].paragraph;
                    const auto own = cellOf(k, table.id);
                    if (!own || own->row >= need.size())
                        break;
                    const auto *merge = table.mergeAt(own->row, own->column);
                    if (merge && (merge->row != own->row || merge->column != own->column))
                        continue;
                    const auto padding = table.paddingAt(own->row, own->column);
                    const double inner = edges[own->column + (merge ? merge->columns : 1)] -
                                         edges[own->column] - padding.left - padding.right;
                    if (inner < 1)
                        break; // refused below, with its reason
                    const auto last = std::min(own->row + (merge ? merge->rows : 1), need.size()) - 1;
                    const auto [found, first] =
                        contents.try_emplace({last, own->column}, padding.top + padding.bottom);
                    const bool starts = own->row == body && !table.rowKept(body);
                    if (p.cell->tableId != table.id) {
                        auto id = p.cell->tableId;
                        while (tablesById.at(id)->parent->tableId != table.id)
                            id = tablesById.at(id)->parent->tableId;
                        std::vector<CellLine> rows;
                        bool fixed = false;
                        k = composeNested(*tablesById.at(id), k, inner, false, availableHeight, rows,
                                          fixed) - 1;
                        if (!starts || first)
                            for (std::size_t n = 0; n < (starts ? 1 : rows.size()); ++n)
                                found->second += rows[n].height;
                        continue;
                    }
                    if (starts && !first)
                        continue; // the body row only has to begin
                    if (p.text().empty() && k > index && k + 1 < document.paragraphs.size() &&
                        locals_[k - 1].paragraph->cell != p.cell && cellOf(k - 1, table.id) == own &&
                        cellOf(k + 1, table.id) != own)
                        continue; // closes the cell after a nested table
                    const auto &lines = measure(p, inner, labels[k], notesSoFar + 1);
                    found->second += spaceBefore(k) + (starts ? 0 : spaceAfter(k));
                    for (std::size_t n = 0; n < (starts ? 1 : lines.size()); ++n)
                        found->second += lines[n].height;
                }
                notesSoFar = notesBefore;
                endnoteIds.resize(endnotesBefore);
                double block = 0;
                for (std::size_t r = 0; r < need.size(); ++r) {
                    const auto rule = table.rowHeights.empty() ? RowHeight{} : table.rowHeights[r];
                    need[r] = std::max(table.minimumRowHeight,
                                       rule.rule == RowHeightRule::AtLeast ? rule.points : 0.0);
                    for (const auto &[key, height] : contents)
                        if (key.first == r)
                            need[r] = std::max(need[r], height);
                    need[r] = rule.rule == RowHeightRule::Exact ? rule.points : need[r] + ruleAboveRow(table, r);
                    block += need[r];
                }
                if (block <= availableHeight &&
                    y + block + notesHeight > page.height - page.marginBottom + 1e-7) {
                    advance();
                    if (column && y + block + notesHeight > page.height - page.marginBottom + 1e-7)
                        newPage();
                }
            }
            const auto rowHeight = [&](std::size_t row) {
                return table.rowHeights.empty() ? RowHeight{} : table.rowHeights[row];
            };
            // Rows that cannot be split (headers, merged rows) must fit on one page. If exact
            // or minimum line heights make them too tall, lay those lines out at the font's
            // own height rather than refuse the document.
            const auto notesBefore = notesSoFar;
            const auto endnotesBefore = endnoteIds.size();
            const bool splittable = cell.row >= table.headerRows;
            RowGroup group;
            for (bool natural = false;; natural = true) {
                firstNotes.clear();
                group = composeGroup(table, edges, index, cell.row, groupEnd, natural, availableHeight);
                if (natural || splittable || !group.fixedHeights || group.height <= availableHeight)
                    break;
                notesSoFar = notesBefore;
                endnoteIds.resize(endnotesBefore);
            }
            auto &[rowTop, rowBottom, rules, heights, boxes, groupNotes, end, groupHeight, fixedHeights] = group;
            // Half a rule lies on each side of the rectangle edge it is drawn on.
            const auto ruleInset = [&](std::size_t r) { return rules[r - cell.row] / 2; };
            // A header is kept together and repeated, unless it is taller than a page: then it
            // starts on a fresh one, breaks like any other row and is not repeated (as in Word).
            const bool header = cell.row < table.headerRows;
            const bool keepRow = header ||
                (!table.rowCantSplit.empty() && table.rowCantSplit[cell.row]);
            const bool merged = groupEnd > cell.row + 1;
            const bool canSplit = !merged && rowHeight(cell.row).rule != RowHeightRule::Exact &&
                (!keepRow || groupHeight > availableHeight);
            const auto groupFits = [&] {
                return std::max(y + groupHeight, sectionBottom) + notesHeight +
                    notesNeed(groupNotes) <= page.height - page.marginBottom;
            };
            // Rows joined by a merged cell still break between rows, and inside them, one by
            // one; only a header that fits a page stays whole.
            const bool flowRows = merged && !groupFits() &&
                                  (!header || groupHeight > availableHeight);
            if (flowRows) {
                if (header && y > sectionTop)
                    advanceTable();
                constexpr double epsilon = 1e-7;
                // Where a cell's current piece starts on the page, and its first content there.
                struct Piece {
                    double top = 0, from = 0;
                    std::size_t next = 0, noted = 0;
                    bool open = false, continued = false;
                };
                std::map<std::pair<std::size_t, std::size_t>, Piece> pieces;
                const auto lineTop = [](const CellLine &line) {
                    return line.baseline - line.shaped.ascent;
                };
                // The distance from a piece's top to content at `at` in its cell.
                const auto offsetOf = [](const Box &box, const Piece &piece, double at) {
                    return (piece.continued ? box.padding.top : 0) + box.carry(piece.next) + at -
                           piece.from;
                };
                // The end of the page, while the row is cut there: a nested row cut or followed
                // by another one also needs room for the rule below it.
                double cutLimit = std::numeric_limits<double>::infinity();
                // The first line of the piece that does not end by `limit` on the page.
                const auto fitting = [&](const Box &box, const Piece &piece, double limit) {
                    auto line = piece.next;
                    for (; line < box.lines.size(); ++line) {
                        const auto &next = box.lines[line];
                        const double bottom =
                            piece.top + offsetOf(box, piece, lineTop(next)) + next.height;
                        if (bottom > limit + epsilon || bottom + next.below > cutLimit + epsilon)
                            break;
                    }
                    return line;
                };
                // The row that grows to hold a merged cell's content: its last flexible one.
                const auto growingRow = [&](const Box &box) {
                    for (auto r = box.row + box.rows; r-- > box.row;)
                        if (rowHeight(r).rule != RowHeightRule::Exact)
                            return r;
                    return box.row + box.rows; // none: the content is cut off
                };
                // Ends a cell's piece at `bottom`, with its lines before `last`.
                const auto close = [&](Box &box, Piece &piece, double bottom, std::size_t last,
                                       bool finished) {
                    const auto fragment = result.cells.size();
                    const double inset = ruleInset(box.row);
                    const double below = finished ? ruleInset(box.row + box.rows) : inset;
                    CellRectangle rectangle{columnLeft() + edges[box.column], piece.top + inset,
                        edges[box.column + box.columns] - edges[box.column],
                        bottom + below - piece.top - inset,
                        pageIndex, box.first, box.last, table.fillAt(box.row, box.column),
                        bordersOf(table, box)};
                    const double spare = bottom - piece.top -
                        offsetOf(box, piece, box.height) - box.padding.bottom;
                    rectangle.clipContent = finished && spare < -epsilon;
                    result.cells.push_back(std::move(rectangle));
                    // Only a cell that is whole on this page can be centred or bottom aligned.
                    const auto alignment = table.alignmentAt(box.row, box.column);
                    const double shift = !finished || piece.continued || spare <= 0 ? 0
                        : alignment == CellVerticalAlignment::Bottom ? spare
                        : alignment == CellVerticalAlignment::Center ? spare / 2 : 0;
                    placeLines(result.cells, result.lines, box, piece.next, last, fragment,
                               columnLeft(), piece.top + offsetOf(box, piece, 0) + shift);
                    piece.next = last;
                    piece.from = last < box.lines.size() ? lineTop(box.lines[last]) : box.height;
                };
                for (auto r = cell.row; r < groupEnd; ++r) {
                    const auto rule = rowHeight(r);
                    const bool exact = rule.rule == RowHeightRule::Exact;
                    const bool keep = !header && !table.rowCantSplit.empty() && table.rowCantSplit[r];
                    double least = exact ? std::min(rule.points, availableHeight)
                                 : rules[r - cell.row] +
                                   std::max(table.minimumRowHeight,
                                            rule.rule == RowHeightRule::AtLeast ? rule.points : 0.0);
                    std::vector<std::pair<Box *, Piece *>> active;
                    for (auto &[key, box] : boxes)
                        if (box.row <= r && r < box.row + box.rows) {
                            auto &piece = pieces[key];
                            if (!piece.open)
                                piece = {y, 0, 0, 0, true, false};
                            active.emplace_back(&box, &piece);
                        }
                    for (bool started = false, placed = false; !placed;) {
                        cutLimit = std::numeric_limits<double>::infinity();
                        double height = least;
                        if (!exact)
                            for (const auto &[box, piece] : active)
                                if (growingRow(*box) == r)
                                    height = std::max(height, piece->top +
                                        offsetOf(*box, *piece, box->height) + box->padding.bottom - y);
                        // Footnotes referred to by the lines that end by `limit`.
                        const auto notesBy = [&](double limit, bool commit) {
                            std::vector<NoteBlock> blocks;
                            for (const auto &[box, piece] : active) {
                                const auto last = fitting(*box, *piece, limit);
                                for (auto i = piece->noted; i < last; ++i) {
                                    for (auto &block : lineNotes(box->lines[i]))
                                        blocks.push_back(std::move(block));
                                }
                                if (commit)
                                    piece->noted = std::max(piece->noted, last);
                            }
                            return blocks;
                        };
                        const double pageBottom = page.height - page.marginBottom;
                        const bool top = y <= sectionTop + epsilon && column == 0 &&
                                         sectionTop <= page.marginTop + epsilon;
                        const auto fits = [&](double bottom) {
                            return std::max(bottom, sectionBottom) + notesHeight +
                                       notesNeed(notesBy(bottom, false)) <= pageBottom + epsilon;
                        };
                        const bool splits = !exact && (!keep || height > availableHeight);
                        double cut = 0; // where to end this page's piece of the row
                        if (!fits(y + height) && splits) {
                            double limit = pageBottom - notesHeight - rowBottom[r - cell.row];
                            for (;;) {
                                cutLimit = limit;
                                const double room = pageBottom - notesHeight - rowBottom[r - cell.row] -
                                                    notesNeed(notesBy(limit, false));
                                if (room >= limit - epsilon)
                                    break;
                                limit = room;
                            }
                            bool starts = true, any = false;
                            for (const auto &[box, piece] : active) {
                                const auto last = fitting(*box, *piece, limit);
                                any = any || last > piece->next;
                                // Every cell that begins in this row must begin on this page.
                                if (!started && box->row == r && !box->lines.empty() && last == 0)
                                    starts = false;
                                const double end = piece->top + offsetOf(*box, *piece,
                                    last < box->lines.size() ? lineTop(box->lines[last]) : box->height);
                                cut = std::max(cut, std::min(limit, end));
                            }
                            if (least > cut - y) // an empty part of a tall row
                                cut = std::max(cut, std::min(limit, y + least));
                            if (cut <= y + epsilon || (!starts && !top) || (!any && !top && !started))
                                cut = 0;
                            if (cut <= 0)
                                cutLimit = std::numeric_limits<double>::infinity();
                        }
                        if (cut > 0) {
                            pendingHeader.reset();
                            auto placedNotes = notesBy(cut, true);
                            addNotes(placedNotes);
                            const double bottom = cut + rowBottom[r - cell.row];
                            for (const auto &[box, piece] : active)
                                close(*box, *piece, bottom, fitting(*box, *piece, cut), false);
                            least = std::max(0.0, least - (bottom - y));
                            y = bottom;
                            sectionBottom = std::max(sectionBottom, y);
                            advanceTable();
                            for (const auto &[box, piece] : active)
                                piece->top = y, piece->continued = true;
                            started = true;
                            continue;
                        }
                        if (!fits(y + height) && pendingHeader) {
                            // The repeated header leaves no room: go without it here.
                            result.cells.resize(pendingHeader->cells);
                            result.lines.resize(pendingHeader->lines);
                            y = pendingHeader->y;
                            sectionBottom = pendingHeader->sectionBottom;
                            pendingHeader.reset();
                            for (const auto &[box, piece] : active)
                                piece->top = y;
                            continue;
                        }
                        if (!fits(y + height) && !top) {
                            // Move the row on, ending the merged cells around it here.
                            for (const auto &[box, piece] : active)
                                if (piece->top < y - epsilon) {
                                    close(*box, *piece, y, fitting(*box, *piece, y), false);
                                    piece->continued = true;
                                }
                            advanceTable(std::min(height, availableHeight));
                            for (const auto &[box, piece] : active)
                                piece->top = y;
                            continue;
                        }
                        pendingHeader.reset();
                        auto placedNotes = notesBy(y + height, true);
                        addNotes(placedNotes);
                        y += height;
                        sectionBottom = std::max(sectionBottom, y);
                        for (const auto &[box, piece] : active)
                            if (box->row + box->rows == r + 1) {
                                close(*box, *piece, y, box->lines.size(), true);
                                piece->open = false;
                            }
                        placed = true;
                    }
                }
                if (groupEnd == table.rows)
                    y += rules.back();
                sectionBottom = std::max(sectionBottom, y);
                for (auto k = index + 1; k < end; ++k)
                    checkpoints[k].valid = false;
                index = end - 1;
                continue;
            }
            // Start an oversized kept row in a fresh writing area and keep its
            // remaining text visible in continuation fragments.
            if (canSplit && keepRow && y > sectionTop)
                advanceTable();
            if (!canSplit && !groupFits() && (y > sectionTop || sectionBottom > sectionTop)) {
                advanceTable(groupHeight + notesNeed(groupNotes));
                if (!groupFits() && column != 0) {
                    newPage();
                    repeatHeaders(groupHeight + notesNeed(groupNotes));
                }
            }
            const bool needsFragments = canSplit && !groupFits();
            if (!needsFragments)
                addNotes(groupNotes);
            // Each cell breaks at its own line boundary. The cells share the
            // tallest fragment's rectangle height so their borders stay aligned.
            if (needsFragments) {
                constexpr double epsilon = 1e-7;
                const double bottomInset = rowBottom.front();
                const double contentEnd = groupHeight - bottomInset;
                bool continuation = false;
                for (;;) {
                    const double topInset = continuation ? rowTop.front() : 0;
                    const double pageBottom = page.height - page.marginBottom;
                    const double available = pageBottom - y - notesHeight - topInset - bottomInset;
                    double capacity = available;
                    std::vector<NoteBlock> fragmentNotes;
                    double used = 0;
                    bool hasLine = false, more = false;
                    for (;;) {
                        fragmentNotes.clear();
                        used = 0;
                        hasLine = more = false;
                        double firstNoteTop = capacity;
                        for (auto &[key, box] : boxes) {
                            const double carry = box.carry(box.nextLine);
                            box.fragmentEnd =
                                std::min(contentEnd, box.from + std::max(0.0, capacity - carry));
                            const double room = box.from + capacity - carry;
                            box.fragmentLast = box.nextLine;
                            while (box.fragmentLast < box.lines.size()) {
                                const auto &line = box.lines[box.fragmentLast];
                                const double top = line.baseline - line.shaped.ascent;
                                if (top + line.height > box.fragmentEnd + epsilon ||
                                    top + line.height + line.below > room + epsilon) {
                                    box.fragmentEnd = std::max(box.from, std::min(box.fragmentEnd, top));
                                    break;
                                }
                                ++box.fragmentLast;
                            }
                            for (auto i = box.nextLine; i < box.fragmentLast; ++i) {
                                const auto &line = box.lines[i];
                                for (auto &block : lineNotes(line)) {
                                    firstNoteTop = std::min(firstNoteTop,
                                        line.baseline - line.shaped.ascent - box.from + carry);
                                    fragmentNotes.push_back(std::move(block));
                                }
                            }
                            used = std::max(used, box.fragmentEnd - box.from + carry);
                            hasLine = hasLine || box.fragmentLast > box.nextLine;
                            more = more || box.fragmentEnd < contentEnd - epsilon;
                        }
                        const double required = notesNeed(fragmentNotes);
                        double room = available - required;
                        if (sectionBottom + notesHeight + required > pageBottom)
                            room = std::min(room, firstNoteTop);
                        if (room >= capacity - epsilon)
                            break;
                        capacity = room;
                    }
                    // Every cell begins on the page its row begins on; if one cannot, the
                    // whole row moves on (as in Word), unless it already has a page to itself.
                    const bool fresh = y <= sectionTop + 1e-7 && column == 0 &&
                                       sectionTop <= page.marginTop + 1e-7;
                    bool waiting = false, left = false;
                    for (const auto &[key, box] : boxes) {
                        left = left || box.nextLine < box.lines.size();
                        waiting = waiting || (!continuation && !box.lines.empty() && !box.fragmentLast);
                    }
                    if (used <= epsilon || (!hasLine && more && left) ||
                        (waiting && (!fresh || pendingHeader))) {
                        if (pendingHeader) {
                            result.cells.resize(pendingHeader->cells);
                            result.lines.resize(pendingHeader->lines);
                            y = pendingHeader->y;
                            sectionBottom = pendingHeader->sectionBottom;
                            pendingHeader.reset();
                            continue;
                        }
                        if (fresh)
                            throw std::runtime_error("A table line is taller than the writing area");
                        advanceTable();
                        continue;
                    }
                    pendingHeader.reset();
                    addNotes(fragmentNotes);
                    const double fragmentHeight = used + topInset + bottomInset;
                    for (auto &[key, box] : boxes) {
                        const auto fragment = result.cells.size();
                        const double inset = ruleInset(box.row);
                        result.cells.push_back({columnLeft() + edges[box.column], y + inset,
                            edges[box.column + box.columns] - edges[box.column],
                            fragmentHeight + (more ? 0 : ruleInset(box.row + 1) - inset),
                            pageIndex, box.first, box.last, table.fillAt(box.row, box.column),
                            bordersOf(table, box)});
                        placeLines(result.cells, result.lines, box, box.nextLine, box.fragmentLast,
                                   fragment, columnLeft(),
                                   y - box.from + topInset + box.carry(box.nextLine));
                        box.nextLine = box.fragmentLast;
                        box.from = box.fragmentEnd;
                    }
                    y += fragmentHeight;
                    sectionBottom = std::max(sectionBottom, y);
                    if (!more)
                        break;
                    continuation = true;
                    advanceTable();
                }
            } else {
            placeGroup(result.cells, result.lines, table, edges, group, cell.row, columnLeft(), y,
                       pageIndex);
            y += groupHeight;
            sectionBottom = std::max(sectionBottom, y);
            }
            if (groupEnd == table.rows)
                y += rules.back();
            sectionBottom = std::max(sectionBottom, y);
            // No checkpoints inside the row group (the reused vector may hold old ones).
            for (auto k = index + 1; k < end; ++k)
                checkpoints[k].valid = false;
            index = end - 1;
            continue;
        }
        if (index && paragraph.pageBreakBefore)
            newPage();
        if ((y > page.marginTop || sectionBottom > page.marginTop) &&
            (paragraph.keepWithNext || paragraph.keepLines)) {
            // Measure the minimum group before placing it. Explicit breaks and table
            // boundaries end a text group; oversized groups use ordinary line splitting.
            double bodyHeight = 0, noteHeight = 0;
            double ownBody = 0, ownNotes = 0;
            bool chainHasLink = false;
            auto noteNumber = notesSoFar + 1;
            auto endnoteNumber = endnoteIds.size() + 1;
            for (auto k = index; k < document.paragraphs.size(); ++k) {
                const auto &p = *locals_[k].paragraph;
                const bool follows = p.keepWithNext && !p.sectionBreak &&
                    k + 1 < document.paragraphs.size() &&
                    !locals_[k + 1].paragraph->cell &&
                    !locals_[k + 1].paragraph->pageBreakBefore;
                const auto &lines = measure(p, columnWidth, labels[k], noteNumber, endnoteNumber);
                const bool whole = p.keepLines || follows;
                const auto minimum = whole ? lines.size() :
                    p.widowControl ? std::min(lines.size(), std::size_t{lines.size() == 3 ? 3u : 2u}) : 1u;
                const auto end = lines[minimum - 1].end;
                if (k != index)
                    bodyHeight += bodySpaceBefore(k);
                for (std::size_t n = 0; n < minimum; ++n)
                    bodyHeight += lines[n].height;
                for (const auto &block : notesIn(p, noteNumber, 0, end))
                    noteHeight += block.height;
                if (k == index) {
                    ownBody = bodyHeight;
                    ownNotes = noteHeight;
                    chainHasLink = follows;
                }
                if (!follows || bodyHeight + noteHeight > availableHeight)
                    break;
                bodyHeight += spaceAfter(k);
                noteNumber += countNotes(p);
                endnoteNumber += countNotes(p, true);
            }
            const bool oversized = bodyHeight + noteHeight + (noteHeight > 0 ? noteGap : 0) >
                                   availableHeight;
            if (paragraph.keepLines && oversized) {
                bodyHeight = ownBody;
                noteHeight = ownNotes;
            }
            const double freshNeed = bodyHeight + noteHeight + (noteHeight > 0 ? noteGap : 0);
            auto fitsHere = [&] {
                const double before = y > sectionTop ? bodySpaceBefore(index) : 0;
                return fitsWritingArea(bodyHeight, noteHeight, before);
            };
            const bool startsChain = chainHasLink &&
                (index == 0 || !locals_[index - 1].paragraph->keepWithNext ||
                 locals_[index - 1].paragraph->sectionBreak);
            if ((startsChain && oversized) || (!fitsHere() && freshNeed <= availableHeight)) {
                advance();
                // A continuous section or notes already on this page can leave all
                // remaining columns too short even when a fresh page can hold it.
                if (freshNeed <= availableHeight && !fitsHere())
                    newPage();
            }
        }
        if (y > sectionTop || index == 0)
            y += bodySpaceBefore(index);
        const auto firstNote = notesSoFar + 1;
        notesSoFar += countNotes(paragraph);
        const auto firstEndnote = endnoteIds.size() + 1;
        collectEndnotes(paragraph);
        // Resolve at the paragraph opening before its own exclusion moves visible text.
        // Never clamp/normalize explicit page, margin or column coordinates.
        const auto firstFloating = result.floatingImages.size();
        std::size_t atomOffset = 0;
        for (const auto &run : paragraph.runs) {
            if (const auto *image = run.image(); image && image->floating) {
                const auto &f = *image->floating;
                FloatingBox box{{paragraph.id, atomOffset, Affinity::After}, *image, pageIndex};
                box.x = f.x + (f.horizontal == ImageHorizontalOrigin::Page ? 0 :
                    f.horizontal == ImageHorizontalOrigin::Margin ? page.marginLeft : columnLeft());
                box.y = f.y + (f.vertical == ImageVerticalOrigin::Page ? 0 :
                    f.vertical == ImageVerticalOrigin::Margin ? page.marginTop : y);
                // A later anchor can point above already composed text. Retain the box,
                // but report the unsupported backward exclusion rather than moving it.
                if (!f.behindText && f.wrap != ImageWrap::None && box.y - f.distanceTop < y && index)
                    result.unresolvedImages.push_back({box.anchor, "Wrapping reaches text before this paragraph anchor"});
                result.floatingImages.push_back(std::move(box));
            }
            atomOffset += run.text().size();
        }
        auto paragraphLines = measure(paragraph, columnWidth, labels[index], firstNote, firstEndnote);
        std::size_t segmentStart = 0;
        double measuredWidth = columnWidth;
        for (std::size_t n = 0; n < paragraphLines.size();) {
            double exclusionLeft = 0;
            if (floating) {
                // The rectangle excludes full line height. Choose the widest surviving
                // interval for square wrapping; top-bottom excludes the whole column.
                for (;;) {
                    const double height = paragraphLines[n].height;
                    std::vector<std::pair<double, double>> intervals{{columnLeft(), columnLeft() + columnWidth}};
                    double below = y;
                    for (const auto &box : result.floatingImages) {
                        const auto &f = *box.image.floating;
                        if (box.page != pageIndex || f.behindText || f.wrap == ImageWrap::None) continue;
                        const double left = box.x - f.distanceLeft, right = box.x + box.image.width + f.distanceRight;
                        const double top = box.y - f.distanceTop, bottom = box.y + box.image.height + f.distanceBottom;
                        if (y + height <= top || y >= bottom || right <= columnLeft() || left >= columnLeft() + columnWidth) continue;
                        below = std::max(below, bottom);
                        if (f.wrap == ImageWrap::TopBottom) { intervals.clear(); break; }
                        std::vector<std::pair<double, double>> remaining;
                        for (const auto &[a, b] : intervals) {
                            if (right <= a || left >= b) remaining.emplace_back(a, b);
                            else {
                                if (left > a) remaining.emplace_back(a, left);
                                if (right < b) remaining.emplace_back(right, b);
                            }
                        }
                        intervals = std::move(remaining);
                    }
                    auto best = std::max_element(intervals.begin(), intervals.end(), [](const auto &a, const auto &b) {
                        return a.second - a.first < b.second - b.first;
                    });
                    const double indent = paragraph.indentLeft + std::max(0.0, paragraph.indentFirstLine) + paragraph.indentRight +
                        (paragraph.list != ListKind::None ? 40 : 0);
                    if (best != intervals.end() && best->second - best->first >= 36 + indent) {
                        exclusionLeft = best->first - columnLeft();
                        const double width = best->second - best->first;
                        if (width != measuredWidth) {
                            measuredWidth = width;
                            const auto from = paragraphLines[n].start;
                            auto tail = measure(paragraph, width, labels[index], firstNote, firstEndnote, from);
                            paragraphLines.resize(n);
                            paragraphLines.insert(paragraphLines.end(), tail.begin(), tail.end());
                        }
                        break;
                    }
                    if (below <= y) break;
                    y = below;
                    if (y + height > page.height - page.marginBottom - notesHeight) advance();
                }
            }
            auto line = paragraphLines[n];
            auto reservation = [&](std::size_t from, std::size_t count) {
                double height = 0, noteHeight = 0;
                for (std::size_t k = from; k < from + count; ++k)
                    height += paragraphLines[k].height;
                for (const auto &block : notesIn(paragraph, firstNote, paragraphLines[from].start,
                                                paragraphLines[from + count - 1].end))
                    noteHeight += block.height;
                return std::pair{height, noteHeight};
            };
            // Reserve the opening pair and the closing pair. A three-line paragraph
            // needs all three together when possible: splitting it always isolates a line.
            std::size_t reserve = 1;
            if (paragraph.widowControl && paragraphLines.size() > 1) {
                if (n == segmentStart)
                    reserve = std::min(paragraphLines.size() - n, std::size_t{2});
                // Only a three-line segment itself must stay whole. After two
                // lines are already placed, a three-line tail may split as 1+2.
                if (n + 3 == paragraphLines.size() && n == segmentStart)
                    reserve = 3;
                if (n + 2 == paragraphLines.size() && n > segmentStart + 1)
                    reserve = 2;
            }
            if (paragraph.widowControl && n + 4 == paragraphLines.size()) {
                const auto tail = reservation(n + 1, 3);
                if (tail.first + tail.second + (tail.second > 0 ? noteGap : 0) > availableHeight)
                    reserve = 2; // Split an infeasible three-line tail as two pairs instead.
            }
            auto [bodyHeight, noteHeight] = reservation(n, reserve);
            // Impossible constraints relax to ordinary splitting, without retry loops.
            if (bodyHeight + noteHeight + (noteHeight > 0 ? noteGap : 0) > availableHeight) {
                reserve = std::min(reserve, std::size_t{2});
                std::tie(bodyHeight, noteHeight) = reservation(n, reserve);
                if (bodyHeight + noteHeight + (noteHeight > 0 ? noteGap : 0) > availableHeight)
                    std::tie(bodyHeight, noteHeight) = reservation(n, 1);
            }
            auto fits = [&] {
                return fitsWritingArea(bodyHeight, noteHeight);
            };
            // An ordinary overflow starts a new segment too. Reserve its opening
            // pair before selecting a column whose remaining note area may be short.
            if (paragraph.widowControl && reserve == 1 && !fits() && n + 1 < paragraphLines.size()) {
                const auto pair = reservation(n, 2);
                if (pair.first + pair.second + (pair.second > 0 ? noteGap : 0) <= availableHeight)
                    std::tie(bodyHeight, noteHeight) = pair;
            }
            // If all three lines cannot share this area with their kept heading, the
            // feasible heading + opening pair takes priority over widow control.
            if (n == 0 && reserve == 3 && !fits() && index &&
                locals_[index - 1].paragraph->keepWithNext &&
                !locals_[index - 1].paragraph->sectionBreak &&
                !locals_[index - 1].paragraph->cell && !paragraph.pageBreakBefore) {
                const auto pair = reservation(n, 2);
                if (fitsWritingArea(pair.first, pair.second))
                    std::tie(bodyHeight, noteHeight) = pair;
            }
            if (!fits() && bodyHeight + noteHeight + (noteHeight > 0 ? noteGap : 0) <= availableHeight &&
                (y > page.marginTop || sectionBottom > page.marginTop)) {
                advance();
                if (!fits()) newPage();
                segmentStart = n;
                if (floating) continue;
            }
            if (line.height > availableHeight)
                throw std::runtime_error("A line is taller than the page writing area");
            auto blocks = notesIn(paragraph, firstNote, line.start, line.end);
            if (std::max(y + line.height, sectionBottom) + notesHeight + notesNeed(blocks) >
                    page.height - page.marginBottom && (y > page.marginTop || sectionBottom > page.marginTop)) {
                advance();
                segmentStart = n;
                if (floating) continue;
            }
            addNotes(blocks);
            if (n == 0)
                for (auto i = firstFloating; i < result.floatingImages.size(); ++i) {
                    auto &box = result.floatingImages[i];
                    const auto &f = *box.image.floating;
                    if (f.wrap == ImageWrap::None || f.behindText) {
                        box.page = pageIndex;
                        box.x = f.x + (f.horizontal == ImageHorizontalOrigin::Page ? 0 :
                            f.horizontal == ImageHorizontalOrigin::Margin ? page.marginLeft : columnLeft());
                        box.y = f.y + (f.vertical == ImageVerticalOrigin::Page ? 0 :
                            f.vertical == ImageVerticalOrigin::Margin ? page.marginTop : y);
                    } else if (box.page != pageIndex)
                        result.unresolvedImages.push_back({box.anchor,
                            "Wrapping moved anchor text to a later page; box remains on its opening page"});
                }
            line.paragraph = index;
            line.page = pageIndex;
            line.x += columnLeft() + exclusionLeft;
            line.markerX += columnLeft() + exclusionLeft;
            line.baseline = y + line.shaped.ascent;
            result.lines.push_back(std::move(line));
            y += result.lines.back().height;
            ++n;
            sectionBottom = std::max(sectionBottom, y);
        }
        y += spaceAfter(index);
    }
    releaseBefore(std::numeric_limits<std::size_t>::max(),
                  converged ? composedLines : result.lines.size());
    if (!converged && !stoppedAt)
        record(checkpoints[count]);
    // Endnotes follow the text below a short rule, continuing onto new pages as needed
    // (footnotes keep their room at the bottom of each page).
    if (!endnoteIds.empty() && !stoppedAt) {
        y = std::max(y, sectionBottom); // below every column
        if (y + 2 * noteGap + notesHeight > page.height - page.marginBottom)
            newPage();
        else
            y += noteGap;
        result.noteSeparators.emplace_back(pageIndex, y + noteGap / 2);
        y += noteGap;
        for (std::size_t i = 0; i < endnoteIds.size(); ++i)
            for (auto line : noteBlock(endnoteIds[i], i + 1, true).lines) {
                if (y + line.height + notesHeight > page.height - page.marginBottom && y > page.marginTop)
                    newPage();
                line.page = pageIndex;
                line.x += page.marginLeft;
                line.markerX += page.marginLeft;
                line.baseline = y + line.shaped.ascent;
                y += line.height;
                result.notes.push_back(std::move(line));
            }
    }
    flushNotes();
    if (!incremental)
        std::erase_if(cache_, [&](const auto &entry) {
            if (liveIds.contains(entry.first))
                return false;
            cacheBytes_ -= entry.second.bytes;
            return true;
        });
    trimCache(budget_);
    for (const auto &paragraph : document.paragraphs)
        if (floating && paragraph.cell) {
            std::size_t offset = 0;
            for (const auto &run : paragraph.runs) {
                if (const auto *image = run.image(); image && image->floating)
                    result.unresolvedImages.push_back({{paragraph.id, offset, Affinity::After},
                        "Floating anchors inside table cells are not resolved by this slice"});
                offset += run.text().size();
            }
        }
    result.pageCount = pageIndex + 1;
    result.complete = !stoppedAt;
    result.completePages = stoppedAt ? pageIndex : result.pageCount;
    result.pageStyles.resize(result.pageCount, page);
    // Headers and footers sit centred in the top and bottom margins (when there is room).
    // A page's bands depend on its geometry, whether it is the first or an even page, its
    // number (for {PAGE}) and the page count (for {NUMPAGES}); a page whose band key is
    // unchanged keeps its band lines, so adding pages does not redraw the others. An
    // incomplete composition leaves out band text showing the page count.
    const auto bandStyle = plainBandStyle(document);
    // A page shows the headers of the section its first content is in. Its number counts from
    // the page that section starts on, even one it shares with the section before. A section
    // with its own headers has a title page if it starts one.
    const bool perSection = sectionBands(document);
    const bool sectioned = sectionPages.size() > 1;
    result.pageBands.resize(result.pageCount);
    auto &shown = result.pageBands;
    // Sections in document order; sectionPages holds them from the last to the first.
    const auto sectionBand = [&](std::size_t section) -> const PageStyle & {
        return sectioned ? sectionPages[sectionPages.size() - 1 - section] : document.page;
    };
    const auto sectionNumber = [&](std::size_t paragraph) {
        return sectionPages.size() - 1 - sectionOf[paragraph];
    };
    const auto firstNumber = sectionBand(0).firstPageNumber.value_or(1);
    for (std::size_t number = 0; number < result.pageCount; ++number)
        shown[number] = {0, number == 0, firstNumber + number};
    if (sectioned) {
        // Each section's first page, and the number it has there.
        std::vector<std::pair<std::size_t, std::size_t>> starts(sectionPages.size(),
                                                                {result.pageCount, 0});
        starts[0] = {0, firstNumber};
        for (std::size_t i = 1; i < sectionOf.size(); ++i)
            if (sectionOf[i] != sectionOf[i - 1]) {
                const auto section = sectionNumber(i);
                const auto line = std::lower_bound(
                    result.lines.begin(), result.lines.end(), i,
                    [](const Line &placed, std::size_t p) { return placed.paragraph < p; });
                if (line == result.lines.end())
                    break; // not composed yet
                const auto &before = starts[section - 1];
                starts[section] = {line->page, sectionBand(section).firstPageNumber.value_or(
                                                   before.second + line->page - before.first)};
            }
        std::size_t section = 0;
        for (std::size_t number = 0; number < result.pageCount; ++number) {
            const auto placed = result.linesOnPages(number, number);
            if (placed.begin() != placed.end() && placed.begin()->paragraph < sectionOf.size())
                section = std::max(section, sectionNumber(placed.begin()->paragraph));
            shown[number] = {static_cast<std::uint32_t>(section),
                             perSection ? starts[section].first == number : number == 0,
                             starts[section].second + number - starts[section].first};
        }
    }
    std::vector<std::uint64_t> bandBases;
    std::vector<char> numberedBands, countedBands;
    bool banded = false;
    for (std::size_t section = 0; section < (sectioned ? sectionPages.size() : 1); ++section) {
        const auto &page = sectionBand(section);
        Key base;
        base.add(bandStyle).add(page.differentFirstPage).add(page.differentOddEven)
            .add(page.headerDistance).add(page.footerDistance)
            .add(static_cast<std::uint64_t>(page.pageNumberFormat));
        bool numbered = false, counted = false;
        for (const auto *band : {&page.header, &page.footer, &page.evenHeader, &page.evenFooter,
                                 &page.firstHeader, &page.firstFooter}) {
            addBand(base, *band);
            if (band->content)
                for (const auto &paragraph : band->content->paragraphs)
                    for (const auto &run : paragraph.runs) {
                        numbered = numbered || run.text().find(u"{PAGE}") != std::u16string::npos;
                        counted = counted || run.text().find(u"{NUMPAGES}") != std::u16string::npos;
                    }
        }
        for (const auto *band : {&page.header, &page.footer, &page.evenHeader, &page.evenFooter,
                                 &page.firstHeader, &page.firstFooter})
            for (const auto *text : {&band->left, &band->center, &band->right}) {
                numbered = numbered || text->find(u"{PAGE}") != std::u16string::npos;
                counted = counted || text->find(u"{NUMPAGES}") != std::u16string::npos;
            }
        bandBases.push_back(base.value);
        numberedBands.push_back(numbered);
        countedBands.push_back(counted);
        banded = banded || page.anyBand();
    }
    std::vector<std::uint64_t> pageBands(result.pageCount);
    if (banded)
        for (std::size_t number = 0; number < result.pageCount; ++number) {
            const auto &[section, title, label] = shown[number];
            Key key;
            key.add(bandBases[section]).geometry(result.pageStyles[number]).add(title)
                .add(label % 2 == 0);
            if (numberedBands[section])
                key.add(static_cast<std::uint64_t>(label));
            if (countedBands[section])
                key.add(static_cast<std::uint64_t>(stoppedAt ? 0 : result.pageCount));
            pageBands[number] = key.value;
        }
    // The leading pages whose bands are unchanged keep their band lines in place (sharing
    // their chunks); the rest are reused one by one or made anew.
    std::size_t sameBands = 0;
    if (incremental && banded)
        while (sameBands < result.pageCount && sameBands < pageBands_.size() &&
               pageBands_[sameBands] == pageBands[sameBands])
            ++sameBands;
    const auto keptBands = static_cast<std::size_t>(
        std::lower_bound(oldBands.begin(), oldBands.end(), sameBands,
                         [](const Line &line, std::size_t page) { return line.page < page; }) -
        oldBands.begin());
    const auto keptBandCells = static_cast<std::size_t>(
        std::lower_bound(oldBandCells.begin(), oldBandCells.end(), sameBands,
                         [](const CellRectangle &cell, std::size_t page) { return cell.page < page; }) -
        oldBandCells.begin());
    if (banded) {
        result.bands = std::move(oldBands);
        result.bandCells = std::move(oldBandCells);
    }
    auto laterBands = result.bands.splitAt(keptBands);
    auto laterBandCells = result.bandCells.splitAt(keptBandCells);
    // Old band lines and cells are in page order.
    std::size_t oldBand = keptBands, oldBandCell = keptBandCells;
    for (std::size_t number = sameBands; number < result.pageCount && banded; ++number) {
        while (oldBand < laterBands.size() && laterBands[oldBand].page < number)
            ++oldBand;
        while (oldBandCell < laterBandCells.size() && laterBandCells[oldBandCell].page < number)
            ++oldBandCell;
        if (incremental && number < pageBands_.size() && pageBands_[number] == pageBands[number]) {
            while (oldBand < laterBands.size() && laterBands[oldBand].page == number)
                result.bands.push_back(laterBands.take(oldBand++));
            while (oldBandCell < laterBandCells.size() && laterBandCells[oldBandCell].page == number)
                result.bandCells.push_back(laterBandCells.take(oldBandCell++));
            continue;
        }
        const auto &page = result.pageStyles[number];
        const auto &bands = sectionBand(shown[number].section);
        const double width = page.contentWidth();
        std::size_t pageCells = 0; // band cells on this page
        for (const bool top : {true, false}) {
            const double distance = top ? bands.headerDistance : bands.footerDistance;
            const auto &band = *bands.band(top, shown[number].title, shown[number].number);
            if (band.content) {
                auto content = composeBand(
                    *band.content, width,
                    formatListNumber(static_cast<std::uint32_t>(shown[number].number),
                                     bands.pageNumberFormat),
                    stoppedAt ? std::u16string() : utf16(std::to_string(result.pageCount)));
                const double edge = std::max(0.0, distance);
                const double from = top ? edge : page.height - edge - content.height;
                // Pictures placed on the page, drawn before the text.
                const auto &paragraphs = band.content->paragraphs;
                for (std::size_t index = 0; index < paragraphs.size(); ++index)
                    for (const auto &run : paragraphs[index].runs)
                        if (const auto *picture = run.image(); picture && picture->floating) {
                            double paragraphTop = from, columnLeft = page.marginLeft;
                            const auto first = std::find_if(
                                content.lines.begin(), content.lines.end(),
                                [&](const Line &line) { return line.paragraph == index; });
                            if (first != content.lines.end()) {
                                paragraphTop = from + first->baseline - first->shaped.ascent;
                                if (first->box != noBox) // in a cell, its text's left edge
                                    columnLeft += content.cells[first->box].x +
                                                  cellPadding(*band.content, paragraphs[index]).left;
                            }
                            const auto &f = *picture->floating;
                            GlyphRun glyphs;
                            glyphs.image = *picture;
                            glyphs.style = run.style;
                            glyphs.width = picture->width;
                            glyphs.ascent = picture->height;
                            glyphs.end = 1;
                            Line line;
                            line.paragraph = bandLine;
                            line.page = number;
                            line.end = 1;
                            line.shaped.width = picture->width;
                            line.shaped.ascent = line.height = picture->height;
                            line.shaped.runs.push_back(std::move(glyphs));
                            line.x = f.x + (f.horizontal == ImageHorizontalOrigin::Page     ? 0
                                            : f.horizontal == ImageHorizontalOrigin::Column ? columnLeft
                                                                                            : page.marginLeft);
                            line.baseline = picture->height + f.y +
                                            (f.vertical == ImageVerticalOrigin::Page     ? 0
                                             : f.vertical == ImageVerticalOrigin::Margin ? bands.marginTop
                                                                                         : paragraphTop);
                            result.bands.push_back(std::move(line));
                        }
                for (auto &line : content.lines) {
                    line.paragraph = bandLine;
                    line.page = number;
                    line.x += page.marginLeft;
                    line.markerX += page.marginLeft;
                    line.baseline += from;
                    if (line.box != noBox)
                        line.box += pageCells;
                    result.bands.push_back(std::move(line));
                }
                pageCells += content.cells.size();
                for (auto &cell : content.cells) {
                    cell.page = number;
                    cell.x += page.marginLeft;
                    cell.y += from;
                    result.bandCells.push_back(std::move(cell));
                }
                continue;
            }
            if (distance < 0 && (top ? bands.marginTop : bands.marginBottom) < 24)
                continue; // no room for the band in that margin
            const std::u16string *texts[] = {&band.left, &band.center, &band.right};
            for (int position = 0; position < 3; ++position) {
                if (texts[position]->empty() ||
                    (stoppedAt && texts[position]->find(u"{NUMPAGES}") != std::u16string::npos))
                    continue;
                Paragraph label;
                label.runs = {
                    {bandText(*texts[position],
                              formatListNumber(static_cast<std::uint32_t>(shown[number].number),
                                               bands.pageNumberFormat),
                              result.pageCount),
                     bandStyle}};
                Line line;
                line.paragraph = bandLine;
                line.page = number;
                line.end = label.runs.front().text().size();
                line.shaped = shaper_.shape(label, 0, line.end);
                line.height = line.shaped.ascent + line.shaped.descent;
                const double remaining = std::max(0.0, width - line.shaped.width);
                line.x = page.marginLeft + (position == 1   ? remaining / 2
                                        : position == 2 ? remaining
                                                        : 0);
                const double middle =
                    top ? bands.marginTop / 2 : page.height - bands.marginBottom / 2;
                line.baseline = (distance < 0 ? middle - line.height / 2
                                 : top        ? distance
                                              : page.height - distance - line.height) +
                                line.shaped.ascent;
                result.bands.push_back(std::move(line));
            }
        }
    }
    // New stamps for every page this composition drew; reused pages keep theirs unless
    // their header or footer changed.
    result.pageStamps.resize(result.pageCount);
    // Without endnotes the last page holds only reused text and footnotes, which the
    // converged state reproduces exactly; endnotes are recomposed, so their pages are new.
    if (converged && endnoteIds.empty() && oldEndnotes.empty())
        ++tailEnd;
    for (std::size_t page = 0; page < result.pageCount; ++page) {
        std::optional<std::size_t> old;
        if (incremental) {
            if (page < keptPrefix)
                old = page;
            else if (converged) {
                const auto from = static_cast<std::ptrdiff_t>(page) - tailShift;
                if (from > static_cast<std::ptrdiff_t>(tailFirst) &&
                    from < static_cast<std::ptrdiff_t>(tailEnd))
                    old = static_cast<std::size_t>(from);
            }
            if (old && (*old >= pageBands_.size() || pageBands_[*old] != pageBands[page]))
                old.reset();
        }
        result.pageStamps[page] = old && *old < oldStamps.size() ? oldStamps[*old] : ++stamps;
    }
    keys_ = std::move(keys);
    ids_ = std::move(ids);
    endnoteIds_ = std::move(endnoteIds);
    checkpoints_ = std::move(checkpoints);
    composedUntil_ = stoppedAt ? *stoppedAt : count;
    if (!sameInputs) {
        page_ = document.page;
        tables_ = document.tables;
        footnotes_ = document.footnotes;
        lists_ = document.lists;
    }
    globalKey_ = globalKey;
    pageBands_ = std::move(pageBands);
    generation_ = result.generation = ++generations;
    return result;
}
namespace {
ChunkedVector<CellRectangle>::Range onPage(const ChunkedVector<CellRectangle> &cells,
                                           std::size_t page) {
    const auto begin = std::lower_bound(
        cells.begin(), cells.end(), page,
        [](const CellRectangle &cell, std::size_t number) { return cell.page < number; });
    const auto end = std::upper_bound(
        begin, cells.end(), page,
        [](std::size_t number, const CellRectangle &cell) { return number < cell.page; });
    return {begin, end};
}
} // namespace
ChunkedVector<CellRectangle>::Range Layout::cellsOnPage(std::size_t page) const {
    return onPage(cells, page);
}
ChunkedVector<CellRectangle>::Range Layout::bandCellsOnPage(std::size_t page) const {
    return onPage(bandCells, page);
}
ChunkedVector<Line>::Range Layout::linesOnPages(std::size_t first, std::size_t last) const {
    const auto begin = std::lower_bound(
        lines.begin(), lines.end(), first,
        [](const Line &line, std::size_t page) { return line.page < page; });
    const auto end = std::upper_bound(
        begin, lines.end(), last, [](std::size_t page, const Line &line) { return page < line.page; });
    return {begin, end};
}
bool Layout::released(std::size_t first, std::size_t last) const {
    for (const auto &line : linesOnPages(first, last))
        if (line.released)
            return true;
    return false;
}
void LayoutEngine::release(Layout &layout, std::size_t first, std::size_t last) {
    const auto range = layout.linesOnPages(first, last);
    const auto begin = static_cast<std::size_t>(range.begin() - layout.lines.begin());
    const auto end = static_cast<std::size_t>(range.end() - layout.lines.begin());
    for (auto i = begin; i < end; ++i)
        if (!layout.lines[i].released)
            releaseLine(layout.lines.edit(i));
}
bool LayoutEngine::restore(const Document &document, Layout &layout, std::size_t first,
                           std::size_t last) {
    const auto range = layout.linesOnPages(first, last);
    const auto begin = static_cast<std::size_t>(range.begin() - layout.lines.begin());
    const auto end = static_cast<std::size_t>(range.end() - layout.lines.begin());
    std::size_t measured = 0;
    for (auto i = begin; i < end; ++i) {
        const auto &line = layout.lines[i];
        if (!line.released)
            continue;
        if (line.paragraph >= document.paragraphs.size())
            return false;
        // The same measurement the composition placed (cached, or measured again: equal
        // inputs measure equal lines). Placing it moved only its x, baseline and page.
        // A fixed line height that was limited to its writing area is limited the same way.
        const auto &paragraph = document.paragraphs[line.paragraph];
        const double room = line.height < paragraph.lineHeight.points()
                                ? line.height
                                : std::numeric_limits<double>::infinity();
        const auto &lines = measure(paragraph, line.measuredWidth, line.label(), line.firstNote,
                                    line.firstEndnote, line.measuredFrom, measured, room);
        const auto match = std::find_if(lines.begin(), lines.end(),
                                        [&](const Line &m) { return m.start == line.start; });
        if (match == lines.end() || match->end != line.end || match->height != line.height ||
            match->shaped.width != line.shaped.width)
            return false;
        auto &restored = layout.lines.edit(i);
        restored.shaped.runs = match->shaped.runs;
        restored.listLabel = match->listLabel;
        restored.caretStops = match->caretStops;
        restored.released = false;
    }
    if (cacheBytes_ > budget_ + budget_ / 4)
        trimCache(budget_ - budget_ / 4);
    return true;
}
const ShapedLine &Line::marker() const {
    static const ShapedLine none;
    return marked && listLabel ? listLabel->marker : none;
}
const std::u16string &Line::markerText() const {
    static const std::u16string none;
    return marked && listLabel ? listLabel->text : none;
}
const std::u16string &Line::label() const {
    static const std::u16string none;
    return listLabel ? listLabel->text : none;
}
std::vector<Line> Layout::furniture() const {
    // Notes and bands are each in page order; on a page the notes come first.
    std::vector<Line> merged;
    merged.reserve(notes.size() + bands.size());
    std::merge(notes.begin(), notes.end(), bands.begin(), bands.end(), std::back_inserter(merged),
               [](const Line &a, const Line &b) { return a.page < b.page; });
    return merged;
}
Position Layout::hitTest(double x, double y, std::size_t pageIndex) const {
    const Line *closest = nullptr;
    double distance = std::numeric_limits<double>::max();
    std::size_t targetCell = noBox;
    for (std::size_t i = 0; i < cells.size(); ++i) {
        const auto &cell = cells[i];
        if (cell.page == pageIndex && x >= cell.x && x <= cell.x + cell.width && y >= cell.y &&
            y <= cell.y + cell.height) {
            // A cell of a table inside this one comes after it.
            if (targetCell != noBox && !(cell.firstParagraph >= cells[targetCell].firstParagraph &&
                                         cell.lastParagraph < cells[targetCell].lastParagraph))
                continue;
            targetCell = i;
        }
    }
    for (const auto &line : lines) {
        if (targetCell != noBox && line.box != targetCell)
            continue;
        const double top = line.baseline - line.shaped.ascent;
        if (line.box != noBox && cells[line.box].clipContent &&
            (top >= cells[line.box].y + cells[line.box].height ||
             top + line.height <= cells[line.box].y))
            continue;
        const double vertical = y < top                 ? top - y
                                : y > top + line.height ? y - top - line.height
                                                        : 0;
        const double candidate =
            vertical + std::abs(static_cast<double>(line.page) - pageIndex) * page.height +
            (x < line.x                       ? line.x - x
             : x > line.x + line.shaped.width ? x - line.x - line.shaped.width
                                              : 0) *
                0.001;
        if (candidate < distance) {
            distance = candidate;
            closest = &line;
        }
    }
    if (!closest) {
        if (targetCell == noBox)
            return {};
        const auto &target = cells[targetCell];
        // A continuation cell may have exhausted its text on an earlier page.
        // Keep a click on its blank fragment at the end of that cell's text.
        if (!target.clipContent) {
            const Line *previous = nullptr;
            for (const auto &line : lines)
                if (line.page < target.page && line.box != noBox) {
                    const auto &box = cells[line.box];
                    if (box.firstParagraph == target.firstParagraph &&
                        box.lastParagraph == target.lastParagraph && !box.repeatedHeader)
                        previous = &line;
                }
            if (previous)
                return {previous->paragraph, previous->end};
        }
        return {target.firstParagraph, 0};
    }
    std::size_t offset = closest->start;
    distance = std::numeric_limits<double>::max();
    for (auto [position, caretX] : closest->caretStops) {
        auto candidate = std::abs(x - closest->x - caretX);
        if (candidate < distance) {
            distance = candidate;
            offset = position;
        }
    }
    return {closest->paragraph, offset};
}
Layout::Caret Layout::caret(Position position) const {
    const Line *match = nullptr;
    // Body lines run in paragraph order, so a body paragraph's lines are found by binary
    // search (a long document has hundreds of thousands of lines, and the caret is asked for
    // on every keystroke). Table lines need not be in order (repeated header rows), so a
    // paragraph in a table, or a search that lands anywhere unexpected, takes the full scan.
    const auto first = std::partition_point(lines.begin(), lines.end(), [&](const Line &line) {
        return line.paragraph < position.paragraph;
    });
    if (first == lines.begin() || std::prev(first)->paragraph < position.paragraph)
        for (auto line = first; line != lines.end() && line->paragraph == position.paragraph;
             ++line) {
            if (line->box != noBox) {
                match = nullptr;
                break;
            }
            if (position.offset >= line->start && position.offset <= line->end)
                match = &*line;
            if (match && position.offset < line->end)
                break;
        }
    if (!match)
        for (const auto &line : lines) {
            if (line.box != noBox && cells[line.box].repeatedHeader)
                continue;
            if (line.paragraph == position.paragraph && position.offset >= line.start &&
                position.offset <= line.end)
                match = &line;
            if (match && position.offset < line.end)
                break;
        }
    if (!match)
        return {page.marginLeft, page.marginTop, 14, 0};
    double x = 0;
    for (auto [offset, caretX] : match->caretStops)
        if (offset == position.offset) {
            x = caretX;
            break;
        }
    double top = match->baseline - match->shaped.ascent, height = match->height;
    if (match->box != noBox && cells[match->box].clipContent) {
        const auto &cell = cells[match->box];
        height = std::min(height, cell.height);
        top = std::clamp(top, cell.y, cell.y + cell.height - height);
    }
    return {match->x + x, top, height, match->page};
}
} // namespace wf
