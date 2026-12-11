#pragma once
#include "apps/desktop/page_view.hpp"
#include "apps/desktop/recovery_file.hpp"
#include "core/formats/plain_text.hpp"
#include <QMainWindow>
#include <cstdint>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>
class QLabel;
namespace wf {
struct DocumentFormatInfo;
}
namespace wf {
Document sampleDocument();
class MainWindow : public QMainWindow {
    Q_OBJECT
  public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;
    PageView *pageView() const {
        return view_;
    }
    // Opens a file before returning; reading, parsing or validation errors are thrown.
    void openFile(const QString &, std::string_view textEncoding = {});
    // Reads, parses and validates the file on a worker thread while the window keeps
    // responding, then adopts it. The current document stays until then, and stays if the
    // file cannot be opened (the error is shown). Starting another open abandons this one.
    void openFileInBackground(const QString &, const std::string &textEncoding = {});
    // Opens a file named on the command line. It opens in the background once the window is
    // shown, so a long document does not hold up start-up and a file that cannot be opened
    // shows why in the window instead of ending it. A snapshot captures the document as soon
    // as the window is shown, so for one the file opens before this returns, and errors are
    // thrown as from openFile.
    void openOnStartup(const QString &path, bool forSnapshot);
    bool opening() const {
        return opening_.joinable();
    }
    // True while a recovery snapshot is being written on its worker thread.
    bool savingRecovery() const {
        return checkpointing_.joinable();
    }
    // Saves before returning; errors are thrown.
    void saveFile(const QString &, const PlainTextFormat *textFormat = nullptr);
    // Serializes and writes a copy of the document on a worker thread while the window keeps
    // responding, then marks it saved (unless it was edited meanwhile) or shows the error.
    // Anything that needs the result first (closing, asking about unsaved changes, replacing
    // the document, another save) waits for it.
    // A plain-text export (with `textFormat`, or the document's own) is written the same way
    // but does not mark the document saved.
    void saveFileInBackground(const QString &, const PlainTextFormat *textFormat = nullptr);
    bool saving() const {
        return saving_.joinable();
    }
    void recoverDrafts();

  protected:
    void closeEvent(QCloseEvent *) override;

  private:
    std::size_t shownComments_ = 0;
    PageView *view_;
    QLabel *statistics_ = nullptr;
    QLabel *documentState_ = nullptr;
    QString path_;
    std::optional<PlainTextFormat> textFormat_;
    bool dirty_ = false;
    bool panelBeforeFocus_ = true;
    // The document's word count. A count that would read many paragraphs (a newly opened
    // document) runs on counting_ from a copy of the document, which owns counter_ until
    // it hands back; the status bar says the count is pending meanwhile.
    DocumentCounter counter_;
    std::thread counting_;
    std::uint64_t countingRun_ = 0;
    std::optional<std::size_t> documentWords();
    void finishCounting();
    // A file being opened: opening_ fills opened_ or openingError_, which the interface
    // thread reads only after joining it.
    struct OpenedFile;
    std::thread opening_;
    std::uint64_t openingRun_ = 0;
    std::uint64_t openingRevision_ = 0;
    std::unique_ptr<OpenedFile> opened_;
    std::exception_ptr openingError_;
    // What the interface thread does with opened_ once opening_ hands it back.
    std::function<void(OpenedFile &&)> adoptingOpened_;
    static OpenedFile readForOpening(const QString &path, std::string_view textEncoding);
    static OpenedFile preparedForOpening(Document);
    // Runs `read` on opening_ and then `adopt` on this thread, unless abandoned first.
    void openInBackground(const QString &message, std::function<OpenedFile()> read,
                          std::function<void(OpenedFile &&)> adopt);
    void adopt(const QString &path, OpenedFile &&);
    void adoptDraft(RecoveryFile &abandoned, OpenedFile &&);
    void adoptOpened();
    void abandonOpening();
    // A save in progress: saving_ fills savedFile_, which this thread reads only after
    // joining it (finishSaving).
    struct SavedFile {
        QString path;
        bool formatted = true;
        std::uint64_t revision = 0;
        std::exception_ptr error;
    };
    std::thread saving_;
    std::uint64_t savingRun_ = 0;
    std::optional<SavedFile> savedFile_;
    void finishSaving();
    void markSaved(const QString &path, std::uint64_t revision);
    static void writeFile(const QString &path, const DocumentFormatInfo &, const Document &,
                          const PlainTextFormat &);
    RecoveryFile recovery_{RecoveryFile::newPath()};
    // The periodic snapshot is serialized and written on checkpointing_ from a copy of the
    // document. recovery_ is used on this thread only after joining it.
    std::thread checkpointing_;
    std::uint64_t checkpointRun_ = 0;
    // Set when the snapshot is cleared while one is being written: it is removed once that
    // write is done, rather than this thread waiting for it.
    bool clearAfterCheckpoint_ = false;
    void finishCheckpoint();
    void removeRecovery();
    void checkpointRecovery();
    void clearRecovery();
    bool confirmDiscard();
    void buildUi();
    void updateStatus();
    void showWordCount();
    void save(bool saveAs = false);
    void exportText();
    void showError(const QString &);
};
} // namespace wf
