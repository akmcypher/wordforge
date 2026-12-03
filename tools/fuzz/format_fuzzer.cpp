// Parser fuzz target for every import adapter: native, DOCX (and DOCM/DOTX/DOTM), plain
// text, RTF, Markdown, ODT/OTT, HTML, MHTML, Word 97-2003 DOC and CSV mail-merge data.
//
// The first input byte chooses the adapter; the rest is the file. An adapter may reject
// its input with a std::exception. Anything else is a failure: a crash, a sanitizer report,
// another exception type, an accepted document that does not pass validateDocument, or a
// native file written from it that does not read back.
//
// With libFuzzer (clang -fsanitize=fuzzer) this file is the whole target. Without it,
// fuzz_driver.cpp supplies main(): it replays files and runs a bounded, seeded mutation
// loop over seeds that every writer produces, so ctest can run it briefly everywhere.
#include "tools/fuzz/format_fuzzer.hpp"

#include "core/formats/document_file.hpp"
#include "core/formats/mail_merge.hpp"
#include "core/formats/native.hpp"

#include <QGuiApplication>

#include <cstdio>
#include <cstdlib>
#include <exception>
#include <string>

namespace wf::fuzz {
namespace {
// Adapters in selector order; the selector after the last one picks CSV mail merge.
constexpr DocumentFormat adapters[]{
    DocumentFormat::Native,   DocumentFormat::Docx, DocumentFormat::Docm,
    DocumentFormat::Dotx,     DocumentFormat::Dotm, DocumentFormat::PlainText,
    DocumentFormat::Rtf,      DocumentFormat::Markdown, DocumentFormat::Odt,
    DocumentFormat::Ott,      DocumentFormat::Html, DocumentFormat::Mhtml,
    DocumentFormat::Doc,
};
constexpr std::size_t adapterCount = std::size(adapters);

[[noreturn]] void fail(const char *adapter, const char *what) {
    std::fprintf(stderr, "fuzz failure in %s: %s\n", adapter, what);
    std::fflush(stderr);
    std::abort();
}

const char *name(std::size_t selector) {
    static constexpr const char *names[]{"native", "docx", "docm", "dotx", "dotm", "text",
                                         "rtf",    "markdown", "odt", "ott", "html", "mhtml",
                                         "doc",    "csv"};
    return names[selector];
}

// An accepted document must be consistent and serializable.
void check(const Document &document, const char *adapter) {
    try {
        validateDocument(document);
    } catch (const std::exception &error) {
        fail(adapter, (std::string("accepted an invalid document: ") + error.what()).c_str());
    }
    // The native writer may refuse a document with a reason (for example DOCX content it
    // cannot yet retain); what it writes must read back.
    std::string native;
    try {
        native = writeDocumentFile(DocumentFormat::Native, document);
    } catch (const std::exception &) {
        return;
    }
    try {
        validateDocument(readDocumentFile(DocumentFormat::Native, native).document);
    } catch (const std::exception &error) {
        fail(adapter, (std::string("native round trip failed: ") + error.what()).c_str());
    }
}
} // namespace

void ensureGuiApplication() {
    if (QGuiApplication::instance())
        return;
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    static int argc = 1;
    static char name[] = "wordforge_fuzz";
    static char *argv[] = {name, nullptr};
    static QGuiApplication application(argc, argv);
}

std::size_t selectors() { return adapterCount + 1; }

std::string seedInput(std::size_t selector, const std::string &file) {
    return std::string(1, static_cast<char>(selector)) + file;
}

void consume(const std::uint8_t *data, std::size_t size) {
    if (!size)
        return;
    ensureGuiApplication();
    const auto selector = data[0] % selectors();
    const std::string bytes(reinterpret_cast<const char *>(data + 1), size - 1);
    const auto *adapter = name(selector);
    if (selector == adapterCount) {
        MailMergeData merge;
        try {
            merge = readMailMergeCsv(bytes);
        } catch (const std::exception &) {
            return;
        }
        if (merge.records.empty())
            return;
        Document form;
        form.paragraphs.edit(0).runs = {{u"{{" + (merge.columns.empty() ? std::u16string(u"x")
                                                                   : merge.columns[0]) +
                                        u"}} and {{missing}}",
                                    {}}};
        try {
            check(mergeMailRecord(form, merge, merge.records.size() - 1), adapter);
        } catch (const std::exception &) {
            // Merging may refuse a record (for example an oversized field).
        }
        return;
    }
    DocumentFileImport imported;
    try {
        imported = readDocumentFile(adapters[selector], bytes);
    } catch (const std::exception &) {
        return; // rejected with a reason: the expected outcome for damaged files
    }
    check(imported.document, adapter);
}
} // namespace wf::fuzz

#ifdef WORDFORGE_LIBFUZZER
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size) {
    wf::fuzz::consume(data, size);
    return 0;
}
#endif
