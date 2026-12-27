#include "apps/desktop/main_window.hpp"
#include "apps/desktop/appearance.hpp"
#include "apps/desktop/bookmarks_dialog.hpp"
#include "apps/desktop/commands.hpp"
#include "apps/desktop/mail_merge_dialog.hpp"
#include "apps/desktop/pictures.hpp"
#include "apps/desktop/search_bar.hpp"
#include "apps/desktop/shell.hpp"
#include "apps/desktop/spelling.hpp"
#include "core/formats/document_file.hpp"
#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPrintDialog>
#include <QPrintPreviewDialog>
#include <QPrinter>
#include <QSaveFile>
#include <QSignalBlocker>
#include <QSlider>
#include <QStatusBar>
#include <QStyle>
#include <QSysInfo>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>
#include <cmath>
#include <memory>
#include <stdexcept>
namespace wf {
namespace {
QStringList textEncodings() {
    return {"UTF-8", "UTF-16LE", "UTF-16BE", "UTF-32LE", "UTF-32BE", "windows-1252",
            "windows-1251", "windows-874", "Shift_JIS", "GB18030", "Big5", "EUC-KR"};
}
QString documentOpenFilter() {
    QStringList patterns;
    for (const auto &format : documentFormats())
        patterns.push_back("*." + QString::fromLatin1(format.extension.data(), format.extension.size()));
    return "Documents (" + patterns.join(' ') + ")";
}
QString documentFilter(const DocumentFormatInfo &format) {
    return QString::fromLatin1(format.name.data(), format.name.size()) + " (*." +
           QString::fromLatin1(format.extension.data(), format.extension.size()) + ')';
}
}

Document sampleDocument() {
    Document document;
    document.paragraphs.clear();
    CharacterStyle body;
    body.family = "Times New Roman";
    body.size = 12;
    CharacterStyle label;
    label.size = 10;
    label.bold = true;
    label.color = 0xff805a3b;
    auto heading = body;
    heading.size = 30;
    auto subtitle = body;
    subtitle.size = 15;
    subtitle.italic = true;
    subtitle.color = 0xff776b60;
    auto add = [&](std::u16string text, CharacterStyle style, double after = 12) {
        Paragraph paragraph;
        paragraph.id = document.allocateId();
        paragraph.runs = {{std::move(text), std::move(style)}};
        paragraph.spaceAfter = after;
        document.paragraphs.push_back(std::move(paragraph));
    };
    add(u"W O R D F O R G E  /  F I E L D  N O T E S", label, 20);
    add(u"The shape of a thought", heading, 10);
    add(u"A working page, ready for your next draft.", subtitle, 24);
    add(u"A good document begins with room to think. The page provides a quiet boundary: a place "
        u"to gather an observation, test an argument, and give an idea its own shape.",
        body);
    add(u"This is editable text. Select a passage to change its font, size, emphasis or alignment. "
        u"Use the Format panel to change the paper and margins, and View to choose a comfortable "
        u"zoom.",
        body);
    auto section = label;
    section.size = 12;
    add(u"Words across languages", section, 10);
    add(u"Typography carries more than letters. नमस्ते दुनिया — مرحبا بالعالم — שלום עולם. Each "
        u"script asks for its own shaping, spacing and direction.",
        body, 20);
    add(u"Save your work as a Wordforge document to retain formatting, or export a PDF to share "
        u"the page. Plain-text export contains the words alone.",
        body);
    adoptStyles(document); // the sample's formatting is direct on top of Normal
    return document;
}
MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent), view_(new PageView(this)) {
    applyAppearance(*this, savedTheme());
    resize(1180, 900);
    buildUi();
    connect(view_, &PageView::contentChanged, this, [this] {
        dirty_ = true;
        updateStatus();
    });
    connect(view_, &PageView::selectionChanged, this, &MainWindow::updateStatus);
    connect(view_, &PageView::errorOccurred, this, &MainWindow::showError);
    connect(view_, &PageView::editRefused, this,
            [this](const QString &message) { statusBar()->showMessage(message, 4000); });
    auto *recoveryTimer = new QTimer(this);
    recoveryTimer->setObjectName("recoveryTimer");
    recoveryTimer->setInterval(30000);
    connect(recoveryTimer, &QTimer::timeout, this, &MainWindow::checkpointRecovery);
    recoveryTimer->start();
    updateStatus();
}
void MainWindow::checkpointRecovery() {
    // Serializing a long document takes about a second at 10,000 pages, so it is done on a
    // worker; a snapshot still being written lets this one go.
    if (!dirty_ || checkpointing_.joinable())
        return;
    checkpointing_ = std::thread([this, run = ++checkpointRun_, document = view_->document()] {
        QString message = "Recovery snapshot saved";
        try {
            recovery_.write(document);
        } catch (const std::exception &error) {
            message = QString("Recovery unavailable: ") + error.what();
        }
        QMetaObject::invokeMethod(
            this,
            [this, run, message] {
                if (run != checkpointRun_ || !checkpointing_.joinable())
                    return;
                const bool cleared = clearAfterCheckpoint_;
                finishCheckpoint();
                if (!cleared)
                    statusBar()->showMessage(message,
                                             message.startsWith("Recovery snapshot") ? 3000 : 0);
            },
            Qt::QueuedConnection);
    });
}
void MainWindow::finishCheckpoint() {
    if (checkpointing_.joinable())
        checkpointing_.join();
    if (std::exchange(clearAfterCheckpoint_, false))
        removeRecovery();
}
void MainWindow::clearRecovery() {
    // A snapshot being written would otherwise land after it was cleared, so it is removed
    // once written. Writing one takes seconds for a long document; this thread does not wait.
    if (checkpointing_.joinable()) {
        clearAfterCheckpoint_ = true;
        return;
    }
    removeRecovery();
}
void MainWindow::removeRecovery() {
    try {
        recovery_.clear();
    } catch (const std::exception &error) {
        statusBar()->showMessage(QString("Recovery cleanup failed: ") + error.what());
    }
}
struct MainWindow::OpenedFile {
    const DocumentFormatInfo *format;
    ValidatedDocument document;
    // What composing it derives from the document alone, prepared with it (on the worker
    // thread when opening in the background), so the first screen is composed sooner.
    LayoutEngine::Prepared layout;
    std::vector<std::string> warnings;
    std::optional<PlainTextFormat> textFormat;
};
void MainWindow::recoverDrafts() {
    const QDir directory(RecoveryFile::directory());
    for (const auto &name : directory.entryList({"*.wfg"}, QDir::Files, QDir::Time)) {
        RecoveryFile abandoned(directory.filePath(name));
        if (!abandoned.locked())
            continue;
        const auto response =
            QMessageBox::question(this, "Recover document",
                                  "A draft was left by a previous Wordforge session. Restore it?\n"
                                  "Restored drafts open as unsaved documents.",
                                  QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel);
        if (response == QMessageBox::Cancel)
            return; // Keep the remaining drafts for a later session.
        try {
            if (response == QMessageBox::No) {
                abandoned.clear();
                continue;
            }
            if (!confirmDiscard())
                return;
            // The draft is read, validated and prepared for layout on the worker. It keeps
            // its lock until it is adopted, and stays if it cannot be.
            abandoned.release();
            const auto draft = std::make_shared<RecoveryFile>(abandoned.path());
            openInBackground(
                "Recovering draft…",
                [draft] { return preparedForOpening(draft->read()); },
                [this, draft](OpenedFile &&opened) { adoptDraft(*draft, std::move(opened)); });
            return;
        } catch (const std::exception &error) {
            showError(QString::fromUtf8(error.what()));
            return;
        }
    }
}
void MainWindow::adoptDraft(RecoveryFile &abandoned, OpenedFile &&opened) {
    finishSaving();
    // Commit to the view first; failed layout must preserve the abandoned draft.
    view_->setDocument(std::move(opened.document), std::move(opened.layout));
    path_.clear();
    textFormat_.reset();
    dirty_ = true;
    finishCheckpoint();
    // The draft's file becomes this window's snapshot as it is, rather than being written
    // again from the document here.
    try {
        recovery_.takeOver(abandoned);
    } catch (const std::exception &) {
        recovery_.write(view_->document());
        abandoned.clear();
    }
    updateStatus();
}
void MainWindow::showError(const QString &error) {
    QMessageBox::critical(this, "Wordforge", error);
}
bool MainWindow::confirmDiscard() {
    finishSaving();
    if (!dirty_)
        return true;
    const auto result = QMessageBox::warning(
        this, "Unsaved document", "Save your changes before closing this document?",
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
    if (result == QMessageBox::Save) {
        save();
        finishSaving();
        return !dirty_;
    }
    return result == QMessageBox::Discard;
}
void MainWindow::openFile(const QString &path, std::string_view textEncoding) {
    adopt(path, readForOpening(path, textEncoding));
}
void MainWindow::openOnStartup(const QString &path, bool forSnapshot) {
    if (forSnapshot)
        openFile(path);
    else
        openFileInBackground(path);
}
void MainWindow::openFileInBackground(const QString &path, const std::string &textEncoding) {
    openInBackground(
        "Opening " + QFileInfo(path).fileName() + "…",
        [path, textEncoding] { return readForOpening(path, textEncoding); },
        [this, path](OpenedFile &&opened) { adopt(path, std::move(opened)); });
}
void MainWindow::openInBackground(const QString &message, std::function<OpenedFile()> read,
                                  std::function<void(OpenedFile &&)> adopt) {
    abandonOpening();
    const auto run = ++openingRun_;
    openingRevision_ = view_->document().revision;
    adoptingOpened_ = std::move(adopt);
    statusBar()->showMessage(message);
    opening_ = std::thread([this, run, read = std::move(read)] {
        try {
            opened_ = std::make_unique<OpenedFile>(read());
        } catch (...) {
            openingError_ = std::current_exception();
        }
        QMetaObject::invokeMethod(
            this,
            [this, run] {
                if (run == openingRun_ && opening_.joinable()) {
                    opening_.join();
                    adoptOpened();
                }
            },
            Qt::QueuedConnection);
    });
}
void MainWindow::abandonOpening() {
    if (opening_.joinable())
        opening_.join();
    opened_.reset();
    openingError_ = nullptr;
    adoptingOpened_ = nullptr;
}
void MainWindow::adoptOpened() {
    statusBar()->clearMessage();
    auto opened = std::move(opened_);
    const auto error = std::exchange(openingError_, nullptr);
    const auto adopting = std::exchange(adoptingOpened_, nullptr);
    try {
        if (error)
            std::rethrow_exception(error);
        // Edits made while the file was read would be lost: ask, as before opening.
        if (view_->document().revision != openingRevision_ && !confirmDiscard())
            return;
        adopting(std::move(*opened));
    } catch (const std::exception &failure) {
        showError(QString::fromUtf8(failure.what()));
    } catch (...) {
        showError("The document could not be opened.");
    }
}
void MainWindow::adopt(const QString &path, OpenedFile &&opened) {
    if (!opened.warnings.empty()) {
        QStringList warnings;
        for (const auto &warning : opened.warnings)
            warnings.push_back(QString::fromStdString(warning));
        const auto response = QMessageBox::warning(
            this, "Document import limitations",
            "Wordforge has limitations with this document:\n\n" + warnings.join("\n") +
                "\n\nOpen an editable copy? The source file stays unchanged.",
            QMessageBox::Open | QMessageBox::Cancel, QMessageBox::Cancel);
        if (response != QMessageBox::Open)
            return;
    }
    finishSaving();
    view_->setDocument(std::move(opened.document), std::move(opened.layout));
    textFormat_ = std::move(opened.textFormat);
    const bool copy = opened.format->opensAsCopy || !opened.warnings.empty();
    path_ = copy ? QString{} : path;
    dirty_ = copy;
    clearRecovery();
    updateStatus();
}
// Everything opening a file does before the window adopts it. It touches nothing of the
// window's, so it can run on a worker thread.
MainWindow::OpenedFile MainWindow::readForOpening(const QString &path,
                                                  std::string_view textEncoding) {
    const auto *format = documentFormatForExtension(QFileInfo(path).suffix().toStdString());
    if (!format)
        throw std::runtime_error("Unsupported document extension");
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        throw std::runtime_error(file.errorString().toStdString());
    if (file.size() > 16 * 1024 * 1024)
        throw std::runtime_error("Document exceeds the current 16 MiB file limit");
    const auto bytes = file.readAll();
    auto imported = readDocumentFile(format->format, bytes.toStdString(), pictureToPng, textEncoding);
    auto opened = preparedForOpening(std::move(imported.document));
    opened.format = format;
    opened.warnings = std::move(imported.warnings);
    opened.textFormat = std::move(imported.textFormat);
    return opened;
}
MainWindow::OpenedFile MainWindow::preparedForOpening(Document document) {
    ValidatedDocument validated(std::move(document));
    auto layout = LayoutEngine::prepare(validated.document());
    return {nullptr, std::move(validated), std::move(layout), {}, {}};
}
void MainWindow::writeFile(const QString &path, const DocumentFormatInfo &format,
                           const Document &document, const PlainTextFormat &options) {
    const auto bytes = writeDocumentFile(format.format, document, options);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) ||
        file.write(bytes.data(), static_cast<qint64>(bytes.size())) !=
            static_cast<qint64>(bytes.size()) ||
        !file.commit())
        throw std::runtime_error("Could not atomically save the document");
}
void MainWindow::saveFile(const QString &path, const PlainTextFormat *textFormat) {
    finishSaving();
    const auto *format = documentFormatForExtension(QFileInfo(path).suffix().toStdString());
    if (!format || !format->canSave)
        throw std::runtime_error("This document extension cannot be saved");
    const PlainTextFormat defaults;
    const auto &options = textFormat ? *textFormat : textFormat_ ? *textFormat_ : defaults;
    writeFile(path, *format, view_->document(), options);
    // A text export does not become the authoritative formatted document.
    if (format->format != DocumentFormat::PlainText)
        markSaved(path, view_->document().revision);
}
void MainWindow::saveFileInBackground(const QString &path, const PlainTextFormat *textFormat) {
    finishSaving();
    const auto *format = documentFormatForExtension(QFileInfo(path).suffix().toStdString());
    if (!format || !format->canSave)
        throw std::runtime_error("This document extension cannot be saved");
    const auto run = ++savingRun_;
    statusBar()->showMessage("Saving " + QFileInfo(path).fileName() + "…");
    // The copy shares the document's paragraphs, so taking it is cheap; serializing it is
    // what takes long.
    saving_ = std::thread([this, run, path, format, document = view_->document(),
                           options = textFormat ? *textFormat
                                                : textFormat_.value_or(PlainTextFormat{})] {
        SavedFile saved{path, format->format != DocumentFormat::PlainText, document.revision, {}};
        try {
            writeFile(path, *format, document, options);
        } catch (...) {
            saved.error = std::current_exception();
        }
        savedFile_ = std::move(saved);
        QMetaObject::invokeMethod(
            this,
            [this, run] {
                if (run == savingRun_ && saving_.joinable())
                    finishSaving();
            },
            Qt::QueuedConnection);
    });
}
void MainWindow::finishSaving() {
    if (saving_.joinable())
        saving_.join();
    auto saved = std::exchange(savedFile_, std::nullopt);
    if (!saved)
        return;
    statusBar()->clearMessage();
    if (saved->error) {
        try {
            std::rethrow_exception(saved->error);
        } catch (const std::exception &error) {
            showError(QString::fromUtf8(error.what()));
        } catch (...) {
            showError("The document could not be saved.");
        }
        return;
    }
    if (saved->formatted) {
        markSaved(saved->path, saved->revision);
        statusBar()->showMessage("Saved " + QFileInfo(saved->path).fileName(), 3000);
    } else {
        statusBar()->showMessage("Exported " + QFileInfo(saved->path).fileName(), 3000);
    }
}
void MainWindow::markSaved(const QString &path, std::uint64_t revision) {
    path_ = path;
    // Edits made while it was written are not in the file: it stays unsaved, with its
    // recovery snapshot.
    dirty_ = view_->document().revision != revision;
    if (!dirty_)
        clearRecovery();
    updateStatus();
}
void MainWindow::exportText() {
    QDialog dialog(this);
    dialog.setWindowTitle("Export plain text");
    QFormLayout layout(&dialog);
    auto options = textFormat_.value_or(PlainTextFormat{});
    QComboBox encoding;
    encoding.addItems(textEncodings());
    const auto sourceEncoding = QString::fromStdString(options.encoding);
    if (encoding.findText(sourceEncoding) < 0)
        encoding.addItem(sourceEncoding);
    encoding.setCurrentText(sourceEncoding);
    QComboBox endings;
    endings.addItems({"Preserve source endings", "LF", "CRLF", "CR"});
    endings.setCurrentIndex(textFormat_ ? 0 : 1);
    QCheckBox bom("Write a byte-order mark");
    bom.setChecked(options.byteOrderMark);
    const auto updateBom = [&] { bom.setEnabled(encoding.currentText().startsWith("UTF-")); };
    connect(&encoding, &QComboBox::currentTextChanged, &dialog, updateBom);
    updateBom();
    layout.addRow("Encoding", &encoding);
    layout.addRow("Line endings", &endings);
    layout.addRow(&bom);
    QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(&buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout.addRow(&buttons);
    if (dialog.exec() != QDialog::Accepted)
        return;
    options.encoding = encoding.currentText().toStdString();
    options.byteOrderMark = bom.isEnabled() && bom.isChecked();
    if (endings.currentIndex() != 0) {
        options.lineEndings.clear();
        options.newLineEnding = static_cast<TextLineEnding>(endings.currentIndex() - 1);
    }
    auto path = QFileDialog::getSaveFileName(this, "Export words without formatting",
                                             "Document.txt", "Plain text (*.txt)");
    if (path.isEmpty())
        return;
    if (!path.endsWith(".txt", Qt::CaseInsensitive))
        path += ".txt";
    try {
        saveFileInBackground(path, &options);
    } catch (const std::exception &error) {
        showError(QString::fromUtf8(error.what()));
    }
}
void MainWindow::save(bool saveAs) {
    auto path = path_;
    QString selectedFilter;
    const auto macroPackage = wordMacroPackage(view_->document());
    const QString macroSuffix = macroPackage == WordMacroPackage::Document ? ".docm" : ".dotm";
    if (saveAs || path.isEmpty() ||
        QFileInfo(path).suffix().compare("txt", Qt::CaseInsensitive) == 0) {
        const bool retainDocx = bool(view_->document().docxSource);
        QStringList filters;
        if (macroPackage) {
            filters.push_back(documentFilter(*documentFormatForExtension(macroSuffix.toStdString())));
        } else {
            const auto native = documentFilter(*documentFormatForExtension("wfg"));
            const auto word = documentFilter(*documentFormatForExtension("docx"));
            filters = retainDocx ? QStringList{word, native} : QStringList{native, word};
            for (const auto &format : documentFormats())
                if (format.canSave && format.format != DocumentFormat::Native &&
                    format.format != DocumentFormat::Docx && format.format != DocumentFormat::Docm &&
                    format.format != DocumentFormat::Dotm && format.format != DocumentFormat::PlainText &&
                    format.extension != "markdown")
                    filters.push_back(documentFilter(format));
            if (const auto *current = documentFormatForExtension(QFileInfo(path).suffix().toStdString())) {
                const auto filter = current->format == DocumentFormat::Markdown
                    ? documentFilter(*documentFormatForExtension("md")) : documentFilter(*current);
                if (filters.contains(filter))
                    selectedFilter = filter;
            }
        }
        if (path.isEmpty())
            path = macroPackage ? "Untitled" + macroSuffix : (retainDocx ? "Untitled.docx" : "Untitled.wfg");
        path = QFileDialog::getSaveFileName(
            this, "Save document", path, filters.join(";;"), &selectedFilter);
    }
    if (path.isEmpty())
        return;
    if (QFileInfo(path).suffix().isEmpty()) {
        const auto start = selectedFilter.lastIndexOf("*.");
        path += start < 0 ? (macroPackage ? macroSuffix : ".wfg")
                          : selectedFilter.mid(start + 1, selectedFilter.size() - start - 2);
    }
    try {
        saveFileInBackground(path);
    } catch (const std::exception &error) {
        showError(QString::fromUtf8(error.what()));
    }
}
void MainWindow::updateStatus() {
    const auto protection = view_->protectionSummary();
    documentState_->setText(dirty_         ? "Unsaved changes"
                            : path_.isEmpty() ? "New document"
                                              : "Saved locally");
    setWindowTitle((path_.isEmpty() ? QString("Untitled") : QFileInfo(path_).fileName()) +
                   (dirty_ ? " *" : "") + (protection.isEmpty() ? "" : " (" + protection + ")") + " — Wordforge");
    const auto total = documentWords();
    const auto caret = view_->caret();
    const auto selection = view_->activeSelection();
    const auto selected = selection.anchor == selection.focus
                              ? std::optional<std::size_t>{}
                              : countText(view_->selectedText().toStdU16String()).words;
    const auto words = !total     ? selected ? QString("%1 selected, counting words…").arg(*selected)
                                             : QString("Counting words…")
                       : selected ? QString("%1 of %2 words").arg(*selected).arg(*total)
                                  : QString("%1 words").arg(*total);
    statistics_->setText(QString("Page %1 of %2    ·    %3")
                             .arg(caret.page + 1)
                             .arg(view_->layout().pageCount)
                             .arg(words));
}
namespace {
// Counting more paragraphs than this (about 10 ms of ICU word breaking) on the interface
// thread would hold up input, so the count goes to a worker instead.
constexpr std::size_t countOnTheInterfaceThread = 5000;
} // namespace
std::optional<std::size_t> MainWindow::documentWords() {
    if (counting_.joinable())
        return std::nullopt;
    const auto &document = view_->document();
    if (counter_.uncounted(document) <= countOnTheInterfaceThread)
        return counter_.count(document).words;
    // The copy shares the paragraphs; an edit meanwhile copies what it changes.
    counting_ = std::thread([this, run = ++countingRun_, copy = document] {
        bool counted = true;
        try {
            counter_.count(copy);
        } catch (...) {
            counter_ = {}; // counted again from the start next time
            counted = false;
        }
        QMetaObject::invokeMethod(
            this,
            [this, run, counted] {
                if (run != countingRun_ || !counting_.joinable())
                    return;
                counting_.join();
                if (counted)
                    updateStatus();
            },
            Qt::QueuedConnection);
    });
    return std::nullopt;
}
void MainWindow::finishCounting() {
    if (counting_.joinable())
        counting_.join();
}
MainWindow::~MainWindow() {
    if (saving_.joinable())
        saving_.join();
    abandonOpening();
    finishCounting();
    finishCheckpoint();
}
void MainWindow::showWordCount() {
    const auto selection = view_->activeSelection();
    const bool selected = selection.anchor != selection.focus;
    // The dialog shows an exact count, so it waits for one in progress and counts the rest
    // here.
    finishCounting();
    const auto count = selected ? countText(view_->selectedText().toStdU16String())
                                : counter_.count(view_->document());
    updateStatus();
    QDialog dialog(this);
    dialog.setObjectName("wordCountDialog");
    dialog.setWindowTitle(selected ? "Word count — selection" : "Word count");
    auto *form = new QFormLayout(&dialog);
    auto row = [form](const QString &label, std::size_t value, const QString &name) {
        auto *number = new QLabel(QLocale().toString(qulonglong(value)));
        number->setObjectName(name);
        number->setAlignment(Qt::AlignRight);
        form->addRow(label, number);
    };
    row("Words", count.words, "countWords");
    row("Characters (no spaces)", count.charactersWithoutSpaces, "countCharactersNoSpaces");
    row("Characters (with spaces)", count.characters, "countCharacters");
    row("Paragraphs", count.paragraphs, "countParagraphs");
    if (!selected)
        row("Pages", view_->layout().pageCount, "countPages");
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    form->addRow(buttons);
    dialog.exec();
}
void MainWindow::buildUi() {
    auto *commands = new Commands(view_, this);
    setCentralWidget(view_);
    auto named = [](QAction *action, const QString &id) {
        action->setObjectName(id + "Action");
        return action;
    };

    auto *file = new QMenu("&File", this);
    auto *create = commands->add(named(file->addAction("&New", QKeySequence::New), "new"), "File");
    connect(create, &QAction::triggered, this, [this] {
        if (confirmDiscard()) {
            finishSaving();
            view_->setDocument({});
            path_.clear();
            textFormat_.reset();
            dirty_ = false;
            clearRecovery();
            updateStatus();
        }
    });
    auto *fromTemplate = commands->add(
        named(file->addAction("New from template…"), "newFromTemplate"), "File");
    connect(fromTemplate, &QAction::triggered, this, [this] {
        if (!confirmDiscard())
            return;
        const auto path = QFileDialog::getOpenFileName(
            this, "New from template", {}, "Document templates (*.dotx *.ott)");
        if (path.isEmpty())
            return;
        try {
            const auto *format = documentFormatForExtension(QFileInfo(path).suffix().toStdString());
            if (!format || (format->format != DocumentFormat::Dotx && format->format != DocumentFormat::Ott))
                throw std::runtime_error("Select a Word or OpenDocument template.");
            openFileInBackground(path);
        } catch (const std::exception &error) {
            showError(QString::fromUtf8(error.what()));
        }
    });
    auto *open =
        commands->add(named(file->addAction("&Open…", QKeySequence::Open), "open"), "File");
    connect(open, &QAction::triggered, this, [this] {
        if (!confirmDiscard())
            return;
        const auto path = QFileDialog::getOpenFileName(this, "Open document", {}, documentOpenFilter());
        if (!path.isEmpty())
            openFileInBackground(path);
    });
    auto *openText = commands->add(named(file->addAction("Open text with encoding…"), "openEncodedText"), "File");
    connect(openText, &QAction::triggered, this, [this] {
        if (!confirmDiscard())
            return;
        const auto path = QFileDialog::getOpenFileName(this, "Open plain text", {}, "Plain text (*.txt)");
        if (path.isEmpty())
            return;
        bool accepted = false;
        const auto encoding = QInputDialog::getItem(this, "Text encoding", "Encoding",
                                                     textEncodings(), 0, true, &accepted);
        if (!accepted || encoding.trimmed().isEmpty())
            return;
        openFileInBackground(path, encoding.trimmed().toStdString());
    });
    connect(commands->add(named(file->addAction("Recover drafts…"), "recoverDrafts"), "File"),
            &QAction::triggered, this, &MainWindow::recoverDrafts);
    auto *saveAction =
        commands->add(named(file->addAction("&Save", QKeySequence::Save), "save"), "File");
    saveAction->setIcon(style()->standardIcon(QStyle::SP_DialogSaveButton));
    connect(saveAction, &QAction::triggered, this, [this] { save(); });
    auto *saveAs =
        commands->add(named(file->addAction("Save &as…", QKeySequence::SaveAs), "saveAs"), "File");
    connect(saveAs, &QAction::triggered, this, [this] { save(true); });
    file->addSeparator();
    auto *pdf = commands->add(named(file->addAction("Export &PDF…"), "exportPdf"), "File");
    connect(pdf, &QAction::triggered, this, [this] {
        auto path = QFileDialog::getSaveFileName(this, "Export PDF", "Document.pdf", "PDF (*.pdf)");
        if (path.isEmpty())
            return;
        if (QFileInfo(path).suffix().isEmpty())
            path += ".pdf";
        try {
            view_->exportPdf(path);
        } catch (const std::exception &error) {
            showError(QString::fromUtf8(error.what()));
        }
    });
    auto *text =
        commands->add(named(file->addAction("Export plain &text…"), "exportText"), "File");
    connect(text, &QAction::triggered, this, &MainWindow::exportText);
    file->addSeparator();
    auto *printAction =
        commands->add(named(file->addAction("&Print…", QKeySequence::Print), "print"), "File");
    connect(printAction, &QAction::triggered, this, [this] {
        QPrinter printer(QPrinter::HighResolution);
        view_->configurePrinter(printer);
        QPrintDialog dialog(&printer, this);
        dialog.setOption(QAbstractPrintDialog::PrintCurrentPage);
        if (dialog.exec() != QDialog::Accepted)
            return;
        try {
            view_->print(printer);
        } catch (const std::exception &error) {
            showError(QString::fromUtf8(error.what()));
        }
    });
    auto *previewAction =
        commands->add(named(file->addAction("Print pre&view…"), "printPreview"), "File");
    connect(previewAction, &QAction::triggered, this, [this] {
        QPrinter printer(QPrinter::HighResolution);
        view_->configurePrinter(printer);
        QPrintPreviewDialog preview(&printer, this);
        preview.setObjectName("printPreviewDialog");
        connect(&preview, &QPrintPreviewDialog::paintRequested, this, [this](QPrinter *target) {
            try {
                view_->print(*target);
            } catch (const std::exception &error) {
                showError(QString::fromUtf8(error.what()));
            }
        });
        preview.exec();
    });
    file->addSeparator();
    connect(commands->add(named(file->addAction("E&xit", QKeySequence::Quit), "exit"), "File"),
            &QAction::triggered, this, &QWidget::close);

    // Editing shortcuts are handled by the document surface so they also work
    // in embedding applications. Menus invoke the same command path.
    auto *edit = new QMenu("&Edit", this);
    auto fill = [commands](QMenu *menu, std::initializer_list<const char *> ids) {
        for (const auto *id : ids)
            if (*id)
                menu->addAction(commands->get(id));
            else
                menu->addSeparator();
    };
    fill(edit, {"undo", "redo", "", "cut", "copy", "paste", "selectAll", ""});
    auto *findAction =
        commands->add(named(edit->addAction("&Find…", QKeySequence::Find), "find"), "Edit");
    findAction->setIcon(style()->standardIcon(QStyle::SP_FileDialogContentsView));
    auto *replaceAction = commands->add(
        named(edit->addAction("&Replace…", QKeySequence::Replace), "replace"), "Edit");
    auto *goToPage = commands->add(
        named(edit->addAction("Go to page…", QKeySequence(Qt::CTRL | Qt::Key_G)), "goToPage"),
        "Edit");
    connect(goToPage, &QAction::triggered, this, [this] {
        bool accepted = false;
        const auto page = QInputDialog::getInt(
            this, "Go to page", "Page number", 1, 1,
            static_cast<int>(view_->layout().pageCount), 1, &accepted);
        if (accepted)
            view_->goToPage(static_cast<std::size_t>(page));
    });

    auto *insert = new QMenu("&Insert", this);
    fill(insert, {"pageBreak", "sectionBreakNextPage", "sectionBreakContinuous",
                  "removeSectionBreak", "", "picture", "table", "equation", "editEquation", "date", "", "tableOfContents",
                  "updateTableOfContents", "", "link", "removeLink", "",
                  "footnote", "endnote", "editFootnote", "comment", "editComment", "deleteComment", "",
                  "editHeader", "editFooter", "insertPageNumber", "insertPageCount",
                  "closeHeaderFooter", "headerFooter"});
    auto *controls = insert->addMenu("Content control");
    for (const auto *id : {"controlRichText", "controlPlainText", "controlCheckBox", "controlDropDown",
                           "controlComboBox", "controlDate"})
        controls->addAction(commands->get(id));
    controls->addSeparator();
    for (const auto *id : {"controlFill", "controlProperties", "controlRemove"})
        controls->addAction(commands->get(id));
    auto *symbols = insert->addMenu("Symbol");
    for (int index = 0; index < 7; ++index)
        symbols->addAction(commands->get("symbol" + QString::number(index)));
    insert->addSeparator();
    auto *bookmarksAction = commands->add(
        named(insert->addAction("Bookmarks…", QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F5)),
              "bookmarks"),
        "Insert");
    connect(bookmarksAction, &QAction::triggered, this,
            [this] { showBookmarksDialog(view_, this); });

    auto *format = new QMenu("F&ormat", this);
    fill(format, {"bold", "italic", "underline", "strike", "caps", "smallCaps", "superscript", "subscript", "highlight", "fontColor",
                  "clearFormatting", "", "bullets", "numbering", "decreaseIndent",
                  "increaseIndent", "", "alignLeft", "alignCenter", "alignRight",
                  "alignJustify"});
    fill(format->addMenu("Underline style"), {"underline", "underlineDouble", "underlineThick",
                                              "underlineDotted", "underlineDashed",
                                              "underlineWavy"});
    fill(format->addMenu("Line spacing"),
         {"lineSpacing1", "lineSpacing115", "lineSpacing15", "lineSpacing2",
          "lineSpacingOptions"});
    fill(format->addMenu("Styles"),
         {"styleNormal", "styleTitle", "styleHeading1", "styleHeading2", "", "updateStyle",
          "newStyle", "renameStyle", "deleteStyle", "", "newCharacterStyle",
          "removeCharacterStyle"});
    format->addSeparator();
    format->addAction(commands->get("pictureSize"));
    format->addAction(commands->get("picturePlacement"));
    format->addAction(commands->get("pictureReplace"));
    format->addAction(commands->get("pictureCompress"));
    fill(format->addMenu("Table"), {"tableRowAbove", "tableRowBelow", "tableColumnLeft",
                                    "tableColumnRight", "", "tableDeleteRow",
                                    "tableDeleteColumn", "tableDelete", "", "tableMerge",
                                    "tableSplit", "tableColumnWidth", "tableDistribute", "",
                                    "tableCellProperties", "tableBorders", "tableShading", "tableNoShading"});
    fill(format->addMenu("Page setup"), {"marginsDefault", "marginsNormal", "marginsModerate",
                                         "marginsNarrow", "marginsCustom", "",
                                         "portrait", "landscape", "", "paperA4", "paperLetter", "",
                                         "columns1", "columns2", "columns3"});

    auto *panel = new FormatPanel(view_, *commands, this);
    addDockWidget(Qt::RightDockWidgetArea, panel);
    resizeDocks({panel}, {260}, Qt::Horizontal);
    auto *panelAction = commands->add(named(panel->toggleViewAction(), "formatPanel"), "View");
    panelAction->setText("Format panel");
    panelAction->setIconText("Format");
    panelAction->setToolTip("Show or hide the format panel");
    auto *comments = new CommentsPanel(view_, *commands, this);
    addDockWidget(Qt::RightDockWidgetArea, comments);
    tabifyDockWidget(panel, comments);
    panel->raise();
    comments->hide();
    auto *commentsAction =
        commands->add(named(comments->toggleViewAction(), "commentsPanel"), "View");
    commentsAction->setText("Comments panel");
    commentsAction->setIconText("Comments");
    // The panel appears when a document gains its first comment (or opens with some).
    connect(view_, &PageView::contentChanged, comments, [this, comments] {
        const auto count = view_->document().comments.size();
        if (count > shownComments_)
            comments->show(), comments->raise();
        shownComments_ = count;
    });
    auto *palette = new CommandPalette(*commands, this);
    auto *paletteAction =
        commands->add(named(new QAction("Command palette…", this), "commandPalette"), "View");
    paletteAction->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_K));
    paletteAction->setIconText("Commands");
    paletteAction->setToolTip("Search all commands (Ctrl+K)");
    connect(paletteAction, &QAction::triggered, palette, &CommandPalette::showPalette);
    auto *navigation = new NavigationPanel(view_, this);
    addDockWidget(Qt::LeftDockWidgetArea, navigation);
    navigation->hide();
    auto *navigationAction =
        commands->add(named(navigation->toggleViewAction(), "navigationPanel"), "View");
    auto *viewMenu = new QMenu("&View", this);
    viewMenu->addAction(navigationAction);
    viewMenu->addAction(panelAction);
    viewMenu->addAction(commentsAction);
    viewMenu->addAction(paletteAction);
    viewMenu->addSeparator();
    fill(viewMenu, {"zoom100", "zoomPageWidth", ""});
    auto *themes = viewMenu->addMenu("Theme");
    auto *themeGroup = new QActionGroup(this);
    const auto current = savedTheme();
    for (auto [id, text, theme] : {std::tuple{"themeSystem", "Match system", Theme::System},
                                   std::tuple{"themeLight", "Light", Theme::Light},
                                   std::tuple{"themeDark", "Dark", Theme::Dark}}) {
        auto *action = commands->add(named(themes->addAction(text), id), "View");
        action->setText(QString("Theme: ") + text);
        action->setIconText(text);
        action->setCheckable(true);
        action->setChecked(theme == current);
        themeGroup->addAction(action);
        connect(action, &QAction::triggered, this, [this, commands, theme] {
            saveTheme(theme);
            applyAppearance(*this, theme);
            commands->refreshIcons();
        });
    }
    viewMenu->addSeparator();
    auto *focusAction = commands->add(
        named(viewMenu->addAction("Focus mode", QKeySequence(Qt::Key_F11)), "focusMode"), "View");
    focusAction->setCheckable(true);

    auto *tools = new QMenu("&Tools", this);
    auto *countAction = commands->add(
        named(tools->addAction("Word count…", QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_G)),
              "wordCount"),
        "Tools");
    connect(countAction, &QAction::triggered, this, &MainWindow::showWordCount);
    auto *mergeAction = commands->add(named(tools->addAction("Mail merge…"), "mailMerge"), "Tools");
    connect(mergeAction, &QAction::triggered, this, [this] { openMailMerge(*view_, this); });
    tools->addSeparator();
    auto *spellAction = commands->add(
        named(tools->addAction("Check spelling as you type", QKeySequence(Qt::Key_F7)),
              "spellCheck"),
        "Tools");
    spellAction->setCheckable(true);
    spellAction->setChecked(view_->spellCheck());
    connect(spellAction, &QAction::toggled, view_, &PageView::setSpellCheck);
    auto *languages = tools->addMenu("Spelling language");
    languages->setObjectName("spellingLanguageMenu");
    // Filled when opened, so dictionaries installed while running appear.
    connect(languages, &QMenu::aboutToShow, this, [this, languages] {
        languages->clear();
        auto &checker = SpellChecker::shared();
        const auto available = SpellChecker::availableLanguages();
        if (available.isEmpty()) {
            languages->addAction("No dictionaries installed")->setEnabled(false);
            return;
        }
        auto *group = new QActionGroup(languages);
        for (const auto &language : available) {
            auto *action = languages->addAction(language);
            action->setCheckable(true);
            action->setChecked(language == checker.language());
            group->addAction(action);
            connect(action, &QAction::triggered, this, [this, language] {
                SpellChecker::shared().load(language);
                view_->viewport()->update();
            });
        }
    });

    auto *review = new QMenu("&Review", this);
    fill(review, {"trackChanges", "", "nextChange", "acceptChange", "rejectChange",
                  "acceptAllChanges", "rejectAllChanges", "", "comment", "editComment",
                  "deleteComment", "", "restrictEditing", "editableRegion", "removeEditableRegion"});
    auto *help = new QMenu("&Help", this);
    help->setToolTipsVisible(true);
    auto *feedback = commands->add(named(help->addAction("Send feedback…"), "feedback"), "Help");
    feedback->setToolTip("Opens a new public issue on GitHub in your browser (needs a GitHub "
                         "account). It is filled in with the Wordforge version and your operating "
                         "system; nothing is sent until you submit it.");
    connect(feedback, &QAction::triggered, this, [this] {
        const QString issues = "https://github.com/akmcypher/wordforge/issues";
        QUrlQuery query;
        query.addQueryItem(
            "body", QString::fromLatin1(QUrl::toPercentEncoding(
                        "What happened, or what would you like?\n\n\n---\nWordforge " +
                        QApplication::applicationVersion() + " (" + WORDFORGE_BUILD_ID + "), " +
                        QSysInfo::prettyProductName() + ", " + QSysInfo::buildCpuArchitecture())));
        QUrl url(issues + "/new");
        url.setQuery(query);
        if (!QDesktopServices::openUrl(url))
            showError("No browser could be opened. You can send feedback at " + issues);
    });
    auto *about = commands->add(named(help->addAction("About Wordforge"), "about"), "Help");
    connect(about, &QAction::triggered, this, [this] {
        QMessageBox::about(
            this, "Wordforge " + QApplication::applicationVersion(),
            "Native document editor\n\nQt 6 · Skia · HarfBuzz · FreeType · ICU · Hunspell\n\n"
            "Developer preview: paragraph styles, lists, tables, pictures, headers and "
            "footers, footnotes, comments, tracked changes, bookmarks, spell check, printing, "
            "find/replace, native files and PDF export, with partial DOCX import/export. "
            "Advanced layout and full Word fidelity are not implemented yet.\n\nBuild "
            WORDFORGE_BUILD_ID);
    });
    for (auto *menu : {file, edit, insert, format, review, tools, viewMenu, help})
        menuBar()->addMenu(menu);
    // Shortcuts keep working while focus mode hides the menu bar.
    for (auto *action : commands->all())
        if (!action->shortcut().isEmpty())
            addAction(action);

    auto *toolbar = new CompactToolbar(view_, *commands, insert, this);
    addToolBar(toolbar);
    connect(focusAction, &QAction::toggled, this,
            [this, toolbar, panel, navigation, navigationWasVisible = false](bool focus) mutable {
                if (focus) {
                    panelBeforeFocus_ = panel->isVisible();
                    navigationWasVisible = navigation->isVisible();
                }
                menuBar()->setVisible(!focus);
                toolbar->setVisible(!focus);
                panel->setVisible(!focus && panelBeforeFocus_);
                navigation->setVisible(!focus && navigationWasVisible);
            });
    addToolBarBreak();
    auto *search = new SearchBar(view_, this);
    addToolBar(search);
    connect(findAction, &QAction::triggered, this, [search] { search->focusSearch(); });
    connect(replaceAction, &QAction::triggered, this, [search] { search->focusSearch(true); });
    documentState_ = new QLabel;
    documentState_->setObjectName("documentState");
    statusBar()->addPermanentWidget(documentState_);
    statistics_ = new QLabel;
    statistics_->setObjectName("statistics");
    statusBar()->addWidget(statistics_);
    auto *zoom = new QSlider(Qt::Horizontal);
    zoom->setRange(25, 300);
    zoom->setValue(100);
    zoom->setMaximumWidth(150);
    zoom->setAccessibleName("Zoom percentage");
    auto *percentage = new QLabel("100%");
    percentage->setMinimumWidth(45);
    statusBar()->addPermanentWidget(zoom);
    statusBar()->addPermanentWidget(percentage);
    connect(zoom, &QSlider::valueChanged, this, [this, percentage](int value) {
        view_->setZoom(value / 100.0);
        percentage->setText(QString::number(value) + "%");
    });
    connect(view_, &PageView::zoomChanged, this, [zoom, percentage](double value) {
        QSignalBlocker blocker(zoom);
        zoom->setValue(static_cast<int>(std::round(value * 100)));
        percentage->setText(QString::number(static_cast<int>(std::round(value * 100))) + "%");
    });
}
void MainWindow::closeEvent(QCloseEvent *event) {
    if (confirmDiscard()) {
        clearRecovery();
        event->accept();
    } else
        event->ignore();
}
} // namespace wf
