#include "apps/desktop/mail_merge_dialog.hpp"
#include "apps/desktop/page_view.hpp"
#include "core/formats/document_file.hpp"
#include "core/formats/mail_merge.hpp"
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QProgressDialog>
#include <QPushButton>
#include <QSaveFile>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTimer>
#include <stdexcept>

namespace wf {
namespace {
constexpr auto dialogName = "mailMergeDialog";

class MailMergeDialog final : public QDialog {
  public:
    MailMergeDialog(PageView &view, QWidget *parent) : QDialog(parent), view_(view) {
        setObjectName(dialogName);
        setWindowTitle("Mail merge");
        setAttribute(Qt::WA_DeleteOnClose);
        resize(525, 415);

        auto *form = new QFormLayout(this);
        auto *load = new QPushButton("Open UTF-8 CSV…");
        load->setObjectName("mailMergeLoad");
        form->addRow("Recipient source", load);
        source_ = new QLabel("Choose a CSV file whose first row is the column names.");
        source_->setTextFormat(Qt::PlainText);
        source_->setWordWrap(true);
        form->addRow(source_);

        auto *fieldControls = new QHBoxLayout;
        columns_ = new QComboBox;
        columns_->setAccessibleName("Merge field");
        columns_->setEnabled(false);
        insert_ = new QPushButton("Insert at caret");
        insert_->setObjectName("mailMergeInsert");
        insert_->setEnabled(false);
        fieldControls->addWidget(columns_, 1);
        fieldControls->addWidget(insert_);
        form->addRow("Merge field", fieldControls);

        record_ = new QSpinBox;
        record_->setObjectName("mailMergeRecord");
        record_->setRange(1, 1);
        record_->setEnabled(false);
        form->addRow("Recipient", record_);

        preview_ = new QPlainTextEdit;
        preview_->setObjectName("mailMergePreview");
        preview_->setAccessibleName("Merged body text preview");
        preview_->setReadOnly(true);
        form->addRow("Body text preview", preview_);
        status_ = new QLabel;
        status_->setWordWrap(true);
        status_->setTextFormat(Qt::PlainText);
        status_->setTextInteractionFlags(Qt::TextSelectableByMouse);
        form->addRow(status_);

        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
        generate_ = buttons->addButton("Generate DOCX copies…", QDialogButtonBox::ActionRole);
        generate_->setObjectName("mailMergeGenerate");
        generate_->setEnabled(false);
        form->addRow(buttons);

        connect(load, &QPushButton::clicked, this, [this] { loadCsv(); });
        connect(insert_, &QPushButton::clicked, this, [this] {
            view_.insertText("{{" + columns_->currentText() + "}}");
            refreshPreview();
        });
        connect(record_, &QSpinBox::valueChanged, this, [this] { refreshPreview(); });
        connect(generate_, &QPushButton::clicked, this, [this] { generateCopies(); });
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

        refresh_.setSingleShot(true);
        refresh_.setInterval(150);
        connect(&view_, &PageView::layoutChanged, &refresh_, qOverload<>(&QTimer::start));
        connect(&refresh_, &QTimer::timeout, this, [this] { refreshPreview(); });
    }

  private:
    void loadCsv() {
        const auto path = QFileDialog::getOpenFileName(this, "Open recipient CSV", {}, "CSV files (*.csv)");
        if (path.isEmpty())
            return;
        try {
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly))
                throw std::runtime_error(file.errorString().toStdString());
            const auto bytes = file.read(maxMailMergeCsvBytes + 1);
            if (file.error() != QFileDevice::NoError)
                throw std::runtime_error(file.errorString().toStdString());
            data_ = readMailMergeCsv(bytes.toStdString());
            columns_->clear();
            for (const auto &column : data_.columns)
                columns_->addItem(QString::fromStdU16String(column));
            columns_->setEnabled(true);
            insert_->setEnabled(true);
            const QSignalBlocker recordSignals(record_);
            record_->setMaximum(static_cast<int>(data_.records.size()));
            record_->setValue(1);
            record_->setEnabled(true);
            source_->setText(QString("%1 (%2 recipients)")
                                 .arg(QFileInfo(path).fileName(),
                                      QString::number(data_.records.size())));
            refreshPreview();
        } catch (const std::exception &error) {
            status_->setText(QString::fromUtf8(error.what()));
        }
    }

    void refreshPreview() {
        refresh_.stop();
        if (data_.records.empty())
            return;
        try {
            const auto merged = mergeMailRecord(view_.document(), data_, record_->value() - 1);
            preview_->setPlainText(QString::fromStdU16String(merged.text()));
            status_->clear();
            generate_->setEnabled(true);
        } catch (const std::exception &error) {
            preview_->clear();
            status_->setText(QString::fromUtf8(error.what()));
            generate_->setEnabled(false);
        }
    }

    void generateCopies() {
        refreshPreview();
        if (!generate_->isEnabled())
            return;
        const auto folder = QFileDialog::getExistingDirectory(this, "Choose where to save merged copies");
        if (folder.isEmpty())
            return;
        try {
            QTemporaryDir batch(QDir(folder).filePath("Wordforge merge-XXXXXX"));
            if (!batch.isValid())
                throw std::runtime_error(batch.errorString().toStdString());
            const auto document = view_.document();
            const auto count = static_cast<int>(data_.records.size());
            QProgressDialog progress("Generating DOCX copies…", "Cancel", 0, count, this);
            progress.setWindowModality(Qt::ApplicationModal);
            progress.setMinimumDuration(350);
            for (int record = 0; record < count; ++record) {
                progress.setValue(record);
                if (progress.wasCanceled()) {
                    status_->setText("Merge canceled.");
                    return;
                }
                const auto merged = mergeMailRecord(document, data_, record);
                const auto bytes = writeDocumentFile(DocumentFormat::Docx, merged);
                const auto name = QString("Letter-%1.docx").arg(record + 1, 4, 10, QChar('0'));
                QSaveFile file(batch.filePath(name));
                if (!file.open(QIODevice::WriteOnly) ||
                    file.write(bytes.data(), static_cast<qint64>(bytes.size())) !=
                        static_cast<qint64>(bytes.size()) ||
                    !file.commit())
                    throw std::runtime_error(file.errorString().toStdString());
            }
            progress.setValue(count);
            batch.setAutoRemove(false);
            status_->setText(QString("Saved %1 DOCX copies in %2.")
                                 .arg(count)
                                 .arg(QDir::toNativeSeparators(batch.path())));
        } catch (const std::exception &error) {
            status_->setText(QString::fromUtf8(error.what()));
        }
    }

    PageView &view_;
    MailMergeData data_;
    QComboBox *columns_;
    QPushButton *insert_;
    QPushButton *generate_;
    QSpinBox *record_;
    QLabel *source_;
    QLabel *status_;
    QPlainTextEdit *preview_;
    QTimer refresh_;
};
} // namespace

void openMailMerge(PageView &view, QWidget *parent) {
    auto *dialog = parent->findChild<QDialog *>(dialogName);
    if (!dialog)
        dialog = new MailMergeDialog(view, parent);
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
}
} // namespace wf
