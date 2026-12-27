#include "apps/desktop/page_view.hpp"
#include "core/formats/docx.hpp"
#include "core/formats/html.hpp"
#include "apps/desktop/pictures.hpp"
#include "apps/desktop/spelling.hpp"
#include "core/rendering/page_export.hpp"
#include <bit>
#include <QApplication>
#include <QDateTime>
#include <QLocale>
#include <QTime>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QDesktopServices>
#include <QToolTip>
#include <QUrl>
#include <QMenu>
#include <QPainterPath>
#include <QFileInfo>
#include <QFocusEvent>
#include <QInputMethod>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QPageLayout>
#include <QPainter>
#include <QPrinter>
#include <QSaveFile>
#include <QScrollBar>
#include <QStringList>
#include <QWheelEvent>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <include/core/SkData.h>
#include <include/core/SkPaint.h>
#include <include/core/SkStream.h>
#include <include/core/SkSurface.h>
#include <limits>
#include <stdexcept>
#include <thread>
namespace wf {
namespace {
sk_sp<SkSurface> wrapImage(QImage &image) {
    return SkSurfaces::WrapPixels(SkImageInfo::Make(image.width(), image.height(),
                                                    kBGRA_8888_SkColorType, kPremul_SkAlphaType),
                                  image.bits(), image.bytesPerLine());
}
} // namespace
PageView::PageView(QWidget *parent)
    : QAbstractScrollArea(parent), shaper_(systemFontFiles()), engine_(shaper_) {
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_InputMethodEnabled);
    viewport()->setCursor(Qt::IBeamCursor);
    viewport()->setMouseTracking(true); // link tooltips
    viewport()->setAttribute(Qt::WA_OpaquePaintEvent);
    setAccessibleName("Document editing surface");
    blink_.setInterval(std::max(100, QApplication::cursorFlashTime() / 2));
    connect(&blink_, &QTimer::timeout, this, [this] {
        caretVisible_ = !caretVisible_;
        viewport()->update(caretRectangle());
    });
    pagination_.setSingleShot(true);
    pagination_.setInterval(0);
    connect(&pagination_, &QTimer::timeout, this, &PageView::continuePagination);
    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, &PageView::invalidateScene);
    connect(horizontalScrollBar(), &QScrollBar::valueChanged, this, &PageView::invalidateScene);
    refresh(false);
}
double PageView::scale() const {
    return zoom_ * 96.0 / 72.0;
}
double PageView::widestPage() const {
    double widest = layout_.page.width;
    for (const auto &style : layout_.pageStyles)
        widest = std::max(widest, style.width);
    return widest;
}
double PageView::pageOffset(std::size_t page) const {
    // Prefix sums of the page heights, so finding a page's position is O(1); painting asks
    // for it once per laid-out line.
    if (!layout_.generation || pageOffsetsGeneration_ != layout_.generation ||
        pageOffsets_.size() != layout_.pageCount + 1) {
        pageOffsets_.assign(1, 0.0);
        pageOffsets_.reserve(layout_.pageCount + 1);
        for (std::size_t i = 0; i < layout_.pageCount; ++i)
            pageOffsets_.push_back(pageOffsets_.back() + layout_.pageStyle(i).height);
        pageOffsetsGeneration_ = layout_.generation;
    }
    if (page < pageOffsets_.size())
        return pageOffsets_[page];
    return pageOffsets_.back() +
           static_cast<double>(page - layout_.pageCount) * layout_.page.height;
}
double PageView::pageLeft(std::size_t page) const {
    const double widest = widestPage();
    return std::max(24.0, (viewport()->width() - widest * scale()) / 2) +
           (widest - layout_.pageStyle(page).width) * scale() / 2 - horizontalScrollBar()->value();
}
double PageView::pageTop(std::size_t index) const {
    return 24 + pageOffset(index) * scale() + static_cast<double>(index) * 24 -
           verticalScrollBar()->value();
}
std::size_t PageView::pageAtY(double viewportY) const {
    // The last page whose top (less the gap above it) is at or above viewportY.
    std::size_t low = 0, high = layout_.pageCount ? layout_.pageCount - 1 : 0;
    while (low < high) {
        const auto middle = low + (high - low + 1) / 2;
        if (pageTop(middle) - 12 <= viewportY)
            low = middle;
        else
            high = middle - 1;
    }
    return low;
}
void PageView::updateScrollbars() {
    verticalScrollBar()->setPageStep(viewport()->height());
    horizontalScrollBar()->setPageStep(viewport()->width());
    verticalScrollBar()->setRange(
        0, std::max(
               0, static_cast<int>(pageOffset(layout_.pageCount) * scale() +
                                   static_cast<double>(layout_.pageCount) * 24 + 24) -
                      viewport()->height()));
    horizontalScrollBar()->setRange(
        0, std::max(0, static_cast<int>(widestPage() * scale() + 48) - viewport()->width()));
}
void PageView::revealCaret() {
    const auto caret = this->caret();
    const auto top = pageTop(caret.page) + caret.y * scale(), bottom = top + caret.height * scale();
    if (top < 12)
        verticalScrollBar()->setValue(verticalScrollBar()->value() + static_cast<int>(top - 12));
    else if (bottom > viewport()->height() - 12)
        verticalScrollBar()->setValue(verticalScrollBar()->value() +
                                      static_cast<int>(bottom - viewport()->height() + 12));
    const auto x = pageLeft(caret.page) + caret.x * scale();
    if (x < 12)
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() + static_cast<int>(x - 12));
    else if (x > viewport()->width() - 12)
        horizontalScrollBar()->setValue(horizontalScrollBar()->value() +
                                        static_cast<int>(x - viewport()->width() + 12));
}
void PageView::refresh(bool content) {
    displayCaret_ = active().selection.focus;
    if (band_ && !preedit_.isEmpty()) {
        // The document with the header as it would be with the text being composed.
        Editor preview;
        preview.reset(band_->editor.document);
        preview.selection = band_->editor.selection;
        preview.typingStyle = band_->editor.typingStyle;
        preview.typingStyle.underline = true;
        preview.replace(preedit_.toStdU16String());
        Editor shown;
        shown.reset(editor_.document);
        shown.setBand(band_->place, preview.document, engine().plainBandHeight(editor_.document));
        LayoutEngine previewEngine(shaper());
        layout_ = previewEngine.compose(shown.document);
        displayCaret_ = preview.selection.focus;
        band_->layout =
            previewEngine.layoutBand(preview.document, layout_, band_->page, band_->place.header,
                                     sectionPageAt(shown.document, band_->place.section));
    } else if (preedit_.isEmpty())
        layout_ = engine().compose(
            editor_.document,
            ComposeLimit{std::numeric_limits<std::size_t>::max(), {}, 0, keepInView(editor_)});
    else {
        Editor preview;
        preview.reset(editor_.document);
        preview.selection = editor_.selection;
        preview.typingStyle = editor_.typingStyle;
        preview.typingStyle.underline = true;
        preview.replace(preedit_.toStdU16String());
        LayoutEngine previewEngine(shaper());
        layout_ = previewEngine.compose(preview.document);
        displayCaret_ = preview.selection.focus;
    }
    renderer_.synchronize(layout_);
    if (preedit_.isEmpty())
        layOutBand();
    invalidateScene();
    emit layoutChanged();
    present(content);
}
void PageView::layOutBand() {
    if (band_)
        band_->layout =
            engine().layoutBand(band_->editor.document, layout_, band_->page, band_->place.header,
                                sectionPageAt(editor_.document, band_->place.section));
}
bool PageView::placeBand() {
    const auto &place = band_->place;
    const auto shows = [&](std::size_t page) {
        const auto &shown = layout_.pageBands[page];
        return shown.section == place.section &&
               layout_.bandPlace(editor_.document, page, place.header) == place;
    };
    if (band_->page < layout_.pageBands.size() && shows(band_->page))
        return true;
    for (std::size_t page = 0; page < layout_.pageBands.size(); ++page)
        if (shows(page)) {
            band_->page = page;
            return true;
        }
    return false;
}
void PageView::reloadBand() {
    if (!band_)
        return;
    if (!placeBand()) {
        band_.reset();
        return;
    }
    auto &editor = band_->editor;
    auto selection = editor.selection;
    editor.reset(bandDraft(editor_.document, band_->place));
    const auto &paragraphs = std::as_const(editor.document.paragraphs);
    for (auto *position : {&selection.anchor, &selection.focus}) {
        position->paragraph = std::min(position->paragraph, paragraphs.size() - 1);
        const auto &paragraph = paragraphs[position->paragraph];
        const auto text = paragraph.text();
        auto offset = std::min(position->offset, text.size());
        const auto stops = paragraph.boundaries();
        offset = *std::prev(std::upper_bound(stops.begin(), stops.end(), offset));
        position->offset = outsideBandField(text, offset, 0);
    }
    editor.selection = selection;
    editor.typingStyle = editor.document.styleAt(selection.focus);
}
bool PageView::editBand(std::size_t page, bool header) {
    if (page >= layout_.pageCount || !allowed(Edit::Structure, std::nullopt)) {
        if (page < layout_.pageCount)
            emit editRefused("This part of the document is protected (" + protectionSummary() + ")");
        return false;
    }
    if (auto *input = QApplication::inputMethod())
        input->commit();
    restorePages(page, page);
    BandEdit next;
    next.page = page;
    next.place = layout_.bandPlace(editor_.document, page, header);
    next.editor.reset(bandDraft(editor_.document, next.place));
    // The document's own caret waits in the same section, whose page settings are then the
    // ones shown and changed.
    const auto start = sectionStart(editor_.document, next.place.section);
    const auto caret = editor_.selection.focus.paragraph;
    bool inside = caret >= start;
    for (auto i = start; inside && i < caret; ++i)
        inside = !std::as_const(editor_.document.paragraphs)[i].sectionBreak;
    if (!inside)
        editor_.selection = {{start, 0}, {start, 0}};
    band_ = std::move(next);
    layOutBand();
    displayCaret_ = {};
    invalidateScene();
    present(false);
    return true;
}
void PageView::closeBand() {
    if (!band_)
        return;
    if (auto *input = QApplication::inputMethod())
        input->commit();
    const bool composing = !preedit_.isEmpty();
    preedit_.clear();
    band_.reset();
    displayCaret_ = editor_.selection.focus;
    // Stay on the page the header was on; the document's caret may be elsewhere.
    const auto x = horizontalScrollBar()->value(), y = verticalScrollBar()->value();
    invalidateScene();
    if (composing)
        refresh(false);
    else
        present(false);
    horizontalScrollBar()->setValue(x);
    verticalScrollBar()->setValue(y);
}
bool PageView::edit(const std::function<void(Editor &)> &command, Edit kind,
                    std::optional<Selection> range) {
    return band_ ? changeBand(command) : change(command, kind, range);
}
bool PageView::changeBand(const std::function<void(Editor &)> &command) {
    const auto before = band_->editor;
    try {
        auto &editor = band_->editor;
        const auto revision = editor.document.revision;
        command(editor);
        const auto text = [&](Position p) {
            return std::as_const(editor.document.paragraphs)[p.paragraph].text();
        };
        for (auto *position : {&editor.selection.anchor, &editor.selection.focus})
            position->offset = outsideBandField(text(*position), position->offset, 1);
        if (editor.document.revision == revision && preedit_.isEmpty()) {
            displayCaret_ = editor.selection.focus;
            present(false);
            return true;
        }
        try {
            bandContent(editor.document);
        } catch (const std::invalid_argument &unsupported) {
            band_->editor = before;
            emit editRefused(unsupported.what());
            return false;
        }
        const auto height = engine().plainBandHeight(editor_.document);
        committingBand_ = true;
        const bool done = change(
            [&](Editor &candidate) { candidate.setBand(band_->place, editor.document, height); });
        committingBand_ = false;
        if (done)
            return true;
    } catch (const std::exception &error) {
        committingBand_ = false;
        emit errorOccurred(QString::fromUtf8(error.what()));
    }
    if (band_) {
        band_->editor = before;
        refresh(false);
    }
    return false;
}
double PageView::bandEdge(std::size_t page, bool header) const {
    const auto &sheet = layout_.pageStyle(page);
    double edge = header ? sheet.marginTop : sheet.height - sheet.marginBottom;
    const auto widen = [&](const Line &line) {
        const auto &runs = line.shaped.runs;
        if (line.page != page || (!runs.empty() && runs.front().image && runs.front().image->floating))
            return;
        const auto top = line.baseline - line.shaped.ascent;
        if ((top + line.height / 2 < sheet.height / 2) != header)
            return;
        edge = header ? std::max(edge, top + line.height) : std::min(edge, top);
    };
    for (auto line = std::lower_bound(layout_.bands.begin(), layout_.bands.end(), page,
                                      [](const Line &l, std::size_t p) { return l.page < p; });
         line != layout_.bands.end() && line->page == page; ++line)
        widen(*line);
    const auto widenCell = [&](const CellRectangle &cell) {
        if ((cell.y + cell.height / 2 < sheet.height / 2) == header)
            edge = header ? std::max(edge, cell.y + cell.height) : std::min(edge, cell.y);
    };
    for (const auto &cell : layout_.bandCellsOnPage(page))
        widenCell(cell);
    if (band_ && band_->page == page && band_->place.header == header)
    {
        for (const auto &line : band_->layout.lines)
            widen(line);
        for (const auto &cell : band_->layout.cells)
            widenCell(cell);
    }
    return edge;
}
std::optional<bool> PageView::bandAt(QPointF point, std::size_t &page) const {
    page = pageAtY(point.y());
    const double y = (point.y() - pageTop(page)) / scale();
    if (y >= 0 && y < bandEdge(page, true))
        return true;
    if (y > bandEdge(page, false) && y <= layout_.pageStyle(page).height)
        return false;
    return std::nullopt;
}
void PageView::paintBandFrame(QPainter &painter) {
    if (!band_)
        return;
    // The rest is dimmed, and a dashed line and a label show what is edited, as in Word.
    for (auto page = pageAtY(0); page < layout_.pageCount && pageTop(page) < viewport()->height();
         ++page) {
        const auto &sheet = layout_.pageStyle(page);
        const double left = pageLeft(page), width = sheet.width * scale();
        const auto y = [&](double points) { return pageTop(page) + points * scale(); };
        const double header = bandEdge(page, true), footer = bandEdge(page, false);
        painter.fillRect(QRectF(left, y(header), width, (footer - header) * scale()),
                         QColor(255, 255, 255, 140));
        for (const bool top : {true, false}) {
            const auto place = layout_.bandPlace(editor_.document, page, top);
            const double edge = y(top ? header : footer);
            const QColor ink(0x5b, 0x6b, 0x8c);
            painter.setPen(QPen(ink, 1, Qt::DashLine));
            painter.drawLine(QPointF(left, edge), QPointF(left + width, edge));
            auto label = place.kind == BandKind::First  ? QString(top ? "First-page header" : "First-page footer")
                         : place.kind == BandKind::Even ? QString(top ? "Even-page header" : "Even-page footer")
                                                        : QString(top ? "Header" : "Footer");
            if (sectionBands(editor_.document))
                label += QString(" · section %1").arg(place.section + 1);
            const auto size = painter.fontMetrics().size(0, label) + QSize(12, 4);
            const QRectF tag(left, top ? edge : edge - size.height(), size.width(), size.height());
            painter.fillRect(tag, page == band_->page && top == band_->place.header
                                      ? QColor(0xc9, 0xd6, 0xf0) : QColor(0xe4, 0xe8, 0xf0));
            painter.setPen(ink);
            painter.drawText(tag, Qt::AlignCenter, label);
        }
    }
}
ComposeLimit PageView::viewLimit(const Editor &editor, std::size_t pages) const {
    if (!pages)
        pages = (layout_.pageCount ? pageAtY(viewport()->height()) : 0) + 1;
    const auto &selection = editor.selection;
    // Two pages beyond those in view, so scrolling a little finds them composed.
    return {pages + 2, {}, std::max(selection.anchor.paragraph, selection.focus.paragraph),
            keepInView(editor, pages)};
}
std::function<bool(std::size_t, std::size_t)> PageView::keepInView(const Editor &editor,
                                                                   std::size_t pages) const {
    std::size_t first = 0, last = pages;
    if (!pages && layout_.pageCount) {
        first = pageAtY(0);
        last = first;
        while (last + 1 < layout_.pageCount && pageTop(last + 1) < viewport()->height())
            ++last;
    }
    first = first > 2 ? first - 2 : 0;
    last += 2;
    const auto &selection = editor.selection;
    const auto from = std::min(selection.anchor.paragraph, selection.focus.paragraph);
    const auto to = std::max(selection.anchor.paragraph, selection.focus.paragraph);
    return [first, last, from, to](std::size_t page, std::size_t paragraph) {
        return (page >= first && page <= last) || (paragraph >= from && paragraph <= to);
    };
}
void PageView::restorePages(std::size_t first, std::size_t last) {
    // A preview layout (input method text) is composed in full, for another document.
    if (!preedit_.isEmpty() || first > last || !layout_.released(first, last))
        return;
    auto &engine = this->engine(); // stops background pagination, which may move the layout
    if (!layout_.released(first, last))
        return;
    if (!engine.restore(editor_.document, layout_, first, last)) {
        // Not expected (the shown layout is always for the document): compose it again in
        // full, with every line's glyphs.
        engine.clear();
        layout_ = engine.compose(editor_.document);
        renderer_.synchronize(layout_);
        restored_.clear();
        invalidateScene();
        emit layoutChanged();
        return;
    }
    for (auto page = first; page <= last; ++page) {
        std::erase(restored_, page);
        restored_.push_back(page);
    }
    // Pages restored long ago and out of view are released again, keeping memory bounded
    // however much of the document is looked at.
    const auto keep = keepInView(editor_);
    for (auto excess = restored_.size() > restoredLimit ? restored_.size() - restoredLimit : 0;
         excess && !restored_.empty(); --excess) {
        const auto page = restored_.front();
        restored_.pop_front();
        if (page < layout_.pageCount && !keep(page, std::numeric_limits<std::size_t>::max()))
            LayoutEngine::release(layout_, page, page);
    }
    if (!layout_.complete)
        pagination_.start();
}
void PageView::restoreSelection() {
    if (!preedit_.isEmpty())
        return;
    for (const auto position : {editor_.selection.anchor, editor_.selection.focus}) {
        const auto page = layout_.caret(position).page;
        restorePages(page, page);
    }
}
PageView::~PageView() {
    if (background_) {
        background_->cancel = true;
        background_->thread.join();
    }
}
void PageView::continuePagination() {
    if (layout_.complete || !preedit_.isEmpty() || background_)
        return;
    auto background = std::make_unique<Background>();
    auto *state = background.get();
    const auto run = ++backgroundRun_;
    backgroundRevision_ = editor_.document.revision;
    auto keep = keepInView(editor_);
    // Copies of the document and the layout, made here: both share their unchanged parts
    // with the originals, which this thread may change (copying what it changes).
    state->thread = std::thread([this, state, run, document = editor_.document,
                                 layout = layout_, keep = std::move(keep)]() mutable {
        const auto handBack = [this, run] {
            QMetaObject::invokeMethod(this, [this, run] { takeBackgroundSlice(run); },
                                      Qt::QueuedConnection);
        };
        try {
            while (!layout.complete && !state->cancel) {
                // About ten slices a second; each costs the interface thread a copy of the
                // layout (a pointer per chunk) and a renderer update.
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
                layout = engine_.compose(document, std::move(layout),
                                         {0,
                                          [state, deadline] {
                                              return state->cancel ||
                                                     std::chrono::steady_clock::now() >= deadline;
                                          },
                                          0, keep});
                ++backgroundSlices_;
                if (layout.complete || state->cancel)
                    break;
                {
                    std::lock_guard lock(state->mutex);
                    state->slice = layout;
                }
                handBack();
            }
            std::lock_guard lock(state->mutex);
            state->last = std::move(layout);
        } catch (...) {
            std::lock_guard lock(state->mutex);
            state->error = std::current_exception();
        }
        {
            std::lock_guard lock(state->mutex);
            state->finished = true;
        }
        handBack();
    });
    background_ = std::move(background);
}
void PageView::takeBackgroundSlice(std::uint64_t run) {
    if (run != backgroundRun_ || !background_)
        return; // from a run since stopped
    std::optional<Layout> slice;
    std::exception_ptr error;
    bool finished = false;
    {
        std::lock_guard lock(background_->mutex);
        finished = background_->finished;
        if (finished) {
            slice = std::move(background_->last);
            error = background_->error;
        } else {
            slice = std::move(background_->slice);
        }
        background_->slice.reset();
    }
    if (finished) {
        background_->thread.join();
        background_.reset();
    }
    if (error) {
        QString message = "Pagination failed";
        try {
            std::rethrow_exception(error);
        } catch (const std::exception &e) {
            message = QString::fromUtf8(e.what());
        } catch (...) {
        }
        engine_.clear();
        refresh(false);
        emit errorOccurred(message);
        return;
    }
    // Revision-checked: a slice is shown only for the document it was composed for.
    if (slice && editor_.document.revision == backgroundRevision_ && preedit_.isEmpty())
        showContinued(std::move(*slice));
    if (!background_ && !layout_.complete)
        pagination_.start();
    if (!background_ && layout_.complete)
        layOutBand(); // it may show the page count, now known
}
void PageView::stopBackground() {
    if (!background_)
        return;
    background_->cancel = true;
    background_->thread.join();
    ++backgroundRun_; // slices of this run still queued are ignored
    auto last = std::move(background_->last);
    const auto error = background_->error;
    background_.reset();
    if (error || !last) {
        engine_.clear(); // its latest result is lost; the next composition is a full one
        return;
    }
    if (editor_.document.revision == backgroundRevision_ && preedit_.isEmpty())
        showContinued(std::move(*last));
    if (!layout_.complete)
        pagination_.start();
}
void PageView::showContinued(Layout &&next) {
    const auto before = pagesInView();
    renderer_.synchronize(next, false);
    layout_ = std::move(next);
    // A slice adds pages after the complete ones; the view repaints only when it shows one.
    updateScrollbars();
    if (const auto after = pagesInView(); before.empty() || after != before)
        invalidateScene();
    emit layoutChanged();
}
std::vector<std::uint64_t> PageView::pagesInView() const {
    if (!layout_.pageCount)
        return {};
    const auto first = pageAtY(0);
    const auto widest = widestPage();
    std::vector<std::uint64_t> view{first, std::bit_cast<std::uint64_t>(widest)};
    for (auto page = first; page < layout_.pageCount && pageTop(page) < viewport()->height(); ++page) {
        const auto stamp = page < layout_.pageStamps.size() ? layout_.pageStamps[page] : 0;
        if (!stamp)
            return {};
        view.push_back(stamp);
    }
    return view;
}
void PageView::composeThroughSelection() {
    const auto &selection = editor_.selection;
    const auto through = std::max(selection.anchor.paragraph, selection.focus.paragraph);
    if (layout_.complete || !preedit_.isEmpty() ||
        (!layout_.lines.empty() && layout_.lines.back().paragraph >= through))
        return;
    auto next = engine().compose(editor_.document, std::move(layout_), viewLimit(editor_, 1));
    renderer_.synchronize(next);
    layout_ = std::move(next);
    invalidateScene();
    emit layoutChanged();
}
void PageView::present(bool content) {
    try {
        composeThroughSelection();
    } catch (const std::exception &error) {
        engine().clear();
        refresh(false);
        emit errorOccurred(QString::fromUtf8(error.what()));
        return;
    }
    if (!layout_.complete)
        pagination_.start();
    restoreSelection();
    selectionDirty_ = true;
    updateScrollbars();
    caretVisible_ = true;
    revealCaret();
    viewport()->update();
    if (content)
        emit contentChanged();
    emit selectionChanged();
    if (auto *input = QApplication::inputMethod())
        input->update(Qt::ImQueryAll);
}
namespace {
QString userName() {
    return qEnvironmentVariable("USERNAME", qEnvironmentVariable("USER", "Author")).left(80);
}
} // namespace
QString PageView::protectionSummary() const {
    const auto &protection = editor_.document.protection;
    switch (protection.mode) {
    case ProtectionMode::ReadOnly:
        return editor_.document.editableRegions.empty() ? "Read only" : "Read only except editable regions";
    case ProtectionMode::Comments:
        return "Protected: comments only";
    case ProtectionMode::TrackedChanges:
        return "Protected: changes are tracked";
    case ProtectionMode::Forms:
        return "Protected: filling in forms";
    case ProtectionMode::None:
        break;
    }
    return protection.formatting ? "Protected: formatting is restricted" : QString{};
}
Selection PageView::eraseRange(bool backward) const {
    auto range = editor_.selection;
    if (range.anchor != range.focus)
        return range;
    const auto &paragraphs = editor_.document.paragraphs;
    auto &p = backward ? range.anchor : range.focus;
    const auto length = paragraphs[p.paragraph].text().size();
    if (backward && p.offset)
        --p.offset;
    else if (backward && p.paragraph)
        p = {p.paragraph - 1, paragraphs[p.paragraph - 1].text().size()};
    else if (!backward && p.offset < length)
        ++p.offset;
    else if (!backward && p.paragraph + 1 < paragraphs.size())
        p = {p.paragraph + 1, 0};
    return range;
}
bool PageView::allowed(Edit kind, std::optional<Selection> range) const {
    if (band_)
        range = editor_.selection;
    const auto &protection = editor_.document.protection;
    switch (kind) {
    case Edit::History:
        return true;
    case Edit::Text: {
        const auto selection = range.value_or(editor_.selection);
        const auto start = std::min(selection.anchor, selection.focus),
                   end = std::max(selection.anchor, selection.focus);
        return editor_.editable(start, end);
    }
    case Edit::Comment:
        return protection.mode == ProtectionMode::None || protection.mode == ProtectionMode::Comments ||
               protection.mode == ProtectionMode::TrackedChanges ||
               (protection.mode == ProtectionMode::ReadOnly && editor_.selectionEditable());
    case Edit::Fill: // checked by the caller with Editor::fillable
        return true;
    case Edit::Protection:
        return !protection.password;
    case Edit::Review:
        return protection.mode == ProtectionMode::None && editor_.structureEditable();
    case Edit::Structure:
    case Edit::Document:
        return editor_.structureEditable();
    }
    return false;
}
bool PageView::change(const std::function<void(Editor &)> &command, Edit kind,
                      std::optional<Selection> range) {
    if (band_ && !committingBand_ && kind != Edit::History && kind != Edit::Document) {
        emit editRefused("This is not available in headers and footers. Press Esc to return to the text.");
        return false;
    }
    if (!allowed(kind, range)) {
        const auto summary = protectionSummary();
        emit editRefused(summary.isEmpty() ? QString("This content control cannot be edited here")
                                           : "This part of the document is protected (" + summary + ")");
        return false;
    }
    try {
        const auto revision = editor_.document.revision;
        Editor candidate = editor_;
        // Tracked changes record who edited, to the minute (as Word does).
        candidate.reviewer = userName().toStdString();
        auto now = QDateTime::currentDateTimeUtc();
        now.setTime(QTime(now.time().hour(), now.time().minute()));
        candidate.reviewDate = now.toString(Qt::ISODate).toStdString();
        command(candidate);
        if (candidate.document.revision == revision && preedit_.isEmpty()) {
            editor_ = std::move(candidate);
            displayCaret_ = active().selection.focus;
            present(false);
            return true;
        }
        // Recomposes only around the change and, in a document still being paginated, only
        // as far as the view needs; the failure path below recomposes fully.
        const auto limit = viewLimit(candidate);
        auto nextLayout = engine().compose(candidate.document, std::move(layout_), limit);
        renderer_.synchronize(nextLayout);
        invalidateScene();
        editor_ = std::move(candidate);
        layout_ = std::move(nextLayout);
        preedit_.clear();
        if (committingBand_ ? !placeBand() : false)
            band_.reset();
        if (!committingBand_)
            reloadBand();
        layOutBand();
        displayCaret_ = active().selection.focus;
        emit layoutChanged();
        present(revision != editor_.document.revision);
        return true;
    } catch (const std::exception &error) {
        engine().clear();
        refresh(false);
        emit errorOccurred(QString::fromUtf8(error.what()));
        return false;
    }
}
void PageView::setDocument(Document d) {
    setDocument(ValidatedDocument(std::move(d)));
}
void PageView::setDocument(ValidatedDocument d, LayoutEngine::Prepared prepared) {
    Editor candidate = editor_;
    candidate.reset(std::move(d));
    band_.reset();
    try {
        // The first screen of pages; the rest is composed between events.
        const auto screen = static_cast<std::size_t>(
            viewport()->height() / std::max(1.0, candidate.document.page.height * scale()));
        auto &engine = this->engine();
        engine.adopt(std::move(prepared));
        auto nextLayout = engine.compose(candidate.document, viewLimit(candidate, screen + 1));
        tookPreparedLayout_ = engine.tookPrepared();
        renderer_.synchronize(nextLayout);
        invalidateScene();
        editor_ = std::move(candidate);
        layout_ = std::move(nextLayout);
        preedit_.clear();
        displayCaret_ = editor_.selection.focus;
        emit layoutChanged();
        present(true);
        verticalScrollBar()->setValue(0);
        horizontalScrollBar()->setValue(0);
    } catch (...) {
        engine().clear();
        refresh(false);
        throw;
    }
}
QStringList PageView::fontFamilies() const {
    // The face list is fixed when the shaper is made, so this may run during background
    // pagination.
    QStringList names;
    for (const auto &family : shaper_.families())
        names.push_back(QString::fromStdString(family));
    return names;
}
bool PageView::findNext(const QString &query) {
    const auto needle = query.toStdU16String();
    if (needle.empty() || needle.find(u'\n') != std::u16string::npos)
        return false;
    closeBand();
    if (auto *input = QApplication::inputMethod())
        input->commit();
    const auto from = std::max(editor_.selection.anchor, editor_.selection.focus);
    for (int pass = 0; pass < 2; ++pass) {
        const auto first = pass ? 0 : from.paragraph;
        const auto last = pass ? from.paragraph + 1 : editor_.document.paragraphs.size();
        for (auto index = first; index < last; ++index) {
            const auto text = editor_.document.paragraphs[index].text();
            const auto begin = !pass && index == from.paragraph ? from.offset : 0;
            auto found = text.find(needle, begin);
            if (found == std::u16string::npos)
                continue;
            const auto boundaries = graphemeBoundaries(text);
            for (; found != std::u16string::npos &&
                   (!pass || index != from.paragraph || found < from.offset);
                 found = text.find(needle, found + 1)) {
                if (!std::binary_search(boundaries.begin(), boundaries.end(), found) ||
                    !std::binary_search(boundaries.begin(), boundaries.end(),
                                        found + needle.size()))
                    continue;
                moveCaret({index, found}, false);
                editor_.selection.focus = {index, found + needle.size()};
                displayCaret_ = editor_.selection.focus;
                present(false);
                return true;
            }
        }
    }
    return false;
}
bool PageView::replaceCurrent(const QString &query, const QString &replacement) {
    if (query.isEmpty() || selectedText() != query)
        return false;
    const auto revision = editor_.document.revision;
    insertText(replacement);
    return editor_.document.revision != revision;
}
void PageView::insertText(const QString &text) {
    edit([&](Editor &candidate) { candidate.replace(text.toStdU16String()); }, Edit::Text);
}
bool PageView::insertPicture(const QString &path) {
    try {
        auto resource = std::make_shared<const ImageResource>(loadPicture(path));
        const auto page = sectionPage();
        const auto &paragraph = activeDocument().paragraphs[activeSelection().focus.paragraph];
        const auto maxWidth = writingWidth();
        const auto maxHeight =
            page.contentHeight() / paragraph.lineSpacing - typingStyle().size;
        double width = resource->pixelWidth * 0.75, height = resource->pixelHeight * 0.75;
        const auto fit = std::min({1.0, 360.0 / width, maxWidth / width, maxHeight / height});
        width *= fit;
        height *= fit;
        return edit([&](Editor &candidate) {
            candidate.insertImage(resource, width, height,
                                  QFileInfo(path).fileName().toStdString());
        });
    } catch (const std::exception &error) {
        emit errorOccurred(QString::fromUtf8(error.what()));
        return false;
    }
}
bool PageView::replacePicture(const QString &path) {
    try {
        auto image = loadPicture(path);
        return edit([&](Editor &candidate) { candidate.replaceImage(std::move(image)); });
    } catch (const std::exception &error) {
        emit errorOccurred(QString::fromUtf8(error.what()));
        return false;
    }
}
bool PageView::compressPicture(int dpi) {
    const auto picture = selectedImage();
    if (!picture)
        return false;
    try {
        if (dpi < 36 || dpi > 600)
            throw std::invalid_argument("Picture resolution must be between 36 and 600 DPI");
        const auto pixels = [dpi](double points) {
            return std::max(1, static_cast<int>(std::round(points * dpi / 72)));
        };
        auto image = downsamplePicture(*activeDocument().images.at(picture->resourceId),
                                       pixels(picture->width), pixels(picture->height));
        if (!image)
            return false;
        return edit([&](Editor &candidate) { candidate.replaceImage(std::move(*image)); });
    } catch (const std::exception &error) {
        emit errorOccurred(QString::fromUtf8(error.what()));
        return false;
    }
}
bool PageView::insertTable(std::size_t rows, std::size_t columns) {
    return edit([&](Editor &candidate) { candidate.insertTable(rows, columns); });
}
bool PageView::tableRow(bool insert, bool before) {
    return edit([&](Editor &candidate) { candidate.tableRow(insert, before); });
}
bool PageView::tableColumn(bool insert, bool before) {
    return edit([&](Editor &candidate) { candidate.tableColumn(insert, before); });
}
bool PageView::removeTable() {
    return edit([](Editor &candidate) { candidate.removeTable(); });
}
bool PageView::addComment(const std::u16string &text) {
    const auto date = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    return change([&](Editor &candidate) {
        candidate.addComment(text, userName().toStdString(), date.toStdString());
    }, Edit::Comment);
}
bool PageView::setTrackChanges(bool on) {
    // Protection for tracked changes keeps tracking on, and changes can't be accepted or rejected.
    if (editor_.document.protection.mode == ProtectionMode::TrackedChanges && !on) {
        emit editRefused("This document is protected: changes are tracked");
        return false;
    }
    return change([on](Editor &candidate) { candidate.setTrackChanges(on); }, Edit::Document);
}
bool PageView::acceptChanges() {
    bool found = false;
    change([&](Editor &candidate) { found = candidate.acceptChanges(); }, Edit::Review);
    return found;
}
bool PageView::rejectChanges() {
    bool found = false;
    change([&](Editor &candidate) { found = candidate.rejectChanges(); }, Edit::Review);
    return found;
}
bool PageView::acceptAllChanges() {
    return change([](Editor &candidate) { candidate.acceptAllChanges(); }, Edit::Review);
}
bool PageView::rejectAllChanges() {
    return change([](Editor &candidate) { candidate.rejectAllChanges(); }, Edit::Review);
}
bool PageView::nextChange() {
    closeBand();
    if (!editor_.nextChange())
        return false;
    selectRange(editor_.selection);
    return true;
}
bool PageView::setCommentText(std::uint64_t id, const std::u16string &text) {
    return change([&](Editor &candidate) { candidate.setCommentText(id, text); }, Edit::Comment);
}
bool PageView::deleteComment(std::uint64_t id) {
    return change([&](Editor &candidate) { candidate.deleteComment(id); }, Edit::Comment);
}
std::optional<std::uint64_t> PageView::commentAtCaret() const {
    const auto caret = editor_.selection.focus;
    std::optional<std::uint64_t> found;
    for (const auto &comment : editor_.document.comments)
        if (const auto range = editor_.commentRange(comment.id))
            if (range->anchor <= caret && caret <= range->focus)
                found = comment.id;
    return found;
}
void PageView::selectRange(Selection range) {
    closeBand();
    moveCaret(range.anchor, false);
    moveCaret(range.focus, true);
    setFocus();
}
bool PageView::insertContentControl(ContentControlKind kind) {
    const auto selection = editor_.selection;
    // A rich text control over several paragraphs covers them whole, as a block.
    const bool block = kind == ContentControlKind::RichText && selection.anchor.paragraph != selection.focus.paragraph;
    return change([&](Editor &candidate) { candidate.insertContentControl(kind, block); });
}
bool PageView::setContentControlProperties(const ContentControl &control) {
    return change([&](Editor &candidate) { candidate.setContentControlProperties(control); });
}
bool PageView::removeContentControl(std::uint64_t id) {
    return change([&](Editor &candidate) { candidate.removeContentControl(id); });
}
bool PageView::setContentControlChecked(std::uint64_t id, bool checked) {
    if (!editor_.fillable(id)) {
        emit editRefused("This content control cannot be changed");
        return false;
    }
    return change([&](Editor &candidate) { candidate.setContentControlChecked(id, checked); }, Edit::Fill);
}
bool PageView::chooseContentControlItem(std::uint64_t id, std::size_t index) {
    if (!editor_.fillable(id)) {
        emit editRefused("This content control cannot be changed");
        return false;
    }
    return change([&](Editor &candidate) { candidate.chooseContentControlItem(id, index); }, Edit::Fill);
}
bool PageView::setContentControlDate(std::uint64_t id, QDate date) {
    if (!editor_.fillable(id) || !date.isValid()) {
        emit editRefused("This content control cannot be changed");
        return false;
    }
    std::string format;
    for (const auto &control : editor_.document.controls)
        if (control.id == id)
            format = control.dateFormat;
    // Word's date formats (M/d/yyyy, dddd, MMMM d...) read the same in Qt, in English as Word's
    // default language.
    const auto text = QLocale(QLocale::English, QLocale::UnitedStates)
                          .toString(date, QString::fromStdString(format.empty() ? "M/d/yyyy" : format));
    return change([&](Editor &candidate) {
        candidate.setContentControlDate(id, date.toString(Qt::ISODate).toStdString(), text.toStdU16String());
    }, Edit::Fill);
}
bool PageView::setProtection(Protection protection) {
    const bool changed = change([&](Editor &candidate) { candidate.setProtection(protection); }, Edit::Protection);
    if (changed)
        emit selectionChanged(); // commands enabled by the protection follow it
    return changed;
}
bool PageView::addEditableRegion() {
    return change([](Editor &candidate) { candidate.addEditableRegion(); }, Edit::Protection);
}
bool PageView::removeEditableRegion(std::uint64_t id) {
    return change([&](Editor &candidate) { candidate.removeEditableRegion(id); }, Edit::Protection);
}
std::optional<std::uint64_t> PageView::editableRegionAtCaret() const {
    const auto caret = editor_.selection.focus;
    for (const auto &region : editor_.document.editableRegions) {
        const auto start = editor_.document.resolve(region.start), end = editor_.document.resolve(region.end);
        if (start && end && *start <= caret && caret <= *end)
            return region.id;
    }
    return std::nullopt;
}
bool PageView::insertEquation(const Equation &equation) {
    return change([&](Editor &candidate) { candidate.insertEquation(equation); });
}
bool PageView::setEquation(const Equation &equation) {
    return change([&](Editor &candidate) { candidate.setEquation(equation); });
}
bool PageView::insertFootnote(const std::u16string &text, bool endnote) {
    return change([&](Editor &candidate) { candidate.insertFootnote(text, endnote); });
}
namespace {
// A full composition that keeps no line's glyphs (each page is restored when it is drawn),
// for printing, exporting and finding pages.
ComposeLimit withoutGlyphs() {
    return {std::numeric_limits<std::size_t>::max(), {}, 0,
            [](std::size_t, std::size_t) { return false; }};
}
// Each paragraph's first page (1-based), from a layout of `document`.
Editor::PageOf pagesOf(Shaper &shaper, const Document &document) {
    LayoutEngine scratch(shaper);
    const auto layout = scratch.compose(document, withoutGlyphs());
    std::vector<std::size_t> pages(document.paragraphs.size(), 0);
    for (const auto &line : layout.lines)
        if (line.paragraph < pages.size() && !pages[line.paragraph])
            pages[line.paragraph] = line.page + 1;
    return [pages](std::size_t paragraph) {
        return paragraph < pages.size() && pages[paragraph] ? pages[paragraph] : 1;
    };
}
} // namespace
bool PageView::insertTableOfContents() {
    return change([&](Editor &candidate) {
        candidate.transact([&](Editor &e) {
            e.insertTableOfContents(pagesOf(shaper(), e.document));
            // Again, now that the table itself moves the headings.
            e.updateTablesOfContents(pagesOf(shaper(), e.document));
        });
    });
}
bool PageView::updateTablesOfContents() {
    return change([&](Editor &candidate) {
        candidate.transact(
            [&](Editor &e) { e.updateTablesOfContents(pagesOf(shaper(), e.document)); });
    });
}
bool PageView::insertSectionBreak(bool continuous) {
    return change([&](Editor &candidate) { candidate.insertSectionBreak(continuous); });
}
bool PageView::removeSectionBreak() {
    bool removed = false;
    const bool ok = change([&](Editor &candidate) { removed = candidate.removeSectionBreak(); });
    return ok && removed;
}
bool PageView::hasTableOfContents() const {
    return std::any_of(editor_.document.fields.begin(), editor_.document.fields.end(),
                       [](const Field &f) { return tableOfContentsField(f.instruction); });
}
bool PageView::selectedNoteIsEndnote() const {
    const auto id = editor_.selectedFootnote();
    if (!id)
        return false;
    for (const auto &paragraph : editor_.document.paragraphs)
        for (const auto &run : paragraph.runs)
            if (const auto *note = run.note(); note && note->id == *id)
                return note->endnote;
    return false;
}
bool PageView::setLink(const std::string &target, const std::u16string &text) {
    return change([&](Editor &candidate) { candidate.setLink(target, text); });
}
std::string PageView::linkAt(Position position) const {
    const auto &paragraph = editor_.document.paragraphs.at(position.paragraph);
    std::size_t offset = 0;
    for (const auto &run : paragraph.runs) {
        const auto end = offset + run.text().size();
        if (position.offset >= offset && position.offset < end)
            return run.link;
        offset = end;
    }
    return {};
}
QString PageView::changeAt(Position position) const {
    const auto &document = editor_.document;
    const auto &paragraph = document.paragraphs.at(position.paragraph);
    QStringList changes;
    const auto add = [&](const QString &what, std::uint64_t id) {
        const auto *revision = document.findRevision(id);
        if (!revision)
            return;
        auto who = QString::fromStdString(revision->author);
        const auto when = QDateTime::fromString(QString::fromStdString(revision->date), Qt::ISODate);
        if (when.isValid())
            who += ", " + QLocale().toString(when, QLocale::ShortFormat);
        changes += what + "\n" + who;
    };
    std::size_t offset = 0;
    for (const auto &run : paragraph.runs) {
        const auto end = offset + run.text().size();
        if (position.offset >= offset && position.offset < end) {
            if (run.inserted)
                add("Inserted", run.inserted);
            if (run.deleted)
                add("Deleted", run.deleted);
            if (run.formatChange)
                add("Formatted: " + QString::fromStdString(describeFormatChange(run)),
                    run.formatChange->revision);
        }
        offset = end;
    }
    if (paragraph.formatChange)
        add("Paragraph formatted: " +
                QString::fromStdString(describeFormatChange(document, paragraph)),
            paragraph.formatChange->revision);
    return changes.join("\n");
}
bool PageView::openLink(const std::string &target) {
    if (target.starts_with("#")) {
        for (const auto &bookmark : editor_.document.bookmarks)
            if (bookmark.name == target.substr(1))
                return goToBookmark(bookmark.id);
        emit errorOccurred("This document has no bookmark named " +
                           QString::fromStdString(target.substr(1)));
        return false;
    }
    if (!externalLink(target)) {
        emit errorOccurred("Only web and e-mail links open from Wordforge");
        return false;
    }
    return QDesktopServices::openUrl(QUrl(QString::fromStdString(target), QUrl::StrictMode));
}
bool PageView::setFootnoteText(std::uint64_t id, const std::u16string &text) {
    return change([&](Editor &candidate) { candidate.setFootnoteText(id, text); });
}
bool PageView::mergeCells() {
    return edit([](Editor &candidate) { candidate.mergeCells(); });
}
bool PageView::splitCell() {
    return edit([](Editor &candidate) { candidate.splitCell(); });
}
bool PageView::setColumnWidth(double points) {
    return edit([points](Editor &candidate) { candidate.setColumnWidth(points); });
}
bool PageView::distributeColumns() {
    return edit([](Editor &candidate) { candidate.distributeColumns(); });
}
bool PageView::setTableBorder(TableBorder border) {
    return edit([border](Editor &candidate) { candidate.setTableBorder(border); });
}
bool PageView::setCellPadding(CellPadding padding) {
    return edit([&](Editor &candidate) { candidate.setCellPadding(padding); });
}
bool PageView::setCellVerticalAlignment(CellVerticalAlignment alignment) {
    return edit([&](Editor &candidate) { candidate.setCellVerticalAlignment(alignment); });
}
bool PageView::setRowHeight(RowHeight height) {
    return edit([&](Editor &candidate) { candidate.setRowHeight(height); });
}
bool PageView::setCellAndRowProperties(const std::array<std::optional<double>, 4> &padding,
                                      std::optional<CellVerticalAlignment> alignment,
                                      std::optional<RowHeight> height,
                                      std::optional<bool> allowSplit,
                                      std::optional<std::size_t> headerRows) {
    if (!alignment && !height && !allowSplit && !headerRows &&
        std::none_of(padding.begin(), padding.end(), [](const auto &side) { return side.has_value(); }))
        return false;
    return edit([&](Editor &candidate) {
        candidate.transact([&](Editor &e) {
            constexpr std::array sides{CellSide::Top, CellSide::Right,
                                       CellSide::Bottom, CellSide::Left};
            for (std::size_t n = 0; n < sides.size(); ++n)
                if (padding[n])
                    e.setCellPaddingSide(sides[n], *padding[n]);
            if (alignment)
                e.setCellVerticalAlignment(*alignment);
            if (height)
                e.setRowHeight(*height);
            if (allowSplit)
                e.setRowAllowSplit(*allowSplit);
            if (headerRows)
                e.setTableHeaderRows(*headerRows);
        });
    });
}
bool PageView::shadeCells(std::uint32_t color) {
    return edit([color](Editor &candidate) { candidate.shadeCells(color); });
}
double PageView::writingWidth() const {
    const auto page = band_ ? band_->editor.document.page : sectionPage();
    const auto &paragraph = activeDocument().paragraphs[activeSelection().focus.paragraph];
    double width = (page.contentWidth() -
                    static_cast<double>(page.columns - 1) * page.columnGap) /
                   static_cast<double>(page.columns);
    if (paragraph.cell) {
        const auto table = std::find_if(activeDocument().tables.begin(), activeDocument().tables.end(),
                                        [&](const auto &t) { return t.id == paragraph.cell->tableId; });
        if (table != activeDocument().tables.end()) {
            const auto &cell = *paragraph.cell;
            const auto *merge = table->mergeAt(cell.row, cell.column);
            const auto row = merge ? merge->row : cell.row;
            const auto column = merge ? merge->column : cell.column;
            width = tableWidth(activeDocument(), table->id, width);
            const auto edges = columnEdges(*table, width);
            const auto padding = table->paddingAt(row, column);
            width = edges[column + (merge ? merge->columns : 1)] - edges[column] -
                    padding.left - padding.right;
        }
    }
    return width - paragraph.indentLeft - std::max(0.0, paragraph.indentFirstLine) -
           paragraph.indentRight - (paragraph.list == ListKind::None ? 0 : 36);
}
bool PageView::setPicturePlacement(std::optional<FloatingImage> placement) {
    return edit([&](Editor &candidate) { candidate.setImagePlacement(placement); });
}

bool PageView::resizePicture(double width, double height) {
    return edit([&](Editor &candidate) { candidate.resizeImage(width, height); });
}
std::uint64_t PageView::addBookmark(const QString &name) {
    std::uint64_t id = 0;
    const bool committed =
        change([&](Editor &candidate) { id = candidate.addBookmark(name.toStdString()); });
    return committed ? id : 0;
}
void PageView::removeBookmark(std::uint64_t id) {
    change([id](Editor &candidate) { candidate.removeBookmark(id); });
}
bool PageView::goToBookmark(std::uint64_t id) {
    closeBand();
    if (auto *input = QApplication::inputMethod())
        input->commit();
    if (!editor_.goToBookmark(id))
        return false;
    moveCaret(editor_.selection.focus, false);
    setFocus();
    return true;
}
bool PageView::goToPage(std::size_t number) {
    if (!number || number > layout_.pageCount)
        return false;
    const auto target = pageTop(number - 1) + verticalScrollBar()->value() - 24;
    verticalScrollBar()->setValue(static_cast<int>(
        std::clamp(target, 0.0, static_cast<double>(verticalScrollBar()->maximum()))));
    setFocus();
    return true;
}
QImage PageView::pageThumbnail(std::size_t page, QSize bounds) {
    if (page >= layout_.pageCount || bounds.isEmpty())
        return {};
    restorePages(page, page);
    if (page >= layout_.pageCount)
        return {};
    const auto &sheet = layout_.pageStyle(page);
    const auto factor = std::min(bounds.width() / sheet.width, bounds.height() / sheet.height);
    QImage image(std::max(1, qRound(sheet.width * factor)),
                 std::max(1, qRound(sheet.height * factor)), QImage::Format_ARGB32_Premultiplied);
    if (auto surface = wrapImage(image)) {
        auto *canvas = surface->getCanvas();
        canvas->clear(SK_ColorWHITE);
        canvas->scale(factor, factor);
        renderer_.drawPage(*canvas, layout_, page);
        return image;
    }
    return {};
}
void PageView::format(const std::function<void(CharacterStyle &)> &command) {
    edit([&](Editor &candidate) { candidate.format(command); });
}
void PageView::align(Alignment alignment) {
    edit([&](Editor &candidate) { candidate.align(alignment); });
}
void PageView::formatParagraph(const std::function<void(ParagraphFormat &)> &command) {
    edit([&](Editor &candidate) { candidate.formatParagraph(command); });
}
void PageView::applyPreset(ParagraphPreset preset) {
    edit([&](Editor &candidate) { candidate.applyPreset(preset); });
}
void PageView::updateStyleFromSelection() {
    change([](Editor &candidate) { candidate.updateStyleFromSelection(); });
}
void PageView::applyStyle(const std::string &id) {
    edit([&](Editor &candidate) { candidate.applyStyle(id); });
}
bool PageView::createStyleFromSelection(const QString &name) {
    return change([&](Editor &candidate) { candidate.createStyleFromSelection(name.toStdString()); });
}
bool PageView::createCharacterStyleFromSelection(const QString &name) {
    return change(
        [&](Editor &candidate) { candidate.createCharacterStyleFromSelection(name.toStdString()); });
}
void PageView::applyCharacterStyle(const std::string &id) {
    edit([&](Editor &candidate) { candidate.applyCharacterStyle(id); });
}
bool PageView::renameStyle(const std::string &id, const QString &name) {
    return change([&](Editor &candidate) { candidate.renameStyle(id, name.toStdString()); });
}
bool PageView::deleteStyle(const std::string &id) {
    return change([&](Editor &candidate) { candidate.deleteStyle(id); });
}
void PageView::clearCharacterFormatting() {
    edit([](Editor &candidate) { candidate.clearCharacterFormatting(); });
}
void PageView::insertPageBreak() {
    change([](Editor &candidate) { candidate.insertPageBreak(); });
}
void PageView::setPage(PageStyle page) {
    change([&](Editor &candidate) { candidate.setPage(page); }, Edit::Document);
}
void PageView::setHeaders(PageStyle page, bool perSection) {
    change([&](Editor &candidate) {
        candidate.transact([&](Editor &e) {
            e.setBandsPerSection(perSection);
            e.setPage(page);
        });
    }, Edit::Document);
}
void PageView::undo() {
    change([&](Editor &candidate) { candidate.undo(); }, Edit::History);
}
void PageView::redo() {
    change([&](Editor &candidate) { candidate.redo(); }, Edit::History);
}
QString PageView::selectedText() const {
    const auto start = std::min(active().selection.anchor, active().selection.focus),
               end = std::max(active().selection.anchor, active().selection.focus);
    std::u16string result;
    for (auto i = start.paragraph; i <= end.paragraph; ++i) {
        if (i > start.paragraph)
            result += u'\n';
        auto text = active().document.paragraphs[i].text();
        const auto a = i == start.paragraph ? start.offset : 0,
                   b = i == end.paragraph ? end.offset : text.size();
        result += text.substr(a, b - a);
    }
    return QString::fromStdU16String(result);
}
void PageView::copy() {
    if (active().selection.anchor == active().selection.focus)
        return;
    // Plain text for any application, HTML so formatting survives a paste.
    auto *data = new QMimeData;
    data->setText(selectedText());
    data->setHtml(fragmentToHtml(active().copySelection()));
    QApplication::clipboard()->setMimeData(data);
}
void PageView::cut() {
    copy();
    insertText("");
}
void PageView::paste() {
    const auto *data = QApplication::clipboard()->mimeData();
    if (!data)
        return;
    if (data->hasHtml()) {
        try {
            auto fragment = fragmentFromHtml(data->html(), typingStyle());
            if (band_) // headers hold neither lists nor links
                for (auto &paragraph : fragment) {
                    paragraph.list = ListKind::None;
                    paragraph.listId = paragraph.listLevel = 0;
                    for (auto &run : paragraph.runs)
                        run.link.clear();
                }
            if (!fragment.empty() &&
                edit([&](Editor &candidate) { candidate.insertFragment(fragment); }, Edit::Text))
                return;
        } catch (const std::exception &error) {
            emit errorOccurred(QString::fromUtf8(error.what()));
        }
    }
    // Plain text, or HTML that could not be pasted with its formatting.
    insertText(data->text());
}
void PageView::selectAll() {
    auto &editor = band_ ? band_->editor : editor_;
    const auto &paragraphs = std::as_const(editor.document.paragraphs);
    editor.selection = {{0, 0}, {paragraphs.size() - 1, paragraphs.back().text().size()}};
    const bool composing = !preedit_.isEmpty();
    preedit_.clear();
    displayCaret_ = active().selection.focus;
    if (composing)
        refresh(false);
    else
        present(false);
}
void PageView::setZoom(double zoom) {
    if (!std::isfinite(zoom))
        return;
    zoom_ = std::clamp(zoom, 0.25, 3.0);
    updateScrollbars();
    invalidateScene();
    emit zoomChanged(zoom_);
}
void PageView::invalidateScene() {
    sceneDirty_ = true;
    selectionDirty_ = true;
    viewport()->update();
}
QRect PageView::caretRectangle() const {
    const auto caret = this->caret();
    return QRectF(pageLeft(caret.page) + caret.x * scale(), pageTop(caret.page) + caret.y * scale(), 1.5,
                  caret.height * scale())
        .toAlignedRect()
        .adjusted(-1, -1, 1, 1);
}
void PageView::paintEvent(QPaintEvent *) {
    const auto dpr = viewport()->devicePixelRatioF();
    const QSize dimensions(static_cast<int>(std::ceil(viewport()->width() * dpr)),
                           static_cast<int>(std::ceil(viewport()->height() * dpr)));
    if (dimensions.isEmpty())
        return;
    if (buffer_.size() != dimensions || buffer_.devicePixelRatio() != dpr) {
        buffer_ = QImage(dimensions, QImage::Format_ARGB32_Premultiplied);
        sceneDirty_ = true;
        selectionDirty_ = true;
    }
    if (layout_.pageCount) {
        auto last = pageAtY(0);
        while (last + 1 < layout_.pageCount && pageTop(last + 1) < viewport()->height())
            ++last;
        restorePages(pageAtY(0), last);
    }
    const auto selection = activeSelection();
    const bool selected = selection.anchor != selection.focus && preedit_.isEmpty();
    const bool paintScene = sceneDirty_, paintSelection = selected && selectionDirty_;
    if (paintScene || paintSelection) {
        if (paintSelection && selectionBuffer_.size() != dimensions)
            selectionBuffer_ = QImage(dimensions, QImage::Format_ARGB32_Premultiplied);
        auto surface = paintScene ? wrapImage(buffer_) : nullptr;
        auto overlay = paintSelection ? wrapImage(selectionBuffer_) : nullptr;
        if ((paintScene && !surface) || (paintSelection && !overlay)) {
            emit errorOccurred("Cannot allocate the Skia viewport surface");
            return;
        }
        if (surface) {
            surface->getCanvas()->clear(0xffe9e2d8);
            surface->getCanvas()->scale(dpr, dpr);
        }
        if (overlay) {
            overlay->getCanvas()->clear(SK_ColorTRANSPARENT);
            overlay->getCanvas()->scale(dpr, dpr);
        }
        const auto first = pageAtY(0);
        auto last = first;
        while (last < layout_.pageCount && pageTop(last) < viewport()->height())
            ++last;
        for (auto page = first; page < last; ++page) {
            const auto top = pageTop(page);
            const auto &sheet = layout_.pageStyle(page);
            const auto left = pageLeft(page);
            auto transform = [&](SkCanvas *canvas) {
                canvas->save();
                canvas->translate(left, top);
                canvas->scale(scale(), scale());
                canvas->clipRect(SkRect::MakeWH(sheet.width, sheet.height));
            };
            if (surface) {
                auto *canvas = surface->getCanvas();
                SkPaint shadow;
                shadow.setColor(0x18000000);
                canvas->drawRect(SkRect::MakeXYWH(left + 2, top + 3, sheet.width * scale(),
                                                  sheet.height * scale()),
                                 shadow);
                transform(canvas);
                renderer_.drawPage(*canvas, layout_, page);
                // Text everyone may edit in a read-only document is shaded, as in Word.
                if (editor_.document.protection.mode == ProtectionMode::ReadOnly)
                    for (const auto &region : editor_.document.editableRegions) {
                        const auto start = editor_.document.resolve(region.start),
                                   end = editor_.document.resolve(region.end);
                        if (start && end)
                            renderer_.drawSelection(*canvas, layout_, {*start, *end}, page, 0x30ffd400);
                    }
                canvas->restore();
            }
            if (overlay) {
                auto *canvas = overlay->getCanvas();
                transform(canvas);
                // Commented text in light yellow, under the selection.
                for (const auto &comment : editor_.document.comments)
                    if (const auto range = editor_.commentRange(comment.id))
                        renderer_.drawSelection(*canvas, layout_, *range, page, 0x55f2c230);
                renderer_.drawSelection(*canvas, activeLayout(), selection, page);
                canvas->restore();
            }
        }
        buffer_.setDevicePixelRatio(dpr);
        selectionBuffer_.setDevicePixelRatio(dpr);
        sceneDirty_ = false;
        selectionDirty_ = false;
        if (paintScene)
            emit viewportRasterized();
    }
    QPainter painter(viewport());
    painter.drawImage(QPoint(0, 0), buffer_);
    if (selected)
        painter.drawImage(QPoint(0, 0), selectionBuffer_);
    paintSpelling(painter);
    paintBandFrame(painter);
    if (hasFocus() && caretVisible_ && !selected) {
        const auto caret = this->caret();
        painter.fillRect(QRectF(pageLeft(caret.page) + caret.x * scale(),
                                pageTop(caret.page) + caret.y * scale(), 1.2,
                                caret.height * scale()),
                         palette().color(QPalette::Highlight));
    }
}
void PageView::setSpellCheck(bool enabled) {
    spellCheck_ = enabled;
    viewport()->update();
}
const std::vector<std::pair<std::size_t, std::size_t>> &
PageView::misspellings(std::size_t index) const {
    static const std::vector<std::pair<std::size_t, std::size_t>> none;
    auto &checker = SpellChecker::shared();
    if (!spellCheck_ || !checker.available() || index >= editor_.document.paragraphs.size())
        return none;
    const auto &paragraph = editor_.document.paragraphs[index];
    auto &cached = spelling_[paragraph.id];
    cached.used = ++spellingUses_;
    if (!cached.generation || cached.generation != checker.generation() ||
        cached.revision != paragraph.revision) {
        cached.ranges = checker.misspelled(paragraph.text());
        cached.ranges.shrink_to_fit();
        cached.revision = paragraph.revision;
        cached.generation = checker.generation();
        spellingBytes_ -= cached.bytes;
        // The entry, its key and the hash node's links, and its ranges.
        cached.bytes = sizeof(SpellingCache) + 4 * sizeof(void *) +
                       cached.ranges.capacity() * sizeof(cached.ranges.front());
        spellingBytes_ += cached.bytes;
        if (spellingBytes_ > spellingBudget_)
            trimSpelling(paragraph.id);
    }
    return cached.ranges;
}
void PageView::trimSpelling(std::uint64_t keep) const {
    // Evicting in batches keeps the sort rare: a quarter of the budget is freed at a time.
    std::vector<std::pair<std::uint64_t, std::uint64_t>> byUse; // (used, id)
    byUse.reserve(spelling_.size());
    for (const auto &[id, entry] : spelling_)
        if (id != keep)
            byUse.emplace_back(entry.used, id);
    std::ranges::sort(byUse);
    const auto target = spellingBudget_ - spellingBudget_ / 4;
    for (const auto &[used, id] : byUse) {
        if (spellingBytes_ <= target)
            break;
        const auto found = spelling_.find(id);
        spellingBytes_ -= found->second.bytes;
        spelling_.erase(found);
    }
}
void PageView::paintSpelling(QPainter &painter) {
    if (!spellCheck_ || !preedit_.isEmpty() || !SpellChecker::shared().available())
        return;
    const auto caret = editor_.selection.focus;
    const bool collapsed = editor_.selection.anchor == editor_.selection.focus;
    QPen pen(QColor(0xd0, 0x30, 0x30));
    pen.setWidthF(std::max(1.0, scale() * 0.8));
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(pen);
    const auto height = viewport()->height();
    const auto firstPage = pageAtY(-4), lastPage = pageAtY(height + 4);
    for (const auto &line : layout_.linesOnPages(firstPage, lastPage)) {
        const auto y = pageTop(line.page) + (line.baseline + 2) * scale();
        if (y < -4 || y > height + 4)
            continue;
        for (const auto &[start, end] : misspellings(line.paragraph)) {
            if (end <= line.start || start >= line.end)
                continue;
            // Leave the word being typed alone.
            if (collapsed && caret.paragraph == line.paragraph && start <= caret.offset &&
                caret.offset <= end)
                continue;
            const auto a = std::max(start, line.start), b = std::min(end, line.end);
            double x1 = -1, x2 = -1;
            for (const auto &[offset, x] : line.caretStops) {
                if (offset == a)
                    x1 = x;
                if (offset == b)
                    x2 = x;
            }
            if (x1 < 0 || x2 < 0)
                continue;
            if (x1 > x2)
                std::swap(x1, x2);
            const double left = pageLeft(line.page) + (line.x + x1) * scale(),
                         right = pageLeft(line.page) + (line.x + x2) * scale();
            const double step = std::max(2.0, 2.0 * scale());
            QPainterPath wave(QPointF(left, y));
            bool up = true;
            for (double x = left + step; x < right + step / 2; x += step, up = !up)
                wave.lineTo(std::min(x, right), y + (up ? -step / 2 : 0));
            painter.drawPath(wave);
        }
    }
    painter.restore();
}
bool PageView::replaceRange(std::size_t paragraph, std::size_t start, std::size_t end,
                            const QString &text) {
    return change([&](Editor &candidate) {
        candidate.selection = {{paragraph, start}, {paragraph, end}};
        candidate.typingStyle = candidate.document.styleAt({paragraph, start + (start < end)});
        candidate.replace(text.toStdU16String());
    }, Edit::Text, Selection{{paragraph, start}, {paragraph, end}});
}
void PageView::contextMenuEvent(QContextMenuEvent *event) {
    QMenu menu(this);
    menu.setObjectName("documentContextMenu");
    if (band_) {
        const bool selected = activeSelection().anchor != activeSelection().focus;
        menu.addAction("Cut", this, &PageView::cut)->setEnabled(selected);
        menu.addAction("Copy", this, &PageView::copy)->setEnabled(selected);
        menu.addAction("Paste", this, &PageView::paste);
        menu.addSeparator();
        menu.addAction("Insert page number", this, [this] { insertText("{PAGE}"); });
        menu.addAction("Insert page count", this, [this] { insertText("{NUMPAGES}"); });
        menu.addSeparator();
        menu.addAction("Close header and footer", this, &PageView::closeBand);
        menu.exec(event->globalPos());
        return;
    }
    const auto position = positionAt(event->pos());
    const auto &ranges = misspellings(position.paragraph);
    const auto hit = std::find_if(ranges.begin(), ranges.end(), [&](const auto &range) {
        return range.first <= position.offset && position.offset <= range.second;
    });
    if (hit != ranges.end()) {
        const auto [start, end] = *hit;
        const auto paragraph = position.paragraph;
        const auto word = QString::fromStdU16String(
            editor_.document.paragraphs[paragraph].text().substr(start, end - start));
        const auto suggestions = SpellChecker::shared().suggestions(word);
        for (const auto &suggestion : suggestions) {
            auto *action = menu.addAction(suggestion);
            auto font = action->font();
            font.setBold(true);
            action->setFont(font);
            connect(action, &QAction::triggered, this, [this, paragraph, start, end, suggestion] {
                replaceRange(paragraph, start, end, suggestion);
            });
        }
        if (suggestions.isEmpty())
            menu.addAction("No suggestions")->setEnabled(false);
        menu.addSeparator();
        connect(menu.addAction("Add to dictionary"), &QAction::triggered, this, [this, word] {
            SpellChecker::shared().addToDictionary(word);
            viewport()->update();
        });
        connect(menu.addAction("Ignore"), &QAction::triggered, this, [this, word] {
            SpellChecker::shared().ignore(word);
            viewport()->update();
        });
        menu.addSeparator();
    }
    if (const auto link = linkAt(position); !link.empty()) {
        connect(menu.addAction("Open link"), &QAction::triggered, this,
                [this, link] { openLink(link); });
        connect(menu.addAction("Edit link…"), &QAction::triggered, this, [this, position] {
            moveCaret(position, false);
            emit editLinkRequested();
        });
        connect(menu.addAction("Remove link"), &QAction::triggered, this, [this, position] {
            moveCaret(position, false);
            setLink({});
        });
        menu.addSeparator();
    }
    const bool selected = editor_.selection.anchor != editor_.selection.focus;
    auto *cutAction = menu.addAction("Cut", this, &PageView::cut);
    auto *copyAction = menu.addAction("Copy", this, &PageView::copy);
    auto *pasteAction = menu.addAction("Paste", this, &PageView::paste);
    pasteAction->setEnabled(allowed(Edit::Text, std::nullopt));
    cutAction->setEnabled(selected && allowed(Edit::Text, std::nullopt));
    copyAction->setEnabled(selected);
    menu.exec(event->globalPos());
}
void PageView::resizeEvent(QResizeEvent *event) {
    QAbstractScrollArea::resizeEvent(event);
    updateScrollbars();
    invalidateScene();
}
void PageView::moveCaret(Position position, bool extend) {
    if (auto *input = QApplication::inputMethod())
        input->commit();
    auto &editor = band_ ? band_->editor : editor_;
    if (band_) // never inside a page number
        position.offset = outsideBandField(
            std::as_const(editor.document.paragraphs)[position.paragraph].text(), position.offset,
            position < editor.selection.focus ? -1 : 1);
    editor.selection.focus = position;
    if (!extend)
        editor.selection.anchor = position;
    editor.typingStyle = editor.document.styleAt(position);
    const bool composing = !preedit_.isEmpty();
    preedit_.clear();
    displayCaret_ = active().selection.focus;
    if (composing)
        refresh(false);
    else
        present(false);
}
namespace {
// With the caret next to a page number, selects it, so that it is deleted as one.
void takeField(Editor &editor, bool backward) {
    auto &[anchor, focus] = editor.selection;
    if (anchor != focus)
        return;
    const auto text = std::as_const(editor.document.paragraphs)[focus.paragraph].text();
    if (backward)
        anchor.offset -= bandFieldBefore(text, focus.offset);
    else
        focus.offset += bandFieldAfter(text, focus.offset);
}
} // namespace
void PageView::keyPressEvent(QKeyEvent *event) {
    if (event->matches(QKeySequence::Undo)) {
        undo();
        return;
    }
    if (event->matches(QKeySequence::Redo)) {
        redo();
        return;
    }
    if (event->matches(QKeySequence::Copy)) {
        copy();
        return;
    }
    if (event->matches(QKeySequence::Cut)) {
        cut();
        return;
    }
    if (event->matches(QKeySequence::Paste)) {
        paste();
        return;
    }
    if (event->matches(QKeySequence::SelectAll)) {
        selectAll();
        return;
    }
    if (event->matches(QKeySequence::Bold)) {
        const bool value = !active().typingStyle.bold;
        format([value](auto &s) { s.bold = value; });
        return;
    }
    if (event->matches(QKeySequence::Italic)) {
        const bool value = !active().typingStyle.italic;
        format([value](auto &s) { s.italic = value; });
        return;
    }
    if (event->matches(QKeySequence::Underline)) {
        const bool value = !active().typingStyle.underline;
        format([value](auto &s) {
            s.underline = value;
            s.underlineStyle = UnderlineStyle::Single;
        });
        return;
    }
    if (event->modifiers().testFlag(Qt::ControlModifier) &&
        !event->modifiers().testFlag(Qt::AltModifier) &&
        (event->key() == Qt::Key_Equal || event->key() == Qt::Key_Plus)) {
        const auto target = event->modifiers().testFlag(Qt::ShiftModifier) ?
            TextBaseline::Superscript : TextBaseline::Subscript;
        const auto value = active().typingStyle.baseline == target ? TextBaseline::Normal : target;
        format([value](auto &s) { s.baseline = value; });
        return;
    }
    if (band_ && event->key() == Qt::Key_Escape) {
        closeBand();
        return;
    }
    const bool extend = event->modifiers().testFlag(Qt::ShiftModifier);
    auto position = active().selection.focus;
    const auto text = active().document.paragraphs[position.paragraph].text();
    switch (event->key()) {
    case Qt::Key_Backspace:
        edit([&](Editor &candidate) { if (band_)
                    takeField(candidate, true);
                candidate.eraseBackward(); }, Edit::Text, eraseRange(true));
        return;
    case Qt::Key_Delete:
        edit([&](Editor &candidate) { if (band_)
                    takeField(candidate, false);
                candidate.eraseForward(); }, Edit::Text, eraseRange(false));
        return;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        if (event->modifiers().testFlag(Qt::ControlModifier))
            insertPageBreak();
        else
            edit([](Editor &candidate) { candidate.insertParagraphBreak(); }, Edit::Text);
        return;
    case Qt::Key_Tab:
        // In a table, Tab moves to the next cell (adding a row after the last one).
        if (active().selectedCell())
            edit([](Editor &candidate) { candidate.nextCell(); });
        else
            insertText("\t");
        return;
    case Qt::Key_Backtab:
        if (active().selectedCell())
            edit([](Editor &candidate) { candidate.nextCell(true); });
        return;
    case Qt::Key_Left:
        if (position.offset)
            position.offset =
                previousGrapheme(active().document.paragraphs[position.paragraph], position.offset);
        else if (position.paragraph) {
            --position.paragraph;
            position.offset = active().document.paragraphs[position.paragraph].text().size();
        }
        moveCaret(position, extend);
        return;
    case Qt::Key_Right:
        if (position.offset < text.size())
            position.offset =
                nextGrapheme(active().document.paragraphs[position.paragraph], position.offset);
        else if (position.paragraph + 1 < active().document.paragraphs.size()) {
            ++position.paragraph;
            position.offset = 0;
        }
        moveCaret(position, extend);
        return;
    case Qt::Key_Home:
    case Qt::Key_End:
        if (event->modifiers().testFlag(Qt::ControlModifier))
            position = event->key() == Qt::Key_Home
                           ? Position{}
                           : Position{active().document.paragraphs.size() - 1,
                                      active().document.paragraphs.back().text().size()};
        else
            for (const auto &line : activeLayout().lines)
                if (line.paragraph == position.paragraph && position.offset >= line.start &&
                    position.offset <= line.end) {
                    position.offset = event->key() == Qt::Key_Home ? line.start : line.end;
                    break;
                }
        moveCaret(position, extend);
        return;
    case Qt::Key_Up:
    case Qt::Key_Down: {
        const auto caret = activeLayout().caret(position);
        const int direction = event->key() == Qt::Key_Up ? -1 : 1;
        if (band_) {
            moveCaret(band_->layout.hitTest(
                          caret.x, caret.y + direction * caret.height + caret.height / 2, caret.page),
                      extend);
            return;
        }
        auto page = caret.page;
        double y = caret.y + direction * caret.height + caret.height / 2;
        const auto &sheet = layout_.pageStyle(page);
        if (y < sheet.marginTop && page) {
            --page;
            y = layout_.pageStyle(page).height - layout_.pageStyle(page).marginBottom - 1;
        } else if (y > sheet.height - sheet.marginBottom && page + 1 < layout_.pageCount) {
            ++page;
            y = layout_.pageStyle(page).marginTop;
        }
        restorePages(page, page);
        moveCaret(layout_.hitTest(caret.x, y, page), extend);
        return;
    }
    default:
        break;
    }
    if (!event->text().isEmpty() && !event->modifiers().testFlag(Qt::ControlModifier) &&
        !event->modifiers().testFlag(Qt::MetaModifier)) {
        insertText(event->text());
        return;
    }
    QAbstractScrollArea::keyPressEvent(event);
}
Position PageView::positionAt(QPointF point) const {
    if (band_) {
        const auto page = band_->page;
        return band_->layout.hitTest((point.x() - pageLeft(page)) / scale(),
                                     (point.y() - pageTop(page)) / scale(), page);
    }
    const auto page = pageAtY(point.y());
    const double x = (point.x() - pageLeft(page)) / scale();
    const double y = (point.y() - pageTop(page)) / scale();
    const FloatingBox *front = nullptr;
    for (const auto &box : layout_.floatingImages)
        if (box.page == page && !box.image.floating->behindText &&
            x >= box.x && x <= box.x + box.image.width &&
            y >= box.y && y <= box.y + box.image.height &&
            (!front || box.image.floating->relativeHeight >= front->image.floating->relativeHeight))
            front = &box;
    if (front)
        if (const auto position = editor_.document.resolve(front->anchor))
            return *position;
    return layout_.hitTest(x, y, page);
}
void PageView::mousePressEvent(QMouseEvent *event) {
    if (event->button() == Qt::LeftButton) {
        setFocus();
        if (band_) {
            // The header or footer clicked, also on another page; the text needs a double
            // click, as in Word.
            std::size_t page = 0;
            const auto header = bandAt(event->position(), page);
            const bool extend = event->modifiers().testFlag(Qt::ShiftModifier);
            if (!header)
                return;
            if (!extend && (page != band_->page || *header != band_->place.header))
                editBand(page, *header);
            moveCaret(positionAt(event->position()), extend);
            return;
        }
        const auto position = positionAt(event->position());
        // Ctrl+click follows a link, as in Word.
        if (event->modifiers().testFlag(Qt::ControlModifier))
            if (const auto link = linkAt(position); !link.empty()) {
                openLink(link);
                return;
            }
        moveCaret(position, event->modifiers().testFlag(Qt::ShiftModifier));
        // Clicking a check box ticks or clears it, as in Word.
        if (event->modifiers() == Qt::NoModifier)
            for (const auto &control : editor_.document.controls) {
                if (control.kind != ContentControlKind::CheckBox)
                    continue;
                const auto start = editor_.document.resolve(control.start), end = editor_.document.resolve(control.end);
                if (start && end && *start <= position && position <= *end && *start != *end) {
                    setContentControlChecked(control.id, !control.checked);
                    break;
                }
            }
    } else
        QAbstractScrollArea::mousePressEvent(event);
}
void PageView::mouseDoubleClickEvent(QMouseEvent *event) {
    std::size_t page = 0;
    const auto header = event->button() == Qt::LeftButton ? bandAt(event->position(), page)
                                                          : std::nullopt;
    if (header && !band_) {
        if (editBand(page, *header))
            moveCaret(positionAt(event->position()), false);
        return;
    }
    if (!header && band_ && event->button() == Qt::LeftButton)
        closeBand();
    mousePressEvent(event);
}
void PageView::mouseMoveEvent(QMouseEvent *event) {
    if (event->buttons().testFlag(Qt::LeftButton)) {
        std::size_t page = 0;
        if (!band_ || bandAt(event->position(), page)) // not a drag that began in the text
            moveCaret(positionAt(event->position()), true);
    } else if (!band_) {
        const auto position = positionAt(event->position());
        QStringList hints;
        if (const auto link = linkAt(position); !link.empty())
            hints += QString::fromStdString(link) + "\nCtrl+click to open";
        if (const auto change = changeAt(position); !change.isEmpty())
            hints += change;
        if (hints.isEmpty())
            QToolTip::hideText();
        else
            QToolTip::showText(event->globalPosition().toPoint(), hints.join("\n"), viewport());
    }
}
void PageView::inputMethodEvent(QInputMethodEvent *event) {
    if (!event->commitString().isEmpty() && !allowed(Edit::Text, std::nullopt)) {
        emit editRefused("This part of the document is protected (" + protectionSummary() + ")");
        event->ignore();
        return;
    }
    if (event->replacementLength() || event->replacementStart()) {
        emit errorOccurred("Input-method replacement ranges are not supported yet");
        event->ignore();
        return;
    }
    if (!event->commitString().isEmpty())
        insertText(event->commitString());
    preedit_ = event->preeditString();
    refresh(false);
    event->accept();
}
QVariant PageView::inputMethodQuery(Qt::InputMethodQuery query) const {
    const auto caret = this->caret();
    switch (query) {
    case Qt::ImCursorRectangle:
        return QRectF(pageLeft(caret.page) + caret.x * scale(), pageTop(caret.page) + caret.y * scale(), 1,
                      caret.height * scale());
    case Qt::ImSurroundingText:
        return QString::fromStdU16String(
            activeDocument().paragraphs[activeSelection().focus.paragraph].text());
    case Qt::ImCursorPosition:
        return static_cast<int>(activeSelection().focus.offset);
    case Qt::ImAnchorPosition:
        return static_cast<int>(activeSelection().anchor.offset);
    case Qt::ImCurrentSelection:
        return selectedText();
    default:
        return QAbstractScrollArea::inputMethodQuery(query);
    }
}
void PageView::focusInEvent(QFocusEvent *event) {
    QAbstractScrollArea::focusInEvent(event);
    caretVisible_ = true;
    blink_.start();
    viewport()->update();
}
void PageView::focusOutEvent(QFocusEvent *event) {
    QAbstractScrollArea::focusOutEvent(event);
    blink_.stop();
    caretVisible_ = false;
    viewport()->update();
}
void PageView::wheelEvent(QWheelEvent *event) {
    if (event->modifiers().testFlag(Qt::ControlModifier)) {
        setZoom(zoom_ * (event->angleDelta().y() > 0 ? 1.1 : 1 / 1.1));
        event->accept();
    } else
        QAbstractScrollArea::wheelEvent(event);
}
void PageView::configurePrinter(QPrinter &printer) const {
    const auto &page = layout_.pageStyle(0);
    const bool landscape = page.width > page.height;
    const QPageSize size(QSizeF(std::min(page.width, page.height), std::max(page.width, page.height)),
                         QPageSize::Point, {}, QPageSize::FuzzyMatch);
    printer.setFullPage(true);
    printer.setPageLayout(QPageLayout(size,
                                      landscape ? QPageLayout::Landscape : QPageLayout::Portrait,
                                      QMarginsF(0, 0, 0, 0), QPageLayout::Point));
}
Layout &PageView::committedLayout(Layout &composed) {
    auto &engine = this->engine(); // stops background pagination, which may move the layout
    if (preedit_.isEmpty() && layout_.complete)
        return layout_;
    composed = engine.compose(editor_.document, withoutGlyphs());
    return composed;
}
void PageView::print(QPrinter &printer) {
    // Released pages are restored, drawn once and released again, one at a time.
    Layout composed;
    auto &committed = committedLayout(composed);
    PageRenderer renderer(0);
    renderer.synchronize(committed, false);
    const auto count = static_cast<int>(committed.pageCount);
    int first = 1, last = count;
    if (printer.printRange() == QPrinter::PageRange && printer.fromPage() > 0) {
        first = std::max(1, printer.fromPage());
        last = std::min(count, printer.toPage() > 0 ? printer.toPage() : count);
    } else if (printer.printRange() == QPrinter::CurrentPage) {
        first = last = static_cast<int>(layout_.caret(editor_.selection.focus).page) + 1;
    }
    if (first > last)
        return;
    QPainter painter;
    if (!painter.begin(&printer))
        throw std::runtime_error("The printer could not be started");
    // Rasterize one page at a time; 300 dpi is ample for text and bounds memory use.
    const double dpi = std::min(300, std::max(72, printer.resolution()));
    for (int page = first; page <= last; ++page) {
        const auto &sheet = committed.pageStyle(static_cast<std::size_t>(page - 1));
        if (page != first) {
            // Sections may change the paper size or orientation.
            const bool landscape = sheet.width > sheet.height;
            printer.setPageLayout(QPageLayout(
                QPageSize(QSizeF(std::min(sheet.width, sheet.height),
                                 std::max(sheet.width, sheet.height)),
                          QPageSize::Point, {}, QPageSize::FuzzyMatch),
                landscape ? QPageLayout::Landscape : QPageLayout::Portrait, QMarginsF(0, 0, 0, 0),
                QPageLayout::Point));
            if (!printer.newPage())
                throw std::runtime_error("The printer rejected a new page");
        }
        const QRectF target(QPointF(0, 0), QSizeF(printer.width(), printer.height()));
        QImage image(static_cast<int>(std::ceil(sheet.width * dpi / 72)),
                     static_cast<int>(std::ceil(sheet.height * dpi / 72)),
                     QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::white);
        auto surface = SkSurfaces::WrapPixels(
            SkImageInfo::Make(image.width(), image.height(), kBGRA_8888_SkColorType,
                              kPremul_SkAlphaType),
            image.bits(), static_cast<size_t>(image.bytesPerLine()));
        if (!surface)
            throw std::runtime_error("Could not prepare the page for printing");
        surface->getCanvas()->scale(static_cast<float>(dpi / 72), static_cast<float>(dpi / 72));
        const auto index = static_cast<std::size_t>(page - 1);
        const bool released = committed.released(index, index);
        if (released && !engine().restore(editor_.document, committed, index, index))
            throw std::runtime_error("The page could not be prepared for printing");
        renderer.drawPage(*surface->getCanvas(), committed, index);
        if (released)
            LayoutEngine::release(committed, index, index);
        painter.drawImage(target, image);
    }
    if (!painter.end())
        throw std::runtime_error("Printing did not finish");
}
void PageView::exportPdf(const QString &path) {
    // Export the committed scene; preedit text never enters persisted files.
    Layout composed;
    const auto bytes = renderPdf(engine(), editor_.document, committedLayout(composed));
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) ||
        file.write(bytes.data(), static_cast<qint64>(bytes.size())) !=
            static_cast<qint64>(bytes.size()) ||
        !file.commit())
        throw std::runtime_error("Could not atomically save the PDF");
}
} // namespace wf
