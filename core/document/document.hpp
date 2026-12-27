#pragma once
#include "core/document/lists.hpp"
#include "core/document/math.hpp"
#include "core/document/styles.hpp"
#include <cmath>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <functional>
#include <iterator>
#include <stdexcept>
#include <type_traits>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace wf {
struct CharacterStyle {
    TextBaseline baseline = TextBaseline::Normal;
    ThemeFont themeFont; // the Word theme font `family` came from; here to fill padding
    std::string family = "Arial";
    double size = 12;
    bool bold = false, italic = false, underline = false;
    UnderlineStyle underlineStyle = UnderlineStyle::Single;
    bool strike = false;
    // Word's all caps and small caps; all caps wins when both are on. The text is kept as
    // typed and only shown in capitals.
    bool caps = false, smallCaps = false;
    // Points added after each character (Word's character spacing); negative condenses.
    double spacing = 0;
    std::uint32_t color = 0xff202631;
    std::uint32_t highlight = 0;
    ThemeColor theme; // the Word theme colour `color` came from, if any
    bool operator==(const CharacterStyle &) const = default;
};
void validateCharacterStyle(const CharacterStyle &);
enum class Alignment { Left, Center, Right, Justify };
enum class ListKind { None, Bullet, Decimal };
enum class ParagraphPreset { Normal, Title, Heading1, Heading2 };
// An optional value kept on the heap, for members that nearly every value leaves empty: it
// takes one pointer when empty instead of the value's size. Copies copy the value; otherwise
// it is used as std::optional is.
template <class T> class HeapOptional {
  public:
    HeapOptional() = default;
    HeapOptional(std::nullopt_t) {}
    HeapOptional(T value) : value_(std::make_unique<T>(std::move(value))) {}
    HeapOptional(const std::optional<T> &value)
        : value_(value ? std::make_unique<T>(*value) : nullptr) {}
    HeapOptional(const HeapOptional &other)
        : value_(other.value_ ? std::make_unique<T>(*other.value_) : nullptr) {}
    HeapOptional(HeapOptional &&) noexcept = default;
    HeapOptional &operator=(const HeapOptional &other) {
        if (this != &other)
            value_ = other.value_ ? std::make_unique<T>(*other.value_) : nullptr;
        return *this;
    }
    HeapOptional &operator=(HeapOptional &&) noexcept = default;
    HeapOptional &operator=(std::nullopt_t) {
        value_.reset();
        return *this;
    }
    bool has_value() const {
        return bool(value_);
    }
    explicit operator bool() const {
        return bool(value_);
    }
    T &operator*() {
        return *value_;
    }
    const T &operator*() const {
        return *value_;
    }
    T *operator->() {
        return value_.get();
    }
    const T *operator->() const {
        return value_.get();
    }
    T &value() {
        if (!value_)
            throw std::bad_optional_access();
        return *value_;
    }
    const T &value() const {
        if (!value_)
            throw std::bad_optional_access();
        return *value_;
    }
    template <class U> T value_or(U &&fallback) const {
        return value_ ? *value_ : static_cast<T>(std::forward<U>(fallback));
    }
    template <class... Args> T &emplace(Args &&...args) {
        value_ = std::make_unique<T>(std::forward<Args>(args)...);
        return *value_;
    }
    void reset() {
        value_.reset();
    }
    std::optional<T> optional() const {
        return value_ ? std::optional<T>(*value_) : std::nullopt;
    }
    friend bool operator==(const HeapOptional &a, const HeapOptional &b) {
        return a.has_value() == b.has_value() && (!a.has_value() || *a == *b);
    }
    friend bool operator==(const HeapOptional &a, std::nullopt_t) {
        return !a.has_value();
    }

  private:
    std::unique_ptr<T> value_;
};
struct ParagraphFormat {
    std::vector<TabStop> tabs;
    Alignment alignment = Alignment::Left;
    ListKind list = ListKind::None;
    double indentLeft = 0, spaceBefore = 0, spaceAfter = 8, lineSpacing = 1.15;
    // Points: the first line starts this far right of indentLeft (negative: a hanging
    // indent, never left of the margin); the right edge sits indentRight inside the margin.
    // For a list paragraph the first-line indent moves the bullet or number.
    double indentFirstLine = 0, indentRight = 0;
    bool pageBreakBefore = false;
    bool keepWithNext = false, keepLines = false, widowControl = false;
    // Word's "Don't add space between paragraphs of the same style": the space before is
    // dropped after a paragraph of the same style, the space after before one.
    bool contextualSpacing = false;
    // A list paragraph's level (0-8) and the document list numbering it (a
    // ListDefinition id; 0 for Wordforge's own list of its kind). Not part of styles.
    std::uint64_t listId = 0;
    std::uint8_t listLevel = 0;
    // With a rule other than Multiple this sets the line height, and lineSpacing is 1.
    LineHeight lineHeight;
    void setLineMultiple(double multiple) {
        lineSpacing = multiple;
        lineHeight = {};
    }
    void setLineHeight(LineRule rule, double points) {
        lineSpacing = 1;
        lineHeight = {rule, static_cast<std::uint16_t>(
                                std::lround(std::clamp(points, 0.05, 1584.0) * 20))};
    }
    bool operator==(const ParagraphFormat &) const = default;
};
void validateParagraphFormat(const ParagraphFormat &);
struct ImageResource {
    std::uint32_t pixelWidth = 0, pixelHeight = 0;
    std::string png;
    bool operator==(const ImageResource &) const = default;
};
// Offset coordinate systems supported by the format contract (points).
enum class ImageHorizontalOrigin { Page, Margin, Column };
enum class ImageVerticalOrigin { Page, Margin, Paragraph };
enum class ImageWrap { None, TopBottom, Square };
struct FloatingImage {
    ImageHorizontalOrigin horizontal = ImageHorizontalOrigin::Column;
    ImageVerticalOrigin vertical = ImageVerticalOrigin::Paragraph;
    double x = 0, y = 0;
    ImageWrap wrap = ImageWrap::None;
    bool behindText = false;
    double distanceTop = 0, distanceBottom = 0, distanceLeft = 0, distanceRight = 0;
    std::uint32_t relativeHeight = 0;
    bool allowOverlap = true, layoutInCell = true, locked = false;
    bool operator==(const FloatingImage &) const = default;
};
struct InlineImage {
    std::uint64_t resourceId = 0;
    double width = 0, height = 0;
    std::string description;
    // Absent: inline. Floating, the atom anchors to its containing paragraph. On the heap,
    // since nearly every picture is inline and every run's content has room for a picture.
    HeapOptional<FloatingImage> floating;
    bool operator==(const InlineImage &) const = default;
};
struct TextContent {
    std::u16string value;
    bool operator==(const TextContent &) const = default;
};
void validateInlineImage(const InlineImage &);
// The superscript mark in the text that a footnote belongs to.
struct NoteReference {
    std::uint64_t id = 0; // a Footnote::id
    bool endnote = false;  // listed at the end of the document, numbered i, ii, iii
    bool operator==(const NoteReference &) const = default;
};
// An equation in the text, kept as its linear form (see math.hpp). `display`: Word's display
// equation, alone on its line and centred; otherwise inline with the text.
struct Equation {
    std::u16string linear;
    bool display = false;
    bool operator==(const Equation &) const = default;
};
// A tracked formatting change of a run: the Revision that made it, and the run's formatting
// before it. Fields the old formatting did not set follow the paragraph's current style.
struct CharacterChange {
    std::uint64_t revision = 0;
    CharacterStyle style;
    CharacterMask direct = 0;
    std::string characterStyle;
    bool operator==(const CharacterChange &) const = default;
};
class Run {
  public:
    Run(std::u16string text = {}, CharacterStyle style = {});
    // no_unique_address: `direct` goes into the unused bytes at the end of `style`, which
    // keeps a run 8 bytes smaller.
    [[no_unique_address]] CharacterStyle style;
    CharacterMask direct = 0; // fields of `style` set directly, not inherited from the styles
    std::string characterStyle; // named character style; empty for none
    // Hyperlink target: a web or mail address ("https://...", "mailto:...") or "#name" for a
    // bookmark in this document; empty for none. Adjacent runs with one target are one link.
    std::string link;
    // Tracked changes: the Revision that inserted or deleted this run (0 for none). Deleted
    // text stays in the document, shown struck through, until the change is accepted.
    std::uint64_t inserted = 0, deleted = 0;
    bool tracked() const {
        return inserted || deleted;
    }
    HeapOptional<CharacterChange> formatChange; // its formatting was changed with tracking on
    const std::u16string &text() const;
    const InlineImage *image() const;
    const NoteReference *note() const;
    const Equation *equation() const;
    // An indivisible object (picture or footnote reference) occupying one U+FFFC.
    bool atom() const;
    static Run fromImage(InlineImage, CharacterStyle = {});
    static Run fromNote(NoteReference, CharacterStyle = {});
    // Throws std::invalid_argument unless the linear form parses.
    static Run fromEquation(Equation, CharacterStyle = {});
    Run slice(std::size_t start, std::size_t end) const;
    void appendText(const std::u16string &);
    bool operator==(const Run &) const = default;

  private:
    friend class Editor;
    void setImage(InlineImage);
    std::variant<TextContent, InlineImage, NoteReference, Equation> content_;
};
void validateImageResource(const ImageResource &);
// Throws unless `target` is a usable link: at most 2048 bytes, no spaces or control
// characters, and http(s), mailto, ftp or file address, or "#" plus a bookmark name.
void validateLink(const std::string &target);
// Whether a link may be opened outside Wordforge (http, https, mailto).
bool externalLink(const std::string &target);
using ImageResources = std::map<std::uint64_t, std::shared_ptr<const ImageResource>>;
struct TableCell {
    std::uint64_t tableId = 0;
    std::size_t row = 0, column = 0;
    bool operator==(const TableCell &) const = default;
};
// A rectangle of cells shown as one. The top-left cell holds the content; the covered
// cells keep their own paragraphs (normally one empty one), shown inside the merged cell.
struct CellMerge {
    std::size_t row = 0, column = 0, rows = 1, columns = 1;
    bool contains(std::size_t r, std::size_t c) const {
        return r >= row && r < row + rows && c >= column && c < column + columns;
    }
    bool operator==(const CellMerge &) const = default;
};
// How a border line is drawn. A double line's width covers both lines and the gap.
enum class BorderStyle : std::uint8_t { Single, Dashed, Dotted, Double };
// The lines around and between a table's cells, unless a cell sets its own. Width 0: no
// borders.
struct TableBorder {
    double width = 0.5; // points, at most 6
    std::uint32_t color = 0xff805a3b; // opaque ARGB
    BorderStyle style = BorderStyle::Single;
    bool operator==(const TableBorder &) const = default;
};
// A cell's four sides, then its two diagonals (top-left to bottom-right, and top-right to
// bottom-left), which only the cell itself sets.
enum class CellSide : std::uint8_t { Top, Right, Bottom, Left, DiagonalDown, DiagonalUp };
// One side of a cell drawn its own way instead of with the table's border (width 0: no
// line), as Word's cell borders are. For a merged cell, set on its top-left cell.
struct CellBorder {
    std::size_t row = 0, column = 0;
    CellSide side = CellSide::Top;
    TableBorder border;
    bool operator==(const CellBorder &) const = default;
};
// A cell's background colour (for a merged cell, set on its top-left cell).
struct CellShading {
    std::size_t row = 0, column = 0;
    std::uint32_t color = 0; // opaque ARGB
    bool operator==(const CellShading &) const = default;
};
struct CellPadding {
    double top = 4, right = 4, bottom = 4, left = 4;
    bool operator==(const CellPadding &) const = default;
};
enum class CellVerticalAlignment : std::uint8_t { Top, Center, Bottom };
enum class RowHeightRule : std::uint8_t { Auto, AtLeast, Exact };
struct RowHeight {
    RowHeightRule rule = RowHeightRule::Auto;
    double points = 0;
    bool operator==(const RowHeight &) const = default;
};
struct CellFormat {
    std::size_t row = 0, column = 0;
    CellPadding padding;
    CellVerticalAlignment alignment = CellVerticalAlignment::Top;
    bool operator==(const CellFormat &) const = default;
};
struct Table {
    std::uint64_t id = 0;
    std::size_t rows = 0, columns = 0;
    // The background of the cell at (row, column), 0 for none.
    std::uint32_t fillAt(std::size_t row, std::size_t column) const;
    // Relative column widths in points (scaled to the text width); empty = equal.
    std::vector<double> widths;
    std::vector<CellMerge> merges;
    TableBorder border;
    // At most one per cell side, in order of row, column and side.
    std::vector<CellBorder> cellBorders;
    std::vector<CellShading> shading;
    // The cell's own border on `side`, if it sets one.
    const TableBorder *ownBorder(std::size_t row, std::size_t column, CellSide) const;
    // The line drawn on `side` of the cell at (row, column) (for a merged cell, its top-left
    // cell): of the cell's border there and its neighbour's on the shared side (each its
    // own, or else the table's), the wider, as in Word.
    TableBorder borderAt(std::size_t row, std::size_t column, CellSide) const;
    // The merge covering (row, column), if any.
    const CellMerge *mergeAt(std::size_t row, std::size_t column) const;
    CellPadding padding;
    double minimumRowHeight = 24; // legacy native minimum; DOCX resolves its own defaults
    std::vector<RowHeight> rowHeights; // empty or one per row
    std::vector<CellFormat> cellFormats; // resolved overrides, at most one per cell
    // Whether a row must stay on one page: an exact height or "don't split".
    bool rowKept(std::size_t row) const {
        return (!rowCantSplit.empty() && rowCantSplit[row]) ||
               (!rowHeights.empty() && rowHeights[row].rule == RowHeightRule::Exact);
    }
    CellPadding paddingAt(std::size_t row, std::size_t column) const;
    CellVerticalAlignment alignmentAt(std::size_t row, std::size_t column) const;
    std::vector<bool> rowCantSplit; // empty means all rows allow splitting
    std::size_t headerRows = 0; // contiguous leading rows
    // The cell that holds this table, for a table inside another one. Its paragraphs come
    // between that cell's own, the last of which always follows it.
    std::optional<TableCell> parent;
    bool operator==(const Table &) const = default;
};
// Smallest column width that leaves a cell 36 pt of text after its 4 pt paddings.
constexpr double minimumColumnWidth = 44;
// Left edges of the columns plus the right edge, fitting `width`; narrow columns are
// widened to the minimum at the expense of the others. Throws if they cannot fit, except in
// a table inside another one, whose columns share whatever its cell has.
std::vector<double> columnEdges(const Table &, double width);
double leastColumnWidth(const Table &, double width);
// Tables may be this many deep, counting the outermost.
constexpr std::size_t maximumTableDepth = 8;
// Text repeated at the top or bottom of every page, in three tab-like positions.
// "{PAGE}" and "{NUMPAGES}" are replaced by the page number and the page count.
struct BandContent;
struct PageBand {
    std::u16string left, center, right;
    // Formatted paragraphs and pictures, as read from Word. They are what is shown and saved;
    // the three texts then only say what they read, for editing as plain text (which replaces
    // them). Shared, as every page of a section has the same.
    std::shared_ptr<const BandContent> content;
    bool empty() const {
        return left.empty() && center.empty() && right.empty() && !content;
    }
    bool operator==(const PageBand &) const;
};
struct PageStyle {
    double width = 595.28, height = 841.89;
    // Distances from the page edges to the text area. Headers and footers sit halfway into
    // the top and bottom margins.
    double marginTop = 56.7, marginBottom = 56.7, marginLeft = 56.7, marginRight = 56.7;
    double contentWidth() const { return width - marginLeft - marginRight; }
    double contentHeight() const { return height - marginTop - marginBottom; }
    void setMargins(double value) { marginTop = marginBottom = marginLeft = marginRight = value; }
    static PageStyle uniform(double width, double height, double margin) {
        PageStyle page{width, height};
        page.setMargins(margin);
        return page;
    }
    bool uniformMargins() const {
        return marginBottom == marginTop && marginLeft == marginTop && marginRight == marginTop;
    }
    // Newspaper-style columns: text fills each column top to bottom, left to right.
    std::size_t columns = 1;
    double columnGap = 36;
    PageBand header, footer;
    PageBand evenHeader, evenFooter;   // used on even pages when differentOddEven
    PageBand firstHeader, firstFooter; // used on the first page when differentFirstPage
    bool differentFirstPage = false;   // Word's "Different first page"
    bool differentOddEven = false;   // Word's "Different odd and even pages" (one for the document)
    // The number of the section's first page, if it does not go on from the section before,
    // and how {PAGE} shows page numbers.
    std::optional<std::uint32_t> firstPageNumber;
    NumberFormat pageNumberFormat = NumberFormat::Decimal;
    // From the page's top edge to its header and from its footer to the bottom edge;
    // negative (Wordforge's default) centres them in the margins.
    double headerDistance = -1, footerDistance = -1;
    // A formatted header or footer taller than its margin moves the text on its page, unless
    // the margin is fixed (a negative margin in Word).
    bool fixedTop = false, fixedBottom = false;
    bool operator==(const PageStyle &) const = default;
    // Copies the header and footer settings (bands and switches) from `from`.
    void setBands(const PageStyle &from);
    // The header (or footer) of a page numbered `number`; `title`: its section's first page.
    const PageBand *band(bool header, bool title, std::size_t number) const;
    // Whether any page shows a header or footer.
    bool anyBand() const {
        return !header.empty() || !footer.empty() ||
               (differentOddEven && (!evenHeader.empty() || !evenFooter.empty())) ||
               (differentFirstPage && (!firstHeader.empty() || !firstFooter.empty()));
    }
};
// The band's text on the page numbered `number` of `count` pages, fields substituted.
std::u16string bandText(const std::u16string &, const std::u16string &number, std::size_t count);
std::u16string bandText(const std::u16string &, const std::u16string &number,
                        const std::u16string &count);
void validatePage(const PageStyle &);
// Ends a section at the end of its paragraph. The section (from the previous break, or the
// document's start) uses `page`'s size, margins, columns and page numbers. Unless it has its
// own headers and footers (`ownBands`), it shows the document's (document.page) and `page`
// leaves them empty. The last section uses document.page.
struct SectionBreak {
    PageStyle page;
    bool continuous = false; // the next section starts on the same page (Word's "continuous")
    bool ownBands = false;
    bool operator==(const SectionBreak &) const = default;
};
// A tracked formatting change of a paragraph: the Revision, and the format before it.
struct ParagraphChange {
    std::uint64_t revision = 0;
    ParagraphFormat format;
    std::string style = "Normal";
    ParagraphMask direct = 0;
    bool operator==(const ParagraphChange &) const = default;
};
struct Paragraph : ParagraphFormat {
    Paragraph(std::uint64_t identifier = 0) : id(identifier) {}
    std::uint64_t id = 0, revision = 0;
    std::string style = "Normal";
    ParagraphMask direct = 0; // ParagraphFormat fields set directly, not inherited from `style`
    std::vector<Run> runs{{u"", {}}};
    std::optional<TableCell> cell;
    // Never in a table cell. On the heap, since nearly every paragraph has none and a long
    // document has hundreds of thousands of paragraphs (520 bytes each inline).
    HeapOptional<SectionBreak> sectionBreak;
    HeapOptional<ParagraphChange> formatChange; // its format was changed with tracking on
    std::u16string text() const;
    std::vector<std::size_t> boundaries() const;
    bool operator==(const Paragraph &) const = default;
};
// A header's or footer's paragraphs and tables. Their formatting is complete, not inherited
// from the document's styles; "{PAGE}" and "{NUMPAGES}" in a run's text stand for the numbers.
// Its tables are its own: they are numbered from 1 and are not in Document::tables.
struct BandContent {
    std::vector<Paragraph> paragraphs;
    std::vector<Table> tables;
    bool operator==(const BandContent &) const = default;
};
// The paragraphs of a document, copy-on-write: copying a list shares the paragraphs (and
// the list itself) until one of the copies changes. Reading (operator[], iteration) never
// copies; edit(i) gives a paragraph that may be changed, cloning it first if it is shared.
// A reference from edit(i) is valid until the list is next copied, resized or edited
// again at another index; never keep one across a copy of the list.
//
// The list is held in shared chunks of about chunkSize paragraphs, so a change to a list
// that shares its paragraphs with another (an undo snapshot) copies one chunk and the
// chunk table, not a pointer for every paragraph of the document.
class ParagraphList {
    using Node = std::shared_ptr<Paragraph>;
    using Chunk = std::vector<Node>;
    struct Tree {
        std::vector<std::shared_ptr<Chunk>> chunks; // never empty ones
        std::vector<std::size_t> starts;            // index of each chunk's first paragraph
        std::size_t size = 0;
        // Chunks before this one hold exactly chunkSize paragraphs each, so paragraph i of
        // them is found by division.
        std::size_t full = 0;
        // Changes with every mutation of this list (unique across lists), so iterators can
        // tell when the chunk they remember may be gone.
        std::uint64_t stamp = nextStamp();
        Tree() = default;
        Tree(const Tree &other)
            : chunks(other.chunks), starts(other.starts), size(other.size), full(other.full) {}
    };
    static std::uint64_t nextStamp() {
        static std::atomic<std::uint64_t> stamps{0};
        return ++stamps;
    }

  public:
    static constexpr std::size_t chunkSize = 256;
    class const_iterator {
      public:
        using iterator_category = std::random_access_iterator_tag;
        using value_type = Paragraph;
        using difference_type = std::ptrdiff_t;
        using reference = const Paragraph &;
        using pointer = const Paragraph *;
        const_iterator() = default;
        const_iterator(const ParagraphList *list, std::size_t index) : list_(list), index_(index) {}
        reference operator*() const {
            // The iterator remembers the chunk it last read, so walking the list finds each
            // chunk once.
            if (index_ - first_ >= count_ || stamp_ != list_->tree_->stamp) {
                const auto [chunk, offset] = list_->locate(index_);
                const auto &nodes = *list_->tree_->chunks[chunk];
                nodes_ = nodes.data();
                first_ = index_ - offset;
                count_ = nodes.size();
                stamp_ = list_->tree_->stamp;
            }
            return *nodes_[index_ - first_];
        }
        pointer operator->() const {
            return &**this;
        }
        reference operator[](difference_type n) const {
            return *(*this + n);
        }
        std::size_t index() const {
            return index_;
        }
        const_iterator &operator++() {
            ++index_;
            return *this;
        }
        const_iterator operator++(int) {
            auto old = *this;
            ++index_;
            return old;
        }
        const_iterator &operator--() {
            --index_;
            return *this;
        }
        const_iterator operator--(int) {
            auto old = *this;
            --index_;
            return old;
        }
        const_iterator &operator+=(difference_type n) {
            index_ = static_cast<std::size_t>(static_cast<difference_type>(index_) + n);
            return *this;
        }
        const_iterator &operator-=(difference_type n) {
            return *this += -n;
        }
        friend const_iterator operator+(const_iterator i, difference_type n) {
            return i += n;
        }
        friend const_iterator operator+(difference_type n, const_iterator i) {
            return i += n;
        }
        friend const_iterator operator-(const_iterator i, difference_type n) {
            return i -= n;
        }
        friend difference_type operator-(const const_iterator &a, const const_iterator &b) {
            return static_cast<difference_type>(a.index_) - static_cast<difference_type>(b.index_);
        }
        friend bool operator==(const const_iterator &a, const const_iterator &b) {
            return a.index_ == b.index_;
        }
        friend auto operator<=>(const const_iterator &a, const const_iterator &b) {
            return a.index_ <=> b.index_;
        }

      private:
        const ParagraphList *list_ = nullptr;
        std::size_t index_ = 0;
        mutable const Node *nodes_ = nullptr;
        mutable std::size_t first_ = 0, count_ = 0;
        mutable std::uint64_t stamp_ = 0;
    };
    using iterator = const_iterator;
    using value_type = Paragraph;
    using size_type = std::size_t;

    ParagraphList() : tree_(std::make_shared<Tree>()) {}
    ParagraphList(std::initializer_list<Paragraph> paragraphs)
        : ParagraphList(paragraphs.begin(), paragraphs.end()) {}
    ParagraphList(std::vector<Paragraph> paragraphs)
        : ParagraphList(std::make_move_iterator(paragraphs.begin()),
                        std::make_move_iterator(paragraphs.end())) {}
    template <std::input_iterator It> ParagraphList(It first, It last) : ParagraphList() {
        for (; first != last; ++first)
            push_back(*first);
    }

    std::size_t size() const {
        return tree_->size;
    }
    bool empty() const {
        return !tree_->size;
    }
    const Paragraph &operator[](std::size_t i) const {
        const auto [chunk, offset] = locate(i);
        return *(*tree_->chunks[chunk])[offset];
    }
    const Paragraph &at(std::size_t i) const {
        if (i >= size())
            throw std::out_of_range("Paragraph index outside the document");
        return (*this)[i];
    }
    const Paragraph &front() const {
        return (*this)[0];
    }
    const Paragraph &back() const {
        return (*this)[size() - 1];
    }
    const_iterator begin() const {
        return {this, 0};
    }
    const_iterator end() const {
        return {this, size()};
    }
    // Paragraph `i`, to be changed.
    Paragraph &edit(std::size_t i) {
        if (i >= size())
            throw std::out_of_range("Paragraph index outside the document");
        const auto [chunk, offset] = locate(i);
        auto &node = (*ownChunk(chunk))[offset];
        if (shared(node))
            node = std::make_shared<Paragraph>(std::as_const(*node));
        return *node;
    }
    // Calls `change` on every paragraph; only those it changes stop being shared.
    template <class Change> void editEach(Change change) {
        for (std::size_t i = 0; i < size(); ++i) {
            auto copy = (*this)[i];
            change(copy);
            if (copy != (*this)[i])
                edit(i) = std::move(copy);
        }
    }

    void reserve(std::size_t) {}
    void clear() {
        tree_ = std::make_shared<Tree>();
    }
    void push_back(Paragraph p) {
        Chunk added{std::make_shared<Paragraph>(std::move(p))};
        splice(size(), 0, std::move(added));
    }
    template <class... Args> Paragraph &emplace_back(Args &&...args) {
        push_back(Paragraph(std::forward<Args>(args)...));
        return edit(size() - 1);
    }
    void pop_back() {
        splice(size() - 1, 1, {});
    }
    const_iterator insert(const_iterator at, Paragraph p) {
        Chunk added{std::make_shared<Paragraph>(std::move(p))};
        splice(at.index(), 0, std::move(added));
        return at;
    }
    template <std::input_iterator It> const_iterator insert(const_iterator at, It first, It last) {
        Chunk added;
        for (; first != last; ++first)
            added.push_back(std::make_shared<Paragraph>(*first));
        splice(at.index(), 0, std::move(added));
        return at;
    }
    const_iterator erase(const_iterator at) {
        return erase(at, at + 1);
    }
    const_iterator erase(const_iterator first, const_iterator last) {
        splice(first.index(), last.index() - first.index(), {});
        return first;
    }

    // Whether paragraph `i` here and paragraph `j` of `other` are one shared object, so
    // they are equal without comparing them.
    bool shares(std::size_t i, const ParagraphList &other, std::size_t j) const {
        return node(i) == other.node(j);
    }
    // The longest run of leading paragraphs, and then of trailing ones (never overlapping
    // the leading run in either list), that this list shares with `other`. Shared chunks
    // are skipped whole, so this costs about one step per chunk.
    std::pair<std::size_t, std::size_t> sharedSpan(const ParagraphList &other) const;
    bool operator==(const ParagraphList &other) const {
        if (tree_ == other.tree_)
            return true;
        if (size() != other.size())
            return false;
        const auto [prefix, suffix] = sharedSpan(other);
        for (std::size_t i = prefix; i < size() - suffix; ++i)
            if (!shares(i, other, i) && (*this)[i] != other[i])
                return false;
        return true;
    }

  private:
    std::shared_ptr<Tree> tree_;
    // The chunk holding paragraph `i` and its place there. Chunks start out full, so the
    // estimate i / chunkSize is usually right or a step away.
    std::pair<std::size_t, std::size_t> locate(std::size_t i) const {
        if (i / chunkSize < tree_->full)
            return {i / chunkSize, i % chunkSize};
        const auto &starts = tree_->starts;
        const auto count = starts.size();
        auto chunk = std::min(i / chunkSize, count - 1);
        for (int step = 0; step < 4; ++step) {
            if (starts[chunk] > i)
                --chunk;
            else if (chunk + 1 < count && starts[chunk + 1] <= i)
                ++chunk;
            else
                return {chunk, i - starts[chunk]};
        }
        chunk = static_cast<std::size_t>(std::upper_bound(starts.begin(), starts.end(), i) -
                                         starts.begin()) - 1;
        return {chunk, i - starts[chunk]};
    }
    const Node &node(std::size_t i) const {
        const auto [chunk, offset] = locate(i);
        return (*tree_->chunks[chunk])[offset];
    }
    // Whether another list shares `part`, so it must be copied before a change. A copy on
    // another thread (such as background pagination's) may have just let it go: the fence
    // orders that copy's last reads before this list's changes.
    template <class Part> static bool shared(const std::shared_ptr<Part> &part) {
        if (part.use_count() > 1)
            return true;
        std::atomic_thread_fence(std::memory_order_acquire);
        return false;
    }
    Tree &ownTree() {
        if (shared(tree_))
            tree_ = std::make_shared<Tree>(*tree_);
        else
            tree_->stamp = nextStamp();
        return *tree_;
    }
    Chunk *ownChunk(std::size_t chunk) {
        auto &held = ownTree().chunks[chunk];
        if (shared(held))
            held = std::make_shared<Chunk>(*held);
        return held.get();
    }
    // Replaces `count` paragraphs from `at` with `added`.
    void splice(std::size_t at, std::size_t count, Chunk added);
    // Recounts the leading full chunks after a change from chunk `changed` on.
    static void countFull(Tree &tree, std::size_t changed);
};struct Position {
    std::size_t paragraph = 0, offset = 0;
    auto operator<=>(const Position &) const = default;
};
enum class Affinity { Before, After };
struct Anchor {
    std::uint64_t paragraphId = 0;
    std::size_t offset = 0;
    Affinity affinity = Affinity::After;
    bool operator==(const Anchor &) const = default;
};
// A named place in the text, or (with `end`) a named range, as Word's bookmarks are. A
// range grows when text is typed at its edges, like a comment's.
struct Bookmark {
    std::uint64_t id = 0;
    std::string name;
    Anchor anchor;              // the place, or the range's start
    std::optional<Anchor> end;  // the range's end; none for a place
    bool operator==(const Bookmark &) const = default;
};
void validateBookmarkName(const std::string &);
// A review comment on a range of text. The range grows when text is typed at its edges
// (start has Before affinity, end After) and collapses to a point when deleted.
struct Comment {
    std::uint64_t id = 0;
    std::string author; // UTF-8
    std::string date;   // ISO 8601 (as Word writes it), or empty
    std::u16string text; // one paragraph of plain text
    Anchor start, end;
    bool operator==(const Comment &) const = default;
};
void validateCommentText(const std::u16string &);
// A Word field: an instruction ("TOC \o \"1-3\" \h", "PAGEREF _Toc1 \h", "PAGE") whose
// result is the document text between `start` and `end`. The result is ordinary text that
// Wordforge shows and edits; the instruction is kept for saving and for updating tables of
// contents. Fields nest (a table of contents holds page references) but never cross.
struct Field {
    std::uint64_t id = 0;
    std::string instruction; // UTF-8, 1-4096 bytes, no control characters
    Anchor start, end;
    bool operator==(const Field &) const = default;
};
void validateFieldInstruction(const std::string &);
// A content control, as Word's (w:sdt): a range of document text that a form fills in. Its
// text is ordinary document text; the control adds a kind, a title, a tag and locks. A check
// box's text is its box character; a drop-down list's is the chosen item's text. Controls
// nest but never cross. `block` controls cover whole paragraphs.
enum class ContentControlKind : std::uint8_t { RichText, PlainText, CheckBox, DropDownList, ComboBox, Date, Other };
struct ContentControlItem {
    std::u16string text;
    std::string value; // UTF-8
    bool operator==(const ContentControlItem &) const = default;
};
struct ContentControl {
    std::uint64_t id = 0;
    ContentControlKind kind = ContentControlKind::RichText;
    bool block = false;
    std::string title, tag;     // UTF-8, at most 256 bytes each, no control characters
    bool lockContents = false;  // the text cannot be edited
    bool lockControl = false;   // the control cannot be deleted
    bool placeholder = false;   // the text is placeholder text, replaced when typing
    bool checked = false;       // CheckBox
    std::vector<ContentControlItem> items; // DropDownList and ComboBox, at most 1000
    std::string dateFormat;     // Date: Word's format string ("M/d/yyyy")
    std::string date;           // Date: the chosen date as ISO 8601 (yyyy-mm-dd), or empty
    // Word's own properties (w:sdtPr) from an imported file, written back with the fields
    // above applied, so that properties Wordforge does not edit are kept. At most 64 KiB.
    std::string wordProperties;
    Anchor start, end;
    bool operator==(const ContentControl &) const = default;
};
void validateContentControl(const ContentControl &);
// A check box's characters, as Word shows them (MS Gothic).
inline constexpr char16_t checkedBox = u'☒', uncheckedBox = u'☐';
// A range that may be edited while the document is protected (Word's w:permStart/w:permEnd).
// `editor` is "everyone" (with `group`), another group, or a person's name.
struct EditableRegion {
    std::uint64_t id = 0;
    std::string editor = "everyone";
    bool group = true;
    Anchor start, end;
    bool operator==(const EditableRegion &) const = default;
};
// Word's editing restrictions (w:documentProtection with enforcement on).
enum class ProtectionMode : std::uint8_t { None, ReadOnly, Comments, TrackedChanges, Forms };
struct Protection {
    ProtectionMode mode = ProtectionMode::None;
    bool formatting = false; // formatting limited to a selection of styles
    bool password = false;   // Word asks for a password to stop it (Wordforge keeps, not checks, it)
    bool operator==(const Protection &) const = default;
};
// Whether `instruction` is a table of contents field (TOC ...).
bool tableOfContentsField(const std::string &instruction);
void validateCommentAuthor(const std::string &);
// DOCX package parts Wordforge does not edit (document properties, theme, settings, font
// table, web settings, custom XML) kept byte for byte from an imported file, so saving to
// DOCX writes them back. This is package-part preservation only: unknown content inside
// the document body is still omitted (with a warning) on import.
struct PreservedPart {
    std::string path, contentType, data; // relationship parts (.rels) have no content type
    bool operator==(const PreservedPart &) const = default;
};
struct PreservedRelationship {
    bool package = false; // from the package root; otherwise from the main document
    std::string type, target; // target: the path of a preserved part
    bool operator==(const PreservedRelationship &) const = default;
};
struct PreservedPackage {
    std::vector<PreservedPart> parts;
    std::vector<PreservedRelationship> relationships;
    bool operator==(const PreservedPackage &) const = default;
};
// Footnote text (one paragraph of plain text), shown at the bottom of the page that holds
// its reference. Footnotes are numbered in the order of their references.
struct Footnote {
    std::uint64_t id = 0;
    std::u16string text;
    bool operator==(const Footnote &) const = default;
};
void validateFootnoteText(const std::u16string &);
// Who made a tracked change and when (ISO 8601, or empty).
struct Revision {
    std::uint64_t id = 0;
    std::string author, date;
    bool operator==(const Revision &) const = default;
};
// How a run looks with its tracked change shown: insertions underlined, deletions struck
// through, both in the change colour.
CharacterStyle shownStyle(const Run &);
constexpr std::size_t maxPreservedBytes = 16 * 1024 * 1024, maxPreservedParts = 256;
void validatePreserved(const PreservedPackage &);
struct Document;
// The page settings of the section holding paragraph `index` (header and footer from
// document.page).
PageStyle sectionPage(const Document &, std::size_t index);
// Whether sections have headers and footers of their own. If so each one's first page is its
// title page; if not, only the document's is.
bool sectionBands(const Document &);
// Which header or footer: of section `section` (counted from 0), for its first page, its
// even pages or the others.
enum class BandKind : std::uint8_t { Default, Even, First };
struct BandPlace {
    std::size_t section = 0;
    bool header = true;
    BandKind kind = BandKind::Default;
    bool operator==(const BandPlace &) const = default;
};
// How a plain header's text looks.
CharacterStyle plainBandStyle(const Document &);
// The page's header (or footer) distance; where it is not set, the one that centres a line of
// `lineHeight` in the margin, which is where a plain header is shown.
double bandDistance(const PageStyle &, bool header, double lineHeight);
// The page settings of a section, with the headers and footers it shows, and its first
// paragraph. They throw if there is no such section.
PageStyle sectionPageAt(const Document &, std::size_t section);
std::size_t sectionStart(const Document &, std::size_t section);
// A document holding one header's or footer's paragraphs (a blank line if it is empty), to be
// edited like any other; Editor::setBand puts it back. Page numbers stand in it as "{PAGE}"
// and "{NUMPAGES}".
Document bandDraft(const Document &, const BandPlace &);
// The draft as a header's content; null when it is blank. Throws if it holds what headers
// cannot (lists).
std::shared_ptr<const BandContent> bandContent(const Document &draft);
// The content as a document of its own, for code that works on documents (tables, layout).
Document bandDocument(const BandContent &);
// Numbers the tables from 1, in their order, and the cells that name them.
void numberBandTables(BandContent &);
// `offset`, moved out of a page-number field it falls inside: to the field's end
// (direction > 0), its start (< 0) or the nearer one (0).
std::size_t outsideBandField(const std::u16string &text, std::size_t offset, int direction);
// The length of the page-number field that ends (or starts) at `offset`; 0 for none.
std::size_t bandFieldBefore(const std::u16string &text, std::size_t offset);
std::size_t bandFieldAfter(const std::u16string &text, std::size_t offset);
// Calls `use` with each header and footer of the document and its sections.
void forEachBand(const Document &, const std::function<void(const PageBand &)> &use);
// Opaque immutable provenance, constructed by validated DOCX import.
struct DocxSource;
struct Document {
    std::shared_ptr<const DocxSource> docxSource; // retained source for warning-bearing imports
    ParagraphList paragraphs{Paragraph{1}};
    std::shared_ptr<const PreservedPackage> preserved; // set by DOCX import
    std::vector<Bookmark> bookmarks;
    ImageResources images;
    std::vector<Table> tables;
    std::vector<Footnote> footnotes; // each referenced exactly once in the text
    std::vector<Field> fields;
    std::vector<ContentControl> controls;
    std::vector<EditableRegion> editableRegions;
    Protection protection;           // enforced editing restrictions
    std::vector<Comment> comments;
    std::vector<Revision> revisions; // each used by a run or a paragraph
    ListDefinitions lists;           // numbering that list paragraphs may refer to
    const ListDefinition *list(std::uint64_t id) const;
    bool trackChanges = false;       // record edits as tracked changes
    StyleSheet styles = builtinStyles();
    PageStyle page;
    std::uint64_t revision = 0, nextId = 2;
    std::u16string text() const;
    std::uint64_t allocateId();
    Anchor anchorAt(Position, Affinity = Affinity::After) const;
    std::optional<Position> resolve(const Anchor &) const;
    // Positions of every anchor (bookmarks with their ends, then each comment's start and
    // end, then each field's).
    std::vector<Position> bookmarkPositions() const;
    // Like bookmarkPositions(), but only anchors in paragraphs first..last (inclusive) are
    // resolved and checked; every other anchor gets the paragraph index npos. Its cost
    // follows the anchors and the span, not the document.
    std::vector<Position> anchorPositionsIn(std::size_t first, std::size_t last) const;
    std::vector<Anchor *> anchors();
    std::vector<const Anchor *> anchors() const;
    const CharacterStyle &styleAt(Position) const;
    // The run that typing at `position` continues (the one before it at a boundary).
    const Run &runAt(Position) const;
    void pruneUnusedImages(); // and footnotes and revisions no longer referenced
    const Footnote *footnote(std::uint64_t id) const;
    const Revision *findRevision(std::uint64_t id) const;
};
// What a tracked formatting change did, for people to read ("Bold, 20 pt"); empty when the
// run or paragraph has none.
std::string describeFormatChange(const Run &);
std::string describeFormatChange(const Document &, const Paragraph &);
// Throws unless `document` is consistent. `validated`, when given, is a document that
// already passed; paragraphs `document` still shares with it skip their own checks, and
// the checks that join them with the rest (identifiers, references, tables, anchors)
// look at them only when what changed could affect them, so an edit costs about its own
// size plus the number of non-paragraph parts, not the document's length.
void validateDocument(const Document &, const Document *validated = nullptr);
// Effective formatting of a paragraph style after following its based-on chain.
struct ResolvedStyle {
    ParagraphFormat paragraph;
    CharacterStyle character;
};
ResolvedStyle resolveStyle(const StyleSheet &, const std::string &id);
void validateStyles(const StyleSheet &);
// For content whose formatting was stored fully resolved (older files, DOCX, generated
// documents): unknown styles become Normal and every value that differs from the style is
// marked as set directly. Values equal to the style's become inherited.
void adoptStyles(Document &);
// A new empty paragraph carrying the resolved formatting of `style`, with nothing direct.
Paragraph styledParagraph(const Document &, std::uint64_t id, const std::string &style = "Normal");
std::string presetStyleId(ParagraphPreset);
std::optional<ParagraphPreset> presetFor(const std::string &styleId);
void validateTables(const Document &);
const Table *findTable(const Document &, std::uint64_t id);
// The cell of table `id` that holds the paragraph, directly or in a table inside it.
std::optional<TableCell> cellWithin(const Document &, const Paragraph &, std::uint64_t id);
// The width table `id` is laid out in, where the text column is `width` wide.
double tableWidth(const Document &, std::uint64_t id, double width);
struct Selection {
    Position anchor, focus;
};
std::pair<std::size_t, std::size_t> selectedParagraphs(Selection);
// Counts for the word-count display. Paragraphs are non-empty lines; characters are
// user-perceived characters (graphemes), so an emoji or accented letter counts once.
struct TextCount {
    std::size_t words = 0, characters = 0, charactersWithoutSpaces = 0, paragraphs = 0;
    bool operator==(const TextCount &) const = default;
};
TextCount countText(const std::u16string &);
// countText(document.text()), kept up to date across edits: each call recounts only the
// paragraphs no longer shared with the document of the previous call. Counts add up
// paragraph by paragraph because a paragraph break always ends a word and is not counted.
class DocumentCounter {
  public:
    const TextCount &count(const Document &);
    // How many paragraphs the next count of this document would read.
    std::size_t uncounted(const Document &) const;

  private:
    ParagraphList previous_;
    std::vector<TextCount> counts_; // one per paragraph of previous_
    TextCount total_;
};
std::string utf8(const std::u16string &);
std::u16string utf16(const std::string &);
std::size_t previousGrapheme(const std::u16string &, std::size_t);
std::size_t nextGrapheme(const std::u16string &, std::size_t);
std::vector<std::size_t> graphemeBoundaries(const std::u16string &);
std::size_t previousGrapheme(const Paragraph &, std::size_t);
std::size_t nextGrapheme(const Paragraph &, std::size_t);
struct ChangeSet {
    std::uint64_t beforeRevision = 0, afterRevision = 0;
    std::vector<std::uint64_t> inserted, removed, changed;
    bool pageChanged = false;
    bool orderChanged = false;
    bool bookmarksChanged = false;
    bool resourcesChanged = false;
    bool tablesChanged = false;
    bool notesChanged = false; // footnote texts, additions or removals
    bool commentsChanged = false;
    bool fieldsChanged = false;
    bool controlsChanged = false; // content controls, editable regions or protection
    bool revisionsChanged = false; // the revision list or the track-changes switch
};

// A document pruned of unreferenced images, notes and revisions and then validated, so an
// editor can adopt it without validating it again. Its paragraphs get one fresh revision,
// which no editor has given and no other validated document has (their revisions came
// from elsewhere, so layout and other caches keyed by them must not take them for
// paragraphs they have seen). Preparing one is linear in the document and touches nothing
// shared, so it can run on any thread.
class ValidatedDocument {
  public:
    explicit ValidatedDocument(Document);
    const Document &document() const {
        return document_;
    }

  private:
    Document document_;
    friend class Editor;
};
class Editor {
  public:
    Document document;
    Selection selection;
    CharacterStyle typingStyle;
    void replace(const std::u16string &);
    void eraseBackward();
    void eraseForward();
    void format(const std::function<void(CharacterStyle &)> &);
    void align(Alignment);
    void formatParagraph(const std::function<void(ParagraphFormat &)> &);
    void applyPreset(ParagraphPreset);
    // Gives the selected paragraphs `style`, clearing their direct formatting.
    void applyStyle(const std::string &style);
    // Redefines the caret paragraph's style from its current formatting (paragraph and the
    // character formatting at the caret); every paragraph using or inheriting from the
    // style follows, except for properties they set directly.
    void updateStyleFromSelection();
    // Defines a new paragraph style named `name` from the caret paragraph (based on its
    // current style) and gives it to the selected paragraphs without changing how they
    // look. Returns the new style's identifier.
    std::string createStyleFromSelection(const std::string &name);
    // Gives the selected text the character style `id` (empty: none), clearing its direct
    // character formatting. With no selection it sets the typing formatting.
    void applyCharacterStyle(const std::string &id);
    // Makes the selected text a link to `target` (empty: removes links from it). With no
    // selection it inserts `text` (the target itself when empty) as a link at the caret, or,
    // with an empty target, removes the whole link around the caret.
    void setLink(const std::string &target, const std::u16string &text = {});
    // The link at the caret (the selection's start), or empty.
    std::string linkAt() const;
    // The text range of the link around the caret, or nullopt.
    std::optional<Selection> linkRange() const;
    // Defines a character style from the selection's formatting (where the selection ends)
    // relative to its paragraph style, and gives it to the selected text without changing
    // how it looks. Returns the new style's identifier.
    std::string createCharacterStyleFromSelection(const std::string &name);
    // Renames a custom paragraph or character style; built-in styles keep their names.
    void renameStyle(const std::string &id, const std::string &name);
    // Removes a custom style. Its paragraphs (or text, for a character style) take the
    // style it was based on, keeping their direct formatting; styles based on it absorb
    // its properties so they look the same.
    void deleteStyle(const std::string &id);
    // Removes direct character formatting from the selection (or the typing style).
    void clearCharacterFormatting();
    void insertParagraphBreak();
    void insertPageBreak();
    // Size, margins and columns go to the caret's section; header, footer and first-page
    // settings to the whole document.
    void setPage(PageStyle);
    // The caret's section's page (with the document's header and footer).
    PageStyle sectionPage() const;
    // Gives the section holding the cursor its own headers and footers, or all sections its.
    void setBandsPerSection(bool own);
    // Replaces a header or footer with the edited `draft` (see bandDraft), for every section
    // sharing it. `lineHeight` is a plain header line's, which keeps a header that was plain
    // where it was (see bandDistance). Undoable.
    void setBand(const BandPlace &, const Document &draft, double lineHeight);
    // Ends the caret's section at the caret: the paragraph splits there and the next section
    // starts with the second part. Both sections keep the current page settings.
    void insertSectionBreak(bool continuous);
    // Joins the caret's section with the next one, which keeps its settings. False if the
    // caret is in the last section.
    bool removeSectionBreak();
    bool undo();
    bool redo();
    void reset(Document);
    void reset(ValidatedDocument);
    ChangeSet transact(const std::function<void(Editor &)> &);
    std::uint64_t addBookmark(const std::string &, Affinity = Affinity::After);
    void removeBookmark(std::uint64_t);
    bool goToBookmark(std::uint64_t);
    std::uint64_t insertImage(std::shared_ptr<const ImageResource>, double width, double height,
                              const std::string &description = {});
    std::optional<InlineImage> selectedImage() const;
    // Inserts an equation at the caret, replacing the selection.
    void insertEquation(const Equation &);
    // The selected equation, or the one next to the caret.
    std::optional<Equation> selectedEquation() const;
    // Replaces the selected equation (or the one next to the caret). Undoable.
    void setEquation(const Equation &);
    // Content controls. Inserting wraps the selection (or, when empty, a placeholder) in a new
    // control of `kind`; a check box gets its box. Returns the control's id. Undoable.
    std::uint64_t insertContentControl(ContentControlKind, bool block = false);
    // The innermost control holding the caret (or the selection), if any.
    const ContentControl *contentControlAt() const;
    std::optional<Selection> contentControlRange(std::uint64_t id) const;
    // Changes a control's title, tag, locks, items and date format (not its text or kind).
    void setContentControlProperties(const ContentControl &);
    // Ticks or clears a check box, choosing its box character. Undoable.
    void setContentControlChecked(std::uint64_t id, bool checked);
    // Shows item `index` of a drop-down list or combo box as its text. Undoable.
    void chooseContentControlItem(std::uint64_t id, std::size_t index);
    // Sets a date control's date (ISO yyyy-mm-dd) and its shown text. Undoable.
    void setContentControlDate(std::uint64_t id, const std::string &date, const std::u16string &text);
    // Removes the control, keeping its text. Undoable.
    void removeContentControl(std::uint64_t id);
    // Whether the text in [start, end] may change: the document's protection allows it (only
    // inside editable regions when read-only, only inside controls when filling in forms; not
    // at all for comments or tracked-changes protection) and no control's locks forbid it.
    bool editable(Position start, Position end) const;
    bool selectionEditable() const;
    // Whether formatting, styles, tables and other structure may change at the selection.
    bool structureEditable() const;
    // Whether a control's value (its check box, chosen item or date) may be set: its text is
    // not locked, no control around it forbids the change, and the protection allows filling
    // it in.
    bool fillable(std::uint64_t id) const;
    // Changes the editing restrictions. A restriction with a password cannot be changed.
    // Undoable.
    void setProtection(Protection);
    // Lets everyone edit the selection while the document is read only; returns the region's
    // id. Removing a region keeps its text. Undoable.
    std::uint64_t addEditableRegion();
    void removeEditableRegion(std::uint64_t id);
    // Inserts a footnote reference at the caret (replacing the selection) with `text`.
    std::uint64_t insertFootnote(const std::u16string &text, bool endnote = false);
    // A table of contents at the caret, in new paragraphs: one per Title, Heading 1 and
    // Heading 2 paragraph ("text<TAB>page", Heading 2 entries indented), inside a TOC field.
    // `pageOf` gives the 1-based page of a paragraph index; without it no pages are shown.
    // Returns the field id.
    using PageOf = std::function<std::size_t(std::size_t paragraph)>;
    std::uint64_t insertTableOfContents(const PageOf &pageOf = {});
    // Rebuilds every table of contents from the current headings. False if there is none.
    bool updateTablesOfContents(const PageOf &pageOf = {});
    // The footnote whose reference is next to the caret or selected, if any.
    std::optional<std::uint64_t> selectedFootnote() const;
    void setFootnoteText(std::uint64_t id, const std::u16string &text);
    // Comments the selection (or the caret position when nothing is selected).
    std::uint64_t addComment(const std::u16string &text, const std::string &author,
                             const std::string &date);
    void setCommentText(std::uint64_t id, const std::u16string &text);
    void deleteComment(std::uint64_t id);
    // The current text range of a comment.
    std::optional<Selection> commentRange(std::uint64_t id) const;
    // Tracked changes. While document.trackChanges is set, typing and deleting text are
    // recorded under `reviewer` and `reviewDate` (set by the application) instead of being
    // applied: deleted text stays, marked, until accepted. Formatting is applied, and the
    // formatting before it kept until accepted. Paragraph breaks, pictures, footnotes and
    // table structure are not tracked.
    std::string reviewer = "Author", reviewDate;
    void setTrackChanges(bool);
    // Accept or reject the tracked changes in the selection, or the change at the caret.
    // Returns false when there is none.
    bool acceptChanges();
    bool rejectChanges();
    void acceptAllChanges();
    void rejectAllChanges();
    // Selects the next tracked change after the caret, wrapping; false when there is none.
    // A paragraph's formatting change comes after the changes in its text and selects all
    // of the paragraph.
    bool nextChange();
    // The tracked change the caret is in (in the text, else of the paragraph's format), or
    // whether the selection holds one.
    std::optional<Selection> changeAtCaret() const;
    bool selectionHasChanges() const;
    void resizeImage(double width, double height);
    void replaceImage(ImageResource);
    // Sets placement of the selected image; nullopt returns it to inline. Undoable.
    void setImagePlacement(std::optional<FloatingImage>);
    std::optional<TableCell> selectedCell() const;
    void insertTable(std::size_t rows, std::size_t columns);
    void tableRow(bool insert, bool before = false);
    void tableColumn(bool insert, bool before = false);
    void removeTable();
    bool nextCell(bool backward = false);
    // Merge the cells spanned by the selection (two different cells of one table).
    void mergeCells();
    // Undo the merge holding the caret.
    void splitCell();
    // Set the caret column's width in points; the others shrink or grow to fit the page.
    void setColumnWidth(double points);
    void setCellPadding(CellPadding);
    void setCellPaddingSide(CellSide, double points);
    void setCellVerticalAlignment(CellVerticalAlignment);
    void setRowHeight(RowHeight);
    void setRowAllowSplit(bool);
    void setTableHeaderRows(std::size_t);
    void distributeColumns();
    // Borders of the caret's table.
    void setTableBorder(TableBorder);
    // Fills the selected cells (or the caret's cell) with `color`; 0 removes the fill.
    void shadeCells(std::uint32_t color);
    // Formatted clipboard support. copySelection returns the selected text runs with
    // their paragraph formatting (no table membership or pictures). insertFragment
    // replaces the selection with such paragraphs as one undoable step; the first
    // paragraph keeps the target paragraph's formatting unless that paragraph was empty.
    std::vector<Paragraph> copySelection() const;
    void insertFragment(const std::vector<Paragraph> &);

  private:
    struct State {
        Document document;
        Selection selection;
        CharacterStyle typingStyle;
    };
    std::vector<std::shared_ptr<const State>> undo_, redo_;
    std::uint64_t serial_ = 0;
    std::uint64_t idHighWater_ = 2;
    bool inTransaction_ = false;
    // When set, text that replace() inserts takes this character style.
    const std::string *forcedCharacterStyle_ = nullptr;
    const std::string *forcedLink_ = nullptr; // the link of pasted text, while pasting
    bool untracked_ = false; // set while tracked-change machinery edits directly
    struct Untracked { // edits are applied directly while this lives
        bool &flag;
        bool saved;
        explicit Untracked(Editor &editor) : flag(editor.untracked_), saved(flag) {
            flag = true;
        }
        Untracked(const Untracked &) = delete;
        Untracked &operator=(const Untracked &) = delete;
        ~Untracked() {
            flag = saved;
        }
    };
    bool recording() const {
        return document.trackChanges && !untracked_;
    }
    // Records what changed in the formatting from `before` to `now`, when tracking.
    void noteFormat(Run &now, const Run &before);
    void noteFormat(Paragraph &now, const Paragraph &before);
    void checkpoint();
    void validate(Selection) const;
    void tracked(const std::function<void(Editor &)> &);
    void trackedReplace(const std::u16string &, Selection);
    Position trackedDelete(Position start, Position end);
    void trackedErase(bool backward);
    std::uint64_t currentRevision();
    // Rewrites the runs of `paragraph` in [from, to) through `change`.
    void markRuns(std::size_t paragraph, std::size_t from, std::size_t to,
                  const std::function<void(Run &)> &change);
    // Drops or rewrites each run piece of [start, end): `decide` returns true to drop it.
    // Returns how much text was dropped from the last paragraph.
    std::size_t resolveRange(Position start, Position end,
                             const std::function<bool(Run &)> &decide);
    bool resolveChanges(bool accept, bool all);
    void replaceRange(const std::u16string &, Selection, const Run *object = nullptr);
    void remapBookmarks(const std::vector<Position> &, Position start, Position end,
                        Position insertedEnd);
    State state() const;
    void restyle();
    void restore(State, bool preserveAllocator = true);
};
} // namespace wf
