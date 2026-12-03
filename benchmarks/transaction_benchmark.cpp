#include "core/document/document.hpp"
#include <algorithm>
#include <chrono>
#include <iomanip>
#include <iostream>
#ifdef _WIN32
#include <windows.h>

#include <psapi.h>
#else
#include <sys/resource.h>
#endif
namespace {
using Clock = std::chrono::steady_clock;
double elapsed(Clock::time_point begin) {
    return std::chrono::duration<double, std::milli>(Clock::now() - begin).count();
}
double peakMiB() {
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS counters{};
    if (!GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)))
        throw std::runtime_error("Cannot read process memory");
    return counters.PeakWorkingSetSize / (1024.0 * 1024.0);
#else
    rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage))
        throw std::runtime_error("Cannot read process memory");
    return usage.ru_maxrss / 1024.0;
#endif
}
// Typing distribution: `--typing <paragraphs> <keystrokes> <anchors>` types one character
// per transaction into the middle of a document holding `anchors` comments, bookmarks and
// fields each, and reports P50/P95/P99 of the edit and of its validation step.
int typing(std::size_t paragraphs, std::size_t keystrokes, std::size_t anchors) {
    wf::Document document;
    document.paragraphs.clear();
    for (std::size_t index = 0; index < paragraphs; ++index) {
        wf::Paragraph paragraph(document.allocateId());
        paragraph.runs = {{u"A short paragraph for model transaction measurement.", {}}};
        document.paragraphs.push_back(std::move(paragraph));
    }
    for (std::size_t index = 0; index < anchors; ++index) {
        const auto at = document.paragraphs[index * paragraphs / anchors].id;
        const wf::Anchor start{at, 0, wf::Affinity::Before}, end{at, 7, wf::Affinity::After};
        document.bookmarks.push_back({document.allocateId(), "mark_" + std::to_string(index), start});
        document.comments.push_back({document.allocateId(), "Reviewer", "", u"Note", start, end});
        document.fields.push_back({document.allocateId(), "PAGE", start, end});
    }
    wf::Editor editor;
    editor.reset(std::move(document));
    editor.selection = {{paragraphs / 2 + 1, 0}, {paragraphs / 2 + 1, 0}};
    std::vector<double> edits, validations;
    for (std::size_t i = 0; i < keystrokes; ++i) {
        const auto before = editor.document;
        auto begin = Clock::now();
        editor.replace(u"x");
        edits.push_back(elapsed(begin));
        begin = Clock::now();
        wf::validateDocument(editor.document, &before);
        validations.push_back(elapsed(begin));
    }
    auto percentile = [](std::vector<double> values, double p) {
        std::sort(values.begin(), values.end());
        return values[std::min(values.size() - 1, static_cast<std::size_t>(p * values.size()))];
    };
    std::cout << "paragraphs,anchors,keystrokes,edit_p50_ms,edit_p95_ms,edit_p99_ms,"
                 "validate_p50_ms,validate_p95_ms,validate_p99_ms,peak_mib\n"
              << std::fixed << std::setprecision(3) << paragraphs << ',' << anchors << ','
              << keystrokes << ',' << percentile(edits, 0.5) << ',' << percentile(edits, 0.95)
              << ',' << percentile(edits, 0.99) << ',' << percentile(validations, 0.5) << ','
              << percentile(validations, 0.95) << ',' << percentile(validations, 0.99) << ','
              << peakMiB() << '\n';
    return 0;
}
} // namespace
int main(int argc, char **argv) {
    try {
        if (argc > 4 && std::string(argv[1]) == "--typing")
            return typing(std::stoul(argv[2]), std::stoul(argv[3]), std::stoul(argv[4]));
        if (argc > 1 && std::string(argv[1]) == "--tables") {
            wf::Document large;
            large.paragraphs.clear();
            for (std::size_t i = 0; i < 34000; ++i) {
                wf::Paragraph p(large.allocateId());
                p.runs = {{u"Long document navigation workload", {}}};
                large.paragraphs.push_back(std::move(p));
            }
            wf::Editor editor;
            editor.reset(std::move(large));
            editor.selection = {{33999, 0}, {33999, 0}};
            editor.insertTable(2, 2);
            auto begin = Clock::now();
            for (int i = 0; i < 10000; ++i) {
                editor.nextCell();
                editor.nextCell(true);
            }
            const auto navigation = elapsed(begin);
            begin = Clock::now();
            editor.tableRow(true);
            const auto row = elapsed(begin);
            begin = Clock::now();
            editor.tableColumn(true);
            std::cout << "body_paragraphs,cell_moves,navigation_ms,insert_row_ms,insert_column_ms,"
                         "peak_mib\n"
                      << std::fixed << std::setprecision(3) << "34000,20000," << navigation << ','
                      << row << ',' << elapsed(begin) << ',' << peakMiB() << '\n';
            return 0;
        }
        wf::Document document;
        document.paragraphs.clear();
        const bool anchors = argc > 1 && std::string(argv[1]) == "--anchors";
        const std::size_t paragraphs = anchors ? 1 : 34000;
        for (std::size_t index = 0; index < paragraphs; ++index) {
            wf::Paragraph paragraph(document.allocateId());
            paragraph.runs = {{anchors ? std::u16string(100000, u'a')
                                       : u"A short paragraph for model transaction measurement.",
                               {}}};
            document.paragraphs.push_back(std::move(paragraph));
        }
        if (anchors)
            for (int index = 0; index < 1000; ++index)
                document.bookmarks.push_back(
                    {document.allocateId(),
                     "mark_" + std::to_string(index),
                     {document.paragraphs[0].id, 0, wf::Affinity::Before}});
        wf::Editor editor;
        editor.reset(std::move(document));
        editor.selection =
            anchors ? wf::Selection{{0, 50000}, {0, 50000}} : wf::Selection{{17000, 0}, {17000, 0}};
        auto begin = Clock::now();
        editor.replace(u"edited ");
        const auto single = elapsed(begin);
        const auto peakAfterSingle = peakMiB();
        begin = Clock::now();
        editor.insertPageBreak();
        const auto grouped = elapsed(begin);
        const auto peakAfterGrouped = peakMiB();
        begin = Clock::now();
        if (!editor.undo())
            throw std::runtime_error("Missing grouped undo");
        const auto undo = elapsed(begin);
        begin = Clock::now();
        if (!editor.redo())
            throw std::runtime_error("Missing grouped redo");
        const auto redo = elapsed(begin);
        std::cout << "paragraphs,bookmarks,single_edit_ms,grouped_break_ms,undo_ms,redo_ms,peak_"
                     "after_single_"
                     "mib,peak_after_grouped_mib,peak_process_mib\n"
                  << std::fixed << std::setprecision(2) << paragraphs << ',' << (anchors ? 1000 : 0)
                  << ',' << single << ',' << grouped << ',' << undo << ',' << redo << ','
                  << peakAfterSingle << ',' << peakAfterGrouped << ',' << peakMiB() << '\n';
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
