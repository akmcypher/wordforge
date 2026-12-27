#pragma once
#include "core/rendering/page_renderer.hpp"
#include <QAbstractScrollArea>
#include <QDate>
#include <QImage>
#include <QTimer>
#include <atomic>
#include <deque>
#include <exception>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_map>
#include <array>
class QPrinter;
namespace wf {
class PageView : public QAbstractScrollArea {
    Q_OBJECT
  public:
    explicit PageView(QWidget *parent = nullptr);
    ~PageView() override;
    // Pagination slices composed on the background thread so far (for tests).
    std::size_t backgroundSlices() const {
        return backgroundSlices_.load();
    }
    const Document &document() const {
        return editor_.document;
    }
    // Editing a header or footer in place: the caret, typing and formatting go to it until it
    // is closed. `page` counts from 0. False where the document's protection forbids it.
    bool editBand(std::size_t page, bool header);
    void closeBand();
    const BandPlace *editedBand() const {
        return band_ ? &band_->place : nullptr;
    }
    // What the caret is in: the document, or a draft of the header or footer being edited.
    const Document &activeDocument() const {
        return active().document;
    }
    Selection activeSelection() const {
        return active().selection;
    }
    // The caret's place on its page.
    Layout::Caret caret() const {
        return activeLayout().caret(displayCaret_);
    }
    Selection selection() const {
        return editor_.selection;
    }
    const CharacterStyle &typingStyle() const {
        return active().typingStyle;
    }
    const Layout &layout() const {
        return layout_;
    }
    void setDocument(Document);
    // `prepared`, when given, is LayoutEngine::prepare's result for the document, made
    // ahead so the first screen is composed without deriving it.
    void setDocument(ValidatedDocument, LayoutEngine::Prepared prepared = {});
    // What the document's protection allows, for the status bar; empty when unprotected.
    QString protectionSummary() const;
    void insertText(const QString &);
    void format(const std::function<void(CharacterStyle &)> &);
    void align(Alignment);
    void formatParagraph(const std::function<void(ParagraphFormat &)> &);
    void applyPreset(ParagraphPreset);
    void updateStyleFromSelection();
    void applyStyle(const std::string &id);
    // Style management; each reports a refused change through errorOccurred and returns false.
    bool createStyleFromSelection(const QString &name);
    bool createCharacterStyleFromSelection(const QString &name);
    // Empty `id` removes the character style.
    void applyCharacterStyle(const std::string &id);
    bool renameStyle(const std::string &id, const QString &name);
    bool deleteStyle(const std::string &id);
    void clearCharacterFormatting();
    void insertPageBreak();
    void setPage(PageStyle);
    // Applies `page` to the section holding the cursor, with headers and footers of its own or
    // the ones every section shares.
    void setHeaders(PageStyle page, bool perSection);
    void undo();
    void redo();
    void copy();
    void cut();
    void paste();
    void selectAll();
    void setZoom(double);
    double zoom() const {
        return zoom_;
    }
    QString selectedText() const;
    QStringList fontFamilies() const;
    bool findNext(const QString &);
    bool replaceCurrent(const QString &query, const QString &replacement);
    void exportPdf(const QString &);
    // Sets the printer's paper to the document page; call before showing print dialogs.
    void configurePrinter(QPrinter &) const;
    // Prints the committed document (never preedit text), honouring the page range.
    void print(QPrinter &);
    std::uint64_t addBookmark(const QString &);
    void removeBookmark(std::uint64_t);
    bool goToBookmark(std::uint64_t);
    // One-based page navigation; scrolls without changing the caret or selection.
    bool goToPage(std::size_t);
    // Raster preview of a zero-based page, fitted within the pixel bounds.
    QImage pageThumbnail(std::size_t page, QSize bounds);
    bool insertPicture(const QString &);
    bool replacePicture(const QString &);
    bool compressPicture(int dpi);
    bool resizePicture(double width, double height);
    bool setPicturePlacement(std::optional<FloatingImage>);
    std::optional<std::uint64_t> selectedFootnote() const {
        return active().selectedFootnote();
    }
    bool insertFootnote(const std::u16string &text, bool endnote = false);
    std::optional<Equation> selectedEquation() const {
        return active().selectedEquation();
    }
    bool insertEquation(const Equation &);
    bool setEquation(const Equation &);
    bool selectedNoteIsEndnote() const;
    // Content controls and editing restrictions. Filling in a control (its check box, item or
    // date) follows the document's protection; each refused change returns false.
    const ContentControl *contentControlAtCaret() const {
        return active().contentControlAt();
    }
    bool insertContentControl(ContentControlKind);
    bool setContentControlProperties(const ContentControl &);
    bool removeContentControl(std::uint64_t id);
    bool setContentControlChecked(std::uint64_t id, bool checked);
    bool chooseContentControlItem(std::uint64_t id, std::size_t index);
    bool setContentControlDate(std::uint64_t id, QDate);
    bool setProtection(Protection);
    bool addEditableRegion();
    bool removeEditableRegion(std::uint64_t id);
    std::optional<std::uint64_t> editableRegionAtCaret() const;
    // The caret's section's page settings (size, margins, columns, header and footer).
    PageStyle sectionPage() const {
        return editor_.sectionPage();
    }
    bool insertSectionBreak(bool continuous);
    bool removeSectionBreak();
    // A table of contents at the caret, with page numbers from the current layout.
    bool insertTableOfContents();
    bool updateTablesOfContents();
    bool hasTableOfContents() const;
    // Links: `target` on the selection (or `text` inserted at the caret); empty removes.
    bool setLink(const std::string &target, const std::u16string &text = {});
    std::string linkAtCaret() const {
        return active().linkAt();
    }
    std::optional<Selection> linkRange() const {
        return active().linkRange();
    }
    // The link under a document position, or empty.
    // The tracked change at a position, for its tooltip: what, who and when; empty for none.
    QString changeAt(Position) const;
    std::string linkAt(Position) const;
    // Opens a web or mail link in the system's handler, or goes to a "#bookmark".
    bool openLink(const std::string &target);
    bool addComment(const std::u16string &text);
    // Tracked changes, recorded under the user's name.
    bool setTrackChanges(bool on);
    bool acceptChanges();
    bool rejectChanges();
    bool acceptAllChanges();
    bool rejectAllChanges();
    bool nextChange();
    bool selectionHasChanges() const {
        return active().selectionHasChanges();
    }
    bool setCommentText(std::uint64_t id, const std::u16string &text);
    bool deleteComment(std::uint64_t id);
    // The comment whose range holds the caret (the innermost, latest one), if any.
    std::optional<std::uint64_t> commentAtCaret() const;
    void selectRange(Selection);
    bool setFootnoteText(std::uint64_t id, const std::u16string &text);
    std::optional<InlineImage> selectedImage() const {
        return active().selectedImage();
    }
    // Spell checking marks misspelled words with a red wavy underline; right-click
    // offers suggestions. The word being typed is not marked until the caret leaves it.
    void setSpellCheck(bool);
    bool spellCheck() const {
        return spellCheck_;
    }
    const std::vector<std::pair<std::size_t, std::size_t>> &misspellings(std::size_t paragraph) const;
    // Misspellings found are kept per paragraph up to about this many bytes; beyond it the
    // least recently shown are dropped, and checked again if shown again.
    static constexpr std::size_t defaultSpellingBudget = std::size_t{4} << 20;
    void setSpellingBudget(std::size_t bytes) {
        spellingBudget_ = bytes;
    }
    // Whether the latest document set took over layout inputs prepared with it.
    bool tookPreparedLayout() const {
        return tookPreparedLayout_;
    }
    std::size_t spellingBytes() const {
        return spellingBytes_;
    }
    // Replaces [start, end) in a paragraph as one undoable edit (spelling suggestions).
    bool replaceRange(std::size_t paragraph, std::size_t start, std::size_t end, const QString &);
    std::optional<TableCell> selectedCell() const {
        return active().selectedCell();
    }
    bool insertTable(std::size_t rows, std::size_t columns);
    bool tableRow(bool insert, bool before = false);
    bool tableColumn(bool insert, bool before = false);
    bool removeTable();
    bool mergeCells();
    bool splitCell();
    bool setColumnWidth(double points);
    bool distributeColumns();
    bool setTableBorder(TableBorder);
    bool setCellPadding(CellPadding);
    bool setCellVerticalAlignment(CellVerticalAlignment);
    bool setRowHeight(RowHeight);
    // Padding order: top, right, bottom, left. Empty fields retain mixed values.
    bool setCellAndRowProperties(const std::array<std::optional<double>, 4> &,
                                 std::optional<CellVerticalAlignment>, std::optional<RowHeight>,
                                 std::optional<bool> allowSplit = std::nullopt,
                                 std::optional<std::size_t> headerRows = std::nullopt);
    bool shadeCells(std::uint32_t color); // 0 removes the fill
    // Width available for content at the caret: the page body or the table cell,
    // less the paragraph's indent and list marker.
    double writingWidth() const;
  signals:
    void contentChanged();
    void layoutChanged();
    void selectionChanged();
    void zoomChanged(double);
    void errorOccurred(const QString &);
    void editRefused(const QString &); // an edit the document's protection does not allow
    void editLinkRequested(); // the context menu's "Edit link…"
    void viewportRasterized();

  protected:
    void paintEvent(QPaintEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    void keyPressEvent(QKeyEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseDoubleClickEvent(QMouseEvent *) override;
    void inputMethodEvent(QInputMethodEvent *) override;
    QVariant inputMethodQuery(Qt::InputMethodQuery) const override;
    void focusInEvent(QFocusEvent *) override;
    void focusOutEvent(QFocusEvent *) override;
    void wheelEvent(QWheelEvent *) override;
    void contextMenuEvent(QContextMenuEvent *) override;
    bool focusNextPrevChild(bool) override {
        return false;
    }

  private:
    // What an edit touches, for the document's protection: text in a range, comments, the
    // undo history, accepting or rejecting changes, or anything else (formatting, tables,
    // styles). Document: settings of the whole document, which do not depend on the caret.
    enum class Edit { Structure, Text, Comment, History, Review, Fill, Protection, Document };
    Editor editor_;
    // The header or footer being edited: an editor of a draft of it, which every change is
    // copied from into the document, and the draft's lines on page `page`. The document's
    // undo history covers it; the draft's own is not used.
    struct BandEdit {
        BandPlace place;
        std::size_t page = 0;
        Editor editor;
        Layout layout;
    };
    std::optional<BandEdit> band_;
    bool committingBand_ = false;
    const Editor &active() const {
        return band_ ? band_->editor : editor_;
    }
    const Layout &activeLayout() const {
        return band_ ? band_->layout : layout_;
    }
    void layOutBand();
    // Reads the draft from the document again, after an undo; closes it if its page is gone.
    void reloadBand();
    // Finds a page showing the band being edited; false if there is none.
    bool placeBand();
    bool changeBand(const std::function<void(Editor &)> &);
    // Changes the header or footer being edited, or the document.
    bool edit(const std::function<void(Editor &)> &, Edit = Edit::Structure,
              std::optional<Selection> range = std::nullopt);
    // Where the header ends and the text begins on a page (or the text ends and the footer
    // begins), from the page's top.
    double bandEdge(std::size_t page, bool header) const;
    // The header (true) or footer (false) area at a point; nullopt for the text.
    std::optional<bool> bandAt(QPointF, std::size_t &page) const;
    void paintBandFrame(QPainter &);
    // While background pagination runs, its thread alone uses the shaper and the engine.
    // Everything else reaches them through shaper() and engine(), which stop it first.
    Shaper shaper_;
    LayoutEngine engine_;
    Shaper &shaper() {
        stopBackground();
        return shaper_;
    }
    LayoutEngine &engine() {
        stopBackground();
        return engine_;
    }
    PageRenderer renderer_;
    Layout layout_;
    QTimer blink_;
    // Starts composing the rest of a long document, after the pages in view (see
    // ComposeLimit), on a background thread. It continues a copy of the shown layout (which
    // shares its unchanged chunks) for a copy of the document, and hands each slice back.
    QTimer pagination_;
    struct Background {
        std::thread thread;
        std::atomic<bool> cancel{false};
        std::mutex mutex; // guards the members below
        std::optional<Layout> slice; // the latest slice not yet taken
        std::optional<Layout> last;  // the engine's latest result, once the thread ends
        std::exception_ptr error;
        bool finished = false;
    };
    std::unique_ptr<Background> background_;
    // Identifies the current background run; slices of an earlier run are ignored.
    std::uint64_t backgroundRun_ = 0, backgroundRevision_ = 0;
    std::atomic<std::size_t> backgroundSlices_{0};
    bool caretVisible_ = true;
    double zoom_ = 1;
    QString preedit_;
    Position displayCaret_;
    QImage buffer_;
    QImage selectionBuffer_;
    bool spellCheck_ = true;
    struct SpellingCache {
        std::uint64_t revision = 0, generation = 0;
        std::vector<std::pair<std::size_t, std::size_t>> ranges;
        std::size_t bytes = 0;  // approximate, with the map's own node
        std::uint64_t used = 0; // when last shown, for eviction
    };
    mutable std::unordered_map<std::uint64_t, SpellingCache> spelling_;
    mutable std::size_t spellingBytes_ = 0;
    bool tookPreparedLayout_ = false;
    mutable std::uint64_t spellingUses_ = 0;
    std::size_t spellingBudget_ = defaultSpellingBudget;
    // Drops the least recently shown misspellings, except paragraph `keep`'s, until at most
    // three quarters of the budget remain.
    void trimSpelling(std::uint64_t keep) const;
    void paintSpelling(QPainter &);
    bool sceneDirty_ = true, selectionDirty_ = true;
    QRect caretRectangle() const;
    void invalidateScene();
    bool change(const std::function<void(Editor &)> &, Edit = Edit::Structure,
                std::optional<Selection> range = std::nullopt);
    bool allowed(Edit, std::optional<Selection> range) const;
    // The text Backspace (or Delete) removes from a collapsed caret.
    Selection eraseRange(bool backward) const;
    void refresh(bool content = true);
    void present(bool content);
    // What a composition must reach before showing: the pages in view (`pages`, or as
    // the current layout places them) and the selection's paragraphs of `editor`.
    ComposeLimit viewLimit(const Editor &editor, std::size_t pages = 0) const;
    void continuePagination();
    // Takes the slices the background thread handed back for run `run`.
    void takeBackgroundSlice(std::uint64_t run);
    // Stops background pagination and continues from its latest result (for the same
    // document as the shown layout), so the engine's latest result is the shown layout.
    void stopBackground();
    // Shows a layout continued from the shown one by pagination.
    void showContinued(Layout &&);
    // Which lines compositions keep with their glyphs: those on the pages in view (as the
    // current layout places them, or the first `pages` pages) and two either side, and
    // those of the selection's paragraphs. The rest are released (see ComposeLimit::keep).
    std::function<bool(std::size_t, std::size_t)> keepInView(const Editor &,
                                                             std::size_t pages = 0) const;
    // Measures released lines on pages [first, last] again, before they are drawn or the
    // caret or a click uses them. Pages restored this way are released again, oldest first,
    // beyond restoredLimit (unless in view).
    void restorePages(std::size_t first, std::size_t last);
    // The document's complete layout for printing and exporting: the shown one when it is
    // complete and has no input-method text, otherwise a full composition into `composed`
    // that keeps no glyphs. Either way, pages with released lines must be restored to be
    // drawn.
    Layout &committedLayout(Layout &composed);
    void restoreSelection();
    std::deque<std::size_t> restored_;
    static constexpr std::size_t restoredLimit = 48;
    // What is in view: the first page shown, the widest page's width and each shown page's
    // stamp. Equal before and after a pagination slice means the view need not repaint;
    // empty when that cannot be known (a page without a stamp).
    std::vector<std::uint64_t> pagesInView() const;
    // Composes as far as the selection when it moved past an incomplete layout.
    void composeThroughSelection();
    void updateScrollbars();
    void revealCaret();
    void moveCaret(Position, bool extend);
    Position positionAt(QPointF) const;
    double scale() const;
    // Screen position of a page's top-left corner. Pages differ in size between sections;
    // each is centred on the widest.
    double pageLeft(std::size_t page) const;
    double pageTop(std::size_t) const;
    std::size_t pageAtY(double viewportY) const; // the page under (or nearest) a height
    double pageOffset(std::size_t page) const;   // sum of the heights of earlier pages, in pt
    // pageOffset for each page of layout_ (plus the end), rebuilt when the layout changes.
    mutable std::vector<double> pageOffsets_;
    mutable std::uint64_t pageOffsetsGeneration_ = 0;
    double widestPage() const;
};
} // namespace wf
