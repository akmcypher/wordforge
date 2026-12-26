// Word 97-2003 binary documents: writing [MS-DOC] inside a [MS-CFB] compound file.
//
// The text is one Unicode piece. Styles carry their whole formatting; paragraphs and runs
// carry only what differs from their style, as Word writes them. Content the format
// adapter cannot write yet is refused instead of being dropped.
#include "core/formats/doc.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <stdexcept>

namespace wf {
namespace {
[[noreturn]] void cannotExport(const std::string &reason) {
    throw std::invalid_argument("Cannot export DOC: " + reason);
}

struct Bytes {
    std::string b;
    void u8(unsigned v) { b.push_back(static_cast<char>(v & 0xFF)); }
    void u16(unsigned v) { u8(v), u8(v >> 8); }
    void u32(std::uint32_t v) { u16(v & 0xFFFF), u16(v >> 16); }
    void i16(int v) { u16(static_cast<std::uint16_t>(static_cast<std::int16_t>(v))); }
    void pad(std::size_t unit) {
        while (b.size() % unit)
            b.push_back(0);
    }
    void put32(std::size_t at, std::uint32_t v) {
        for (int i = 0; i < 4; ++i)
            b[at + i] = static_cast<char>(v >> (8 * i) & 0xFF);
    }
    std::size_t size() const { return b.size(); }
};

// A list of property modifiers (sprms) with their operands.
struct Grpprl : Bytes {
    void op(std::uint16_t sprm) { u16(sprm); }
    void set8(std::uint16_t sprm, unsigned v) { op(sprm), u8(v); }
    void set16(std::uint16_t sprm, unsigned v) { op(sprm), u16(v); }
    void seti16(std::uint16_t sprm, int v) { op(sprm), i16(v); }
    void set32(std::uint16_t sprm, std::uint32_t v) { op(sprm), u32(v); }
};

int twips(double points) {
    return static_cast<int>(std::lround(points * 20));
}

// Word's 16 indexed colours (ico 1-16), for highlights and Word 97 borders.
constexpr std::array<std::uint32_t, 16> icoColors{0x000000, 0x0000FF, 0x00FFFF, 0x00FF00, 0xFF00FF, 0xFF0000,
                                                  0xFFFF00, 0xFFFFFF, 0x000080, 0x008080, 0x008000, 0x800080,
                                                  0x800000, 0x808000, 0x808080, 0xC0C0C0};
unsigned nearestIco(std::uint32_t argb) {
    unsigned best = 1;
    long bestDistance = -1;
    for (unsigned i = 0; i < icoColors.size(); ++i) {
        long distance = 0;
        for (int shift : {0, 8, 16}) {
            const long d = long(argb >> shift & 0xFF) - long(icoColors[i] >> shift & 0xFF);
            distance += d * d;
        }
        if (bestDistance < 0 || distance < bestDistance)
            best = i + 1, bestDistance = distance;
    }
    return best;
}

std::uint32_t colorRef(std::uint32_t argb) { // red, green, blue, fAuto in file order
    return (argb >> 16 & 0xFF) | (argb & 0xFF00) | (argb & 0xFF) << 16;
}

unsigned underlineKind(const CharacterStyle &s) {
    if (!s.underline)
        return 0;
    switch (s.underlineStyle) {
    case UnderlineStyle::Single: return 1;
    case UnderlineStyle::Double: return 3;
    case UnderlineStyle::Dotted: return 4;
    case UnderlineStyle::Thick: return 6;
    case UnderlineStyle::Dashed: return 7;
    case UnderlineStyle::Wavy: return 11;
    }
    return 1;
}

class Writer {
  public:
    explicit Writer(const Document &document) : document_(document) {}

    std::string write() {
        check();
        prepareStyles();
        prepareLists();
        buildText();
        return assemble();
    }

  private:
    const Document &document_;

    void check() {
        validateDocument(document_);
        if (!document_.images.empty())
            cannotExport("pictures are not supported yet");
        if (!document_.footnotes.empty())
            cannotExport("footnotes and endnotes are not supported yet");
        if (!document_.comments.empty())
            cannotExport("comments are not supported yet");
        if (!document_.revisions.empty())
            cannotExport("tracked changes are not supported yet");
        if (!document_.fields.empty())
            cannotExport("fields are not supported yet");
        if (!document_.bookmarks.empty())
            cannotExport("bookmarks are not supported yet");
        if (!document_.controls.empty() || !document_.editableRegions.empty() ||
            document_.protection != Protection{})
            cannotExport("content controls and editing restrictions are not supported yet");
        if (document_.page.anyBand() || sectionBands(document_))
            cannotExport("headers and footers are not supported yet");
        for (const auto &table : document_.tables) {
            if (table.parent)
                cannotExport("tables inside table cells are not supported yet");
            if (!table.shading.empty() || !table.cellBorders.empty())
                cannotExport("cell shading and individual cell borders are not supported yet");
            if (table.columns > 63)
                cannotExport("tables have at most 63 columns");
        }
        for (const auto &paragraph : document_.paragraphs)
            for (const auto &run : paragraph.runs)
                if (run.atom() || run.tracked())
                    cannotExport("pictures, notes and tracked changes are not supported yet");
    }

    // ---- Fonts and styles --------------------------------------------------------------

    std::vector<std::u16string> fonts_{u"Times New Roman", u"Symbol", u"Arial"};
    unsigned font(const std::string &family) {
        auto name = utf16(family);
        if (name.size() > 64)
            name.resize(64);
        for (std::size_t i = 0; i < fonts_.size(); ++i)
            if (fonts_[i] == name)
                return static_cast<unsigned>(i);
        if (fonts_.size() >= 0x7FFF)
            cannotExport("too many fonts");
        fonts_.push_back(name);
        return static_cast<unsigned>(fonts_.size() - 1);
    }

    // Character properties that differ from `base`; `all` writes every one (for styles).
    std::string chpx(const CharacterStyle &s, const CharacterStyle &base, bool all) {
        Grpprl g;
        if (all || s.family != base.family) {
            const auto f = font(s.family);
            g.set16(0x4A4F, f), g.set16(0x4A50, f), g.set16(0x4A51, f), g.set16(0x4A5E, f);
        }
        if (all || s.size != base.size) {
            const auto hps = static_cast<unsigned>(std::clamp(std::lround(s.size * 2), 2L, 3276L));
            g.set16(0x4A43, hps), g.set16(0x4A61, hps);
        }
        if (all || s.bold != base.bold)
            g.set8(0x0835, s.bold), g.set8(0x085C, s.bold);
        if (all || s.italic != base.italic)
            g.set8(0x0836, s.italic), g.set8(0x085D, s.italic);
        if (all || s.strike != base.strike)
            g.set8(0x0837, s.strike);
        if (all || s.caps != base.caps)
            g.set8(0x083B, s.caps);
        if (all || s.smallCaps != base.smallCaps)
            g.set8(0x083A, s.smallCaps);
        if (all || underlineKind(s) != underlineKind(base))
            g.set8(0x2A3E, underlineKind(s));
        if (all || s.baseline != base.baseline)
            g.set8(0x2A48, s.baseline == TextBaseline::Superscript ? 1
                           : s.baseline == TextBaseline::Subscript ? 2
                                                                   : 0);
        if (all || s.spacing != base.spacing)
            g.seti16(0x8840, std::clamp(twips(s.spacing), -31680, 31680));
        if (all || s.color != base.color)
            g.set32(0x6870, colorRef(s.color));
        if (all || s.highlight != base.highlight)
            g.set8(0x2A0C, s.highlight ? nearestIco(s.highlight) : 0);
        return std::move(g.b);
    }

    static void tabs(Grpprl &g, const std::vector<TabStop> &remove, const std::vector<TabStop> &add) {
        // sprmPChgTabsPapx: deletions, then additions with their alignment and leader.
        const auto removed = std::min<std::size_t>(remove.size(), 64), added = std::min<std::size_t>(add.size(), 64);
        g.op(0xC60D);
        g.u8(static_cast<unsigned>(1 + 2 * removed + 1 + 3 * added));
        g.u8(static_cast<unsigned>(removed));
        for (std::size_t i = 0; i < removed; ++i)
            g.i16(twips(remove[i].position));
        g.u8(static_cast<unsigned>(added));
        for (std::size_t i = 0; i < added; ++i)
            g.i16(twips(add[i].position));
        for (std::size_t i = 0; i < added; ++i) {
            const unsigned jc = add[i].alignment == TabAlignment::Center ? 1
                                : add[i].alignment == TabAlignment::Right ? 2
                                                                          : 0;
            g.u8(jc | (add[i].leader == TabLeader::Dots ? 1u : 0u) << 3);
        }
    }

    // Paragraph properties that differ from `base`; `all` writes every one (for styles).
    static std::string papx(const ParagraphFormat &p, const ParagraphFormat &base, bool all, bool list) {
        Grpprl g;
        if (all || p.alignment != base.alignment) {
            const unsigned jc = p.alignment == Alignment::Center ? 1
                                : p.alignment == Alignment::Right ? 2
                                : p.alignment == Alignment::Justify ? 3
                                                                    : 0;
            g.set8(0x2403, jc), g.set8(0x2461, jc);
        }
        // A list paragraph always states its indents: they win over the list level's.
        if (all || list || p.indentLeft != base.indentLeft)
            g.seti16(0x840F, twips(p.indentLeft)), g.seti16(0x845E, twips(p.indentLeft));
        if (all || list || p.indentFirstLine != base.indentFirstLine)
            g.seti16(0x8411, twips(p.indentFirstLine)), g.seti16(0x8460, twips(p.indentFirstLine));
        if (all || p.indentRight != base.indentRight)
            g.seti16(0x840E, twips(p.indentRight)), g.seti16(0x845D, twips(p.indentRight));
        if (all || p.spaceBefore != base.spaceBefore)
            g.set16(0xA413, static_cast<unsigned>(twips(p.spaceBefore)));
        if (all || p.spaceAfter != base.spaceAfter)
            g.set16(0xA414, static_cast<unsigned>(twips(p.spaceAfter)));
        if (all || p.lineSpacing != base.lineSpacing || p.lineHeight != base.lineHeight) {
            const bool multiple = p.lineHeight.rule == LineRule::Multiple;
            const int fixed = p.lineHeight.rule == LineRule::Exactly ? -int(p.lineHeight.twips)
                                                                     : int(p.lineHeight.twips);
            g.op(0x6412);
            g.i16(multiple ? static_cast<int>(std::lround(p.lineSpacing * 240)) : fixed);
            g.i16(multiple ? 1 : 0); // a multiple of single spacing, or twips
        }
        if (all || p.keepLines != base.keepLines)
            g.set8(0x2405, p.keepLines);
        if (all || p.keepWithNext != base.keepWithNext)
            g.set8(0x2406, p.keepWithNext);
        if (all || p.pageBreakBefore != base.pageBreakBefore)
            g.set8(0x2407, p.pageBreakBefore);
        if (all || p.widowControl != base.widowControl)
            g.set8(0x2431, p.widowControl);
        if (all || p.contextualSpacing != base.contextualSpacing)
            g.set8(0x246D, p.contextualSpacing);
        if (all ? !p.tabs.empty() : p.tabs != base.tabs)
            tabs(g, all ? std::vector<TabStop>{} : base.tabs, p.tabs);
        return std::move(g.b);
    }

    struct StyleEntry {
        std::uint16_t sti = 0, istd = 0;
        std::string id;
        std::u16string name;
        bool character = false;
        std::string papx, chpx;
    };
    std::vector<StyleEntry> styles_;
    std::map<std::string, std::uint16_t> istds_; // Wordforge style id -> istd

    void prepareStyles() {
        // Word's fixed slots: 0 Normal, 1-9 Heading 1-9, 10 Default Paragraph Font, 11-14 free.
        CharacterStyle none; // a base no style matches, so every property is written
        none.family.clear();
        none.size = 0;
        none.color = 0;
        const auto add = [&](const ParagraphStyle &style, std::uint16_t sti, std::uint16_t istd) {
            const auto resolved = styledParagraph(document_, 0, style.id);
            StyleEntry entry{sti, istd, style.id, utf16(style.name.empty() ? style.id : style.name)};
            entry.papx = papx(resolved, ParagraphFormat{}, true, false);
            entry.chpx = chpx(resolved.runs.front().style, none, true);
            istds_[style.id] = istd;
            styles_.push_back(std::move(entry));
        };
        std::uint16_t next = 15;
        for (const auto &style : document_.styles.paragraphStyles) {
            if (style.id == "Normal") {
                add(style, 0, 0);
                styles_.back().name = u"Normal";
            } else if (style.id.size() == 8 && style.id.starts_with("Heading") && style.id[7] >= '1' &&
                       style.id[7] <= '9') {
                const auto level = static_cast<std::uint16_t>(style.id[7] - '0');
                add(style, level, level);
                styles_.back().name = u"heading " + utf16(std::string(1, style.id[7]));
            } else {
                if (next >= 4000)
                    cannotExport("too many styles");
                add(style, style.id == "Title" ? 62 : 0x0FFE, next++);
                if (style.id == "Title")
                    styles_.back().name = u"Title";
            }
        }
        if (!istds_.contains("Normal"))
            cannotExport("the document has no Normal style");
        StyleEntry defaultFont{65, 10, "", u"Default Paragraph Font", true};
        styles_.push_back(std::move(defaultFont));
        std::ranges::sort(styles_, {}, &StyleEntry::istd);
    }

    std::uint16_t istdOf(const std::string &id) const {
        const auto it = istds_.find(id);
        return it == istds_.end() ? 0 : it->second;
    }

    std::string stsh() {
        Bytes s;
        const std::size_t count = styles_.empty() ? 1 : styles_.back().istd + 1u;
        s.u16(18); // cbStshi
        s.u16(static_cast<unsigned>(count));
        s.u16(10);     // cbSTDBaseInFile: Word 97
        s.u16(1);      // fStdStylenamesWritten
        s.u16(0x5B);   // stiMaxWhenSaved
        s.u16(15);     // istdMaxFixedWhenSaved
        s.u16(0);      // nVerBuiltInNamesWhenSaved
        const auto normalFont = font(styledParagraph(document_, 0, "Normal").runs.front().style.family);
        s.u16(normalFont), s.u16(normalFont), s.u16(normalFont); // rgftcStandardChpStsh
        std::size_t at = 0;
        for (std::size_t istd = 0; istd < count; ++istd) {
            if (at >= styles_.size() || styles_[at].istd != istd) {
                s.u16(0); // an empty slot
                continue;
            }
            const auto &e = styles_[at++];
            Bytes std;
            std.u16(e.sti);
            std.u16((e.character ? 2u : 1u) | (e.istd == 0 || e.character ? 0x0FFFu : 0u) << 4);
            std.u16((e.character ? 1u : 2u) | (e.character ? 10u : 0u) << 4);
            std.u16(0); // bchUpe, set below
            std.u16(0);
            std.u16(static_cast<unsigned>(e.name.size()));
            for (const auto ch : e.name)
                std.u16(ch);
            std.u16(0);
            if (!e.character) {
                std.u16(static_cast<unsigned>(2 + e.papx.size()));
                std.u16(e.istd);
                std.b += e.papx;
                std.pad(2);
            }
            std.u16(static_cast<unsigned>(e.chpx.size()));
            std.b += e.chpx;
            std.pad(2);
            std.b[6] = static_cast<char>(std.size() & 0xFF);
            std.b[7] = static_cast<char>(std.size() >> 8 & 0xFF);
            s.u16(static_cast<unsigned>(std.size()));
            s.b += std.b;
        }
        return std::move(s.b);
    }

    std::string fontTable() {
        Bytes s;
        s.u16(static_cast<unsigned>(fonts_.size()));
        s.u16(0);
        for (const auto &name : fonts_) {
            Bytes ffn;
            ffn.u8(name == u"Symbol" ? 0x14 : 0x26); // TrueType; roman or decorative family
            ffn.i16(400);
            ffn.u8(name == u"Symbol" ? 2 : 0); // character set
            ffn.u8(0);
            ffn.b.append(10 + 24, '\0'); // PANOSE and font signature
            for (const auto ch : name)
                ffn.u16(ch);
            ffn.u16(0);
            s.u8(static_cast<unsigned>(ffn.size()));
            s.b += ffn.b;
        }
        return std::move(s.b);
    }

    // ---- Lists ----------------------------------------------------------------------------

    struct ListEntry {
        std::uint64_t id;
        ListKind kind;
        std::array<ListLevel, listLevels> levels;
    };
    std::vector<ListEntry> lists_;
    std::uint16_t listIndex(const Paragraph &p) { // 1-based ilfo
        for (std::size_t i = 0; i < lists_.size(); ++i)
            if (lists_[i].id == p.listId && (p.listId || lists_[i].kind == p.list))
                return static_cast<std::uint16_t>(i + 1);
        ListEntry entry{p.listId, p.list, {}};
        if (const auto *definition = p.listId ? document_.list(p.listId) : nullptr)
            entry.levels = definition->levels;
        else
            for (std::size_t l = 0; l < listLevels; ++l)
                entry.levels[l] = builtinListLevel(p.list, l);
        lists_.push_back(entry);
        return static_cast<std::uint16_t>(lists_.size());
    }
    void prepareLists() {
        for (const auto &p : document_.paragraphs)
            if (p.list != ListKind::None)
                listIndex(p);
        if (lists_.size() > 2000)
            cannotExport("too many lists");
    }

    void writeLists(Bytes &table, std::uint32_t &lstAt, std::uint32_t &lstSize, std::uint32_t &lfoAt,
                    std::uint32_t &lfoSize) {
        if (lists_.empty())
            return;
        lstAt = static_cast<std::uint32_t>(table.size());
        table.i16(static_cast<int>(lists_.size()));
        for (std::size_t i = 0; i < lists_.size(); ++i) {
            table.u32(static_cast<std::uint32_t>(0x10000000 + i)); // lsid
            table.u32(0);                                           // tplc
            for (int l = 0; l < 9; ++l)
                table.u16(0x0FFF);
            table.u8(0), table.u8(0); // multi-level list
        }
        lstSize = static_cast<std::uint32_t>(table.size() - lstAt);
        for (const auto &list : lists_) {
            for (std::size_t l = 0; l < listLevels; ++l) {
                const auto &level = list.levels[l];
                std::u16string text;
                std::vector<unsigned> numbers;
                if (level.format == NumberFormat::Bullet) {
                    text = level.text.empty() ? u"•" : level.text.substr(0, 1);
                } else {
                    for (std::size_t c = 0; c < level.text.size(); ++c) {
                        if (level.text[c] == u'%' && c + 1 < level.text.size() && level.text[c + 1] >= u'1' &&
                            level.text[c + 1] <= u'9') {
                            text.push_back(static_cast<char16_t>(level.text[c + 1] - u'1'));
                            numbers.push_back(static_cast<unsigned>(text.size()));
                            ++c;
                        } else {
                            text.push_back(level.text[c]);
                        }
                    }
                }
                unsigned nfc = 0;
                switch (level.format) {
                case NumberFormat::Decimal: nfc = 0; break;
                case NumberFormat::UpperRoman: nfc = 1; break;
                case NumberFormat::LowerRoman: nfc = 2; break;
                case NumberFormat::UpperLetter: nfc = 3; break;
                case NumberFormat::LowerLetter: nfc = 4; break;
                case NumberFormat::Bullet: nfc = 23; break;
                case NumberFormat::None: nfc = 255; break;
                }
                Grpprl indents;
                indents.seti16(0x840F, 360 * static_cast<int>(l + 1));
                indents.seti16(0x845E, 360 * static_cast<int>(l + 1));
                indents.seti16(0x8411, -360);
                indents.seti16(0x8460, -360);
                table.u32(level.start);
                table.u8(nfc);
                table.u8(0);
                for (std::size_t n = 0; n < 9; ++n)
                    table.u8(n < numbers.size() ? numbers[n] : 0);
                table.u8(0); // a tab follows the number
                table.u32(0), table.u32(0);
                table.u8(0);                                              // cbGrpprlChpx
                table.u8(static_cast<unsigned>(indents.size()));          // cbGrpprlPapx
                table.u8(0), table.u8(0);
                table.b += indents.b;
                table.u16(static_cast<unsigned>(text.size()));
                for (const auto ch : text)
                    table.u16(ch);
            }
        }
        lfoAt = static_cast<std::uint32_t>(table.size());
        table.u32(static_cast<std::uint32_t>(lists_.size()));
        for (std::size_t i = 0; i < lists_.size(); ++i) {
            table.u32(static_cast<std::uint32_t>(0x10000000 + i));
            table.u32(0), table.u32(0), table.u32(0);
        }
        for (std::size_t i = 0; i < lists_.size(); ++i)
            table.u32(0xFFFFFFFF); // LFOData: no overrides
        lfoSize = static_cast<std::uint32_t>(table.size() - lfoAt);
    }

    // ---- Text and formatting runs ----------------------------------------------------------

    std::u16string text_;
    struct Range {
        std::uint32_t cpStart, cpEnd;
        std::string grpprl; // CHPX grpprl, or PAPX istd + grpprl
    };
    std::vector<Range> chpx_, papx_;
    struct FieldMark {
        std::uint32_t cp;
        std::uint8_t ch, value;
    };
    std::vector<FieldMark> fields_;
    struct SectionEnd {
        std::uint32_t cp;
        PageStyle page;
        bool continuousStart;
    };
    std::vector<SectionEnd> sections_;

    void appendRun(const std::u16string &text, const std::string &grpprl, bool raw = false) {
        if (text.empty())
            return;
        const auto start = static_cast<std::uint32_t>(text_.size());
        for (const auto ch : text) {
            if (raw) {
                text_.push_back(ch);
                continue;
            }
            switch (ch) {
            case u' ': text_.push_back(0x0B); break;
            case u'‑': text_.push_back(0x1E); break;
            case u'­': text_.push_back(0x1F); break;
            default: text_.push_back(ch < 0x20 && ch != u'\t' ? u' ' : ch);
            }
        }
        if (!chpx_.empty() && chpx_.back().cpEnd == start && chpx_.back().grpprl == grpprl)
            chpx_.back().cpEnd = static_cast<std::uint32_t>(text_.size());
        else
            chpx_.push_back({start, static_cast<std::uint32_t>(text_.size()), grpprl});
    }

    void fieldMark(char16_t ch, std::uint8_t value) {
        fields_.push_back({static_cast<std::uint32_t>(text_.size()), static_cast<std::uint8_t>(ch), value});
        Grpprl special;
        special.set8(0x0855, 1); // sprmCFSpec
        appendRun(std::u16string(1, ch), special.b, true);
    }

    static std::u16string hyperlinkInstruction(const std::string &link) {
        std::string target = link.starts_with('#') ? link.substr(1) : link;
        std::string escaped;
        for (const char c : target)
            escaped += c == '"' ? std::string("%22") : std::string(1, c);
        return utf16(link.starts_with('#') ? " HYPERLINK \\l \"" + escaped + "\" " : " HYPERLINK \"" + escaped + "\" ");
    }

    void paragraphText(const Paragraph &p, const CharacterStyle &base) {
        std::string openLink;
        for (const auto &run : p.runs) {
            if (run.link != openLink) {
                if (!openLink.empty())
                    fieldMark(0x15, 0x80);
                if (!run.link.empty()) {
                    fieldMark(0x13, 88); // HYPERLINK
                    appendRun(hyperlinkInstruction(run.link), {});
                    fieldMark(0x14, 0xFF);
                }
                openLink = run.link;
            }
            appendRun(run.text(), chpx(run.style, base, false));
        }
        if (!openLink.empty())
            fieldMark(0x15, 0x80);
    }

    void endParagraph(char16_t mark, std::uint32_t start, const std::string &papxData) {
        text_.push_back(mark);
        const auto end = static_cast<std::uint32_t>(text_.size());
        if (!chpx_.empty() && chpx_.back().cpEnd == end - 1 && chpx_.back().grpprl.empty())
            chpx_.back().cpEnd = end;
        else
            chpx_.push_back({end - 1, end, {}});
        papx_.push_back({start, end, papxData});
    }

    std::string paragraphPapx(const Paragraph &p, bool inCell) {
        const auto base = styledParagraph(document_, 0, p.style);
        const bool list = p.list != ListKind::None;
        Grpprl g;
        g.u16(istdOf(p.style));
        g.b += papx(p, base, false, list);
        if (list) {
            g.set16(0x460B, listIndex(p));
            g.set8(0x260A, std::min<unsigned>(p.listLevel, 8));
        }
        if (inCell)
            g.set8(0x2416, 1), g.set32(0x6649, 1);
        return std::move(g.b);
    }

    std::string rowEndPapx(const Table &table, std::size_t row, double width) {
        Grpprl g;
        g.u16(0);
        g.set8(0x2416, 1), g.set8(0x2417, 1), g.set32(0x6649, 1);
        const auto edges = columnEdges(table, width);
        g.seti16(0x9602, twips(table.padding.left)); // sprmTDxaGapHalf
        if (row < table.rowHeights.size() && table.rowHeights[row].rule != RowHeightRule::Auto) {
            const auto h = std::clamp(twips(table.rowHeights[row].points), 0, 31680);
            g.seti16(0x9407, table.rowHeights[row].rule == RowHeightRule::Exact ? -h : h);
        }
        if (row < table.rowCantSplit.size() && table.rowCantSplit[row])
            g.set8(0x3403, 1);
        if (row < table.headerRows)
            g.set8(0x3404, 1);
        // sprmTTableBorders: top, left, bottom, right, inside horizontal, inside vertical.
        g.op(0xD613);
        g.u8(48);
        for (int side = 0; side < 6; ++side) {
            const auto &border = table.border;
            g.u32(colorRef(border.color));
            g.u8(border.width > 0 ? std::clamp<unsigned>(static_cast<unsigned>(std::lround(border.width * 8)), 2, 96) : 0);
            g.u8(border.width <= 0                         ? 0
                 : border.style == BorderStyle::Double ? 3
                 : border.style == BorderStyle::Dotted ? 6
                 : border.style == BorderStyle::Dashed ? 7
                                                       : 1);
            g.u16(0);
        }
        // sprmTDefTable: cell edges, then a TC80 per cell (merges and vertical alignment).
        Bytes def;
        def.u8(static_cast<unsigned>(table.columns));
        for (const auto edge : edges)
            def.i16(twips(edge));
        for (std::size_t c = 0; c < table.columns; ++c) {
            unsigned flags = 0;
            if (const auto *merge = table.mergeAt(row, c)) {
                if (merge->columns > 1)
                    flags |= c == merge->column ? 1u : 2u;
                if (merge->rows > 1)
                    flags |= (row == merge->row ? 3u : 1u) << 5;
            }
            const auto alignment = table.alignmentAt(row, c);
            flags |= (alignment == CellVerticalAlignment::Center ? 1u
                      : alignment == CellVerticalAlignment::Bottom ? 2u
                                                                   : 0u)
                     << 7;
            def.u16(flags);
            def.u16(static_cast<unsigned>(std::max(0, twips(edges[c + 1] - edges[c]))));
            def.b.append(16, '\0'); // Word 97 borders: the table's borders apply
        }
        g.op(0xD608);
        g.u16(static_cast<unsigned>(def.size() + 1));
        g.b += def.b;
        return std::move(g.b);
    }

    void buildText() {
        // The page of the section each paragraph belongs to, for table widths.
        std::vector<const PageStyle *> pages(document_.paragraphs.size(), &document_.page);
        {
            const PageStyle *page = &document_.page;
            for (std::size_t i = document_.paragraphs.size(); i-- > 0;) {
                if (document_.paragraphs[i].sectionBreak)
                    page = &document_.paragraphs[i].sectionBreak->page;
                pages[i] = page;
            }
        }
        bool continuousStart = false;
        const auto &paragraphs = document_.paragraphs;
        for (std::size_t i = 0; i < paragraphs.size(); ++i) {
            const auto &p = paragraphs[i];
            const auto start = static_cast<std::uint32_t>(text_.size());
            const auto base = styledParagraph(document_, 0, p.style).runs.front().style;
            paragraphText(p, base);
            if (p.cell) {
                const auto *table = tableOf(p.cell->tableId);
                const bool lastInCell = i + 1 >= paragraphs.size() || paragraphs[i + 1].cell != p.cell;
                endParagraph(lastInCell ? 0x07 : 0x0D, start, paragraphPapx(p, true));
                const bool rowEnds = lastInCell && p.cell->column + 1 == table->columns;
                if (rowEnds) {
                    const auto rowStart = static_cast<std::uint32_t>(text_.size());
                    endParagraph(0x07, rowStart, rowEndPapx(*table, p.cell->row,
                                                            pages[i]->contentWidth() / double(pages[i]->columns)));
                }
                continue;
            }
            if (p.sectionBreak && i + 1 < paragraphs.size()) {
                endParagraph(0x0C, start, paragraphPapx(p, false));
                sections_.push_back({static_cast<std::uint32_t>(text_.size()), p.sectionBreak->page, continuousStart});
                continuousStart = p.sectionBreak->continuous;
            } else {
                endParagraph(0x0D, start, paragraphPapx(p, false));
            }
        }
        sections_.push_back({static_cast<std::uint32_t>(text_.size()), document_.page, continuousStart});
        if (text_.size() > (16u << 20))
            cannotExport("the document is too long");
    }

    const Table *tableOf(std::uint64_t id) const {
        for (const auto &t : document_.tables)
            if (t.id == id)
                return &t;
        cannotExport("a cell refers to a missing table");
    }

    // ---- Assembly ---------------------------------------------------------------------------

    static std::string sepx(const SectionEnd &s) {
        Grpprl g;
        g.set8(0x3009, s.continuousStart ? 0 : 2);
        g.set8(0x301D, s.page.width > s.page.height ? 2 : 1);
        g.set16(0xB01F, static_cast<unsigned>(twips(s.page.width)));
        g.set16(0xB020, static_cast<unsigned>(twips(s.page.height)));
        g.set16(0xB021, static_cast<unsigned>(twips(s.page.marginLeft)));
        g.set16(0xB022, static_cast<unsigned>(twips(s.page.marginRight)));
        g.seti16(0x9023, twips(s.page.marginTop));
        g.seti16(0x9024, twips(s.page.marginBottom));
        g.set16(0x500B, static_cast<unsigned>(s.page.columns - 1));
        g.set16(0x900C, static_cast<unsigned>(twips(s.page.columnGap)));
        return std::move(g.b);
    }

    // Formatting pages (FKPs) for runs given as CP ranges; returns the PlcfBte.
    std::string fkps(Bytes &word, const std::vector<Range> &ranges, bool paragraphs, std::uint32_t textFc,
                     Bytes &data) {
        Bytes bte;
        std::vector<std::uint32_t> firsts, pages;
        std::size_t r = 0;
        while (r < ranges.size()) {
            word.pad(512);
            const auto pageAt = word.size();
            std::string page(512, '\0');
            std::vector<std::uint32_t> fcs;
            std::vector<unsigned> offsets;
            std::size_t top = 511; // property storage grows down from here
            std::map<std::string, unsigned> stored;
            while (r < ranges.size()) {
                const auto &range = ranges[r];
                std::string body = range.grpprl;
                if (paragraphs && body.size() > 400) { // sprmPHugePapx: the grpprl in the Data stream
                    const auto at = static_cast<std::uint32_t>(data.size());
                    data.u16(static_cast<unsigned>(body.size() - 2));
                    data.b += body.substr(2);
                    Grpprl huge;
                    huge.b = body.substr(0, 2);
                    huge.set32(0x6646, at);
                    body = std::move(huge.b);
                }
                std::string stored_bytes;
                if (paragraphs) {
                    if (body.size() % 2) {
                        stored_bytes.push_back(static_cast<char>((body.size() + 1) / 2));
                    } else {
                        stored_bytes.push_back(0);
                        stored_bytes.push_back(static_cast<char>(body.size() / 2));
                    }
                    stored_bytes += body;
                } else if (!body.empty()) {
                    stored_bytes.push_back(static_cast<char>(body.size()));
                    stored_bytes += body;
                }
                const auto count = fcs.size() + 1;
                const auto header = 4 * (count + 1) + count * (paragraphs ? 13 : 1);
                const bool known = stored.contains(stored_bytes);
                const auto need = known || stored_bytes.empty() ? 0 : stored_bytes.size() + 1;
                if (header + need > top || count > 0x7F) {
                    if (fcs.empty())
                        cannotExport("a paragraph has too much formatting");
                    break;
                }
                unsigned offset = 0;
                if (!stored_bytes.empty()) {
                    if (known) {
                        offset = stored[stored_bytes];
                    } else {
                        top = (top - stored_bytes.size()) & ~std::size_t{1};
                        std::copy(stored_bytes.begin(), stored_bytes.end(), page.begin() + top);
                        offset = static_cast<unsigned>(top / 2);
                        stored[stored_bytes] = offset;
                    }
                }
                fcs.push_back(textFc + 2 * range.cpStart);
                offsets.push_back(offset);
                ++r;
            }
            const auto crun = fcs.size();
            fcs.push_back(textFc + 2 * ranges[r - 1].cpEnd);
            Bytes head;
            for (const auto fc : fcs)
                head.u32(fc);
            for (const auto offset : offsets) {
                head.u8(offset);
                if (paragraphs)
                    head.b.append(12, '\0'); // PHE
            }
            std::copy(head.b.begin(), head.b.end(), page.begin());
            page[511] = static_cast<char>(crun);
            word.b += page;
            firsts.push_back(fcs.front());
            pages.push_back(static_cast<std::uint32_t>(pageAt / 512));
            if (r == ranges.size())
                firsts.push_back(fcs.back());
        }
        for (const auto fc : firsts)
            bte.u32(fc);
        for (const auto pn : pages)
            bte.u32(pn);
        return std::move(bte.b);
    }

    std::string assemble() {
        constexpr std::uint32_t textFc = 1024;
        constexpr std::size_t pairCount = 93;
        std::array<std::pair<std::uint32_t, std::uint32_t>, pairCount> pairs{};
        Bytes word;
        word.b.assign(textFc, '\0');
        for (const auto ch : text_)
            word.u16(ch);
        const auto textEnd = static_cast<std::uint32_t>(word.size());
        // Section properties, in the WordDocument stream.
        std::vector<std::uint32_t> sepxAt;
        for (const auto &s : sections_) {
            word.pad(2);
            sepxAt.push_back(static_cast<std::uint32_t>(word.size()));
            const auto g = sepx(s);
            word.i16(static_cast<int>(g.size()));
            word.b += g;
        }
        Bytes data;
        data.b.assign(8, '\0'); // no grpprl at offset 0
        const auto chpxBte = fkps(word, chpx_, false, textFc, data);
        const auto papxBte = fkps(word, papx_, true, textFc, data);
        word.pad(512);

        Bytes table;
        const auto place = [&](std::size_t index, const std::string &bytes) {
            pairs[index] = {static_cast<std::uint32_t>(table.size()), static_cast<std::uint32_t>(bytes.size())};
            table.b += bytes;
        };
        // Lists first: their LVLs follow the PlfLst outside its length.
        std::uint32_t lstAt = 0, lstSize = 0, lfoAt = 0, lfoSize = 0;
        writeLists(table, lstAt, lstSize, lfoAt, lfoSize);
        pairs[73] = {lstAt, lstSize};
        pairs[74] = {lfoAt, lfoSize};
        place(1, stsh());
        pairs[0] = pairs[1];
        {
            Bytes sed;
            sed.u32(0);
            for (const auto &s : sections_)
                sed.u32(s.cp);
            for (const auto at : sepxAt) {
                sed.u16(0), sed.u32(at), sed.u16(0), sed.u32(0xFFFFFFFF);
            }
            place(6, sed.b);
        }
        place(12, chpxBte);
        place(13, papxBte);
        if (!fields_.empty()) {
            Bytes plc;
            for (const auto &f : fields_)
                plc.u32(f.cp);
            plc.u32(static_cast<std::uint32_t>(text_.size()));
            for (const auto &f : fields_)
                plc.u8(f.ch), plc.u8(f.value);
            place(16, plc.b);
        }
        place(15, fontTable());
        {
            Bytes dop;
            dop.b.assign(500, '\0');
            dop.b[2] = 4;                    // footnotes numbered from 1
            dop.b[10] = 0xD0, dop.b[11] = 2; // default tab stops every 720 twips
            dop.b[14] = 0x68, dop.b[15] = 1; // hyphenation zone 360 twips
            dop.b[52] = 4;                   // endnotes numbered from 1
            place(31, dop.b);
        }
        {
            Bytes clx;
            clx.u8(2);
            clx.u32(16);
            clx.u32(0);
            clx.u32(static_cast<std::uint32_t>(text_.size()));
            clx.u16(0), clx.u32(textFc), clx.u16(0);
            place(33, clx.b);
        }

        // The File Information Block.
        Bytes fib;
        fib.u16(0xA5EC);
        fib.u16(0x00C1);
        fib.u16(0);
        fib.u16(0x0409);
        fib.u16(0);
        fib.u16(0x1200); // fExtChar, and the table stream is 1Table
        fib.u16(0x00BF);
        fib.u32(0);
        fib.u8(0), fib.u8(0);
        fib.u16(0), fib.u16(0);
        fib.u32(textFc), fib.u32(textEnd);
        fib.u16(14);
        for (int i = 0; i < 14; ++i)
            fib.u16(i == 13 ? 0x0409 : 0);
        fib.u16(22);
        const auto lwAt = fib.size();
        for (int i = 0; i < 22; ++i)
            fib.u32(i == 11 || i == 14 || i == 17 ? 0x000FFFFF : 0);
        fib.put32(lwAt + 3 * 4, static_cast<std::uint32_t>(text_.size()));
        fib.u16(pairCount);
        for (const auto &[fc, lcb] : pairs)
            fib.u32(fc), fib.u32(lcb);
        fib.u16(0); // cswNew
        std::copy(fib.b.begin(), fib.b.end(), word.b.begin());
        // Streams under 4096 bytes would belong in the mini stream: keep them larger.
        while (word.size() < 4096)
            word.b.append(512, '\0');
        word.put32(lwAt, static_cast<std::uint32_t>(word.size())); // cbMac
        table.pad(512);
        while (table.size() < 4096)
            table.b.append(512, '\0');
        std::vector<std::pair<std::u16string, std::string>> streams{{u"WordDocument", std::move(word.b)},
                                                                    {u"1Table", std::move(table.b)}};
        if (data.size() > 8) {
            data.pad(512);
            while (data.size() < 4096)
                data.b.append(512, '\0');
            streams.push_back({u"Data", std::move(data.b)});
        }
        return compoundFile(streams);
    }

    // A version 3 compound file with 512-byte sectors, no mini stream and no DIFAT sectors.
    static std::string compoundFile(const std::vector<std::pair<std::u16string, std::string>> &streams) {
        constexpr std::uint32_t endOfChain = 0xFFFFFFFE, freeSector = 0xFFFFFFFF, fatSector = 0xFFFFFFFD,
                                noStream = 0xFFFFFFFF;
        std::size_t streamSectors = 0;
        for (const auto &s : streams)
            streamSectors += s.second.size() / 512;
        const std::size_t entries = 1 + streams.size();
        const std::size_t directorySectors = (entries + 3) / 4;
        std::size_t fatSectors = 1;
        while (fatSectors * 128 < fatSectors + directorySectors + streamSectors)
            ++fatSectors;
        if (fatSectors > 109)
            cannotExport("the document is too large for a Word 97-2003 file");
        std::vector<std::uint32_t> fat;
        for (std::size_t i = 0; i < fatSectors; ++i)
            fat.push_back(fatSector);
        const auto chain = [&](std::size_t count) {
            const auto first = static_cast<std::uint32_t>(fat.size());
            for (std::size_t i = 0; i < count; ++i)
                fat.push_back(i + 1 == count ? endOfChain : static_cast<std::uint32_t>(fat.size() + 1));
            return first;
        };
        const auto directoryStart = chain(directorySectors);
        std::vector<std::uint32_t> starts;
        for (const auto &s : streams)
            starts.push_back(chain(s.second.size() / 512));
        fat.resize(fatSectors * 128, freeSector);

        Bytes out;
        static constexpr unsigned char signature[] = {0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1};
        out.b.assign(reinterpret_cast<const char *>(signature), 8);
        out.b.append(16, '\0');
        out.u16(0x003E), out.u16(0x0003), out.u16(0xFFFE), out.u16(9), out.u16(6);
        out.b.append(6, '\0');
        out.u32(0);
        out.u32(static_cast<std::uint32_t>(fatSectors));
        out.u32(directoryStart);
        out.u32(0);
        out.u32(4096);
        out.u32(endOfChain), out.u32(0);
        out.u32(endOfChain), out.u32(0);
        for (std::size_t i = 0; i < 109; ++i)
            out.u32(i < fatSectors ? static_cast<std::uint32_t>(i) : freeSector);
        for (const auto entry : fat)
            out.u32(entry);

        // Directory: the root, then the streams as a chain of left siblings, shortest name
        // (the smallest in compound file order) deepest.
        std::vector<std::size_t> order(streams.size());
        for (std::size_t i = 0; i < order.size(); ++i)
            order[i] = i;
        std::ranges::sort(order, [&](std::size_t a, std::size_t b) {
            return streams[a].first.size() > streams[b].first.size();
        });
        const auto entry = [&](const std::u16string &name, unsigned type, std::uint32_t left, std::uint32_t child,
                               std::uint32_t start, std::uint32_t size, bool root) {
            Bytes e;
            for (const auto ch : name)
                e.u16(ch);
            e.b.resize(64, '\0');
            e.u16(name.empty() ? 0 : static_cast<unsigned>(2 * (name.size() + 1)));
            e.u8(type);
            e.u8(1); // black
            e.u32(left), e.u32(noStream), e.u32(child);
            if (root) { // Word's document class
                static constexpr unsigned char clsid[] = {0x06, 0x09, 0x02, 0x00, 0, 0, 0, 0,
                                                          0xC0, 0, 0, 0, 0, 0, 0, 0x46};
                e.b.append(reinterpret_cast<const char *>(clsid), 16);
            } else {
                e.b.append(16, '\0');
            }
            e.u32(0);
            e.b.append(16, '\0');
            e.u32(start), e.u32(size), e.u32(0);
            out.b += e.b;
        };
        // Stream i (in `order`) is directory entry i + 1; each has the next as its left sibling.
        entry(u"Root Entry", 5, noStream, 1, endOfChain, 0, true);
        for (std::size_t i = 0; i < order.size(); ++i) {
            const auto &s = streams[order[i]];
            entry(s.first, 2, i + 1 < order.size() ? static_cast<std::uint32_t>(i + 2) : noStream, noStream,
                  starts[order[i]], static_cast<std::uint32_t>(s.second.size()), false);
        }
        for (std::size_t i = entries; i < directorySectors * 4; ++i)
            entry(u"", 0, noStream, noStream, 0, 0, false);
        for (const auto &s : streams)
            out.b += s.second;
        return std::move(out.b);
    }
};
} // namespace

std::string serializeDoc(const Document &document) {
    return Writer(document).write();
}
} // namespace wf
