#pragma once
#include "apps/desktop/page_view.hpp"
#include "apps/desktop/recovery_file.hpp"
#include "core/formats/plain_text.hpp"
#include <QMainWindow>
#include <cstdint>
#include <optional>
#include <thread>
class QLabel;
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
    void openFile(const QString &, std::string_view textEncoding = {});
    void saveFile(const QString &, const PlainTextFormat *textFormat = nullptr);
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
    RecoveryFile recovery_{RecoveryFile::newPath()};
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
