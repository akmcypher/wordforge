#pragma once
#include <map>
#include <limits>
#include <array>
#include "core/layout/chunked_vector.hpp"
#include "core/typography/shaper.hpp"
#include <memory>
#include <unordered_map>
namespace wf {
constexpr std::size_t noBox = static_cast<std::size_t>(-1);
// A caret position in a line: a character offset in the paragraph and its x from the
// line's x. Two per character, so it is kept small (8 bytes) for long documents.
struct CaretStop {
    std::uint32_t offset = 0;
    float x = 0;
};
// A list paragraph's label ("1.", a bullet) and its marker as shaped. The lines of one
// measurement share it.
struct LineLabel {
    std::u16string text;
    ShapedLine marker;
    // The same label with the marker's sizes but not its glyphs, for released lines; null
    // when `marker` has no glyphs.
    std::shared_ptr<const LineLabel> released;
};
// One laid-out line. Long documents have hundreds of thousands, so a line keeps only
// numbers inline; a list paragraph's label is shared by its lines.
struct Line {
    std::size_t paragraph = 0, start = 0, end = 0, page = 0;
    std::size_t box = noBox; // index into Layout::cells for table text
    double x = 0, baseline = 0, height = 0;
    ShapedLine shaped;
    double markerX = 0;
    std::vector<CaretStop> caretStops;
    std::shared_ptr<const LineLabel> listLabel; // null outside list paragraphs
    // What the line was measured with, so that LayoutEngine::restore can measure it again:
    // the width, the offset measuring started from and the first footnote and endnote
    // numbers (and listLabel's text).
    double measuredWidth = 0;
    std::uint32_t measuredFrom = 0, firstNote = 1, firstEndnote = 1;
    bool marked = false; // shows the list marker (a list paragraph's first line)
    // Composed without its glyphs (see ComposeLimit::keep): `shaped` and the marker keep
    // their sizes but no runs, and there are no caret stops. Its place on the page, its
    // height and its text range are exact. Drawing, hit testing or a caret in it needs
    // LayoutEngine::restore first.
    bool released = false;
    bool changed = false; // holds a tracked change, or its paragraph's format is one
    // The marker as shaped and its text; empty on lines that show none.
    const ShapedLine &marker() const;
    const std::u16string &markerText() const;
    // The list label the line was measured with; empty outside lists.
    const std::u16string &label() const;
};
struct CellRectangle {
    double x, y, width, height;
    std::size_t page, firstParagraph, lastParagraph;
    std::uint32_t fill = 0; // background, 0 for none
    // The lines on each side and diagonal, indexed by CellSide (top, right, bottom, left,
    // down, up).
    std::array<TableBorder, 6> borders;
    bool clipContent = false; // exact row heights can be shorter than their text
    bool repeatedHeader = false; // linked rendering of a source header cell
};
struct FloatingBox {
    Anchor anchor;
    InlineImage image;
    std::size_t page = 0;
    double x = 0, y = 0;
};
struct UnresolvedImage {
    Anchor anchor;
    std::string reason;
};
// A composition's result. Lines, cells, notes, bands and page settings are kept in shared
// chunks, so a copy of a layout costs a pointer per chunk, and a composition continued from
// a copy (while the original is still shown) shares every chunk it does not change.
struct Layout {
    ChunkedVector<Line> lines;
    ChunkedVector<CellRectangle> cells;
    // Page-local resolved rectangles, in document anchor order. Original offsets stay in image.
    std::vector<FloatingBox> floatingImages;
    std::vector<UnresolvedImage> unresolvedImages;
    // Footnote and endnote lines, and header and footer lines (bands), each sorted by page;
    // not hit-tested. On a page the notes are drawn first.
    ChunkedVector<Line> notes, bands;
    // The cells of tables in headers and footers, in page order. A band line's `box` is its
    // cell's place among those of its page, so that a page's can be reused on their own.
    ChunkedVector<CellRectangle> bandCells;
    // The notes and bands merged in page order, notes first on each page (a copy).
    std::vector<Line> furniture() const;
    // The rule above each page's footnotes: (page, y).
    std::vector<std::pair<std::size_t, double>> noteSeparators;
    std::size_t pageCount = 1, measuredParagraphs = 0;
    // False for a composition stopped early by a ComposeLimit: only the first completePages
    // pages are final (the last page shown may be partly filled, and page counts in headers
    // and footers are provisional). Passing it back to compose() continues from there.
    bool complete = true;
    std::size_t completePages = 1;
    // Steps (paragraphs or table row groups) paginated by this composition; an incremental
    // one skips the unchanged ones before and after an edit.
    std::size_t composedParagraphs = 0;
    // Identifies this result to the engine that made it, for incremental composition.
    std::uint64_t generation = 0;
    // One per page. A page keeps its stamp while an incremental composition reuses it
    // unchanged (even at a new index); recomposed pages get new stamps. Equal stamps mean
    // equal content, so renderers can skip comparing those pages.
    std::vector<std::uint64_t> pageStamps;
    // Which header and footer each page shows: those of section `section` (counted from 0),
    // for its title page or a page numbered `number`. One per page.
    struct PageBands {
        std::uint32_t section = 0;
        bool title = false;
        std::size_t number = 1;
    };
    std::vector<PageBands> pageBands;
    // The header or footer (`header`) page `page` shows.
    BandPlace bandPlace(const Document &, std::size_t page, bool header) const;
    PageStyle page; // the first page's
    // Each page's size, margins and columns (sections can differ); pageCount entries.
    ChunkedVector<PageStyle, 64> pageStyles;
    const PageStyle &pageStyle(std::size_t index) const {
        return index < pageStyles.size() ? pageStyles[index] : page;
    }
    ImageResources images;
    // The table cells on `page`; cells are kept in page order.
    ChunkedVector<CellRectangle>::Range cellsOnPage(std::size_t page) const;
    ChunkedVector<CellRectangle>::Range bandCellsOnPage(std::size_t page) const;
    // The body lines on pages [first, last], found by binary search (lines are in page
    // order).
    ChunkedVector<Line>::Range linesOnPages(std::size_t first, std::size_t last) const;
    // Whether a body line on pages [first, last] was composed without its glyphs.
    bool released(std::size_t first, std::size_t last) const;
    Position hitTest(double x, double y, std::size_t pageIndex) const;
    struct Caret {
        double x, y, height;
        std::size_t page;
    };
    Caret caret(Position) const;
};
// Bounds a composition so that the pages in view can be shown before the rest of a long
// document is paginated. The composition stops at the first paragraph boundary after at
// least `pages` pages are complete and paragraph `through` is composed at which `stop`
// (when given) agrees; for example a time budget.
//
// `keep`, when given, bounds the result's memory: body lines are composed with their
// glyphs and caret stops only on the pages (or in the paragraphs) it keeps, and the rest are
// released (see Line::released). Pagination is the same either way.
struct ComposeLimit {
    std::size_t pages = 0;
    std::function<bool()> stop;
    std::size_t through = 0;
    std::function<bool(std::size_t page, std::size_t paragraph)> keep;
};
class LayoutEngine {
  public:
    // Measured paragraph lines are kept for reuse by later compositions, up to about
    // `measurementBudget` bytes; beyond it the least recently used are dropped (between
    // paragraphs, so a long composition stays within it too). Dropping only costs
    // measuring again. Zero keeps nothing between paragraphs.
    static constexpr std::size_t defaultMeasurementBudget = std::size_t{16} << 20;
    // How many pages beyond its limit a limited composition continues while it can still
    // converge with the previous composition's later pages.
    static constexpr std::size_t convergencePages = 20;
    explicit LayoutEngine(Shaper &shaper, std::size_t measurementBudget = defaultMeasurementBudget)
        : shaper_(shaper), budget_(measurementBudget) {}
    // Approximate bytes of measured lines currently kept.
    std::size_t measurementBytes() const {
        return cacheBytes_;
    }
    // The lines of a header or footer being edited (`draft`, see bandDraft), at its place on
    // page `page` of `shown`: a layout of the draft, whose carets and hits are in the draft.
    Layout layoutBand(const Document &draft, const Layout &shown, std::size_t page, bool header,
                      const PageStyle &section);
    // The height of a plain header's line (see bandDistance).
    double plainBandHeight(const Document &);
    Layout compose(const Document &);
    // The same result as compose(document), recomposed from the earliest paragraph whose
    // pagination inputs changed and reusing `previous` (this engine's latest result) before
    // that point and, where pagination converges again, after it. Any other `previous`
    // gives a full composition. `previous` is consumed either way.
    Layout compose(const Document &, Layout &&previous);
    // As above, stopping early as `limit` allows. Continue an incomplete result by passing
    // it back as `previous`, with this or another limit, until Layout::complete. The
    // complete result equals compose(document). A composition that can still converge with
    // `previous`'s later pages continues up to convergencePages beyond the limit for it to
    // do so, so a complete layout stays complete after a local edit; an edit that moves
    // every later line stops there and leaves the layout incomplete. Documents with floating
    // pictures are always composed in full.
    Layout compose(const Document &, const ComposeLimit &limit);
    Layout compose(const Document &, Layout &&previous, const ComposeLimit &limit);
    // Measures the released body lines on pages [first, last] of `layout` (this engine's
    // latest result for `document`) again, so they equal what a composition without `keep`
    // gives. Returns false, leaving the rest released, when a line no longer matches its
    // paragraph (`layout` was not composed from `document`).
    bool restore(const Document &, Layout &, std::size_t first, std::size_t last);
    // Releases the body lines on pages [first, last] again, as a composition that does not
    // keep them would have.
    static void release(Layout &, std::size_t first, std::size_t last);
    // What a composition derives from the document alone, before laying anything out: each
    // paragraph's pagination inputs and keys, the sections, contextual spacing and list
    // labels, and room for the checkpoints. For a long document this is most of the work
    // of composing its first screen, and preparing it reads only the document (no fonts or
    // engine), so it can run on any thread, as a file is read.
    class Prepared {
      public:
        Prepared();
        Prepared(Prepared &&) noexcept;
        Prepared &operator=(Prepared &&) noexcept;
        ~Prepared();

      private:
        friend class LayoutEngine;
        struct Data;
        std::unique_ptr<Data> data_;
    };
    static Prepared prepare(const Document &);
    // The next composition takes over `prepared` instead of deriving it again, if its
    // document is still the one it was prepared from (the same paragraphs, sections, tables,
    // notes, lists and pictures); otherwise it is dropped. Either way the result is the
    // same as without it.
    void adopt(Prepared &&prepared);
    // Whether a composition took over the inputs last adopted.
    bool tookPrepared() const {
        return tookPrepared_;
    }
    void clear() {
        cache_.clear();
        cacheBytes_ = 0;
        generation_ = 0;
        prepared_ = Prepared{};
    }

  private:
    struct Cached {
        std::uint64_t revision;
        double width;
        std::size_t start = 0;
        double fixedHeight = 0; // the exact or minimum height used, 0 for neither
        std::vector<Line> lines;
        std::u16string label; // the list label it was measured with
        std::size_t firstNote = 1, firstEndnote = 1;
        std::size_t bytes = 0;  // approximate size of `lines`
        std::uint64_t used = 0; // when last measured or reused, for eviction
    };
    struct NoteBlock {
        std::uint64_t id = 0, text = 0; // the note and a hash of its text
        std::size_t number = 0;
        std::vector<Line> lines;
        double height = 0;
    };
    // Pagination state where a paragraph (or a table's row group) starts.
    struct State {
        std::size_t pageIndex = 0, column = 0, notesSoFar = 0, endnotes = 0;
        double y = 0, sectionTop = 0, sectionBottom = 0, notesHeight = 0;
        std::vector<NoteBlock> pageNotes; // footnotes waiting for the bottom of this page
        // Which header the page shows: its section's title page, or one with an even number.
        bool title = true, even = false;
    };
    // A State as a checkpoint keeps it. A long document has a checkpoint per paragraph, so
    // counts are 32 bits (a document's pages, lines and notes stay far below 2^32) and the
    // footnotes waiting for the page, which nearly every paragraph has none of, are on the
    // heap.
    struct SavedState {
        double y = 0, sectionTop = 0, sectionBottom = 0, notesHeight = 0;
        std::uint32_t pageIndex = 0, column : 30 = 0, title : 1 = 0, even : 1 = 0, notesSoFar = 0,
                      endnotes = 0;
        HeapOptional<std::vector<NoteBlock>> pageNotes;
        SavedState() = default;
        SavedState(const State &);
        operator State() const;
    };
    struct Checkpoint {
        SavedState state;
        std::uint32_t lines = 0, cells = 0, notes = 0, separators = 0; // output so far
        bool valid = false; // false inside a table row group
    };
    Layout paginate(const Document &, Layout *previous, const ComposeLimit *limit);
    // A paragraph's lines at `width` from offset `from`, measured or from the cache.
    // `measured` counts the paragraphs measured afresh.
    // `room` limits an exact or minimum line height to the writing area it is placed in; a
    // negative one lays such lines out at the font's own height.
    const std::vector<Line> &measure(const Paragraph &, double width, const std::u16string &label,
                                     std::size_t firstNote, std::size_t firstEndnote,
                                     std::size_t from, std::size_t &measured,
                                     double room = std::numeric_limits<double>::infinity());
    Shaper &shaper_;
    std::unordered_map<std::uint64_t, Cached> cache_;
    std::size_t budget_ = defaultMeasurementBudget, cacheBytes_ = 0;
    std::uint64_t uses_ = 0;
    void forget(std::uint64_t id);
    // A formatted header's or footer's lines and table cells from its top left at (0, 0), and
    // its height. `paragraph` counts from its first one; `box` is an index into `cells`.
    struct BandLines {
        std::vector<Line> lines;
        std::vector<CellRectangle> cells;
        double height = 0;
    };
    BandLines composeBand(const BandContent &, double width, const std::u16string &number,
                          const std::u16string &pages);
    BandLines composeBandTables(const BandContent &, double width, const std::u16string &number,
                                const std::u16string &pages);
    // Heights of the bands in use, kept from one composition to the next.
    std::map<std::pair<std::shared_ptr<const BandContent>, double>, double> bandHeights_;
    // Drops least recently used measurements until at most `target` bytes remain.
    void trimCache(std::size_t target);
    // Retained from the latest composition: each paragraph's pagination key and id, the
    // checkpoints (one per paragraph plus the state after the last), endnote order.
    std::uint64_t generation_ = 0, globalKey_ = 0;
    std::vector<std::uint64_t> keys_, ids_, endnoteIds_;
    std::vector<std::uint64_t> pageBands_; // each page's header and footer key
    std::vector<Checkpoint> checkpoints_;
    // Paragraphs [0, composedUntil_) were composed by the latest composition; an incomplete
    // one stopped at the checkpoint of paragraph composedUntil_.
    std::size_t composedUntil_ = 0;
    // The parts besides paragraphs that the latest composition's keys were made from.
    PageStyle page_;
    std::vector<Table> tables_;
    std::vector<Footnote> footnotes_;
    std::vector<ListDefinition> lists_;
    // Derived from the same inputs and reused while they are unchanged (between the slices
    // of a long document): each paragraph's section, contextual spacing and list label.
    std::vector<PageStyle> sectionPages_;
    std::vector<std::size_t> sectionOf_;
    std::vector<char> dropBefore_, dropAfter_;
    std::vector<std::u16string> labels_;
    // Each paragraph's own pagination inputs, kept for the paragraphs of the latest
    // composition (shared paragraphs are unchanged, so their entries carry over).
    struct Local {
        std::uint64_t key = 0, id = 0, tableId = 0;
        std::uint64_t group = 0;     // style and container, for contextual spacing
        std::uint64_t container = 0; // the body or a table cell, for list numbering
        std::uint64_t listId = 0;
        ListKind list{};
        std::uint8_t listLevel = 0;
        bool sectionBreak = false, cell = false, notes = false, contextual = false;
        bool floating = false; // holds a floating picture
        // The paragraph itself, kept alive by paragraphs_. Indexing the chunked paragraph
        // list is slower than reading a vector, and pagination reads neighbours many times.
        const Paragraph *paragraph = nullptr;
    };
    ParagraphList paragraphs_;
    std::vector<Local> locals_;
    std::size_t floatingLocals_ = 0; // locals_ holding a floating picture
    Prepared prepared_; // adopted for the next composition
    bool tookPrepared_ = false;
    // Installs prepared_ as the latest composition's inputs if it was prepared from
    // `document`; returns whether it did. It is dropped either way.
    bool takePrepared(const Document &, std::vector<Checkpoint> &checkpoints);
    // The parts of preparation shared by prepare() and paginate().
    static Local localOf(const Paragraph &);
    static std::uint64_t globalKeyOf(const Document &);
    static void contextualSpacing(const std::vector<Local> &, std::vector<char> &dropBefore,
                                  std::vector<char> &dropAfter, std::size_t from, std::size_t to);
    static void deriveInputs(const Document &, const std::vector<Local> &,
                             std::vector<PageStyle> &sectionPages,
                             std::vector<std::size_t> &sectionOf, std::vector<char> &dropBefore,
                             std::vector<char> &dropAfter, std::vector<std::u16string> &labels);
    // Pagination keys and ids of paragraphs [from, to); `tables` adds each cell's table key
    // (not needed when no paragraph in the range is in a table).
    static void keysOf(const Document &, const std::vector<Local> &,
                       const std::vector<PageStyle> &sectionPages,
                       const std::vector<std::size_t> &sectionOf,
                       const std::vector<char> &dropBefore, const std::vector<char> &dropAfter,
                       const std::vector<std::u16string> &labels, std::size_t from,
                       std::size_t to, bool tables, std::vector<std::uint64_t> &keys,
                       std::vector<std::uint64_t> &ids);
};
} // namespace wf
