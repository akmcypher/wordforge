#include "core/document/document.hpp"
#include <algorithm>
#include <cctype>
#include <set>
#include <stdexcept>

namespace wf {
void validateFieldInstruction(const std::string &instruction) {
    if (instruction.empty() || instruction.size() > 4096)
        throw std::invalid_argument("Invalid field instruction");
    for (unsigned char ch : instruction)
        if (ch < 32 || ch == 127)
            throw std::invalid_argument("Invalid field instruction");
    (void)utf16(instruction); // valid UTF-8
}
bool tableOfContentsField(const std::string &instruction) {
    const auto first = instruction.find_first_not_of(' ');
    if (first == std::string::npos)
        return false;
    auto word = instruction.substr(first, instruction.find(' ', first) - first);
    std::transform(word.begin(), word.end(), word.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return word == "TOC";
}
namespace {
// The text of a table of contents for `document`: one line per heading.
struct TocEntries {
    std::u16string text;
    std::vector<bool> indented;
};
TocEntries tocEntries(const Document &document, const Editor::PageOf &pageOf,
                      const std::set<std::size_t> &skip) {
    TocEntries entries;
    for (std::size_t i = 0; i < document.paragraphs.size(); ++i) {
        const auto &p = document.paragraphs[i];
        if (skip.contains(i) || p.cell ||
            (p.style != "Title" && p.style != "Heading1" && p.style != "Heading2"))
            continue;
        std::u16string line;
        for (const auto &run : p.runs)
            if (!run.atom() && !run.deleted)
                line += run.text();
        for (auto &ch : line)
            if (ch == u'\t')
                ch = u' ';
        if (line.find_first_not_of(u' ') == std::u16string::npos)
            continue;
        if (pageOf)
            line += u'\t' + utf16(std::to_string(pageOf(i)));
        if (!entries.text.empty())
            entries.text += u'\n';
        entries.text += line;
        entries.indented.push_back(p.style == "Heading2");
    }
    if (entries.text.empty()) {
        entries.text = u"No table of contents entries found.";
        entries.indented.push_back(false);
    }
    return entries;
}
void formatTocEntry(Editor &e, std::size_t paragraph, bool indented, bool numbered) {
    const auto page = sectionPage(e.document, paragraph);
    const double width =
        (page.contentWidth() - (page.columns - 1) * page.columnGap) / page.columns;
    e.selection = {{paragraph, 0}, {paragraph, 0}};
    e.formatParagraph([&](ParagraphFormat &f) {
        f.indentLeft = indented ? 18 : 0;
        f.indentFirstLine = f.indentRight = 0;
        f.tabs = numbered ? std::vector<TabStop>{{width, TabAlignment::Right, TabLeader::Dots}}
                          : std::vector<TabStop>{};
    });
}
} // namespace
std::uint64_t Editor::insertTableOfContents(const PageOf &pageOf) {
    std::uint64_t id = 0;
    auto command = [&](Editor &e) {
        if (e.document.fields.size() >= 100000)
            throw std::invalid_argument("Too many fields");
        // Own paragraphs: break before (unless at an empty paragraph's start) and after.
        e.replace(u"");
        auto at = e.selection.focus;
        if (!e.document.paragraphs[at.paragraph].text().empty()) {
            if (at.offset)
                e.insertParagraphBreak();
            e.insertParagraphBreak();
            e.selection.focus = e.selection.anchor = {e.selection.focus.paragraph - 1, 0};
        }
        {
            const Untracked guard(e); // made with the table, as its paragraphs are
            e.applyStyle("Normal");
        }
        const auto first = e.selection.focus.paragraph;
        const auto entries = tocEntries(e.document, pageOf, {});
        e.replace(entries.text);
        const auto last = e.selection.focus;
        const Untracked guard(e);
        for (std::size_t k = 0; k < entries.indented.size(); ++k)
            formatTocEntry(e, first + k, entries.indented[k], bool(pageOf));
        e.document.nextId = std::max(e.document.nextId, e.idHighWater_);
        id = e.document.allocateId();
        e.document.fields.push_back({id, "TOC \\o \"1-3\" \\h \\z \\u",
                                     e.document.anchorAt({first, 0}, Affinity::Before),
                                     e.document.anchorAt(last, Affinity::After)});
        e.selection = {last, last};
    };
    if (inTransaction_)
        command(*this);
    else
        transact(command);
    return id;
}
bool Editor::updateTablesOfContents(const PageOf &pageOf) {
    bool found = false;
    auto command = [&](Editor &e) {
        for (std::size_t n = 0; n < e.document.fields.size(); ++n) {
            if (!tableOfContentsField(e.document.fields[n].instruction))
                continue;
            found = true;
            const auto start = e.document.resolve(e.document.fields[n].start);
            const auto end = e.document.resolve(e.document.fields[n].end);
            if (!start || !end)
                continue;
            std::set<std::size_t> inside;
            for (auto i = start->paragraph; i <= end->paragraph; ++i)
                inside.insert(i);
            const auto entries = tocEntries(e.document, pageOf, inside);
            // Fields nested in the old entries (page references) go with them.
            const auto id = e.document.fields[n].id;
            std::erase_if(e.document.fields, [&](const Field &f) {
                if (f.id == id)
                    return false;
                const auto a = e.document.resolve(f.start), b = e.document.resolve(f.end);
                return a && b && *start <= *a && *b <= *end;
            });
            auto &field = *std::find_if(e.document.fields.begin(), e.document.fields.end(),
                                        [&](const Field &f) { return f.id == id; });
            e.selection = {*start, *end};
            e.replace(entries.text);
            const auto last = e.selection.focus;
            const auto first = last.paragraph + 1 - entries.indented.size();
            const Untracked guard(e);
            for (std::size_t k = 0; k < entries.indented.size(); ++k) {
                formatTocEntry(e, first + k, entries.indented[k], bool(pageOf));
            }
            field.start = e.document.anchorAt({first, start->offset}, Affinity::Before);
            field.end = e.document.anchorAt(last, Affinity::After);
            e.selection = {last, last};
            n = static_cast<std::size_t>(&field - e.document.fields.data());
        }
    };
    if (inTransaction_)
        command(*this);
    else
        transact(command);
    return found;
}
} // namespace wf
