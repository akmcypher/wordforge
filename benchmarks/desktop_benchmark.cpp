#include "apps/desktop/main_window.hpp"
#include "apps/desktop/recovery_file.hpp"
#include "core/formats/document_file.hpp"
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QMessageBox>
#include <QPushButton>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTimer>
#include <QScrollBar>
#include <optional>
#include <QPainter>
#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <string_view>
#include <vector>
#ifdef _WIN32
#include <windows.h>

#include <psapi.h>
#else
#include <sys/resource.h>
#endif

namespace {
// Committed private memory now and at its peak: unlike the working set, these do not
// change when the system pages or compresses memory.
double committedMiB() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS_EX counters{};
    if (!GetProcessMemoryInfo(GetCurrentProcess(),
                              reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&counters), sizeof(counters)))
        return 0;
    return counters.PrivateUsage / (1024.0 * 1024.0);
#else
    return 0;
#endif
}
double peakCommittedMiB() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS counters{};
    if (!GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)))
        return 0;
    return counters.PeakPagefileUsage / (1024.0 * 1024.0);
#else
    return 0;
#endif
}
double peakMiB() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS counters{};
    if (!GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)))
        return 0;
    return counters.PeakWorkingSetSize / (1024.0 * 1024.0);
#else
    rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage))
        return 0;
    return usage.ru_maxrss / 1024.0;
#endif
}
bool positiveInt(std::string_view text, int &value) {
    const auto end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), end, value);
    return parsed.ec == std::errc{} && parsed.ptr == end && value > 0;
}
} // namespace

int main(int argc, char **argv) {
    QElapsedTimer startup;
    startup.start();
    QApplication app(argc, argv);
    QApplication::setStyle("Fusion");
#ifdef _WIN32
    QApplication::setFont(QFont("Segoe UI", 10));
#endif
    if (argc > 1 && std::strcmp(argv[1], "--open") == 0) {
        int paragraphs = 16000;
        const std::string_view extension = argc > 3 ? argv[3] : "docx";
        const auto *format = wf::documentFormatForExtension(extension);
        if (argc > 4 || (argc > 2 && !positiveInt(argv[2], paragraphs)) || !format ||
            !format->canSave) {
            std::fputs("Usage: wordforge_desktop_benchmark --open [paragraphs] [docx|wfg|odt]\n",
                       stderr);
            return 2;
        }
        // Opening a file from disk: once with openFile, which reads, parses and
        // validates before returning, and once in the background, timing each event-loop
        // pass until the document is shown. The longest pass is how long input could wait.
        wf::Document document;
        document.paragraphs.clear();
        for (int i = 0; i < paragraphs; ++i) {
            wf::Paragraph paragraph(document.allocateId());
            paragraph.runs = {{u"Long document paragraph used to measure opening time.", {}}};
            document.paragraphs.push_back(std::move(paragraph));
        }
        QTemporaryDir directory;
        const auto path =
            QDir(directory.path()).filePath("long." + QString::fromLatin1(extension.data(), extension.size()));
        {
            const auto bytes = wf::writeDocumentFile(format->format, document);
            QFile file(path);
            if (!file.open(QIODevice::WriteOnly) ||
                file.write(bytes.data(), static_cast<qint64>(bytes.size())) !=
                    static_cast<qint64>(bytes.size()))
                return 1;
        }
        const auto fileMiB = QFileInfo(path).size() / (1024.0 * 1024.0);
        wf::MainWindow window;
        window.show();
        QApplication::processEvents();
        QElapsedTimer opened;
        opened.start();
        window.openFile(path);
        const auto blocking = opened.nsecsElapsed() / 1e6;
        if (window.pageView()->document().paragraphs.size() < std::size_t(paragraphs))
            return 1;
        window.pageView()->setDocument({});
        QApplication::processEvents();
        std::vector<double> passes;
        opened.restart();
        window.openFileInBackground(path);
        passes.push_back(opened.nsecsElapsed() / 1e6); // the call itself
        while (window.opening() ||
               window.pageView()->document().paragraphs.size() < std::size_t(paragraphs)) {
            QElapsedTimer pass;
            pass.start();
            QApplication::processEvents(QEventLoop::WaitForMoreEvents, 5);
            passes.push_back(pass.nsecsElapsed() / 1e6);
        }
        const auto shown = opened.nsecsElapsed() / 1e6;
        std::printf("format,paragraphs,file_mib,open_file_ms,background_shown_ms,"
                    "max_background_pass_ms\n"
                    "%s,%d,%.2f,%.2f,%.2f,%.2f\n",
                    format->extension.data(), paragraphs, fileMiB, blocking, shown,
                    *std::max_element(passes.begin(), passes.end()));
        return 0;
    }
    if (argc > 1 && std::strcmp(argv[1], "--pdf") == 0) {
        int paragraphs = 32000;
        if (argc > 3 || (argc > 2 && !positiveInt(argv[2], paragraphs))) {
            std::fputs("Usage: wordforge_desktop_benchmark --pdf [paragraphs]\n", stderr);
            return 2;
        }
        // Exporting a paginated N-paragraph document to PDF: the time, and committed memory
        // before and at its peak (which includes pagination's own peak).
        wf::Document document;
        document.paragraphs.clear();
        for (int i = 0; i < paragraphs; ++i) {
            wf::Paragraph paragraph(document.allocateId());
            paragraph.runs = {{u"Long document paragraph used to measure PDF export.", {}}};
            document.paragraphs.push_back(std::move(paragraph));
        }
        wf::MainWindow window;
        auto *view = window.pageView();
        view->setDocument(std::move(document));
        window.show();
        while (!view->layout().complete)
            QApplication::processEvents();
        const auto before = committedMiB(), peakBefore = peakCommittedMiB();
        QTemporaryDir directory;
        const auto path = QDir(directory.path()).filePath("export.pdf");
        QElapsedTimer exported;
        exported.start();
        view->exportPdf(path);
        const auto exportMs = exported.nsecsElapsed() / 1e6;
        std::printf("paragraphs,pages,export_ms,pdf_mib,committed_before_mib,"
                    "peak_before_mib,peak_after_mib,committed_after_mib\n"
                    "%d,%zu,%.0f,%.2f,%.1f,%.1f,%.1f,%.1f\n",
                    paragraphs, view->layout().pageCount, exportMs,
                    QFileInfo(path).size() / (1024.0 * 1024.0), before, peakBefore,
                    peakCommittedMiB(), committedMiB());
        return 0;
    }
    if (argc > 1 && std::strcmp(argv[1], "--recover-draft") == 0) {
        int paragraphs = 80000;
        if (argc > 3 || (argc > 2 && !positiveInt(argv[2], paragraphs))) {
            std::fputs("Usage: wordforge_desktop_benchmark --recover-draft [paragraphs]\n",
                       stderr);
            return 2;
        }
        // Restoring a draft left by an earlier session: the longest event-loop pass (the
        // call itself counts as one) from answering Restore until the draft is shown. The
        // recovery directory is Qt's test location, apart from the user's.
        QStandardPaths::setTestModeEnabled(true);
        const QDir recovery(wf::RecoveryFile::directory());
        for (const auto &name : recovery.entryList({"*.wfg", "*.lock"}, QDir::Files))
            QFile::remove(recovery.filePath(name));
        {
            wf::Document document;
            document.paragraphs.clear();
            for (int i = 0; i < paragraphs; ++i) {
                wf::Paragraph paragraph(document.allocateId());
                paragraph.runs = {{u"Long document paragraph used to measure draft recovery.", {}}};
                document.paragraphs.push_back(std::move(paragraph));
            }
            wf::RecoveryFile draft(wf::RecoveryFile::newPath());
            draft.write(document);
        }
        wf::MainWindow window;
        window.show();
        QApplication::processEvents();
        QElapsedTimer answered;
        QTimer answering;
        answering.setInterval(1);
        QObject::connect(&answering, &QTimer::timeout, [&] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                answered.start();
                box->button(QMessageBox::Yes)->click();
            }
        });
        answering.start();
        window.recoverDrafts();
        std::vector<double> passes{answered.nsecsElapsed() / 1e6};
        while (window.opening() ||
               window.pageView()->document().paragraphs.size() < std::size_t(paragraphs)) {
            QElapsedTimer pass;
            pass.start();
            QApplication::processEvents(QEventLoop::WaitForMoreEvents, 5);
            passes.push_back(pass.nsecsElapsed() / 1e6);
            if (answered.elapsed() > 60000)
                return 1;
        }
        const auto shown = answered.nsecsElapsed() / 1e6;
        std::printf("paragraphs,shown_ms,longest_pass_ms\n%d,%.2f,%.2f\n", paragraphs, shown,
                    *std::max_element(passes.begin(), passes.end()));
        return 0;
    }
    if (argc > 1 && std::strcmp(argv[1], "--save") == 0) {
        int paragraphs = 80000;
        const std::string_view extension = argc > 3 ? argv[3] : "wfg";
        const auto *format = wf::documentFormatForExtension(extension);
        if (argc > 4 || (argc > 2 && !positiveInt(argv[2], paragraphs)) || !format ||
            !format->canSave) {
            std::fputs("Usage: wordforge_desktop_benchmark --save [paragraphs] [wfg|docx|odt|txt]\n",
                       stderr);
            return 2;
        }
        // Saving a long document: once with saveFile, which serializes and writes before
        // returning (what Ctrl+S did), and once in the background, timing each event-loop
        // pass (the call itself counts as one) until the window shows it saved.
        wf::Document document;
        document.paragraphs.clear();
        for (int i = 0; i < paragraphs; ++i) {
            wf::Paragraph paragraph(document.allocateId());
            paragraph.runs = {{u"Long document paragraph used to measure saving.", {}}};
            document.paragraphs.push_back(std::move(paragraph));
        }
        QTemporaryDir directory;
        const auto path = QDir(directory.path())
                              .filePath("long." + QString::fromLatin1(extension.data(),
                                                                      extension.size()));
        wf::MainWindow window;
        auto *view = window.pageView();
        view->setDocument(std::move(document));
        window.show();
        while (!view->layout().complete)
            QApplication::processEvents();
        QElapsedTimer timer;
        timer.start();
        window.saveFile(path);
        const auto blocking = timer.nsecsElapsed() / 1e6;
        view->insertText("x");
        QApplication::processEvents();
        std::vector<double> passes;
        timer.restart();
        window.saveFileInBackground(path);
        passes.push_back(timer.nsecsElapsed() / 1e6);
        // A plain-text export does not mark the document saved.
        const bool formatted = format->format != wf::DocumentFormat::PlainText;
        while (window.saving() || (formatted && window.windowTitle().contains(" *"))) {
            QElapsedTimer pass;
            pass.start();
            QApplication::processEvents(QEventLoop::WaitForMoreEvents, 5);
            passes.push_back(pass.nsecsElapsed() / 1e6);
            if (timer.elapsed() > 60000)
                return 1;
        }
        const auto saved = timer.nsecsElapsed() / 1e6;
        std::printf("format,paragraphs,file_mib,save_file_ms,background_saved_ms,"
                    "max_background_pass_ms\n%s,%d,%.2f,%.2f,%.2f,%.2f\n",
                    format->extension.data(), paragraphs,
                    QFileInfo(path).size() / (1024.0 * 1024.0), blocking, saved,
                    *std::max_element(passes.begin(), passes.end()));
        return 0;
    }
    if (argc > 1 && std::strcmp(argv[1], "--recovery") == 0) {
        int paragraphs = 32000;
        if (argc > 3 || (argc > 2 && !positiveInt(argv[2], paragraphs))) {
            std::fputs("Usage: wordforge_desktop_benchmark --recovery [paragraphs]\n", stderr);
            return 2;
        }
        // The periodic recovery snapshot of an unsaved document: how long the timer's
        // handler takes, and how long until its result is shown.
        wf::Document document;
        document.paragraphs.clear();
        for (int i = 0; i < paragraphs; ++i) {
            wf::Paragraph paragraph(document.allocateId());
            paragraph.runs = {{u"Long document paragraph used to measure recovery snapshots.", {}}};
            document.paragraphs.push_back(std::move(paragraph));
        }
        wf::MainWindow window;
        auto *view = window.pageView();
        view->setDocument(std::move(document));
        window.show();
        while (!view->layout().complete)
            QApplication::processEvents();
        auto *timer = window.findChild<QTimer *>("recoveryTimer");
        if (!timer)
            return 1;
        // The timer may have fired by itself while paginating.
        while (window.savingRecovery())
            QApplication::processEvents(QEventLoop::WaitForMoreEvents, 5);
        window.statusBar()->clearMessage();
        QElapsedTimer handler;
        handler.start();
        QMetaObject::invokeMethod(timer, "timeout");
        const auto handlerMs = handler.nsecsElapsed() / 1e6;
        // Then every event-loop pass until the snapshot's result is shown (at most 60 s).
        double longest = handlerMs;
        while (window.statusBar()->currentMessage().isEmpty() && handler.elapsed() < 60000) {
            QElapsedTimer pass;
            pass.start();
            QApplication::processEvents(QEventLoop::WaitForMoreEvents, 5);
            longest = std::max(longest, pass.nsecsElapsed() / 1e6);
        }
        const auto snapshotMs = handler.nsecsElapsed() / 1e6;
        std::printf("paragraphs,pages,snapshot_handler_ms,longest_pass_ms,snapshot_ms,status\n"
                    "%d,%zu,%.2f,%.2f,%.0f,%s\n",
                    paragraphs, view->layout().pageCount, handlerMs, longest, snapshotMs,
                    qPrintable(window.statusBar()->currentMessage()));
        return 0;
    }
    if (argc > 1 && std::strcmp(argv[1], "--reflow") == 0) {
        int paragraphs = 32000;
        if (argc > 3 || (argc > 2 && !positiveInt(argv[2], paragraphs))) {
            std::fputs("Usage: wordforge_desktop_benchmark --reflow [paragraphs]\n", stderr);
            return 2;
        }
        // Pressing Enter at the start of a paginated document moves every later line, so the
        // rest is paginated again on the background thread. Reports how long that takes, the
        // longest event-loop pass meanwhile, and committed memory once the first pagination
        // is complete.
        wf::Document document;
        document.paragraphs.clear();
        for (int i = 0; i < paragraphs; ++i) {
            wf::Paragraph paragraph(document.allocateId());
            paragraph.runs = {{u"Long document paragraph used to measure pagination again.", {}}};
            document.paragraphs.push_back(std::move(paragraph));
        }
        wf::MainWindow window;
        auto *view = window.pageView();
        view->setDocument(std::move(document));
        window.show();
        while (!view->layout().complete)
            QApplication::processEvents();
        const auto committed = committedMiB();
        view->setFocus();
        QKeyEvent home(QEvent::KeyPress, Qt::Key_Home, Qt::ControlModifier);
        QApplication::sendEvent(view, &home);
        QElapsedTimer reflowed;
        reflowed.start();
        QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
        QApplication::sendEvent(view, &enter);
        const auto handled = reflowed.nsecsElapsed() / 1e6;
        double longest = 0;
        while (!view->layout().complete) {
            QElapsedTimer pass;
            pass.start();
            QApplication::processEvents();
            longest = std::max(longest, pass.nsecsElapsed() / 1e6);
        }
        std::printf("paragraphs,pages,committed_mib,enter_ms,paginated_again_ms,longest_pass_ms\n"
                    "%d,%zu,%.1f,%.2f,%.2f,%.2f\n",
                    paragraphs, view->layout().pageCount, committed, handled,
                    reflowed.nsecsElapsed() / 1e6, longest);
        return 0;
    }
    if (argc > 1 && std::strcmp(argv[1], "--report") == 0) {
        int pages = 1000;
        const std::string_view kind = argc > 3 ? argv[3] : "many";
        if (argc > 4 || (argc > 2 && !positiveInt(argv[2], pages)) ||
            (kind != "many" && kind != "one" && kind != "merged" && kind != "prose")) {
            std::fputs("Usage: wordforge_desktop_benchmark --report [pages] [many|one|merged|prose]\n",
                       stderr);
            return 2;
        }
        // About `pages` pages of ordinary text with a 12 x 4 table on each (many), or tables of
        // 1000 rows (one), joined in tens by a merged label (merged), or paragraphs of about a
        // hundred words without tables (prose). Times the first
        // view, typing and undo near the start, middle and end, and scrolling by a page.
        wf::Document document;
        document.paragraphs.clear();
        const auto text = [&](std::u16string content, std::optional<wf::TableCell> cell) {
            wf::Paragraph paragraph(document.allocateId());
            paragraph.runs = {{std::move(content), {}}};
            paragraph.cell = cell;
            document.paragraphs.push_back(std::move(paragraph));
        };
        const auto table = [&](std::size_t rows, bool merged) {
            wf::Table value;
            value.id = document.allocateId();
            value.rows = rows;
            value.columns = 4;
            value.headerRows = 1;
            if (merged)
                for (std::size_t row = 1; row + 10 <= rows; row += 10)
                    value.merges.push_back({row, 0, 10, 1});
            for (std::size_t row = 0; row < rows; ++row)
                for (std::size_t column = 0; column < 4; ++column)
                    text(merged && row && column == 0 && (row - 1) % 10 ? u"" : u"Cell text",
                         wf::TableCell{value.id, row, column});
            document.tables.push_back(std::move(value));
        };
        const std::u16string body = u"Body text of a report with tables, long enough to wrap onto "
                                    u"a second line of the page as ordinary paragraphs do.";
        if (kind == "prose") {
            const std::u16string words[] = {u"report", u"of", u"the", u"committee", u"on", u"public",
                                            u"works", u"and", u"finance", u"for", u"this", u"year"};
            for (int n = 0; n < pages * 6; ++n) {
                std::u16string paragraph;
                for (int word = 0; word < 100; ++word)
                    paragraph += (word ? u" " : u"") + words[(word * 7 + n * 5 + word / 9) % 12];
                text(paragraph, std::nullopt);
            }
        } else if (kind == "many")
            for (int page = 0; page < pages; ++page) {
                for (int n = 0; n < 8; ++n)
                    text(body, std::nullopt);
                table(12, false);
            }
        else
            for (int rows = pages * 29; rows > 0; rows -= 1000) { // a table holds 1000 rows
                text(body, std::nullopt);
                table(static_cast<std::size_t>(std::clamp(rows, 2, 1000)), kind == "merged");
            }
        text(body, std::nullopt);
        const auto count = document.paragraphs.size();
        wf::MainWindow window;
        auto *view = window.pageView();
        QElapsedTimer opened;
        opened.start();
        view->setDocument(std::move(document));
        window.show();
        QImage target(view->viewport()->size(), QImage::Format_ARGB32_Premultiplied);
        view->viewport()->render(&target);
        const auto first = opened.nsecsElapsed() / 1e6;
        double longest = 0;
        while (!view->layout().complete) {
            QElapsedTimer pass;
            pass.start();
            QApplication::processEvents();
            longest = std::max(longest, pass.nsecsElapsed() / 1e6);
        }
        const auto complete = opened.nsecsElapsed() / 1e6;
        view->setFocus();
        const auto timed = [&](auto action) {
            QElapsedTimer timer;
            timer.start();
            action();
            view->viewport()->render(&target);
            return timer.nsecsElapsed() / 1e6;
        };
        const auto median = [](std::vector<double> samples) {
            std::sort(samples.begin(), samples.end());
            return samples[samples.size() / 2];
        };
        std::printf("kind,pages,paragraphs,first_view_ms,paginated_ms,longest_pass_ms,peak_mib\n"
                    "%s,%zu,%zu,%.1f,%.1f,%.1f,%.1f\nplace,type_ms,max_type_ms,undo_ms,settled_ms\n",
                    kind.data(), view->layout().pageCount, count, first, complete, longest, peakMiB());
        for (const auto &[place, at] : {std::pair{"start", std::size_t{2}},
                                        std::pair{"middle", count / 2}, std::pair{"end", count - 1}}) {
            view->selectRange({{at, 0}, {at, 0}});
            std::vector<double> typed, undone;
            for (int n = 0; n < 9; ++n)
                typed.push_back(timed([&] { view->insertText(QStringLiteral("x")); }));
            QElapsedTimer settled;
            settled.start();
            while (!view->layout().complete)
                QApplication::processEvents();
            const auto rest = settled.nsecsElapsed() / 1e6;
            for (int n = 0; n < 5; ++n)
                undone.push_back(timed([&] { view->undo(); }));
            while (!view->layout().complete)
                QApplication::processEvents();
            std::printf("%s,%.2f,%.2f,%.2f,%.1f\n", place, median(typed),
                        *std::max_element(typed.begin(), typed.end()), median(undone), rest);
        }
        std::vector<double> scrolled;
        auto *bar = view->verticalScrollBar();
        for (int n = 0; n < 40; ++n)
            scrolled.push_back(timed([&] {
                bar->setValue(static_cast<int>(static_cast<double>(bar->maximum()) * n / 40) +
                              (n % 2) * bar->pageStep());
            }));
        std::printf("scroll_ms,max_scroll_ms\n%.2f,%.2f\n", median(scrolled),
                    *std::max_element(scrolled.begin(), scrolled.end()));
        return 0;
    }
    if (argc > 1 && std::strcmp(argv[1], "--long") == 0) {
        int paragraphs = 32000, keystrokes = 100;
        if (argc > 4 || (argc > 2 && !positiveInt(argv[2], paragraphs)) ||
            (argc > 3 && !positiveInt(argv[3], keystrokes))) {
            std::fputs("Usage: wordforge_desktop_benchmark --long [paragraphs] [keystrokes]\n",
                       stderr);
            return 2;
        }
        // Exercise the editor's model edit, incremental layout, renderer sync and viewport paint.
        wf::Document document;
        document.paragraphs.clear();
        for (int i = 0; i < paragraphs; ++i) {
            wf::Paragraph paragraph(document.allocateId());
            paragraph.runs = {{u"Long document paragraph used to measure typing latency.", {}}};
            document.paragraphs.push_back(std::move(paragraph));
        }
        wf::MainWindow window;
        auto *view = window.pageView();
        QElapsedTimer opened;
        opened.start();
        view->setDocument(std::move(document));
        const auto open = opened.nsecsElapsed() / 1e6;
        const auto shown = view->layout().completePages;
        window.show();
        // The rest of the document is paginated while events are handled. Each pass of the
        // event loop is timed: the longest is how long input could wait meanwhile.
        std::vector<double> passes;
        while (!view->layout().complete) {
            QElapsedTimer pass;
            pass.start();
            QApplication::processEvents();
            passes.push_back(pass.nsecsElapsed() / 1e6);
        }
        const auto complete = opened.nsecsElapsed() / 1e6;
        std::sort(passes.begin(), passes.end());
        const auto longestPass = passes.empty() ? 0.0 : passes.back();
        const auto pass99 = passes.empty() ? 0.0 : passes[(passes.size() - 1) * 99 / 100];
        const auto pages = view->layout().pageCount;
        view->setFocus();
        QKeyEvent end(QEvent::KeyPress, Qt::Key_End, Qt::ControlModifier);
        QApplication::sendEvent(view, &end);
        QImage target(view->viewport()->size(), QImage::Format_ARGB32_Premultiplied);
        view->viewport()->render(&target);
        std::vector<double> samples;
        samples.reserve(keystrokes);
        for (int i = 0; i < keystrokes; ++i) {
            QElapsedTimer keystroke;
            keystroke.start();
            view->insertText(QStringLiteral("x"));
            view->viewport()->render(&target);
            samples.push_back(keystroke.nsecsElapsed() / 1e6);
        }
        std::sort(samples.begin(), samples.end());
        const auto percentile = [&samples](std::size_t percent) {
            // Nearest rank, with multiplication expressed safely for large sample counts.
            return samples[(samples.size() - 1) -
                           samples.size() * static_cast<unsigned long long>(100 - percent) / 100];
        };
        std::printf("paragraphs,pages,open_ms,keystrokes,p50_keystroke_ms,p95_keystroke_ms,"
                    "p99_keystroke_ms,max_keystroke_ms,first_pages,paginated_ms,peak_mib,"
                    "p99_paginating_pass_ms,max_paginating_pass_ms\n"
                    "%d,%zu,%.2f,%zu,%.2f,%.2f,%.2f,%.2f,%zu,%.2f,%.1f,%.2f,%.2f\n",
                    paragraphs, pages, open, samples.size(), percentile(50), percentile(95),
                    percentile(99), samples.back(), shown, complete, peakMiB(), pass99,
                    longestPass);
        return 0;
    }
    wf::MainWindow window;
    window.pageView()->setDocument(wf::sampleDocument());
    const auto constructed = startup.nsecsElapsed() / 1e6;
    window.show();
    auto *view = window.pageView();
    view->setFocus();
    QImage target(view->viewport()->size(), QImage::Format_ARGB32_Premultiplied);
    view->viewport()->render(&target);
    const auto firstPaint = startup.nsecsElapsed() / 1e6;
    int rasters = 0;
    QObject::connect(view, &wf::PageView::viewportRasterized, [&] { ++rasters; });
    QElapsedTimer elapsed;
    elapsed.start();
    for (int i = 0; i < 100; ++i) {
        QKeyEvent event(QEvent::KeyPress, i % 2 ? Qt::Key_Left : Qt::Key_Right, Qt::NoModifier);
        QApplication::sendEvent(view, &event);
        view->viewport()->render(&target);
    }
    const auto movement = elapsed.nsecsElapsed() / 1e6;
    const auto movementRasters = rasters;
    rasters = 0;
    elapsed.restart();
    for (int i = 0; i < 100; ++i)
        view->viewport()->render(&target);
    std::printf("construct_ms,entry_to_first_paint_ms,100_caret_frames_ms,caret_rasters,100_"
                "repaint_frames_ms,repaint_rasters\n%.2f,%.2f,%.2f,%d,%.2f,%d\n",
                constructed, firstPaint, movement, movementRasters, elapsed.nsecsElapsed() / 1e6,
                rasters);
}
