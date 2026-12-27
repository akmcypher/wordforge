// Editing a header or footer: a draft document holding one band's paragraphs, and putting
// the edited draft back.
#include "core/document/document.hpp"
#include <algorithm>
#include <functional>
#include <map>
#include <stdexcept>

namespace wf {
namespace {
constexpr std::u16string_view fieldTokens[] = {u"{PAGE}", u"{NUMPAGES}"};

// The paragraph whose break ends section `section`; nullopt for the last one.
std::optional<std::size_t> sectionEnding(const Document &document, std::size_t section) {
    for (std::size_t i = 0; i < document.paragraphs.size(); ++i)
        if (document.paragraphs[i].sectionBreak && !section--)
            return i;
    if (section)
        throw std::out_of_range("No such section");
    return std::nullopt;
}
PageBand &bandOf(PageStyle &page, const BandPlace &place) {
    switch (place.kind) {
    case BandKind::First:
        return place.header ? page.firstHeader : page.firstFooter;
    case BandKind::Even:
        return place.header ? page.evenHeader : page.evenFooter;
    case BandKind::Default:
        break;
    }
    return place.header ? page.header : page.footer;
}
// The three texts a formatted band reads as, split at its tabs.
void readTexts(PageBand &band) {
    std::vector<std::u16string> parts(1);
    const auto &paragraphs = band.content->paragraphs;
    for (std::size_t i = 0; i < paragraphs.size(); ++i) {
        if (i && !parts.back().empty())
            parts.back() += u' ';
        for (const auto &run : paragraphs[i].runs)
            if (!run.atom())
                for (const auto c : run.text())
                    if (c == u'\t')
                        parts.emplace_back();
                    else
                        parts.back() += c < 0x20 || c == 0x7f || c == 0xfffc ? u' ' : c;
    }
    band.left = band.center = band.right = {};
    if (parts.size() == 1) {
        const auto where = paragraphs.front().alignment;
        (where == Alignment::Center  ? band.center
         : where == Alignment::Right ? band.right
                                     : band.left) = parts[0];
    } else {
        band.left = parts[0];
        band.center = parts[1];
        for (std::size_t i = 2; i < parts.size(); ++i)
            band.right += (i > 2 ? u" " : u"") + parts[i];
    }
    for (auto *text : {&band.left, &band.center, &band.right}) {
        if (text->size() > 500)
            text->resize(500);
        if (text->find_first_not_of(u' ') == std::u16string::npos)
            text->clear();
    }
}
// Gives each table a new id, here and in the cells that name it.
void renumberTables(std::vector<Table> &tables, std::vector<Paragraph> &paragraphs,
                    const std::function<std::uint64_t()> &next) {
    std::map<std::uint64_t, std::uint64_t> ids;
    for (auto &table : tables) // an outer table comes before those inside it
        table.id = ids[table.id] = next();
    for (auto &table : tables)
        if (table.parent)
            table.parent->tableId = ids.at(table.parent->tableId);
    for (auto &paragraph : paragraphs)
        if (paragraph.cell)
            paragraph.cell->tableId = ids.at(paragraph.cell->tableId);
}
} // namespace

CharacterStyle plainBandStyle(const Document &document) {
    auto style = resolveStyle(document.styles, "Normal").character;
    style.size = 10;
    style.bold = style.italic = style.underline = style.strike = false;
    style.highlight = 0;
    style.color = 0xff5f6673;
    return style;
}
double bandDistance(const PageStyle &page, bool header, double lineHeight) {
    const auto distance = header ? page.headerDistance : page.footerDistance;
    return distance >= 0 ? distance
                         : std::max(0.0, ((header ? page.marginTop : page.marginBottom) - lineHeight) / 2);
}
PageStyle sectionPageAt(const Document &document, std::size_t section) {
    return sectionPage(document, sectionEnding(document, section).value_or(
                                     document.paragraphs.size() - 1));
}
std::size_t sectionStart(const Document &document, std::size_t section) {
    return section ? sectionEnding(document, section - 1).value() + 1 : 0;
}
Document bandDraft(const Document &document, const BandPlace &place) {
    auto page = sectionPageAt(document, place.section);
    const auto &band = bandOf(page, place);
    Document draft;
    draft.styles = document.styles;
    draft.page = PageStyle::uniform(page.width, page.height, 0);
    draft.page.marginLeft = page.marginLeft;
    draft.page.marginRight = page.marginRight;
    draft.images = document.images;
    std::vector<Paragraph> paragraphs;
    if (band.content) {
        paragraphs = band.content->paragraphs;
        draft.tables = band.content->tables;
    } else {
        // Plain text in three places becomes a line with a centred and a right tab.
        Paragraph line;
        line.lineSpacing = 1;
        line.spaceAfter = 0;
        line.tabs = {{page.contentWidth() / 2, TabAlignment::Center, TabLeader::None},
                     {page.contentWidth(), TabAlignment::Right, TabLeader::None}};
        auto text = band.left;
        if (!band.center.empty() || !band.right.empty())
            text += u"\t" + band.center;
        if (!band.right.empty())
            text += u"\t" + band.right;
        line.runs = {Run(text, plainBandStyle(document))};
        paragraphs = {std::move(line)};
    }
    // Identifiers the document has not given out, so pictures added here can join it.
    draft.nextId = document.nextId;
    renumberTables(draft.tables, paragraphs, [&] { return draft.allocateId(); });
    ParagraphList list;
    for (auto &paragraph : paragraphs) {
        paragraph.id = draft.allocateId();
        paragraph.style = "Normal";
        paragraph.direct = AllParagraphFields;
        for (auto &run : paragraph.runs)
            run.direct = AllCharacterFields;
        list.push_back(std::move(paragraph));
    }
    draft.paragraphs = std::move(list);
    return draft;
}
std::shared_ptr<const BandContent> bandContent(const Document &draft) {
    auto content = std::make_shared<BandContent>();
    for (const auto &source : draft.paragraphs) {
        if (source.list != ListKind::None)
            throw std::invalid_argument("Lists cannot be used in headers and footers yet");
        auto paragraph = source;
        paragraph.id = paragraph.revision = 0;
        paragraph.style = "Normal";
        paragraph.direct = AllParagraphFields;
        paragraph.pageBreakBefore = paragraph.keepWithNext = paragraph.keepLines = false;
        for (auto &run : paragraph.runs) {
            run.characterStyle.clear();
            run.link.clear();
            run.direct = AllCharacterFields;
        }
        content->paragraphs.push_back(std::move(paragraph));
    }
    content->tables = draft.tables;
    numberBandTables(*content);
    const auto &first = content->paragraphs.front();
    if (content->tables.empty() && content->paragraphs.size() == 1 && first.text().empty())
        return nullptr;
    return content;
}
Document bandDocument(const BandContent &content) {
    Document result;
    result.tables = content.tables;
    for (const auto &table : content.tables)
        result.nextId = std::max(result.nextId, table.id + 1);
    ParagraphList paragraphs;
    for (auto paragraph : content.paragraphs) {
        paragraph.id = result.allocateId();
        paragraphs.push_back(std::move(paragraph));
    }
    result.paragraphs = std::move(paragraphs);
    return result;
}
void numberBandTables(BandContent &content) {
    std::uint64_t last = 0;
    renumberTables(content.tables, content.paragraphs, [&] { return ++last; });
}
std::size_t outsideBandField(const std::u16string &text, std::size_t offset, int direction) {
    for (const auto token : fieldTokens)
        for (auto at = text.find(token); at != std::u16string::npos && at < offset;
             at = text.find(token, at + token.size()))
            if (offset < at + token.size()) {
                const bool end = direction > 0 || (!direction && 2 * (offset - at) > token.size());
                return end ? at + token.size() : at;
            }
    return offset;
}
std::size_t bandFieldBefore(const std::u16string &text, std::size_t offset) {
    for (const auto token : fieldTokens)
        if (offset >= token.size() && text.compare(offset - token.size(), token.size(), token) == 0)
            return token.size();
    return 0;
}
std::size_t bandFieldAfter(const std::u16string &text, std::size_t offset) {
    for (const auto token : fieldTokens)
        if (offset <= text.size() && text.compare(offset, token.size(), token) == 0)
            return token.size();
    return 0;
}
void Editor::setBand(const BandPlace &place, const Document &draft, double lineHeight) {
    PageBand band;
    band.content = bandContent(draft);
    if (band.content)
        readTexts(band);
    const auto ending = sectionEnding(document, place.section);
    transact([&](Editor &e) {
        auto &doc = e.document;
        for (const auto &[id, resource] : draft.images)
            doc.images.try_emplace(id, resource); // unused ones are pruned
        doc.nextId = std::max(doc.nextId, draft.nextId);
        // A formatted band has its place from the page's edge, where the plain one was.
        const auto anchor = [&](PageStyle &page) {
            auto &distance = place.header ? page.headerDistance : page.footerDistance;
            if (band.content && distance < 0)
                distance = bandDistance(page, place.header, lineHeight);
        };
        const bool own = ending && doc.paragraphs[*ending].sectionBreak->ownBands;
        const auto revision = ++e.serial_;
        for (std::size_t i = 0; i < doc.paragraphs.size(); ++i) {
            const auto &end = std::as_const(doc.paragraphs)[i].sectionBreak;
            if (!end || (own ? i != *ending : end->ownBands))
                continue;
            auto &paragraph = doc.paragraphs.edit(i);
            anchor(paragraph.sectionBreak->page);
            if (own)
                bandOf(paragraph.sectionBreak->page, place) = band;
            paragraph.revision = revision;
        }
        if (!own) {
            anchor(doc.page);
            bandOf(doc.page, place) = band;
        }
        doc.revision = revision;
    });
}
} // namespace wf
