// Word 97-2003 binary documents ([MS-DOC] inside a [MS-CFB] compound file).
//
// The main text is read through the piece table (CLX), character formatting from the CHPX
// FKPs, paragraph formatting from the PAPX FKPs, both on top of the style sheet (STSH),
// lists from PlfLst/PlfLfo, sections from PlcfSed. Every structure is bounds-checked; a
// malformed file throws instead of producing a partial document.
#include "core/formats/doc.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string_view>

namespace wf {
namespace {
constexpr std::size_t maxInput = 64u << 20;
constexpr std::size_t maxText = 16u << 20;      // characters of the main text
constexpr std::size_t maxParagraphs = 500000;
constexpr std::size_t maxStyles = 4096;
constexpr std::size_t maxLists = 4096;

[[noreturn]] void fail(const std::string &message) {
    throw std::runtime_error("Invalid Word 97-2003 document: " + message);
}

// Little-endian reads from a byte range, all bounds-checked.
struct Bytes {
    std::string_view data;
    std::size_t size() const { return data.size(); }
    void need(std::size_t offset, std::size_t count) const {
        if (offset > data.size() || count > data.size() - offset)
            fail("a structure points outside its stream");
    }
    std::uint8_t u8(std::size_t at) const {
        need(at, 1);
        return static_cast<std::uint8_t>(data[at]);
    }
    std::uint16_t u16(std::size_t at) const {
        need(at, 2);
        return static_cast<std::uint16_t>(u8(at) | u8(at + 1) << 8);
    }
    std::int16_t i16(std::size_t at) const { return static_cast<std::int16_t>(u16(at)); }
    std::uint32_t u32(std::size_t at) const {
        need(at, 4);
        return u16(at) | static_cast<std::uint32_t>(u16(at + 2)) << 16;
    }
    std::int32_t i32(std::size_t at) const { return static_cast<std::int32_t>(u32(at)); }
    std::string_view slice(std::size_t at, std::size_t count) const {
        need(at, count);
        return data.substr(at, count);
    }
};

// ---- Compound file ----------------------------------------------------------------------

constexpr std::uint32_t endOfChain = 0xFFFFFFFE, freeSector = 0xFFFFFFFF;

class CompoundFile {
  public:
    explicit CompoundFile(std::string_view data) : file_{data} {
        static constexpr unsigned char signature[] = {0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1};
        if (data.size() < 512 || std::memcmp(data.data(), signature, 8) != 0)
            fail("not a compound file");
        const auto shift = file_.u16(0x1E);
        if (shift != 9 && shift != 12)
            fail("unsupported sector size");
        sector_ = std::size_t{1} << shift;
        if (file_.u16(0x20) != 6)
            fail("unsupported mini sector size");
        miniCutoff_ = file_.u32(0x38);
        // FAT sectors: 109 in the header, then the DIFAT chain.
        std::vector<std::uint32_t> fatSectors;
        const auto fatCount = file_.u32(0x2C);
        if (fatCount > data.size() / sector_ + 1)
            fail("FAT size exceeds the file");
        for (std::size_t i = 0; i < 109 && fatSectors.size() < fatCount; ++i)
            fatSectors.push_back(file_.u32(0x4C + 4 * i));
        auto difat = file_.u32(0x44);
        for (std::size_t guard = 0; difat != endOfChain && difat != freeSector && fatSectors.size() < fatCount;
             ++guard) {
            if (guard > data.size() / sector_)
                fail("DIFAT loops");
            const auto at = offset(difat);
            const auto entries = sector_ / 4 - 1;
            for (std::size_t i = 0; i < entries && fatSectors.size() < fatCount; ++i)
                fatSectors.push_back(file_.u32(at + 4 * i));
            difat = file_.u32(at + 4 * entries);
        }
        if (fatSectors.size() != fatCount)
            fail("incomplete FAT");
        for (const auto s : fatSectors) {
            const auto at = offset(s);
            for (std::size_t i = 0; i < sector_ / 4; ++i)
                fat_.push_back(file_.u32(at + 4 * i));
        }
        directory_ = chain(fat_, file_.u32(0x30), sector_, [&](std::uint32_t s) { return offset(s); }, file_,
                           std::numeric_limits<std::size_t>::max());
        if (directory_.size() < 128)
            fail("missing directory");
        Bytes dir{directory_};
        // The root entry's stream is the mini stream.
        const auto rootStart = dir.u32(0x74);
        const auto rootSize = dir.u32(0x78);
        if (file_.u32(0x40)) {
            const auto miniFatBytes = chain(fat_, file_.u32(0x3C), sector_,
                                            [&](std::uint32_t s) { return offset(s); }, file_,
                                            std::numeric_limits<std::size_t>::max());
            Bytes mf{miniFatBytes};
            for (std::size_t i = 0; i + 4 <= mf.size(); i += 4)
                miniFat_.push_back(mf.u32(i));
            mini_ = chain(fat_, rootStart, sector_, [&](std::uint32_t s) { return offset(s); }, file_, rootSize);
        }
    }

    // The named stream directly or indirectly under the root (Word's streams are at the top).
    std::optional<std::string> stream(std::u16string_view name) const {
        Bytes dir{directory_};
        for (std::size_t at = 0; at + 128 <= dir.size(); at += 128) {
            const auto type = dir.u8(at + 0x42);
            const auto nameBytes = dir.u16(at + 0x40);
            if (type != 2 || nameBytes < 2 || nameBytes > 64 || nameBytes / 2 - 1 != name.size())
                continue;
            bool same = true;
            for (std::size_t i = 0; i < name.size() && same; ++i)
                same = dir.u16(at + 2 * i) == name[i];
            if (!same)
                continue;
            const auto start = dir.u32(at + 0x74);
            const auto size = dir.u32(at + 0x78);
            if (size > maxInput)
                fail("stream too large");
            if (size < miniCutoff_) {
                Bytes mini{mini_};
                return chain(miniFat_, start, 64, [](std::uint32_t s) { return std::size_t{s} * 64; }, mini, size);
            }
            return chain(fat_, start, sector_, [&](std::uint32_t s) { return offset(s); }, file_, size);
        }
        return std::nullopt;
    }

  private:
    std::size_t offset(std::uint32_t sector) const {
        const auto at = (std::size_t{sector} + 1) * sector_;
        file_.need(at, sector_);
        return at;
    }
    template <typename Offset>
    static std::string chain(const std::vector<std::uint32_t> &table, std::uint32_t start, std::size_t unit,
                             Offset offsetOf, const Bytes &source, std::size_t size) {
        std::string result;
        std::size_t guard = 0;
        for (auto s = start; s != endOfChain && result.size() < size; s = table[s]) {
            if (s >= table.size() || ++guard > table.size())
                fail("broken sector chain");
            result.append(source.slice(offsetOf(s), unit));
        }
        if (size != std::numeric_limits<std::size_t>::max()) {
            if (result.size() < size)
                fail("stream shorter than its size");
            result.resize(size);
        }
        return result;
    }

    Bytes file_;
    std::size_t sector_ = 512;
    std::uint32_t miniCutoff_ = 4096;
    std::vector<std::uint32_t> fat_, miniFat_;
    std::string directory_, mini_;
};

// ---- Properties -------------------------------------------------------------------------

// Word's 16 indexed colours (ico 1-16) as RGB.
std::uint32_t icoRgb(unsigned ico) {
    static constexpr std::uint32_t colors[] = {0x000000, 0x0000FF, 0x00FFFF, 0x00FF00, 0xFF00FF, 0xFF0000,
                                               0xFFFF00, 0xFFFFFF, 0x000080, 0x008080, 0x008000, 0x800080,
                                               0x800000, 0x808000, 0x808080, 0xC0C0C0};
    return ico >= 1 && ico <= 16 ? colors[ico - 1] : 0;
}

struct Chp {
    std::uint16_t font = 0;
    std::uint16_t halfPoints = 20;
    bool bold = false, italic = false, strike = false, doubleStrike = false, caps = false,
         smallCaps = false, hidden = false, special = false, deleted = false;
    std::uint8_t underline = 0; // Word's kul
    std::uint8_t position = 0;  // iss: 0 normal, 1 superscript, 2 subscript
    std::optional<std::uint32_t> color; // RGB; empty: automatic
    std::int16_t spacing = 0;   // twips
    std::uint16_t charStyle = 10; // istd of the character style (10: Default Paragraph Font)
    std::uint8_t highlight = 0;   // ico
};

struct Pap {
    std::uint8_t jc = 0;
    std::int32_t left = 0, right = 0, first = 0;
    std::uint16_t before = 0, after = 0;
    std::int16_t line = 240;
    bool lineMultiple = true;
    bool keep = false, keepNext = false, pageBreakBefore = false, widow = true, contextual = false;
    bool inTable = false, rowEnd = false, innerRowEnd = false;
    std::int32_t depth = 0; // itap
    std::uint16_t lfo = 0;
    std::uint8_t level = 0;
    std::vector<double> cellEdges; // twips, from sprmTDefTable on a row end
    // Tab stops: position (twips), then alignment and leader (TBD).
    std::vector<std::pair<std::int16_t, std::uint8_t>> tabs;
    bool hasLeft = false, hasFirst = false; // set by the grpprl applied last
};

std::size_t operandSize(std::uint16_t sprm, const Bytes &bytes, std::size_t at) {
    switch (sprm >> 13) {
    case 0:
    case 1:
        return 1;
    case 2:
    case 4:
    case 5:
        return 2;
    case 3:
        return 4;
    case 7:
        return 3;
    default: // 6: variable
        if (sprm == 0xD608 || sprm == 0xD606) // sprmTDefTable(10): a 2-byte size, plus one
            return 2 + std::max<std::size_t>(bytes.u16(at), 1) - 1;
        if (sprm == 0xC615 && bytes.u8(at) == 255) // sprmPChgTabs with a long deletion list
            fail("unsupported tab change");
        return 1 + bytes.u8(at);
    }
}

// Calls f(sprm, operand offset) for each property modifier in [begin, end) of `bytes`.
template <typename F> void eachSprm(const Bytes &bytes, std::size_t begin, std::size_t end, F &&f) {
    for (auto at = begin; at + 2 <= end;) {
        const auto sprm = bytes.u16(at);
        const auto size = operandSize(sprm, bytes, at + 2);
        if (at + 2 + size > end)
            break; // Word pads grpprls; a truncated last sprm is ignored, as Word does
        f(sprm, at + 2);
        at += 2 + size;
    }
}

bool toggle(std::uint8_t value, bool current, bool style) {
    if (value == 0x80)
        return style;
    if (value == 0x81)
        return !style;
    return value != 0;
}

void applyChp(Chp &c, const Bytes &b, std::size_t begin, std::size_t end, const Chp &style) {
    eachSprm(b, begin, end, [&](std::uint16_t sprm, std::size_t at) {
        switch (sprm) {
        case 0x0835: c.bold = toggle(b.u8(at), c.bold, style.bold); break;
        case 0x0836: c.italic = toggle(b.u8(at), c.italic, style.italic); break;
        case 0x0837: c.strike = toggle(b.u8(at), c.strike, style.strike); break;
        case 0x2A53: c.doubleStrike = toggle(b.u8(at), c.doubleStrike, style.doubleStrike); break;
        case 0x083A: c.smallCaps = toggle(b.u8(at), c.smallCaps, style.smallCaps); break;
        case 0x083B: c.caps = toggle(b.u8(at), c.caps, style.caps); break;
        case 0x083C: c.hidden = toggle(b.u8(at), c.hidden, style.hidden); break;
        case 0x0855: c.special = b.u8(at) != 0; break;
        case 0x0800: c.deleted = b.u8(at) != 0; break;
        case 0x2A3E: c.underline = b.u8(at); break;
        case 0x2A48: c.position = b.u8(at); break;
        case 0x4A43: c.halfPoints = b.u16(at); break;
        case 0x4A4F: c.font = b.u16(at); break;
        case 0x4A30: c.charStyle = b.u16(at); break;
        case 0x8840: c.spacing = b.i16(at); break;
        case 0x2A0C: c.highlight = b.u8(at); break;
        case 0x2A42: { // ico
            static constexpr std::uint32_t ico[] = {0,        0x000000, 0x0000FF, 0x00FFFF, 0x00FF00, 0xFF00FF,
                                                    0xFF0000, 0xFFFF00, 0xFFFFFF, 0x000080, 0x008080, 0x008000,
                                                    0x800080, 0x800000, 0x808000, 0x808080, 0xC0C0C0};
            const auto value = b.u8(at);
            if (value == 0)
                c.color.reset();
            else if (value < std::size(ico))
                c.color = ico[value];
            break;
        }
        case 0x6870: { // COLORREF: red, green, blue, fAuto
            if (b.u8(at + 3) == 0xFF)
                c.color.reset();
            else
                c.color = std::uint32_t{b.u8(at)} << 16 | std::uint32_t{b.u8(at + 1)} << 8 | b.u8(at + 2);
            break;
        }
        default: break;
        }
    });
}

void applyPap(Pap &p, const Bytes &b, std::size_t begin, std::size_t end) {
    eachSprm(b, begin, end, [&](std::uint16_t sprm, std::size_t at) {
        switch (sprm) {
        case 0x2403:
        case 0x2461: p.jc = b.u8(at); break;
        case 0x840F:
        case 0x845E: p.left = b.i16(at), p.hasLeft = true; break;
        case 0x840E:
        case 0x845D: p.right = b.i16(at); break;
        case 0x8411:
        case 0x8460: p.first = b.i16(at), p.hasFirst = true; break;
        case 0xA413: p.before = b.u16(at); break;
        case 0xA414: p.after = b.u16(at); break;
        case 0x6412:
            p.line = b.i16(at);
            p.lineMultiple = b.i16(at + 2) != 0;
            break;
        case 0x2405: p.keep = b.u8(at); break;
        case 0x2406: p.keepNext = b.u8(at); break;
        case 0x2407: p.pageBreakBefore = b.u8(at); break;
        case 0x2431: p.widow = b.u8(at); break;
        case 0x246D: p.contextual = b.u8(at); break;
        case 0x2416:
            p.inTable = b.u8(at);
            p.depth = std::max<std::int32_t>(p.depth, p.inTable ? 1 : 0);
            break;
        case 0x2417: p.rowEnd = b.u8(at); break;
        case 0x244C: p.innerRowEnd = b.u8(at); break;
        case 0x6649: p.depth = b.i32(at); break;
        case 0x460B: p.lfo = b.u16(at); break;
        case 0x260A: p.level = b.u8(at); break;
        case 0xC60D: { // sprmPChgTabsPapx: deletions, then additions
            const auto size = b.u8(at);
            std::size_t pos = at + 1;
            const auto removed = b.u8(pos++);
            for (std::size_t i = 0; i < removed && pos + 2 <= at + 1 + size; ++i, pos += 2)
                std::erase_if(p.tabs, [&](const auto &tab) { return tab.first == b.i16(pos); });
            const auto added = b.u8(pos++);
            for (std::size_t i = 0; i < added && pos + 2 * added + i < at + 1 + size; ++i) {
                const auto position = b.i16(pos + 2 * i);
                std::erase_if(p.tabs, [&](const auto &tab) { return tab.first == position; });
                p.tabs.emplace_back(position, b.u8(pos + 2 * added + i));
            }
            std::ranges::sort(p.tabs);
            break;
        }
        case 0xD608: { // sprmTDefTable: itcMac, then itcMac + 1 cell edges
            const auto cells = b.u8(at + 2);
            p.cellEdges.clear();
            for (std::size_t i = 0; i <= cells && 3 + 2 * i + 2 <= operandSize(sprm, b, at); ++i)
                p.cellEdges.push_back(b.i16(at + 3 + 2 * i));
            break;
        }
        default: break;
        }
    });
}

// ---- Document reader --------------------------------------------------------------------

struct Style {
    bool used = false;
    std::uint16_t sti = 0x0FFE, kind = 0, base = 0x0FFF;
    std::u16string name;
    std::string papx, chpx; // grpprls
};

struct Piece {
    std::uint32_t cpStart, cpEnd;
    std::size_t fc;   // file offset of cpStart
    bool compressed;  // 8-bit Windows-1252 text
};

struct FkpRun {
    std::uint32_t fcStart, fcEnd;
    std::string_view grpprl; // CHPX grpprl, or PAPX istd + grpprl
};

char16_t windows1252(std::uint8_t b) {
    static constexpr char16_t high[32] = {
        0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
        0x2039, 0x0152, 0x008D, 0x017D, 0x008F, 0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022,
        0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178};
    return b >= 0x80 && b < 0xA0 ? high[b - 0x80] : char16_t{b};
}

struct Reader {
    std::vector<std::string> warnings;
    std::set<std::string> warned;
    void warn(const std::string &w) {
        if (warned.insert(w).second)
            warnings.push_back(w);
    }

    std::string word, table, data;
    Bytes wd{}, tb{}, dt{};
    std::size_t fcLcb = 0, fcLcbCount = 0, rgLw = 0;
    std::vector<Piece> pieces;
    std::vector<FkpRun> chpxRuns, papxRuns;
    std::vector<Style> styles;
    std::vector<std::u16string> fonts;
    Chp defaultChp;
    std::uint32_t textLength = 0;

    std::pair<std::uint32_t, std::uint32_t> pair(std::size_t index) const {
        if (index >= fcLcbCount)
            return {0, 0};
        return {wd.u32(fcLcb + 8 * index), wd.u32(fcLcb + 8 * index + 4)};
    }
    std::string_view tableSlice(std::size_t index) const {
        const auto [fc, lcb] = pair(index);
        return lcb ? tb.slice(fc, lcb) : std::string_view{};
    }

    void readFib(const CompoundFile &file) {
        auto w = file.stream(u"WordDocument");
        if (!w)
            fail("no WordDocument stream");
        word = std::move(*w);
        wd = Bytes{word};
        if (wd.u16(0) != 0xA5EC)
            fail("bad file identifier");
        const auto nFib = wd.u16(2);
        const auto flags = wd.u16(0x0A);
        if (nFib < 0xC1)
            throw std::runtime_error("Word 6.0 and Word 95 documents are not supported; "
                                     "open the file in Word and save it in a newer format.");
        if (flags & 0x0100)
            throw std::runtime_error("Encrypted or password-protected Word 97-2003 documents "
                                     "are not supported.");
        auto t = file.stream(flags & 0x0200 ? u"1Table" : u"0Table");
        if (!t)
            fail("no table stream");
        table = std::move(*t);
        tb = Bytes{table};
        if (auto d = file.stream(u"Data"))
            data = std::move(*d);
        dt = Bytes{data};
        std::size_t at = 32;
        const auto csw = wd.u16(at);
        at += 2 + 2 * std::size_t{csw};
        const auto cslw = wd.u16(at);
        rgLw = at + 2;
        at = rgLw + 4 * std::size_t{cslw};
        fcLcbCount = wd.u16(at);
        fcLcb = at + 2;
        wd.need(fcLcb, 8 * fcLcbCount);
        if (cslw < 11 || fcLcbCount < 75)
            fail("FIB too short");
        textLength = wd.u32(rgLw + 3 * 4);
        if (textLength > maxText)
            fail("main text too long");
        const auto story = [&](std::size_t i) { return wd.u32(rgLw + 4 * i); };
        if (story(4))
            warn("Footnotes are not imported; their reference marks are omitted.");
        if (story(8))
            warn("Endnotes are not imported; their reference marks are omitted.");
        if (story(7))
            warn("Comments are not imported.");
        if (story(9) || story(10))
            warn("Text boxes and shapes are not imported.");
    }

    void readPieces() {
        const auto clx = tableSlice(33);
        if (clx.empty())
            fail("no piece table");
        Bytes c{clx};
        std::size_t at = 0;
        while (at < c.size() && c.u8(at) == 1)
            at += 3 + c.u16(at + 1);
        if (c.u8(at) != 2)
            fail("bad piece table");
        const auto lcb = c.u32(at + 1);
        const auto plc = at + 5;
        c.need(plc, lcb);
        if (lcb < 4 || (lcb - 4) % 12)
            fail("bad piece table size");
        const auto count = (lcb - 4) / 12;
        for (std::size_t i = 0; i < count; ++i) {
            const auto start = c.u32(plc + 4 * i), end = c.u32(plc + 4 * (i + 1));
            const auto raw = c.u32(plc + 4 * (count + 1) + 8 * i + 2);
            const bool compressed = raw & 0x40000000;
            const std::size_t fc = compressed ? (raw & 0x3FFFFFFF) / 2 : raw;
            if (end < start)
                fail("pieces out of order");
            wd.need(fc, std::size_t{end - start} * (compressed ? 1 : 2));
            pieces.push_back({start, end, fc, compressed});
        }
    }

    // The main text with the file offset of each character.
    std::u16string text;
    std::vector<std::uint32_t> fcs;
    void readText() {
        text.reserve(textLength);
        fcs.reserve(textLength);
        for (const auto &p : pieces) {
            for (auto cp = p.cpStart; cp < p.cpEnd && cp < textLength; ++cp) {
                const auto fc = p.fc + std::size_t{cp - p.cpStart} * (p.compressed ? 1 : 2);
                text.push_back(p.compressed ? windows1252(wd.u8(fc)) : wd.u16(fc));
                fcs.push_back(static_cast<std::uint32_t>(fc));
            }
        }
        if (text.size() != textLength)
            fail("piece table does not cover the main text");
    }

    void readFkps(std::size_t index, bool paragraphs) {
        const auto plc = tableSlice(index);
        Bytes b{plc};
        if (plc.size() < 4 || (plc.size() - 4) % 8)
            fail("bad formatting table");
        const auto count = (plc.size() - 4) / 8;
        auto &runs = paragraphs ? papxRuns : chpxRuns;
        for (std::size_t i = 0; i < count; ++i) {
            const auto page = (b.u32(4 * (count + 1) + 4 * i) & 0x3FFFFF) * std::size_t{512};
            const Bytes fkp{wd.slice(page, 512)};
            const auto crun = fkp.u8(511);
            if (4 * (crun + 1) + crun * (paragraphs ? 13 : 1) > 511)
                fail("bad formatting page");
            for (std::size_t r = 0; r < crun; ++r) {
                const auto start = fkp.u32(4 * r), end = fkp.u32(4 * (r + 1));
                const auto offset = std::size_t{fkp.u8(4 * (crun + 1) + r * (paragraphs ? 13 : 1))} * 2;
                std::string_view grpprl;
                if (offset) {
                    if (paragraphs) {
                        auto cb = std::size_t{fkp.u8(offset)};
                        std::size_t begin = offset + 1;
                        if (cb == 0) {
                            cb = std::size_t{fkp.u8(offset + 1)} * 2;
                            begin = offset + 2;
                        } else {
                            cb = cb * 2 - 1;
                        }
                        grpprl = fkp.slice(begin, std::min(cb, 511 - begin));
                    } else {
                        const auto cb = fkp.u8(offset);
                        grpprl = fkp.slice(offset + 1, std::min<std::size_t>(cb, 511 - offset - 1));
                    }
                }
                runs.push_back({start, end, grpprl});
            }
        }
        std::ranges::sort(runs, {}, &FkpRun::fcStart);
    }

    const FkpRun *runAt(const std::vector<FkpRun> &runs, std::uint32_t fc) const {
        auto it = std::ranges::upper_bound(runs, fc, {}, &FkpRun::fcStart);
        if (it == runs.begin())
            return nullptr;
        --it;
        return fc < it->fcEnd ? &*it : nullptr;
    }

    void readFonts() {
        const auto sttb = tableSlice(15);
        if (sttb.empty())
            return;
        Bytes b{sttb};
        std::size_t at = 0;
        std::size_t count = b.u16(0);
        if (count == 0xFFFF)
            fail("unexpected extended font table");
        at = 4; // cData, cbExtra
        for (std::size_t i = 0; i < count && at < b.size(); ++i) {
            const auto size = b.u8(at);
            const Bytes ffn{b.slice(at + 1, size)};
            std::u16string name;
            for (std::size_t c = 39; c + 2 <= ffn.size(); c += 2) {
                const auto ch = ffn.u16(c);
                if (!ch)
                    break;
                name.push_back(ch);
            }
            fonts.push_back(std::move(name));
            at += 1 + size;
        }
    }

    void readStyles() {
        const auto stsh = tableSlice(1);
        Bytes b{stsh};
        if (stsh.size() < 2)
            fail("no style sheet");
        const auto cbStshi = b.u16(0);
        const auto count = b.u16(2);
        const auto baseSize = b.u16(4);
        if (count > maxStyles || baseSize < 10)
            fail("bad style sheet");
        if (cbStshi >= 14)
            defaultChp.font = b.u16(2 + 12);
        std::size_t at = 2 + cbStshi;
        styles.resize(count);
        for (std::size_t i = 0; i < count; ++i) {
            const auto cbStd = b.u16(at);
            const auto std = at + 2;
            at = std + cbStd;
            b.need(std, cbStd);
            if (!cbStd)
                continue;
            auto &s = styles[i];
            s.used = true;
            s.sti = b.u16(std) & 0x0FFF;
            s.kind = b.u16(std + 2) & 0x000F;
            s.base = b.u16(std + 2) >> 4;
            const auto upxCount = b.u16(std + 4) & 0x000F;
            auto pos = std + baseSize;
            const auto nameLength = b.u16(pos);
            for (std::size_t c = 0; c < nameLength; ++c)
                s.name.push_back(b.u16(pos + 2 + 2 * c));
            pos += 2 + 2 * std::size_t{nameLength} + 2;
            for (std::size_t u = 0; u < upxCount && pos + 2 <= std + cbStd; ++u) {
                const auto cbUpx = b.u16(pos);
                const auto upx = b.slice(pos + 2, cbUpx);
                if (s.kind == 1 && u == 0) // paragraph style: istd, then grpprl
                    s.papx = std::string(upx.size() >= 2 ? upx.substr(2) : std::string_view{});
                else if ((s.kind == 1 && u == 1) || (s.kind == 2 && u == 0))
                    s.chpx = std::string(upx);
                pos += 2 + cbUpx + (cbUpx & 1);
            }
        }
    }

    // Style chains, applied base first.
    std::map<std::uint16_t, Chp> styleChp;
    std::map<std::uint16_t, Pap> stylePap;
    const Chp &chpOfStyle(std::uint16_t istd, int depth = 0) {
        if (auto it = styleChp.find(istd); it != styleChp.end())
            return it->second;
        Chp result = defaultChp;
        if (istd < styles.size() && styles[istd].used && depth < 16) {
            const auto &s = styles[istd];
            if (s.base != 0x0FFF && s.base != istd)
                result = chpOfStyle(s.base, depth + 1);
            const Bytes g{s.chpx};
            const Chp base = result;
            applyChp(result, g, 0, g.size(), base);
        }
        return styleChp[istd] = result;
    }
    const Pap &papOfStyle(std::uint16_t istd, int depth = 0) {
        if (auto it = stylePap.find(istd); it != stylePap.end())
            return it->second;
        Pap result;
        if (istd < styles.size() && styles[istd].used && depth < 16) {
            const auto &s = styles[istd];
            if (s.base != 0x0FFF && s.base != istd)
                result = papOfStyle(s.base, depth + 1);
            const Bytes g{s.papx};
            applyPap(result, g, 0, g.size());
        }
        return stylePap[istd] = result;
    }

    // Lists: ilfo (1-based) -> the list's levels and their paragraph properties.
    struct Level {
        ListLevel level;
        std::string papx;
        bool numbered = true;
    };
    struct List {
        std::int32_t id = 0;
        std::vector<Level> levels;
    };
    std::vector<List> lists;
    std::vector<std::int32_t> overrides; // lfo -> lsid
    std::map<std::int32_t, std::uint64_t> listIds; // lsid -> ListDefinition id

    void readLists() {
        // The levels (LVLs) follow the PlfLst in the table stream, outside its length.
        const auto [lstAt, lstSize] = pair(73);
        if (lstSize >= 2) {
            tb.need(lstAt, lstSize);
            Bytes b{tb.data.substr(lstAt)};
            const auto count = static_cast<std::size_t>(b.i16(0));
            if (count > maxLists)
                fail("too many lists");
            std::size_t at = 2 + 28 * count;
            b.need(2, 28 * count);
            for (std::size_t i = 0; i < count; ++i) {
                List list;
                list.id = b.i32(2 + 28 * i);
                const bool simple = b.u8(2 + 28 * i + 26) & 1;
                for (std::size_t l = 0; l < (simple ? 1u : 9u); ++l) {
                    const auto start = b.i32(at);
                    const auto nfc = b.u8(at + 4);
                    const std::size_t numbers = at + 6; // rgbxchNums: positions of the level numbers
                    const auto cbChpx = b.u8(at + 24), cbPapx = b.u8(at + 25);
                    Level level;
                    level.papx = std::string(b.slice(at + 28, cbPapx));
                    auto pos = at + 28 + cbPapx + cbChpx;
                    const auto length = b.u16(pos);
                    std::u16string label;
                    for (std::size_t c = 0; c < length; ++c)
                        label.push_back(b.u16(pos + 2 + 2 * c));
                    at = pos + 2 + 2 * std::size_t{length};
                    (void)numbers;
                    level.level = convertLevel(nfc, label, start, level.numbered);
                    list.levels.push_back(std::move(level));
                }
                lists.push_back(std::move(list));
            }
        }
        const auto lfo = tableSlice(74);
        if (lfo.size() >= 4) {
            Bytes b{lfo};
            const auto count = b.u32(0);
            if (count > maxLists)
                fail("too many list overrides");
            b.need(4, 16 * std::size_t{count});
            for (std::size_t i = 0; i < count; ++i) {
                overrides.push_back(b.i32(4 + 16 * i));
                if (b.u8(4 + 16 * i + 12))
                    warn("List numbering overrides (restarts and changed levels) are not applied.");
            }
        }
    }

    ListLevel convertLevel(std::uint8_t nfc, const std::u16string &label, std::int32_t start, bool &numbered) {
        ListLevel level;
        level.start = static_cast<std::uint32_t>(std::clamp(start, 0, 32767));
        switch (nfc) {
        case 0: level.format = NumberFormat::Decimal; break;
        case 1: level.format = NumberFormat::UpperRoman; break;
        case 2: level.format = NumberFormat::LowerRoman; break;
        case 3: level.format = NumberFormat::UpperLetter; break;
        case 4: level.format = NumberFormat::LowerLetter; break;
        case 23: level.format = NumberFormat::Bullet; break;
        case 255: level.format = NumberFormat::None; break;
        default:
            level.format = NumberFormat::Decimal;
            warn("Some Word list number formats are shown as decimal numbers.");
        }
        numbered = level.format != NumberFormat::Bullet;
        if (level.format == NumberFormat::Bullet) {
            auto bullet = label.empty() ? std::u16string(u"•") : label.substr(0, 1);
            // Symbol and Wingdings bullets are private-use characters.
            if (bullet[0] >= 0xF000 && bullet[0] <= 0xF0FF) {
                const auto ch = bullet[0] - 0xF000;
                bullet = ch == 0xB7 || ch == 0xA7 ? u"•" : ch == 0x6F ? u"◦" : u"▪";
            }
            level.text = bullet;
            return level;
        }
        for (const auto ch : label) {
            if (ch < 9) {
                level.text += u'%';
                level.text += static_cast<char16_t>(u'1' + ch);
            } else if (ch >= 32) {
                level.text += ch;
            }
        }
        if (level.text.size() > 32)
            level.text.resize(32);
        return level;
    }

    // Sections: the CP where each ends and its page setup.
    struct Section {
        std::uint32_t end;
        PageStyle page;
        bool continuous = false;
    };
    std::vector<Section> sections;
    void readSections() {
        const auto plc = tableSlice(6);
        Bytes b{plc};
        if (plc.size() < 4 || (plc.size() - 4) % 16)
            fail("bad section table");
        const auto count = (plc.size() - 4) / 16;
        for (std::size_t i = 0; i < count; ++i) {
            const auto end = b.u32(4 * (i + 1));
            const auto fcSepx = b.u32(4 * (count + 1) + 12 * i + 2);
            std::int32_t width = 12240, height = 15840, left = 1800, right = 1800, top = 1440, bottom = 1440;
            std::uint8_t columns = 0, kind = 2;
            std::int32_t gap = 720;
            if (fcSepx != 0xFFFFFFFF) {
                const auto cb = wd.u16(fcSepx);
                eachSprm(wd, fcSepx + 2, fcSepx + 2 + cb, [&](std::uint16_t sprm, std::size_t at) {
                    switch (sprm) {
                    case 0xB01F: width = wd.u16(at); break;
                    case 0xB020: height = wd.u16(at); break;
                    case 0xB021: left = wd.u16(at); break;
                    case 0xB022: right = wd.u16(at); break;
                    case 0x9023: top = std::abs(wd.i16(at)); break;
                    case 0x9024: bottom = std::abs(wd.i16(at)); break;
                    case 0x500B: columns = static_cast<std::uint8_t>(wd.u16(at)); break;
                    case 0x900C: gap = wd.u16(at); break;
                    case 0x3009: kind = wd.u8(at); break;
                    case 0x3005: // sprmSFTitlePage
                    case 0x5032: break;
                    default: break;
                    }
                });
            }
            PageStyle page;
            page.width = width / 20.0;
            page.height = height / 20.0;
            page.marginLeft = left / 20.0;
            page.marginRight = right / 20.0;
            page.marginTop = top / 20.0;
            page.marginBottom = bottom / 20.0;
            page.columns = std::clamp<std::size_t>(columns + 1, 1, 6);
            page.columnGap = std::clamp(gap / 20.0, 0.0, 144.0);
            try {
                validatePage(page);
            } catch (const std::invalid_argument &) {
                warn("A section's page size or margins are outside Wordforge's limits; defaults are used.");
                page = PageStyle{};
            }
            sections.push_back({end, page, kind == 0});
        }
        if (sections.empty())
            fail("no sections");
    }

    // ---- Building the document ----------------------------------------------------------

    Document document;
    std::map<std::uint16_t, std::string> styleIds;
    std::string styleIdFor(std::uint16_t istd) {
        if (auto it = styleIds.find(istd); it != styleIds.end())
            return it->second;
        std::string id = "Normal";
        if (istd < styles.size() && styles[istd].used) {
            const auto sti = styles[istd].sti;
            if (sti >= 1 && sti <= 9) {
                id = "Heading" + std::to_string(sti);
                if (!document.styles.find(id)) {
                    ParagraphStyle heading{id, "Heading " + std::to_string(sti), "Heading2", "Normal", {}, {}};
                    heading.character.size = 18.0 - sti;
                    document.styles.paragraphStyles.push_back(std::move(heading));
                }
            } else if (sti == 62) {
                id = "Title";
            } else if (sti != 0) {
                warn("Word paragraph styles other than Normal, Title and the headings are applied "
                     "as direct formatting.");
            }
        }
        return styleIds[istd] = id;
    }

    CharacterStyle characterStyle(const Chp &c, const CharacterStyle &base) {
        CharacterStyle s = base;
        if (c.font < fonts.size() && !fonts[c.font].empty())
            s.family = utf8(fonts[c.font]);
        s.size = std::clamp(c.halfPoints / 2.0, 1.0, 200.0);
        s.bold = c.bold;
        s.italic = c.italic;
        s.strike = c.strike || c.doubleStrike;
        s.caps = c.caps;
        s.smallCaps = c.smallCaps;
        s.baseline = c.position == 1 ? TextBaseline::Superscript
                     : c.position == 2 ? TextBaseline::Subscript
                                       : TextBaseline::Normal;
        s.underline = c.underline != 0;
        s.underlineStyle = UnderlineStyle::Single;
        switch (c.underline) {
        case 0: case 1: break;
        case 2: warn("Words-only underlines are shown as single underlines."); break;
        case 3: s.underlineStyle = UnderlineStyle::Double; break;
        case 4: case 20: case 23: s.underlineStyle = UnderlineStyle::Dotted; break;
        case 6: s.underlineStyle = UnderlineStyle::Thick; break;
        case 7: case 39: case 55: s.underlineStyle = UnderlineStyle::Dashed; break;
        case 11: case 43: case 27: s.underlineStyle = UnderlineStyle::Wavy; break;
        default: warn("Some underline styles are shown as single underlines.");
        }
        s.spacing = std::clamp(c.spacing / 20.0, -1584.0, 1584.0);
        if (c.color)
            s.color = 0xFF000000u | *c.color;
        else
            s.color = base.color;
        s.highlight = c.highlight > 0 && c.highlight <= 16 ? 0xFF000000u | icoRgb(c.highlight) : 0;
        s.theme = {};
        return s;
    }

    struct Field {
        std::u16string instruction;
        bool result = false;
        std::string link;
    };

    std::string hyperlinkTarget(const std::u16string &instruction) {
        auto text = utf8(instruction);
        const auto start = text.find_first_not_of(' ');
        if (start == std::string::npos || text.compare(start, 9, "HYPERLINK") != 0)
            return {};
        bool local = text.find("\\l") != std::string::npos;
        const auto open = text.find('"', start);
        const auto close = open == std::string::npos ? open : text.find('"', open + 1);
        if (close == std::string::npos)
            return {};
        auto target = text.substr(open + 1, close - open - 1);
        if (local)
            target = "#" + target;
        try {
            validateLink(target);
        } catch (const std::invalid_argument &) {
            warn("Some hyperlinks have unsupported targets; their text is kept.");
            return {};
        }
        return target;
    }

    struct Pending {
        Paragraph paragraph;
        Pap pap;
        bool cellEnd = false;
    };

    void build() {
        document.paragraphs.clear();
        document.nextId = 1;
        readSections();
        document.page = sections.back().page;
        bool sectionsDiffer = false;
        for (const auto &s : sections)
            sectionsDiffer |= !(s.page == sections.front().page);

        std::vector<Pending> pending; // paragraphs of the table being read
        std::vector<std::vector<std::vector<std::size_t>>> rows; // row -> cell -> pending index
        std::vector<std::vector<double>> rowEdges;
        std::vector<std::size_t> cell;
        std::vector<std::vector<std::size_t>> rowCells;

        std::vector<Field> fields;
        bool pageBreakNext = false;
        std::size_t section = 0;
        std::uint32_t start = 0;

        // Ends the table being read. Paragraphs of a row that never reached its end mark
        // follow the table as ordinary paragraphs, and the row state is cleared with the rest
        // (its cells hold indices into `pending`).
        auto flushTable = [&] {
            if (!cell.empty())
                rowCells.push_back(std::move(cell)), cell.clear();
            std::vector<std::size_t> unfinished;
            for (const auto &c : rowCells)
                unfinished.insert(unfinished.end(), c.begin(), c.end());
            rowCells.clear();
            if (!unfinished.empty())
                warn("An unfinished table row was kept as ordinary paragraphs after its table.");
            const auto release = [&] {
                for (const auto i : unfinished)
                    document.paragraphs.push_back(std::move(pending[i].paragraph));
                pending.clear();
            };
            if (rows.empty()) {
                release();
                return;
            }
            std::size_t columns = 0;
            for (const auto &r : rows)
                columns = std::max(columns, r.size());
            Table t;
            t.id = document.allocateId();
            t.rows = rows.size();
            t.columns = columns;
            bool ragged = false;
            for (const auto &r : rows)
                ragged |= r.size() != columns;
            if (ragged)
                warn("Rows with different numbers of cells are filled out with empty cells.");
            if (!rowEdges.empty() && rowEdges.front().size() == columns + 1) {
                for (std::size_t c = 0; c < columns; ++c)
                    t.widths.push_back(std::max(1.0, (rowEdges.front()[c + 1] - rowEdges.front()[c]) / 20.0));
            }
            warn("Word table borders, shading and merged cells are approximated.");
            for (std::size_t r = 0; r < rows.size(); ++r) {
                for (std::size_t c = 0; c < columns; ++c) {
                    const TableCell where{t.id, r, c};
                    if (c < rows[r].size() && !rows[r][c].empty()) {
                        for (const auto index : rows[r][c]) {
                            auto p = std::move(pending[index].paragraph);
                            p.cell = where;
                            p.pageBreakBefore = false;
                            p.sectionBreak.reset();
                            document.paragraphs.push_back(std::move(p));
                        }
                    } else {
                        auto p = styledParagraph(document, document.allocateId());
                        p.cell = where;
                        document.paragraphs.push_back(std::move(p));
                    }
                }
            }
            document.tables.push_back(std::move(t));
            rows.clear();
            rowEdges.clear();
            release();
        };

        for (std::uint32_t cp = 0; cp < text.size(); ++cp) {
            const auto ch = text[cp];
            // A section break (0x0C) ends its paragraph where a section ends.
            const bool sectionMark = ch == 0x0C && section + 1 < sections.size() && cp + 1 == sections[section].end;
            if (ch != 0x0D && ch != 0x07 && !sectionMark)
                continue;
            if (document.paragraphs.size() + pending.size() >= maxParagraphs)
                fail("too many paragraphs");
            // A paragraph [start, cp]: its properties come from its mark.
            Pap pap;
            std::uint16_t istd = 0;
            if (const auto *run = runAt(papxRuns, fcs[cp])) {
                const Bytes g{run->grpprl};
                if (g.size() >= 2) {
                    istd = g.u16(0);
                    pap = papOfStyle(istd);
                    pap.hasLeft = pap.hasFirst = false;
                    applyPap(pap, g, 2, g.size());
                    resolveHugePapx(pap, g);
                } else {
                    pap = papOfStyle(0);
                }
            } else {
                pap = papOfStyle(0);
            }
            if (pap.depth > 1) {
                warn("Nested tables are flattened into their outer cell.");
                if (pap.innerRowEnd) { // an inner row's end mark: no content
                    start = cp + 1;
                    continue;
                }
            }
            const bool inTable = pap.inTable || pap.depth >= 1;
            if (inTable && pap.rowEnd && pap.depth <= 1) {
                // The row's end mark carries the row; its own text is empty.
                if (!cell.empty())
                    rowCells.push_back(std::move(cell)), cell.clear();
                rows.push_back(std::move(rowCells));
                rowCells.clear();
                rowEdges.push_back(pap.cellEdges);
                start = cp + 1;
                continue;
            }
            if (!inTable)
                flushTable();

            std::vector<Paragraph> made = makeParagraphs(start, cp, pap, istd, fields, pageBreakNext);
            start = cp + 1;
            const bool sectionEnd = section < sections.size() && cp + 1 >= sections[section].end;
            if (sectionEnd) {
                if (section + 1 < sections.size() && !inTable && !made.empty()) {
                    made.back().sectionBreak = SectionBreak{sections[section].page, sections[section + 1].continuous};
                    made.back().sectionBreak->page.setBands(PageStyle{});
                    if (sectionsDiffer)
                        warn("Each section keeps its page size, margins and columns; per-section "
                             "headers and footers are not imported.");
                }
                ++section;
            }
            if (inTable) {
                for (auto &p : made) {
                    pending.push_back({std::move(p), pap, false});
                    cell.push_back(pending.size() - 1);
                }
                if (ch == 0x07 && pap.depth <= 1) {
                    rowCells.push_back(std::move(cell));
                    cell.clear();
                }
            } else {
                for (auto &p : made)
                    document.paragraphs.push_back(std::move(p));
            }
        }
        flushTable();
        if (document.paragraphs.empty() || document.paragraphs.back().cell)
            document.paragraphs.push_back(styledParagraph(document, document.allocateId()));
        if (pageBreakNext)
            warn("A page break at the end of the document was omitted.");
        // The last paragraph never ends a section.
        auto &last = document.paragraphs.edit(document.paragraphs.size() - 1);
        last.sectionBreak.reset();
    }

    void resolveHugePapx(Pap &pap, const Bytes &g) {
        eachSprm(g, 2, g.size(), [&](std::uint16_t sprm, std::size_t at) {
            if (sprm != 0x6646)
                return;
            const auto offset = g.u32(at);
            const auto cb = dt.u16(offset);
            applyPap(pap, dt, offset + 2, offset + 2 + cb);
        });
    }

    std::vector<Paragraph> makeParagraphs(std::uint32_t begin, std::uint32_t mark, const Pap &pap, std::uint16_t istd,
                                          std::vector<Field> &fields, bool &pageBreakNext) {
        const auto styleId = styleIdFor(istd);
        const auto base = styledParagraph(document, 0, styleId);
        auto paragraph = base;
        // Paragraph formatting: Word's values, kept as direct where they differ from the style.
        Pap effective = pap;
        std::optional<std::pair<std::uint64_t, Level>> listLevel;
        if (pap.lfo && pap.lfo <= overrides.size()) {
            const auto lsid = overrides[pap.lfo - 1];
            for (const auto &list : lists) {
                if (list.id != lsid || list.levels.empty())
                    continue;
                const auto level = std::min<std::size_t>(pap.level, list.levels.size() - 1);
                auto [it, added] = listIds.try_emplace(lsid, 0);
                if (added) {
                    ListDefinition definition;
                    definition.id = document.allocateId();
                    for (std::size_t l = 0; l < list.levels.size() && l < listLevels; ++l)
                        definition.levels[l] = list.levels[l].level;
                    for (std::size_t l = list.levels.size(); l < listLevels; ++l)
                        definition.levels[l] = list.levels.back().level;
                    it->second = definition.id;
                    document.lists.push_back(std::move(definition));
                }
                listLevel = {it->second, list.levels[level]};
                // List indents apply unless the paragraph sets its own.
                Pap fromList = papOfStyle(istd);
                const Bytes g{list.levels[level].papx};
                applyPap(fromList, g, 0, g.size());
                if (!pap.hasLeft)
                    effective.left = fromList.left;
                if (!pap.hasFirst)
                    effective.first = fromList.first;
                break;
            }
        }
        ParagraphFormat format = base;
        format.alignment = pap.jc == 1 ? Alignment::Center
                           : pap.jc == 2 ? Alignment::Right
                           : pap.jc == 3 || pap.jc == 4 ? Alignment::Justify
                                                        : Alignment::Left;
        format.indentLeft = std::clamp(effective.left / 20.0, 0.0, 360.0);
        format.indentRight = std::clamp(effective.right / 20.0, 0.0, 360.0);
        format.indentFirstLine = std::clamp(effective.first / 20.0, -format.indentLeft, 360.0);
        format.spaceBefore = std::clamp(pap.before / 20.0, 0.0, 200.0);
        format.spaceAfter = std::clamp(pap.after / 20.0, 0.0, 200.0);
        if (pap.lineMultiple) {
            format.lineSpacing = std::clamp(pap.line / 240.0, 1.0, 3.0);
        } else {
            // Twips: negative for an exact height, positive for a minimum, 0 for neither.
            if (pap.line)
                format.setLineHeight(pap.line < 0 ? LineRule::Exactly : LineRule::AtLeast,
                                     std::abs(pap.line) / 20.0);
            else
                format.setLineMultiple(1);
        }
        format.keepLines = pap.keep;
        format.keepWithNext = pap.keepNext;
        format.widowControl = pap.widow;
        format.contextualSpacing = pap.contextual;
        format.pageBreakBefore = pap.pageBreakBefore || pageBreakNext;
        pageBreakNext = false;
        format.tabs.clear();
        for (const auto &[position, tbd] : pap.tabs) {
            if (position <= 0 || position > 2880 * 20 || format.tabs.size() >= 64)
                continue;
            if ((tbd & 7) > 2)
                warn("Decimal and bar tab stops are shown as left tab stops.");
            const auto jc = tbd & 7;
            format.tabs.push_back({position / 20.0,
                                   jc == 1   ? TabAlignment::Center
                                   : jc == 2 ? TabAlignment::Right
                                             : TabAlignment::Left,
                                   (tbd >> 3 & 7) ? TabLeader::Dots : TabLeader::None});
            if ((tbd >> 3 & 7) > 1)
                warn("Tab leaders other than dots are shown as dots.");
        }
        if (listLevel) {
            format.list = listLevel->second.numbered ? ListKind::Decimal : ListKind::Bullet;
            format.listId = listLevel->first;
            format.listLevel = static_cast<std::uint8_t>(std::min<std::size_t>(pap.level, listLevels - 1));
        }
        static_cast<ParagraphFormat &>(paragraph) = format;
        paragraph.direct = differingFields(static_cast<const ParagraphFormat &>(base), format);

        const auto paragraphChp = chpOfStyle(istd);
        const CharacterStyle styleCharacter = base.runs.front().style;
        std::vector<Paragraph> result;
        paragraph.runs.clear();
        auto finish = [&](bool breakAfter) {
            if (paragraph.runs.empty())
                paragraph.runs.emplace_back(u"", styleCharacter);
            paragraph.id = document.allocateId();
            result.push_back(std::move(paragraph));
            paragraph = result.back();
            paragraph.runs.clear();
            paragraph.pageBreakBefore = breakAfter;
            paragraph.direct = differingFields(static_cast<const ParagraphFormat &>(base),
                                               static_cast<const ParagraphFormat &>(paragraph));
        };
        auto append = [&](char16_t ch, const CharacterStyle &style, const std::string &link) {
            if (!paragraph.runs.empty() && paragraph.runs.back().style == style &&
                paragraph.runs.back().link == link && !paragraph.runs.back().atom()) {
                paragraph.runs.back().appendText(std::u16string(1, ch));
                return;
            }
            Run run(std::u16string(1, ch), style);
            run.direct = differingFields(styleCharacter, style);
            run.link = link;
            paragraph.runs.push_back(std::move(run));
        };

        const FkpRun *chpx = nullptr;
        std::map<const char *, CharacterStyle> cache;
        CharacterStyle current = styleCharacter;
        for (auto cp = begin; cp < mark; ++cp) {
            const auto ch = text[cp];
            const auto *run = runAt(chpxRuns, fcs[cp]);
            Chp chp = paragraphChp;
            if (run != chpx || cp == begin) {
                chpx = run;
                const char *key = run ? run->grpprl.data() : nullptr;
                if (auto it = cache.find(key); it != cache.end()) {
                    current = it->second;
                } else {
                    if (run) {
                        const Bytes g{run->grpprl};
                        // A character style sits between the paragraph style and direct formatting.
                        Chp probe = paragraphChp;
                        applyChp(probe, g, 0, g.size(), paragraphChp);
                        if (probe.charStyle != 10 && probe.charStyle < styles.size() &&
                            styles[probe.charStyle].kind == 2) {
                            Chp withStyle = paragraphChp;
                            const Bytes sg{styles[probe.charStyle].chpx};
                            applyChp(withStyle, sg, 0, sg.size(), paragraphChp);
                            chp = withStyle;
                            applyChp(chp, g, 0, g.size(), withStyle);
                        } else {
                            chp = probe;
                        }
                    }
                    current = characterStyle(chp, styleCharacter);
                    cache[key] = current;
                    lastChp[key] = chp;
                }
            }
            const Chp &props = lastChp.contains(run ? run->grpprl.data() : nullptr)
                                   ? lastChp[run ? run->grpprl.data() : nullptr]
                                   : paragraphChp;
            // Fields: the instruction is hidden, the result shown.
            if (ch == 0x13) {
                fields.push_back({});
                continue;
            }
            if (ch == 0x14 && !fields.empty()) {
                fields.back().result = true;
                fields.back().link = hyperlinkTarget(fields.back().instruction);
                continue;
            }
            if (ch == 0x15 && !fields.empty()) {
                fields.pop_back();
                continue;
            }
            if (!fields.empty() && !fields.back().result) {
                fields.back().instruction.push_back(ch);
                continue;
            }
            if (props.deleted) {
                warn("Tracked changes are shown as accepted: deleted text is omitted.");
                continue;
            }
            if (props.hidden)
                warn("Hidden text is shown.");
            std::string link;
            for (auto it = fields.rbegin(); it != fields.rend(); ++it)
                if (!it->link.empty()) {
                    link = it->link;
                    break;
                }
            switch (ch) {
            case 0x0C:
                if (paragraph.runs.empty() && result.empty())
                    paragraph.pageBreakBefore = true, paragraph.direct = differingFields(
                        static_cast<const ParagraphFormat &>(base), static_cast<const ParagraphFormat &>(paragraph));
                else if (cp + 1 == mark)
                    pageBreakNext = true;
                else
                    finish(true);
                continue;
            case 0x0B: append(u' ', current, link); continue;
            case 0x09: append(u'\t', current, link); continue;
            case 0x1E: append(u'‑', current, link); continue;
            case 0x1F: continue; // optional hyphen
            case 0x0E: continue; // column break
            default: break;
            }
            if (ch < 0x20) {
                if (ch == 0x01 || ch == 0x08)
                    warn("Pictures and drawn objects are not imported.");
                else if (ch == 0x02 || ch == 0x05)
                    ; // note and comment marks, reported once from the FIB
                else
                    warn("Some Word control characters were omitted.");
                continue;
            }
            append(ch, current, link);
        }
        if (!fields.empty() && !fields.back().result)
            ; // a field continues into the next paragraph
        finish(false);
        return result;
    }
    std::map<const char *, Chp> lastChp;
};
} // namespace

DocImport parseDoc(const std::string &bytes) {
    if (bytes.size() > maxInput)
        throw std::runtime_error("The Word 97-2003 document exceeds the 64 MiB limit.");
    Reader reader;
    const CompoundFile file(bytes);
    reader.readFib(file);
    reader.readPieces();
    reader.readText();
    reader.readFkps(12, false);
    reader.readFkps(13, true);
    reader.readFonts();
    reader.readStyles();
    reader.readLists();
    reader.build();
    try {
        validateDocument(reader.document);
    } catch (const std::invalid_argument &error) {
        fail(error.what());
    }
    return {std::move(reader.document), std::move(reader.warnings)};
}
} // namespace wf
