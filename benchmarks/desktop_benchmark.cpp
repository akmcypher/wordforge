#include "apps/desktop/main_window.hpp"
#include <QApplication>
#include <QElapsedTimer>
#include <QKeyEvent>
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
