#include "apps/desktop/appearance.hpp"
#include "apps/desktop/main_window.hpp"
#include "apps/desktop/page_view.hpp"
#include "apps/desktop/recovery_file.hpp"
#include "apps/desktop/spelling.hpp"
#include "core/formats/docx.hpp"
#include "core/formats/document_file.hpp"
#include "core/formats/native.hpp"
#include "core/formats/zip_package.hpp"
#include "core/rendering/page_export.hpp"
#include <QAction>
#include <QTimer>
#include <QMessageBox>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QColorDialog>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QImage>
#include <QIcon>
#include <QInputDialog>
#include <QInputMethodEvent>
#include <QLabel>
#include <QLocale>
#include <QLineEdit>
#include <QListWidget>
#include <QTreeWidget>
#include <QMenuBar>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSet>
#include <QSpinBox>
#include <QPrinter>
#include <QProcess>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QStandardPaths>
#include <QTextDocument>
#include <QTabBar>
#include <QTabWidget>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QToolBar>
#include <QToolButton>
#include <QUrlQuery>
#include <QtTest>
#include <include/core/SkSurface.h>
#include <chrono>
#include <filesystem>
#include <thread>
// Receives the addresses the application opens, instead of a browser.
class UrlCatcher : public QObject {
    Q_OBJECT
public:
    QList<QUrl> urls;
public slots:
    void open(const QUrl &url) { urls.push_back(url); }
};
class DesktopTest : public QObject {
    Q_OBJECT
  private slots:
    void longDocumentsShowTheirFirstPagesAndPaginateTheRestBetweenEvents() {
        std::u16string text;
        for (int n = 0; n < 6000; ++n)
            text += u"Paragraph " + QString::number(n).toStdU16String() +
                    u" of a long document that is paginated in slices after its first pages.\n";
        wf::Editor editor;
        editor.replace(text);
        wf::PageView view;
        view.resize(800, 600);
        QSignalSpy layouts(&view, &wf::PageView::layoutChanged);
        view.setDocument(editor.document);
        // The first screen is composed before setDocument returns, the rest is not.
        QVERIFY(!view.layout().complete);
        QVERIFY(view.layout().completePages >= 2);
        QVERIFY(view.layout().completePages < 20);
        // Typing on the first page while the rest is paginated.
        view.insertText("typed ");
        QVERIFY(view.document().paragraphs[0].text().starts_with(u"typed "));
        // Moving to the end composes through the caret before showing it.
        QTest::keyClick(&view, Qt::Key_End, Qt::ControlModifier);
        const auto last = view.document().paragraphs.size() - 1;
        QCOMPARE(view.selection().focus.paragraph, last);
        QVERIFY(!view.layout().lines.empty());
        QCOMPARE(view.layout().lines.back().paragraph, last);
        QTRY_VERIFY_WITH_TIMEOUT(view.layout().complete, 60000);
        QVERIFY(layouts.count() > 2);
        wf::Shaper shaper(wf::systemFontFiles());
        wf::LayoutEngine engine(shaper);
        const auto full = engine.compose(view.document());
        QCOMPARE(view.layout().pageCount, full.pageCount);
        QCOMPARE(view.layout().lines.size(), full.lines.size());
        for (std::size_t i = 0; i < full.lines.size(); i += 97) {
            QCOMPARE(view.layout().lines[i].paragraph, full.lines[i].paragraph);
            QCOMPARE(view.layout().lines[i].page, full.lines[i].page);
            QCOMPARE(view.layout().lines[i].baseline, full.lines[i].baseline);
        }
        QCOMPARE(view.layout().furniture().size(), full.furniture().size());
    }
    void longDocumentsArePaginatedOnABackgroundThreadWhileEditing() {
        std::u16string text;
        for (int n = 0; n < 6000; ++n)
            text += u"Paragraph " + QString::number(n).toStdU16String() +
                    u" of a long document paginated on a background thread while it is edited.\n";
        wf::Editor editor;
        editor.replace(text);
        wf::PageView view;
        view.resize(800, 600);
        view.setDocument(editor.document);
        QVERIFY(!view.layout().complete);
        QCoreApplication::processEvents(); // starts background pagination
        const auto before = view.layout().completePages;
        // Pagination continues while this thread handles no events at all.
        const auto start = std::chrono::steady_clock::now();
        while (view.backgroundSlices() < 2 &&
               std::chrono::steady_clock::now() - start < std::chrono::seconds(30))
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        QVERIFY(view.backgroundSlices() >= 2);
        QTRY_VERIFY_WITH_TIMEOUT(view.layout().completePages > before, 10000);
        // Edits stop the background thread, continue from its latest slice and restart it.
        for (int i = 0; i < 5; ++i) {
            view.insertText("x");
            QTest::qWait(20);
        }
        QVERIFY(view.document().paragraphs[0].text().starts_with(u"xxxxx"));
        QTRY_VERIFY_WITH_TIMEOUT(view.layout().complete, 60000);
        wf::Shaper shaper(wf::systemFontFiles());
        wf::LayoutEngine engine(shaper);
        const auto full = engine.compose(view.document());
        QCOMPARE(view.layout().pageCount, full.pageCount);
        QCOMPARE(view.layout().lines.size(), full.lines.size());
        for (std::size_t i = 0; i < full.lines.size(); i += 89) {
            QCOMPARE(view.layout().lines[i].paragraph, full.lines[i].paragraph);
            QCOMPARE(view.layout().lines[i].page, full.lines[i].page);
            QCOMPARE(view.layout().lines[i].baseline, full.lines[i].baseline);
        }
        QCOMPARE(view.layout().pageStamps.size(), full.pageCount);
    }
    void longDocumentsKeepGlyphsOnlyNearTheView() {
        std::u16string text;
        for (int n = 0; n < 6000; ++n)
            text += u"Paragraph " + QString::number(n).toStdU16String() +
                    u" of a long document whose lines away from the view keep no glyphs.\n";
        wf::Editor editor;
        editor.replace(text);
        wf::PageView view;
        view.resize(800, 600);
        view.setDocument(editor.document);
        QTRY_VERIFY_WITH_TIMEOUT(view.layout().complete, 60000);
        const auto &layout = view.layout();
        const auto pages = layout.pageCount;
        QVERIFY(pages > 100);
        auto fullPages = [&] {
            std::size_t count = 0;
            for (std::size_t page = 0; page < view.layout().pageCount; ++page)
                count += !view.layout().released(page, page);
            return count;
        };
        QVERIFY(fullPages() < 20);
        // A page drawn from restored lines is the page a full composition draws.
        wf::Shaper shaper(wf::systemFontFiles());
        wf::LayoutEngine engine(shaper);
        const auto full = engine.compose(view.document());
        QCOMPARE(full.pageCount, pages);
        wf::PageRenderer renderer;
        renderer.synchronize(full);
        const QSize bounds(300, 400);
        for (const auto page : {pages / 2, pages - 1}) {
            QVERIFY(view.layout().released(page, page));
            const auto shown = view.pageThumbnail(page, bounds);
            QVERIFY(!view.layout().released(page, page));
            const auto &sheet = full.pageStyle(page);
            const auto factor = std::min(bounds.width() / sheet.width, bounds.height() / sheet.height);
            QImage expected(shown.size(), QImage::Format_ARGB32_Premultiplied);
            auto surface = SkSurfaces::WrapPixels(
                SkImageInfo::Make(expected.width(), expected.height(), kBGRA_8888_SkColorType,
                                  kPremul_SkAlphaType),
                expected.bits(), expected.bytesPerLine());
            QVERIFY(surface);
            surface->getCanvas()->clear(SK_ColorWHITE);
            surface->getCanvas()->scale(factor, factor);
            renderer.drawPage(*surface->getCanvas(), full, page);
            QCOMPARE(shown, expected);
        }
        // The caret's page is restored wherever it goes.
        QTest::keyClick(&view, Qt::Key_End, Qt::ControlModifier);
        const auto caretPage = view.layout().caret(view.selection().focus).page;
        QCOMPARE(caretPage, pages - 1);
        QVERIFY(!view.layout().released(caretPage, caretPage));
        // Looking at every page leaves only the most recent ones with glyphs.
        for (std::size_t page = 0; page < pages; ++page)
            view.pageThumbnail(page, QSize(52, 68));
        QVERIFY(fullPages() <= 48 + 20);
        // Typing after all that still gives the full composition.
        view.insertText("typed at the end ");
        QTRY_VERIFY_WITH_TIMEOUT(view.layout().complete, 60000);
        const auto after = engine.compose(view.document());
        QCOMPARE(view.layout().pageCount, after.pageCount);
        QCOMPARE(view.layout().lines.size(), after.lines.size());
    }
    void wordEditingRestrictionsOpenInReadOnlyView() {
        wf::Editor editor;
        editor.replace(u"Protected text");
        auto parts = wf::opc::read(wf::serializeDocx(editor.document));
        auto &types = parts.at("[Content_Types].xml");
        types.insert(types.rfind("</Types>"),
                     "<Override PartName='/word/settings.xml' ContentType='application/"
                     "vnd.openxmlformats-officedocument.wordprocessingml.settings+xml'/>");
        auto &rels = parts.at("word/_rels/document.xml.rels");
        rels.insert(rels.rfind("</Relationships>"),
                    "<Relationship Id='rIdProtection' Type='http://schemas.openxmlformats.org/"
                    "officeDocument/2006/relationships/settings' Target='settings.xml'/>");
        const std::string settingsStart =
            "<w:settings xmlns:w='http://schemas.openxmlformats.org/wordprocessingml/2006/main'>";
        parts["word/settings.xml"] = settingsStart +
            "<w:documentProtection w:edit='readOnly' w:enforcement='1'/></w:settings>";
        auto protectedSource = wf::opc::write(parts);

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto source = dir.filePath("protected.docx");
        QFile input(source);
        QVERIFY(input.open(QIODevice::WriteOnly));
        QCOMPARE(input.write(QByteArray::fromStdString(protectedSource)),
                 static_cast<qint64>(protectedSource.size()));
        input.close();

        wf::MainWindow window;
        window.openFile(source);
        auto *view = window.pageView();
        view->selectAll();
        QCOMPARE(view->selectedText(), QString("Protected text"));
        view->copy();
        QCOMPARE(QApplication::clipboard()->text(), QString("Protected text"));
        view->insertText("Edited");
        view->align(wf::Alignment::Right);
        QInputMethodEvent inputMethod("Editing", {});
        inputMethod.setCommitString("Edited by input method");
        QApplication::sendEvent(view, &inputMethod);
        QCOMPARE(view->document().text(), u"Protected text");
        QCOMPARE(view->document().paragraphs[0].alignment, wf::Alignment::Left);
        QVERIFY(window.windowTitle().contains("Read only"));
        // Saving keeps the protection; changes made elsewhere can be saved with it.
        QCOMPARE(wf::parseDocx(wf::serializeDocx(view->document())).document.protection.mode,
                 wf::ProtectionMode::ReadOnly);
        wf::Editor modified;
        modified.reset(view->document());
        modified.replace(u"Programmatic edit");
        QCOMPARE(wf::parseDocx(wf::serializeDocx(modified.document)).document.text(), u"Programmatic editProtected text");

        // A region everyone may edit: typing there works, outside it does not.
        wf::Document withRegion = view->document();
        withRegion.editableRegions.push_back({withRegion.allocateId(), "everyone", true,
                                              withRegion.anchorAt({0, 10}, wf::Affinity::Before),
                                              withRegion.anchorAt({0, 14}, wf::Affinity::After)});
        view->setDocument(withRegion);
        view->selectRange({{0, 10}, {0, 14}});
        view->insertText("page");
        QCOMPARE(view->document().text(), u"Protected page");
        view->selectRange({{0, 0}, {0, 0}});
        view->insertText("X");
        QCOMPARE(view->document().text(), u"Protected page");

        // Filling in forms: a check box toggles, the text around it stays.
        wf::Editor form;
        form.replace(u"Agree ");
        const auto box = form.insertContentControl(wf::ContentControlKind::CheckBox);
        form.document.protection.mode = wf::ProtectionMode::Forms;
        view->setDocument(form.document);
        QVERIFY(window.windowTitle().contains("filling in forms"));
        QVERIFY(view->setContentControlChecked(box, true));
        QCOMPARE(view->document().text(), u"Agree ☒");
        view->selectRange({{0, 0}, {0, 0}});
        view->insertText("X");
        QCOMPARE(view->document().text(), u"Agree ☒");
        QVERIFY(view->setProtection({}));
        view->insertText("X");
        QCOMPARE(view->document().text(), u"XAgree ☒");

        parts["word/settings.xml"] = settingsStart +
            "<w:documentProtection w:edit='readOnly' w:enforcement='off'/></w:settings>";
        view->setDocument(wf::parseDocx(wf::opc::write(parts)).document);
        view->selectAll();
        view->insertText("Editable");
        QCOMPARE(view->document().text(), u"Editable");
    }

    void mailMergePreviewsRecordsAndWritesSeparateDocxCopies() {
        const bool nativeDialogs = QApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
        QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
        const auto restoreDialogs = qScopeGuard([nativeDialogs] {
            QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, nativeDialogs);
        });
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QFile csv(directory.filePath("contacts.csv"));
        QVERIFY(csv.open(QIODevice::WriteOnly));
        QCOMPARE(csv.write("Name\nAda\nBen\n"), 13);
        csv.close();

        wf::MainWindow window;
        window.pageView()->setDocument({});
        window.pageView()->insertText("Dear ");
        window.show();
        auto *action = window.findChild<QAction *>("mailMergeAction");
        QVERIFY(action);
        action->trigger();

        const auto choose = [&](const QString &path) {
            QTimer::singleShot(0, &window, [path] {
                if (auto *picker = qobject_cast<QFileDialog *>(QApplication::activeModalWidget())) {
                    if (picker->fileMode() == QFileDialog::Directory)
                        picker->setDirectory(path);
                    else
                        picker->selectFile(path);
                    QMetaObject::invokeMethod(picker, "accept");
                }
            });
        };
        auto *dialog = window.findChild<QDialog *>("mailMergeDialog");
        QVERIFY(dialog);
        auto *load = dialog->findChild<QPushButton *>("mailMergeLoad");
        auto *insert = dialog->findChild<QPushButton *>("mailMergeInsert");
        auto *record = dialog->findChild<QSpinBox *>("mailMergeRecord");
        auto *preview = dialog->findChild<QPlainTextEdit *>("mailMergePreview");
        auto *generate = dialog->findChild<QPushButton *>("mailMergeGenerate");
        QVERIFY(load && insert && record && preview && generate);

        choose(csv.fileName());
        load->click();
        QVERIFY(insert->isEnabled());
        insert->click();
        record->setValue(2);
        QCOMPARE(preview->toPlainText(), QString("Dear Ben"));
        QVERIFY(generate->isEnabled());
        choose(directory.path());
        generate->click();

        const auto batches = QDir(directory.path()).entryList(
            {"Wordforge merge-*"}, QDir::Dirs | QDir::NoDotAndDotDot);
        QCOMPARE(batches.size(), 1);
        const QDir batch(directory.filePath(batches.front()));
        for (const auto &[name, text] :
             {std::pair{"Letter-0001.docx", u"Dear Ada"}, std::pair{"Letter-0002.docx", u"Dear Ben"}}) {
            QFile copy(batch.filePath(name));
            QVERIFY(copy.open(QIODevice::ReadOnly));
            const auto reopened = wf::readDocumentFile(wf::DocumentFormat::Docx, copy.readAll().toStdString());
            QCOMPARE(reopened.document.text(), std::u16string(text));
        }
        QCOMPARE(window.pageView()->document().text(), std::u16string(u"Dear {{Name}}"));
    }

    void navigationPaneFollowsTheDocument() {
        wf::MainWindow window;
        window.resize(1000, 700);
        auto *view = window.pageView();
        view->setDocument({});
        view->insertText("Chapter");
        view->applyPreset(wf::ParagraphPreset::Heading1);
        view->insertPageBreak();
        view->insertText("Topic");
        view->applyPreset(wf::ParagraphPreset::Heading2);
        const auto heading = view->selection().focus.paragraph;
        const auto revision = view->document().revision;
        view->selectRange({{0, 0}, {0, 3}});
        window.show();

        auto *action = window.findChild<QAction *>("navigationPanelAction");
        QVERIFY(action);
        action->trigger();
        auto *tabs = window.findChild<QTabWidget *>("navigationTabs");
        auto *headings = window.findChild<QTreeWidget *>("navigationHeadings");
        auto *pages = window.findChild<QListView *>("navigationPages");
        QVERIFY(tabs && headings && pages);
        QVERIFY(tabs->isVisible());
        QCOMPARE(headings->topLevelItemCount(), 1);
        auto *chapter = headings->topLevelItem(0);
        QCOMPARE(chapter->text(0), QString("Chapter"));
        QCOMPARE(chapter->childCount(), 1);
        QCOMPARE(chapter->child(0)->text(0), QString("Topic"));
        QTest::mouseClick(headings->viewport(), Qt::LeftButton, Qt::NoModifier,
                          headings->visualItemRect(chapter->child(0)).center());
        QCOMPARE(view->selection().focus, (wf::Position{heading, 0}));
        QVERIFY(view->verticalScrollBar()->value() > 0);

        tabs->setCurrentWidget(pages);
        QCOMPARE(pages->model()->rowCount(), 2);
        auto first = pages->model()->index(0, 0);
        const auto preview = first.data(Qt::DecorationRole).value<QIcon>();
        QVERIFY(!preview.isNull());
        const auto image = preview.pixmap(pages->iconSize()).toImage();
        QVERIFY(!image.isNull());
        bool containsInk = false;
        for (int y = 0; y < image.height() && !containsInk; ++y)
            for (int x = 0; x < image.width() && !containsInk; ++x)
                containsInk = qGray(image.pixel(x, y)) < 200;
        QVERIFY(containsInk);
        const auto selection = view->selection();
        QTest::mouseClick(pages->viewport(), Qt::LeftButton, Qt::NoModifier,
                          pages->visualRect(first).center());
        QCOMPARE(view->verticalScrollBar()->value(), 0);
        QCOMPARE(view->selection().focus, selection.focus);
        QCOMPARE(view->document().revision, revision);

        view->insertText("Updated ");
        const auto afterEdit = pages->model()->index(0, 0).data(Qt::DecorationRole).value<QIcon>();
        QVERIFY(afterEdit.cacheKey() != preview.cacheKey());
        tabs->setCurrentWidget(headings);
        QCOMPARE(headings->topLevelItem(0)->child(0)->text(0), QString("Updated Topic"));
        view->setDocument({});
        QCOMPARE(headings->topLevelItemCount(), 0);
        QCOMPARE(pages->model()->rowCount(), 1);
        auto *focusMode = window.findChild<QAction *>("focusModeAction");
        QVERIFY(focusMode);
        focusMode->trigger();
        QVERIFY(!tabs->isVisible());
        focusMode->trigger();
        QVERIFY(tabs->isVisible());
    }

    void goToPageNavigatesWithoutChangingTheSelection() {
        wf::MainWindow window;
        auto *view = window.pageView();
        view->setDocument({});
        view->resize(640, 480);
        view->insertText("First");
        view->insertPageBreak();
        view->insertText("Second");
        view->insertPageBreak();
        view->insertText("Third");
        QCOMPARE(view->layout().pageCount, std::size_t(3));
        view->selectAll();
        const auto selection = view->selection();
        const auto revision = view->document().revision;
        auto *action = window.findChild<QAction *>("goToPageAction");
        QVERIFY(action);
        QCOMPARE(action->shortcut(), QKeySequence(Qt::CTRL | Qt::Key_G));
        QTimer::singleShot(0, [] {
            auto *dialog = qobject_cast<QInputDialog *>(QApplication::activeModalWidget());
            if (dialog) {
                dialog->setIntValue(3);
                dialog->accept();
            }
        });
        view->verticalScrollBar()->setValue(0);
        action->trigger();
        QVERIFY(view->verticalScrollBar()->value() > 0);
        const auto scroll = view->verticalScrollBar()->value();
        QVERIFY(!view->goToPage(0));
        QVERIFY(!view->goToPage(4));
        QCOMPARE(view->verticalScrollBar()->value(), scroll);
        QVERIFY(view->goToPage(1));
        QCOMPARE(view->verticalScrollBar()->value(), 0);
        QCOMPARE(view->selection().anchor, selection.anchor);
        QCOMPARE(view->selection().focus, selection.focus);
        QCOMPARE(view->document().revision, revision);
    }
    void baselineModesToggleExclusivelyAndPersist() {
        QTemporaryDir directory;
        wf::MainWindow window;
        auto *view = window.pageView();
        view->insertText("H2O x2");
        view->selectAll();
        auto *super = window.findChild<QAction *>("superscriptAction");
        auto *sub = window.findChild<QAction *>("subscriptAction");
        QVERIFY(super && sub);
        super->trigger();
        QVERIFY(super->isChecked() && !sub->isChecked());
        sub->trigger();
        QVERIFY(sub->isChecked() && !super->isChecked());
        QCOMPARE(view->document().paragraphs[0].runs[0].style.baseline, wf::TextBaseline::Subscript);
        view->undo();
        QVERIFY(super->isChecked() && !sub->isChecked());
        QTest::keyClick(view, Qt::Key_Equal, Qt::ControlModifier | Qt::ShiftModifier);
        QCOMPARE(view->typingStyle().baseline, wf::TextBaseline::Normal);
        QTest::keyClick(view, Qt::Key_Equal, Qt::ControlModifier);
        QCOMPARE(view->typingStyle().baseline, wf::TextBaseline::Subscript);
        view->copy();
        const auto html = QApplication::clipboard()->mimeData()->html();
        QVERIFY(html.contains("vertical-align:sub"));
        auto *htmlOnly = new QMimeData;
        htmlOnly->setHtml(html);
        QApplication::clipboard()->setMimeData(htmlOnly);
        wf::MainWindow pasted;
        pasted.pageView()->paste();
        QCOMPARE(pasted.pageView()->document().paragraphs[0].runs[0].style.baseline,
                 wf::TextBaseline::Subscript);
        QCOMPARE(pasted.pageView()->document().paragraphs[0].runs[0].style.size, 12.0);
        for (const auto &suffix : {QString("wfg"), QString("docx")}) {
            const auto path = directory.filePath("baseline." + suffix);
            window.saveFile(path);
            wf::MainWindow restored;
            restored.openFile(path);
            QCOMPARE(restored.pageView()->document().text(), view->document().text());
            QCOMPARE(restored.pageView()->document().paragraphs[0].runs[0].style.baseline,
                     wf::TextBaseline::Subscript);
        }
    }
    void widowControlAppliesToSelectionUndoAndPersists() {
        QTemporaryDir directory;
        wf::MainWindow window;
        auto *view = window.pageView();
        view->insertText("First\nSecond");
        auto *widow = window.findChild<QCheckBox *>("panelWidowControl");
        QVERIFY(widow);
        QVERIFY(!widow->accessibleName().isEmpty());
        view->selectAll();
        widow->click();
        for (const auto &p : view->document().paragraphs) QVERIFY(p.widowControl);
        view->undo();
        QVERIFY(!widow->isChecked());
        view->redo();
        QVERIFY(widow->isChecked());
        for (const auto &suffix : {QString("wfg"), QString("docx")}) {
            const auto path = directory.filePath("widows." + suffix);
            window.saveFile(path);
            wf::MainWindow restored;
            restored.openFile(path);
            for (const auto &p : restored.pageView()->document().paragraphs) QVERIFY(p.widowControl);
            QVERIFY(restored.findChild<QCheckBox *>("panelWidowControl")->isChecked());
        }
    }
    void indentingAListItemMovesItALevelAndPersists() {
        QTemporaryDir directory;
        wf::MainWindow window;
        auto *view = window.pageView();
        view->insertText("one\nnested");
        view->selectAll();
        window.findChild<QAction *>("numberingAction")->trigger();
        auto *increase = window.findChild<QAction *>("increaseIndentAction");
        auto *decrease = window.findChild<QAction *>("decreaseIndentAction");
        QVERIFY(increase);
        QVERIFY(decrease);
        view->selectRange({wf::Position{1, 0}, wf::Position{1, 0}});
        increase->trigger();
        QCOMPARE(view->document().paragraphs[1].listLevel, 1);
        QCOMPARE(view->document().paragraphs[0].listLevel, 0);
        for (const auto &suffix : {QString("wfg"), QString("docx")}) {
            const auto path = directory.filePath("levels." + suffix);
            window.saveFile(path);
            wf::MainWindow restored;
            restored.openFile(path);
            QCOMPARE(restored.pageView()->document().paragraphs[1].listLevel, 1);
            QCOMPARE(restored.pageView()->document().paragraphs[1].list, wf::ListKind::Decimal);
        }
        decrease->trigger();
        QCOMPARE(view->document().paragraphs[1].listLevel, 0);
        view->undo();
        QCOMPARE(view->document().paragraphs[1].listLevel, 1);
    }
    void contextualAndCharacterSpacingApplyFromPanelAndPersist() {
        QTemporaryDir directory;
        wf::MainWindow window;
        auto *view = window.pageView();
        view->insertText("First\nSecond");
        auto *contextual = window.findChild<QCheckBox *>("panelContextualSpacing");
        auto *spacing = window.findChild<QDoubleSpinBox *>("panelCharacterSpacing");
        QVERIFY(contextual);
        QVERIFY(spacing);
        QVERIFY(!contextual->accessibleName().isEmpty());
        QVERIFY(!spacing->accessibleName().isEmpty());
        view->selectAll();
        contextual->click();
        spacing->setValue(1.5);
        for (const auto &p : view->document().paragraphs) {
            QVERIFY(p.contextualSpacing);
            for (const auto &run : p.runs)
                if (!run.text().empty())
                    QCOMPARE(run.style.spacing, 1.5);
        }
        view->undo();
        QCOMPARE(view->document().paragraphs[0].runs[0].style.spacing, 0.0);
        view->redo();
        QCOMPARE(view->document().paragraphs[0].runs[0].style.spacing, 1.5);
        for (const auto &suffix : {QString("wfg"), QString("docx")}) {
            const auto path = directory.filePath("spacing." + suffix);
            window.saveFile(path);
            wf::MainWindow restored;
            restored.openFile(path);
            const auto &p = restored.pageView()->document().paragraphs[0];
            QVERIFY(p.contextualSpacing);
            QCOMPARE(p.runs[0].style.spacing, 1.5);
            QVERIFY(restored.findChild<QCheckBox *>("panelContextualSpacing")->isChecked());
        }
    }
    void paragraphKeepsApplyToSelectionUndoAndPersist() {
        QTemporaryDir directory;
        wf::MainWindow window;
        auto *view = window.pageView();
        view->insertText("Heading\nBody\nLast");
        auto *next = window.findChild<QCheckBox *>("panelKeepWithNext");
        auto *lines = window.findChild<QCheckBox *>("panelKeepLines");
        QVERIFY(next && lines);
        view->selectAll();
        next->click();
        lines->click();
        for (const auto &p : view->document().paragraphs) {
            QVERIFY(p.keepWithNext);
            QVERIFY(p.keepLines);
        }
        view->undo();
        QVERIFY(next->isChecked());
        QVERIFY(!lines->isChecked());
        view->redo();
        QVERIFY(lines->isChecked());
        for (const auto &suffix : {QString("wfg"), QString("docx")}) {
            const auto path = directory.filePath("keeps." + suffix);
            window.saveFile(path);
            wf::MainWindow restored;
            restored.openFile(path);
            QCOMPARE(restored.pageView()->document().text(), view->document().text());
            for (const auto &p : restored.pageView()->document().paragraphs) {
                QVERIFY(p.keepWithNext);
                QVERIFY(p.keepLines);
            }
        }
    }
    void toolbarTextFitsWithoutElision() {
        wf::MainWindow window;
        window.resize(1600, 850);
        window.show();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        for (int width : {1600, 1180, 800}) {
            window.resize(width, 850);
            QApplication::processEvents();
            for (const auto *name :
                 {"insertMenuButton", "formatPanelToolButton", "commandPaletteToolButton"}) {
                auto *button = window.findChild<QToolButton *>(name);
                QVERIFY(button);
                if (!button->isVisible()) {
                    QVERIFY(width < 1600);
                    auto *extension = window.findChild<QToolButton *>("qt_toolbar_ext_button");
                    QVERIFY(extension && extension->isVisible());
                    continue;
                }
                // Qt's content minimum includes the label, padding and menu indicator.
                const auto required = button->minimumSizeHint().width();
                QVERIFY2(button->width() >= required,
                         qPrintable(QString("%1: %2 < %3")
                                        .arg(name)
                                        .arg(button->width())
                                        .arg(required)));
            }
        }
    }
    void openingFormattedDocumentUpdatesFontAndImmediateTyping() {
        wf::Editor source;
        source.replace(u"Formatted text");
        source.selection = {{0, 0}, {0, 14}};
        source.format([](auto &s) {
            s.family = "Georgia";
            s.size = 19;
        });
        QTemporaryDir directory;
        const auto path = directory.filePath("formatted.docx");
        wf::MainWindow writer;
        writer.pageView()->setDocument(source.document);
        writer.saveFile(path);
        QVERIFY(QFile::exists(path));
        wf::MainWindow window;
        window.openFile(path);
        auto *family = window.findChild<QComboBox *>("fontFamilyCombo");
        QCOMPARE(family->currentIndex() < 0 ? family->placeholderText() : family->currentText(),
                 QString("Georgia"));
        QCOMPARE(window.findChild<QSpinBox *>("fontSizeSpin")->value(), 19);
        window.pageView()->insertText("X");
        QCOMPARE(window.pageView()->document().paragraphs[0].runs[0].style.family,
                 std::string("Georgia"));
    }
    void contentsLeadersSurviveMenuUpdateUndoAndSaveReopen() {
        QTemporaryDir directory;
        wf::Editor e;
        e.replace(u"\nChapter one\nSection A");
        e.selection = {{1, 0}, {1, 0}};
        e.applyStyle("Heading1");
        e.selection = {{2, 0}, {2, 0}};
        e.applyStyle("Heading2");
        wf::MainWindow window;
        auto *view = window.pageView();
        view->setDocument(e.document);
        QTest::keyClick(view, Qt::Key_Home, Qt::ControlModifier);
        auto *insert = window.findChild<QAction *>("tableOfContentsAction");
        QVERIFY(insert);
        insert->trigger();
        QVERIFY(view->hasTableOfContents());
        const auto original = view->document().text();
        const auto width = e.document.page.contentWidth();
        for (std::size_t p = 0; p < 2; ++p) {
            const auto &paragraph = view->document().paragraphs[p];
            QCOMPARE(paragraph.tabs.size(), std::size_t(1));
            QCOMPARE(paragraph.tabs[0].alignment, wf::TabAlignment::Right);
            QCOMPARE(paragraph.tabs[0].leader, wf::TabLeader::Dots);
            QVERIFY(std::abs(view->layout().caret({p, paragraph.text().size()}).x -
                             e.document.page.marginLeft - width) < 0.1);
        }
        // Update picks up the page geometry; undo restores the previous stops.
        auto page = view->sectionPage();
        page.setMargins(page.marginTop + 18);
        view->setPage(page);
        auto *update = window.findChild<QAction *>("updateTableOfContentsAction");
        QVERIFY(update);
        update->trigger();
        QCOMPARE(view->document().paragraphs[0].tabs[0].position, width - 36);
        view->undo();
        QCOMPARE(view->document().paragraphs[0].tabs[0].position, width);
        view->redo();
        for (const auto &suffix : {QString("wfg"), QString("docx")}) {
            const auto path = directory.filePath("contents." + suffix);
            window.saveFile(path);
            wf::MainWindow reopened;
            reopened.openFile(path);
            const auto &document = reopened.pageView()->document();
            QCOMPARE(document.text(), original);
            QCOMPARE(document.fields.size(), std::size_t(1));
            const auto &expected = view->document().paragraphs[0].tabs;
            const auto &actual = document.paragraphs[0].tabs;
            QCOMPARE(actual.size(), expected.size());
            QCOMPARE(actual[0].alignment, expected[0].alignment);
            QCOMPARE(actual[0].leader, expected[0].leader);
            // DOCX positions are integer twips; WFG retains the exact point value.
            QVERIFY(std::abs(actual[0].position - expected[0].position) <
                    (suffix == "docx" ? 0.026 : 1e-9));
        }
    }
    void minimalShellShowsMenusToolbarAndPanelWithoutARibbon() {
        wf::MainWindow window;
        window.show();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        QStringList menus;
        for (auto *action : window.menuBar()->actions())
            menus << action->text().remove('&');
        QCOMPARE(menus, QStringList({"File", "Edit", "Insert", "Format", "Review", "Tools", "View", "Help"}));
        auto *toolbar = window.findChild<QToolBar *>("compactToolbar");
        QVERIFY(toolbar && toolbar->isVisible());
        auto *panel = window.findChild<QDockWidget *>("formatPanel");
        QVERIFY(panel && panel->isVisible());
        QVERIFY(!window.findChild<QWidget *>("ribbonBar"));
        QVERIFY(!window.findChild<QAction *>("legacyRibbonAction"));
        // Menu bar plus one toolbar row stays well under the old ribbon's height.
        QVERIFY(toolbar->geometry().bottom() < 110);
    }
    void everyCommandIsReachableFromTheMenus() {
        wf::MainWindow window;
        QSet<QAction *> menuActions;
        std::function<void(QMenu *)> collect = [&](QMenu *menu) {
            for (auto *action : menu->actions()) {
                menuActions.insert(action);
                if (action->menu())
                    collect(action->menu());
            }
        };
        for (auto *action : window.menuBar()->actions())
            collect(action->menu());
        const QStringList ids{
            "new", "open", "recoverDrafts", "save", "saveAs", "exportPdf", "exportText", "print",
            "printPreview", "exit",
            "undo", "redo", "cut", "copy", "paste", "selectAll", "find", "replace", "bold",
            "italic", "underline", "strike", "highlight", "fontColor", "clearFormatting",
            "bullets", "numbering", "decreaseIndent", "increaseIndent", "alignLeft", "alignCenter",
            "alignRight", "lineSpacing1", "lineSpacing115", "lineSpacing15", "lineSpacing2",
            "styleNormal", "styleTitle", "styleHeading1", "styleHeading2", "updateStyle",
            "newStyle", "renameStyle", "deleteStyle", "newCharacterStyle",
            "removeCharacterStyle",
            "pageBreak", "date",
            "symbol0", "symbol6", "picture", "pictureSize", "table", "tableRowAbove", "tableRowBelow",
            "tableColumnLeft", "tableColumnRight", "tableDeleteRow", "tableDeleteColumn",
            "tableDelete", "bookmarks", "marginsDefault", "marginsNormal",
            "marginsModerate", "marginsNarrow", "portrait", "landscape", "paperA4", "paperLetter",
            "zoom100", "zoomPageWidth", "focusMode", "formatPanel", "commandPalette", "wordCount",
            "spellCheck", "themeSystem", "themeLight", "themeDark",
            "feedback", "about"};
        for (const auto &id : ids) {
            auto *action = window.findChild<QAction *>(id + "Action");
            QVERIFY2(action, qPrintable(id));
            QVERIFY2(menuActions.contains(action), qPrintable(id + " is not in a menu"));
        }
        for (const auto &name :
             {"styleCombo", "fontFamilyCombo", "panelLineSpacing", "panelMargins",
              "panelOrientation", "panelPaper"})
            QVERIFY2(window.findChild<QComboBox *>(name), name);
        QVERIFY(window.findChild<QSpinBox *>("fontSizeSpin"));
        for (const auto &name : {"panelIndent", "panelSpaceBefore", "panelSpaceAfter"})
            QVERIFY2(window.findChild<QDoubleSpinBox *>(name), name);
    }
    void feedbackOpensAnIssueWithOnlyTheVersionAndSystem() {
        wf::MainWindow window;
        window.pageView()->insertText("secret text");
        UrlCatcher catcher;
        QDesktopServices::setUrlHandler("https", &catcher, "open");
        const auto restore = qScopeGuard([] { QDesktopServices::unsetUrlHandler("https"); });
        window.findChild<QAction *>("feedbackAction")->trigger();
        QCOMPARE(catcher.urls.size(), 1);
        const auto url = catcher.urls.front();
        QCOMPARE(url.adjusted(QUrl::RemoveQuery).toString(),
                 QString("https://github.com/akmcypher/wordforge/issues/new"));
        const QUrlQuery query(url);
        QCOMPARE(query.queryItems().size(), 1);
        const auto body = query.queryItemValue("body", QUrl::FullyDecoded);
        QVERIFY(body.startsWith("What happened, or what would you like?\n"));
        QVERIFY(body.contains("Wordforge " + QApplication::applicationVersion()));
        QVERIFY(body.contains(QSysInfo::prettyProductName()));
        QVERIFY(!body.contains("secret"));
    }
    void toolbarAndFormatPanelEditTheDocument() {
        wf::MainWindow window;
        window.show();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = window.pageView();
        view->setDocument({});
        view->insertText("first\nsecond");
        view->selectAll();
        auto *bold = window.findChild<QToolButton *>("boldToolButton");
        QVERIFY(bold);
        QTest::mouseClick(bold, Qt::LeftButton);
        QVERIFY(view->document().paragraphs[1].runs[0].style.bold);
        QVERIFY(bold->isChecked());
        auto *styles = window.findChild<QComboBox *>("styleCombo");
        styles->setCurrentIndex(2);
        emit styles->activated(2);
        QCOMPARE(QString::fromStdString(view->document().paragraphs[0].style), QString("Heading1"));
        QCOMPARE(styles->currentIndex(), 2);
        auto *indent = window.findChild<QDoubleSpinBox *>("panelIndent");
        indent->setValue(36);
        QCOMPARE(view->document().paragraphs[1].indentLeft, 36.0);
        auto *spacing = window.findChild<QComboBox *>("panelLineSpacing");
        spacing->setCurrentIndex(3);
        emit spacing->activated(3);
        QCOMPARE(view->document().paragraphs[0].lineSpacing, 2.0);
        auto *margins = window.findChild<QComboBox *>("panelMargins");
        QCOMPARE(margins->currentIndex(), 0);
        emit margins->activated(3);
        QVERIFY(view->document().page.uniformMargins());
        QCOMPARE(view->document().page.marginTop, 36.0);
        QCOMPARE(margins->currentIndex(), 3);
        auto *orientation = window.findChild<QComboBox *>("panelOrientation");
        emit orientation->activated(1);
        QVERIFY(view->document().page.width > view->document().page.height);
        auto *paper = window.findChild<QComboBox *>("panelPaper");
        emit paper->activated(1);
        QCOMPARE(view->document().page.width, 792.0);
        QCOMPARE(paper->currentIndex(), 1);
        view->undo();
        QCOMPARE(paper->currentIndex(), 0);
        QVERIFY(!window.findChild<QPushButton *>("panelPictureSize")->isEnabled());
    }
    void commandPaletteFindsAndRunsCommands() {
        wf::MainWindow window;
        window.show();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = window.pageView();
        view->setDocument({});
        view->insertText("text");
        window.findChild<QAction *>("commandPaletteAction")->trigger();
        auto *palette = window.findChild<QDialog *>("commandPalette");
        QVERIFY(palette && palette->isVisible());
        auto *query = palette->findChild<QLineEdit *>("paletteQuery");
        auto *results = palette->findChild<QListWidget *>("paletteResults");
        QTest::keyClicks(query, "insert page brea");
        QCOMPARE(results->count(), 2); // and "Section break (next page)"
        QVERIFY(results->item(0)->text().startsWith("Page break"));
        QTest::keyClick(query, Qt::Key_Return);
        QVERIFY(!palette->isVisible());
        QCOMPARE(view->layout().pageCount, std::size_t(2));
        // A disabled command is listed but cannot run.
        window.findChild<QAction *>("commandPaletteAction")->trigger();
        QTest::keyClicks(query, "picture size");
        QCOMPARE(results->count(), 1);
        QVERIFY(!(results->item(0)->flags() & Qt::ItemIsEnabled));
        QTest::keyClick(query, Qt::Key_Return);
        QVERIFY(palette->isVisible());
        QTest::keyClick(query, Qt::Key_Escape);
        QVERIFY(!palette->isVisible());
    }
    void pictureDialogsInsertAndResizeWithAspectRatio() {
        QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, true);
        wf::MainWindow window;
        window.show();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        const auto path = QString::fromStdString(
            (std::filesystem::path(__FILE__).parent_path().parent_path() / "fixtures/red-blue.png")
                .string());
        bool picked = false;
        QTimer::singleShot(0, &window, [&] {
            if (auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget())) {
                dialog->selectFile(path);
                picked = QMetaObject::invokeMethod(dialog, "accept");
            }
        });
        window.findChild<QAction *>("pictureAction")->trigger();
        QVERIFY(picked);
        QVERIFY(window.pageView()->selectedImage());
        bool resized = false;
        QTimer::singleShot(0, &window, [&] {
            if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
                if (auto *width = dialog->findChild<QDoubleSpinBox *>("pictureWidth")) {
                    width->setValue(72);
                    dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
                    resized = true;
                } else
                    dialog->reject();
            }
        });
        QTest::mouseClick(window.findChild<QPushButton *>("panelPictureSize"), Qt::LeftButton);
        QVERIFY(resized);
        QCOMPARE(window.pageView()->selectedImage()->width, 72.0);
        QCOMPARE(window.pageView()->selectedImage()->height, 36.0);
    }
    void picturePlacementDialogAppliesSquareWrapAndUndoesTogether() {
        wf::MainWindow window;
        auto *view = window.pageView();
        const auto path = QString::fromStdString(
            (std::filesystem::path(__FILE__).parent_path().parent_path() / "fixtures/red-blue.png")
                .string());
        QVERIFY(view->insertPicture(path));
        auto *action = window.findChild<QAction *>("picturePlacementAction");
        QVERIFY(action && action->isEnabled());
        QTimer::singleShot(0, &window, [&] {
            if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
                if (auto *mode = dialog->findChild<QComboBox *>("pictureWrapMode")) {
                    mode->setCurrentIndex(1);
                    dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
                } else {
                    dialog->reject();
                }
            }
        });
        action->trigger();
        QVERIFY(view->selectedImage()->floating);
        QCOMPARE(view->selectedImage()->floating->wrap, wf::ImageWrap::Square);
        view->undo();
        QVERIFY(view->selectedImage());
        QVERIFY(!view->selectedImage()->floating);
    }
    void invalidPictureInputAndResizeLeaveTheDocumentUnchanged() {
        wf::PageView view;
        view.insertText("keep this text");
        QSignalSpy errors(&view, &wf::PageView::errorOccurred);
        QTemporaryDir directory;
        QFile invalid(directory.path() + "/invalid.png");
        QVERIFY(invalid.open(QIODevice::WriteOnly));
        invalid.write("not a picture");
        invalid.close();
        QVERIFY(!view.insertPicture(invalid.fileName()));
        QCOMPARE(view.document().text(), std::u16string(u"keep this text"));
        QCOMPARE(errors.count(), 1);
        const auto valid = QString::fromStdString(
            (std::filesystem::path(__FILE__).parent_path().parent_path() / "fixtures/red-blue.png")
                .string());
        QVERIFY(view.insertPicture(valid));
        const auto width = view.selectedImage()->width;
        QVERIFY(!view.resizePicture(0, 10));
        QCOMPARE(view.selectedImage()->width, width);
        QCOMPARE(errors.count(), 2);
    }
    void pictureReplacementAndCompressionKeepPlacementAndUndo() {
        wf::MainWindow window;
        auto *view = window.pageView();
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto first = directory.filePath("first.png");
        const auto second = directory.filePath("second.png");
        QImage pixels(480, 240, QImage::Format_RGB32);
        pixels.fill(Qt::red);
        QVERIFY(pixels.save(first));
        pixels.fill(Qt::blue);
        QVERIFY(pixels.save(second));
        QVERIFY(view->insertPicture(first));
        QVERIFY(view->resizePicture(72, 36));
        wf::FloatingImage placement;
        placement.wrap = wf::ImageWrap::Square;
        QVERIFY(view->setPicturePlacement(placement));
        const auto before = *view->selectedImage();
        const auto *replace = window.findChild<QAction *>("pictureReplaceAction");
        const auto *compress = window.findChild<QAction *>("pictureCompressAction");
        QVERIFY(replace && replace->isEnabled());
        QVERIFY(compress && compress->isEnabled());
        QVERIFY(view->replacePicture(second));
        const auto replaced = *view->selectedImage();
        QVERIFY(replaced.resourceId != before.resourceId);
        QCOMPARE(replaced.width, before.width);
        QCOMPARE(replaced.height, before.height);
        QVERIFY(replaced.floating == before.floating);
        QCOMPARE(view->document().images.size(), std::size_t{1});
        QTimer::singleShot(0, &window, [] {
            if (auto *dialog = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
                dialog->reject();
        });
        QVERIFY(!view->replacePicture(directory.filePath("missing.png")));
        QVERIFY(*view->selectedImage() == replaced);
        QVERIFY(view->compressPicture(96));
        const auto compressed = *view->selectedImage();
        const auto &resource = *view->document().images.at(compressed.resourceId);
        QCOMPARE(resource.pixelWidth, std::uint32_t{96});
        QCOMPARE(resource.pixelHeight, std::uint32_t{48});
        QVERIFY(compressed.floating == before.floating);
        QVERIFY(!view->compressPicture(96));
        for (const auto *name : {"compressed.wfg", "compressed.docx"}) {
            const auto saved = directory.filePath(name);
            window.saveFile(saved);
            wf::MainWindow reopened;
            reopened.openFile(saved);
            const auto &images = reopened.pageView()->document().images;
            QCOMPARE(images.size(), std::size_t{1});
            QCOMPARE(images.begin()->second->pixelWidth, std::uint32_t{96});
        }
        view->undo();
        QVERIFY(*view->selectedImage() == replaced);
        view->undo();
        QVERIFY(*view->selectedImage() == before);
    }
    void picturesInsertResizeSaveReopenAndExportRealImageData() {
        wf::MainWindow window;
        auto *view = window.pageView();
        const auto path = QString::fromStdString(
            (std::filesystem::path(__FILE__).parent_path().parent_path() / "fixtures/red-blue.png")
                .string());
        QVERIFY(view->insertPicture(path));
        QVERIFY(view->selectedImage());
        const auto originalWidth = view->selectedImage()->width;
        QVERIFY(view->resizePicture(72, 36));
        QCOMPARE(view->selectedImage()->width, 72.0);
        view->undo();
        QCOMPARE(view->selectedImage()->width, originalWidth);
        QTemporaryDir directory;
        window.saveFile(directory.path() + "/picture.wfg");
        window.saveFile(directory.path() + "/picture.docx");
        view->exportPdf(directory.path() + "/picture.pdf");
        QFile pdf(directory.path() + "/picture.pdf");
        QVERIFY(pdf.open(QIODevice::ReadOnly));
        QVERIFY(pdf.readAll().contains("/Image"));
        wf::MainWindow restored;
        restored.openFile(directory.path() + "/picture.wfg");
        QCOMPARE(restored.pageView()->document().images.size(), std::size_t(1));
        QVERIFY(window.findChild<QAction *>("pictureAction"));
        QVERIFY(window.findChild<QAction *>("pictureSizeAction"));
    }
    void bookmarkNavigationUpdatesTypingStyleAndClearsPreedit() {
        wf::PageView view;
        view.insertText("Heading\nBody");
        QTest::keyClick(&view, Qt::Key_Home, Qt::ControlModifier);
        view.applyPreset(wf::ParagraphPreset::Heading1);
        const auto id = view.addBookmark("heading");
        QTest::keyClick(&view, Qt::Key_End, Qt::ControlModifier);
        QVERIFY(!view.typingStyle().bold);
        QInputMethodEvent preedit("pending", {});
        QApplication::sendEvent(&view, &preedit);
        QVERIFY(view.goToBookmark(id));
        QVERIFY(view.typingStyle().bold);
        QCOMPARE(view.typingStyle().size, 20.0);
        view.insertText("X");
        QCOMPARE(view.document().text(), std::u16string(u"XHeading\nBody"));
        QVERIFY(view.document().paragraphs[0].runs[0].style.bold);
    }
    void bookmarksNavigateAndPersistThroughTheNativeWorkflow() {
        wf::MainWindow window;
        auto *view = window.pageView();
        view->insertText("first\nsecond");
        const auto id = view->addBookmark("chapter");
        QVERIFY(id);
        QTest::keyClick(view, Qt::Key_Home, Qt::ControlModifier);
        QVERIFY(view->goToBookmark(id));
        QCOMPARE(view->selection().focus.paragraph, std::size_t(1));
        QCOMPARE(view->selection().focus.offset, std::size_t(6));
        auto *action = window.findChild<QAction *>("bookmarksAction");
        QVERIFY(action);
        bool dialogWorked = false;
        QTimer::singleShot(0, &window, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            auto *name = dialog->findChild<QLineEdit *>("bookmarkName");
            auto *add = dialog->findChild<QPushButton *>("addBookmarkButton");
            auto *list = dialog->findChild<QListWidget *>("bookmarksList");
            if (name && add && list) {
                name->setText("dialog_created");
                add->click();
                dialogWorked =
                    list->count() == 2 && list->currentItem()->text() == "dialog_created";
            }
            dialog->accept();
        });
        action->trigger();
        QVERIFY(dialogWorked);
        QTemporaryDir directory;
        window.saveFile(directory.path() + "/bookmarks.wfg");
        // Word documents keep bookmarks too, with their names.
        window.saveFile(directory.path() + "/bookmarks.docx");
        wf::MainWindow word;
        word.openFile(directory.path() + "/bookmarks.docx");
        QCOMPARE(word.pageView()->document().bookmarks.size(), std::size_t(2));
        QCOMPARE(word.pageView()->document().bookmarks[1].name, std::string("dialog_created"));
        wf::MainWindow restored;
        restored.openFile(directory.path() + "/bookmarks.wfg");
        QCOMPARE(restored.pageView()->document().bookmarks.size(), std::size_t(2));
        QVERIFY(restored.pageView()->goToBookmark(id));
        view->removeBookmark(id);
        QCOMPARE(view->document().bookmarks.size(), std::size_t(1));
        view->undo();
        QCOMPARE(view->document().bookmarks.size(), std::size_t(2));
    }
    void docxExportAndOpenUseRealZipAndAnUnsavedCopy() {
        QTemporaryDir directory;
        const auto path = directory.path() + "/draft.docx";
        wf::MainWindow writer;
        writer.pageView()->insertText("A real Word document नमस्ते");
        writer.pageView()->selectAll();
        writer.pageView()->format([](auto &style) { style.bold = true; });
        writer.saveFile(path);
        QFile package(path);
        QVERIFY(package.open(QIODevice::ReadOnly));
        QCOMPARE(package.read(2), QByteArray("PK"));
        wf::MainWindow reader;
        reader.openFile(path);
        QCOMPARE(reader.pageView()->document().text(), writer.pageView()->document().text());
        QVERIFY(reader.pageView()->document().paragraphs[0].runs[0].style.bold);
        QVERIFY(reader.windowTitle().contains("Untitled *"));
        QFile malformed(directory.path() + "/bad.docx");
        QVERIFY(malformed.open(QIODevice::WriteOnly));
        malformed.write("not a zip");
        malformed.close();
        QVERIFY_THROWS_EXCEPTION(std::exception, reader.openFile(malformed.fileName()));
        QCOMPARE(reader.pageView()->document().text(), writer.pageView()->document().text());
    }
    void docxPackagePartsSurviveOpenEditSaveAndRecovery() {
        QTemporaryDir directory;
        const auto source = QString::fromStdString(
            (std::filesystem::path(__FILE__).parent_path().parent_path() /
             "fixtures/python-docx-basic.docx")
                .string());
        wf::MainWindow window;
        // Accept the import-limitations prompt if the file triggers one.
        QTimer::singleShot(0, &window, [] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
                box->button(QMessageBox::Open)->click();
        });
        window.openFile(source);
        auto *view = window.pageView();
        QVERIFY(view->document().preserved);
        view->insertText("Edited ");
        const auto saved = directory.path() + "/saved.docx";
        window.saveFile(saved);
        QFile file(saved);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto parts = wf::opc::read(file.readAll().toStdString());
        QVERIFY(parts.contains("docProps/core.xml"));
        QVERIFY(parts.contains("customXml/itemProps1.xml"));
        // Through the native format (recovery drafts and .wfg saves) too.
        const auto native = directory.path() + "/saved.wfg";
        window.saveFile(native);
        wf::MainWindow reopened;
        reopened.openFile(native);
        QVERIFY(reopened.pageView()->document().preserved);
        QCOMPARE(*reopened.pageView()->document().preserved, *view->document().preserved);
    }
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QApplication::setStyle("Fusion");
#ifdef Q_OS_WIN
        QApplication::setFont(QFont("Segoe UI", 10));
#endif
    }
    void plainTextExportPreservesTheOpenFilesEncodingAndLineEndings() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto source = directory.filePath("source.txt");
        const QByteArray original("caf\xe9\r\none\rtwo\n");
        {
            QFile file(source);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(original), original.size());
        }
        wf::MainWindow window;
        window.openFile(source, "windows-1252");
        const auto before = window.pageView()->document().text();
        QVERIFY(before == u"café\none\ntwo\n");
        QVERIFY_EXCEPTION_THROWN(window.openFile(source, "UTF-8"), std::runtime_error);
        QVERIFY(window.pageView()->document().text() == before);
        const auto destination = directory.filePath("copy.txt");
        window.saveFile(destination);
        QFile exported(destination);
        QVERIFY(exported.open(QIODevice::ReadOnly));
        QCOMPARE(exported.readAll(), original);
    }
    void htmlImportCanBeCancelledAndDoesNotLoadExternalStylesheets() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto source = directory.filePath("source.htm");
        const QByteArray original("<html><head><link rel='stylesheet' type='text/css' "
                                  "href='https://example.com/style.css'></head>"
                                  "<body><p>HTML copy</p></body></html>");
        QFile file(source);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(original), original.size());
        file.close();

        wf::MainWindow window;
        window.pageView()->setDocument({});
        window.pageView()->insertText("Existing document");
        const auto answer = [&](QMessageBox::StandardButton button) {
            QTimer::singleShot(0, &window, [button] {
                if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
                    box->button(button)->click();
            });
        };
        answer(QMessageBox::Cancel);
        window.openFile(source);
        QCOMPARE(window.pageView()->document().text(), u"Existing document");

        int requests = 0;
        const auto defaultProvider = QTextDocument::defaultResourceProvider();
        const auto resetProvider = qScopeGuard([&] {
            QTextDocument::setDefaultResourceProvider(defaultProvider);
        });
        QTextDocument::setDefaultResourceProvider([&requests](const QUrl &) {
            ++requests;
            return QByteArray("p { font-weight:bold; }");
        });
        QTextDocument unprotectedDocument;
        unprotectedDocument.setHtml(QString::fromUtf8(original));
        QVERIFY(requests > 0);
        requests = 0;
        answer(QMessageBox::Open);
        window.openFile(source);
        QCOMPARE(requests, 0);
        QCOMPARE(window.pageView()->document().text(), u"HTML copy");
        QVERIFY(!window.pageView()->document().paragraphs.front().runs.front().style.bold);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), original);
    }
    void webDocumentExportsReopenAndFailedSavesPreserveTheFile() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        for (const auto *extension : {"html", "mhtml"}) {
            wf::MainWindow window;
            auto *view = window.pageView();
            view->setDocument({});
            view->insertText("Editable  document");
            const auto path = directory.filePath(QString("export.") + extension);
            window.saveFile(path);
            QFile file(path);
            QVERIFY(file.open(QIODevice::ReadOnly));
            const auto before = file.readAll();
            QVERIFY(!before.isEmpty());
            file.close();

            view->selectAll();
            view->format([](auto &style) { style.spacing = 1; });
            QVERIFY_EXCEPTION_THROWN(window.saveFile(path), std::invalid_argument);
            QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(file.readAll(), before);
            file.close();

            wf::MainWindow working;
            const auto acceptImport = [&] {
                QTimer::singleShot(0, &working, [] {
                    if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
                        box->button(QMessageBox::Open)->click();
                });
            };
            acceptImport();
            working.openFile(path);
            auto *reopened = working.pageView();
            QCOMPARE(reopened->document().text(), u"Editable  document");
            QTest::keyClick(reopened, Qt::Key_End, Qt::ControlModifier);
            reopened->insertText(" changed");
            working.saveFile(path);
            acceptImport();
            working.openFile(path);
            QCOMPARE(reopened->document().text(), u"Editable  document changed");
        }
    }
    void alternateDocumentFormatsOpenEditSaveAndReopen() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        wf::MainWindow source;
        source.pageView()->setDocument({});
        source.pageView()->insertText("Editable document");
        for (const auto *extension : {"rtf", "md", "markdown", "odt"}) {
            const auto original = directory.filePath(QString("source.") + extension);
            const auto edited = directory.filePath(QString("edited.") + extension);
            source.saveFile(original);
            wf::MainWindow working;
            working.openFile(original);
            QVERIFY(working.pageView()->document().text() == u"Editable document");
            QTest::keyClick(working.pageView(), Qt::Key_End, Qt::ControlModifier);
            working.pageView()->insertText(" changed");
            working.saveFile(edited);
            wf::MainWindow reopened;
            reopened.openFile(edited);
            QVERIFY(reopened.pageView()->document().text() == u"Editable document changed");
        }
    }
    void periodicRecoveryIsRemovedOnlyAfterFormattedSave() {
        QTemporaryDir directory;
        const QDir recovery(wf::RecoveryFile::directory());
        const auto before = recovery.entryList({"*.wfg"}, QDir::Files);
        wf::MainWindow window;
        window.pageView()->insertText("an unsaved draft");
        auto *timer = window.findChild<QTimer *>("recoveryTimer");
        QVERIFY(timer);
        QVERIFY(QMetaObject::invokeMethod(timer, "timeout"));
        QTRY_VERIFY(!window.savingRecovery());
        auto after = recovery.entryList({"*.wfg"}, QDir::Files);
        for (const auto &name : before)
            after.removeAll(name);
        QCOMPARE(after.size(), 1);
        const auto path = recovery.filePath(after.first());
        window.saveFile(directory.path() + "/export.txt");
        QVERIFY(QFile::exists(path));
        window.saveFile(directory.path() + "/saved.wfg");
        QVERIFY(!QFile::exists(path));
    }
    void recoverySnapshotsAreWrittenOffTheInterfaceThread() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QDir recovery(wf::RecoveryFile::directory());
        const auto before = recovery.entryList({"*.wfg"}, QDir::Files);
        wf::Document document;
        document.paragraphs.clear();
        for (int i = 0; i < 20000; ++i) {
            wf::Paragraph paragraph(document.allocateId());
            paragraph.runs = {{u"A paragraph of a long unsaved draft.", {}}};
            document.paragraphs.push_back(std::move(paragraph));
        }
        wf::MainWindow window;
        auto *view = window.pageView();
        view->setDocument(document);
        view->insertText("Edited ");
        auto *timer = window.findChild<QTimer *>("recoveryTimer");
        QVERIFY(timer);
        // The timer returns at once; the snapshot is written on a worker meanwhile, and
        // editing goes on.
        QVERIFY(QMetaObject::invokeMethod(timer, "timeout"));
        QVERIFY(window.savingRecovery());
        view->insertText("more ");
        QTRY_VERIFY(!window.savingRecovery());
        QCOMPARE(window.statusBar()->currentMessage(), QString("Recovery snapshot saved"));
        auto after = recovery.entryList({"*.wfg"}, QDir::Files);
        for (const auto &name : before)
            after.removeAll(name);
        QCOMPARE(after.size(), 1);
        const auto path = recovery.filePath(after.first());
        // The snapshot is the document as it was when the timer fired.
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto snapshot = wf::parseNative(file.readAll().toStdString());
        file.close();
        QCOMPARE(snapshot.paragraphs.size(), std::size_t(20000));
        QVERIFY(snapshot.paragraphs[0].text().starts_with(u"Edited A paragraph"));
        // Saving while a snapshot is written still removes it once written (without waiting
        // for it; see savingDoesNotWaitForARecoverySnapshotBeingWritten).
        QVERIFY(QMetaObject::invokeMethod(timer, "timeout"));
        QVERIFY(window.savingRecovery());
        window.saveFile(directory.filePath("saved.wfg"));
        QTRY_VERIFY(!window.savingRecovery());
        QVERIFY(!QFile::exists(path));
        QTest::qWait(20);
        QVERIFY(!QFile::exists(path));
    }
    void longDocumentsAreSavedAndRecoveredNatively() {
        // About 3,000 pages: more than 16 MiB of native XML, which could neither be saved
        // nor kept as a recovery snapshot before 0.6.24.
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        wf::Document document;
        document.paragraphs.clear();
        for (int i = 0; i < 90000; ++i) {
            wf::Paragraph paragraph(document.allocateId());
            paragraph.runs = {{u"A paragraph of a long document saved natively.", {}}};
            document.paragraphs.push_back(std::move(paragraph));
        }
        wf::MainWindow window;
        auto *view = window.pageView();
        view->setDocument(document);
        view->insertText("Edited ");
        auto *timer = window.findChild<QTimer *>("recoveryTimer");
        QVERIFY(timer);
        QVERIFY(QMetaObject::invokeMethod(timer, "timeout"));
        QTRY_VERIFY_WITH_TIMEOUT(!window.savingRecovery(), 30000);
        QCOMPARE(window.statusBar()->currentMessage(), QString("Recovery snapshot saved"));
        const auto path = directory.filePath("long.wfg");
        window.saveFile(path);
        QVERIFY(QFileInfo(path).size() < 16 * 1024 * 1024);
        wf::MainWindow reopened;
        reopened.openFile(path);
        QCOMPARE(reopened.pageView()->document().paragraphs.size(), std::size_t(90000));
        QVERIFY(reopened.pageView()->document().paragraphs[0].text().starts_with(u"Edited A paragraph"));
    }
    void recoverySnapshotsSurviveAbandonmentAndRespectLiveOwners() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QString path;
        {
            wf::RecoveryFile draft(directory.path() + "/draft.wfg");
            QVERIFY(draft.locked());
            path = draft.path();
            wf::RecoveryFile competing(path);
            QVERIFY(!competing.locked());
            wf::Editor editor;
            editor.replace(u"Recovered नमस्ते draft");
            draft.write(editor.document);
            QCOMPARE(draft.read().text(), editor.document.text());
        }
        wf::RecoveryFile abandoned(path);
        QVERIFY(abandoned.locked());
        QCOMPARE(abandoned.read().text(), std::u16string(u"Recovered नमस्ते draft"));
        abandoned.clear();
        QVERIFY(!QFile::exists(path));
    }
    void draftsAreRecoveredOnTheWorkerAndKeptAsTheWindowsSnapshot() {
        // Test mode keeps the recovery directory apart from the user's.
        const QDir recovery(wf::RecoveryFile::directory());
        const auto existing = recovery.entryList({"*.wfg"}, QDir::Files);
        for (const auto &name : existing)
            QFile::remove(recovery.filePath(name));
        wf::Document document;
        document.paragraphs.clear();
        for (int i = 0; i < 4000; ++i) {
            wf::Paragraph paragraph(document.allocateId());
            paragraph.runs = {{u"A paragraph of an abandoned draft", {}}};
            document.paragraphs.push_back(std::move(paragraph));
        }
        QString draftPath;
        {
            // Left by a session that ended without clearing it.
            wf::RecoveryFile draft(wf::RecoveryFile::newPath());
            draft.write(document);
            draftPath = draft.path();
        }
        // Restores drafts, discards unsaved changes and acknowledges errors.
        QStringList shown;
        QTimer answering;
        answering.setInterval(5);
        connect(&answering, &QTimer::timeout, this, [&] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                shown << box->text();
                for (const auto button : {QMessageBox::Yes, QMessageBox::Discard, QMessageBox::Ok})
                    if (auto *answer = box->button(button)) {
                        answer->click();
                        break;
                    }
            }
        });
        answering.start();
        {
            wf::MainWindow window;
            window.show();
            window.recoverDrafts();
            QCOMPARE(shown.size(), 1);
            // Read, validated and prepared on the worker; the window keeps responding.
            QVERIFY(window.opening());
            QCOMPARE(window.statusBar()->currentMessage(), QString("Recovering draft…"));
            QTRY_VERIFY(!window.opening());
            QCOMPARE(window.pageView()->document().paragraphs.size(), std::size_t(4000));
            QCOMPARE(window.pageView()->document().paragraphs[0].text(),
                     u"A paragraph of an abandoned draft");
            QVERIFY(window.pageView()->tookPreparedLayout());
            QVERIFY(window.windowTitle().contains("*"));
            // The draft's file is now this window's snapshot: the draft is gone and one
            // snapshot holds the document.
            QVERIFY(!QFile::exists(draftPath));
            const auto snapshots = recovery.entryList({"*.wfg"}, QDir::Files);
            QCOMPARE(snapshots.size(), 1);
            {
                wf::RecoveryFile competing(recovery.filePath(snapshots.first()));
                QVERIFY(!competing.locked()); // still the window's
            }
            QFile file(recovery.filePath(snapshots.first()));
            QVERIFY(file.open(QIODevice::ReadOnly));
            QCOMPARE(wf::parseNative(file.readAll().toStdString()).paragraphs.size(),
                     std::size_t(4000));
        }
        // A draft that cannot be read stays for a later session, and the error is shown.
        shown.clear();
        for (const auto &name : recovery.entryList({"*.wfg"}, QDir::Files))
            QFile::remove(recovery.filePath(name));
        {
            QFile broken(wf::RecoveryFile::newPath());
            QVERIFY(broken.open(QIODevice::WriteOnly));
            broken.write("not a native document");
            draftPath = broken.fileName();
        }
        {
            wf::MainWindow window;
            window.show();
            window.pageView()->insertText("Kept");
                window.recoverDrafts();
            QTRY_VERIFY(!window.opening());
            QTRY_COMPARE(shown.size(), 3); // restore?, unsaved changes?, the error
            QVERIFY(QFile::exists(draftPath));
        }
        QFile::remove(draftPath);
    }
    void recoverySurvivesAKilledProcess() {
        const auto childPath = qEnvironmentVariable("WORDFORGE_CRASH_TEST_PATH");
        if (!childPath.isEmpty()) {
            wf::RecoveryFile draft(childPath);
            wf::Editor editor;
            editor.replace(u"survives process termination");
            draft.write(editor.document);
            QTest::qWait(60000); // The parent kills this process while it owns the lock.
            QFAIL("Parent did not terminate the crash fixture");
        }
        QTemporaryDir directory;
        const auto path = directory.path() + "/crashed.wfg";
        QProcess child;
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert("WORDFORGE_CRASH_TEST_PATH", path);
        child.setProcessEnvironment(environment);
        child.start(QCoreApplication::applicationFilePath(), {"recoverySurvivesAKilledProcess"});
        QVERIFY(child.waitForStarted());
        QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(path), 5000);
        {
            wf::RecoveryFile live(path);
            QVERIFY(!live.locked());
        }
        child.kill();
        QVERIFY(child.waitForFinished());
        wf::RecoveryFile orphan(path);
        QVERIFY(orphan.locked());
        QCOMPARE(orphan.read().text(), std::u16string(u"survives process termination"));
        orphan.clear();
    }
    void recoveryWriteFailureKeepsPreviousSnapshot() {
        QTemporaryDir directory;
        wf::RecoveryFile draft(directory.path() + "/draft.wfg");
        wf::Editor editor;
        editor.replace(u"last good draft");
        draft.write(editor.document);
        auto invalid = editor.document;
        invalid.page.width = -1;
        QVERIFY_THROWS_EXCEPTION(std::exception, draft.write(invalid));
        QCOMPARE(draft.read().text(), editor.document.text());
    }
    void listTogglesExcludeTheParagraphAtAZeroOffsetSelectionEnd() {
        wf::MainWindow window;
        auto *view = window.pageView();
        view->insertText("first\nsecond");
        QVERIFY(view->findNext("first"));
        auto *bullets = window.findChild<QToolButton *>("bulletsToolButton");
        QVERIFY(bullets);
        bullets->click();
        QCOMPARE(view->document().paragraphs[0].list, wf::ListKind::Bullet);
        QTest::keyClick(view, Qt::Key_Right, Qt::ShiftModifier);
        QCOMPARE(view->selection().focus.paragraph, std::size_t(1));
        QCOMPARE(view->selection().focus.offset, std::size_t(0));
        QVERIFY(bullets->isChecked());
        bullets->click();
        QCOMPARE(view->document().paragraphs[0].list, wf::ListKind::None);
        auto *numbering = window.findChild<QToolButton *>("numberingToolButton");
        QVERIFY(numbering);
        numbering->click();
        QVERIFY(numbering->isChecked());
        numbering->click();
        QCOMPARE(view->document().paragraphs[0].list, wf::ListKind::None);
        QCOMPARE(view->document().paragraphs[1].list, wf::ListKind::None);
    }
    void formattingInsertAndStyleCommandsWorkWithoutTheRibbon() {
        wf::MainWindow window;
        window.show();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = window.pageView();
        view->insertText("first\nsecond");
        view->selectAll();
        for (const auto &name : {"numberingToolButton", "increaseIndentToolButton"}) {
            auto *button = window.findChild<QToolButton *>(name);
            QVERIFY2(button, name);
            QTest::mouseClick(button, Qt::LeftButton);
        }
        QTest::mouseClick(window.findChild<QToolButton *>("highlightToolButton"), Qt::LeftButton);
        QTest::mouseClick(window.findChild<QToolButton *>("panelStrike"), Qt::LeftButton);
        QCOMPARE(view->document().paragraphs[0].list, wf::ListKind::Decimal);
        QCOMPARE(view->document().paragraphs[1].indentLeft, 18.0);
        QVERIFY(view->document().paragraphs[0].runs[0].style.strike);
        QCOMPARE(view->document().paragraphs[0].runs[0].style.highlight, std::uint32_t(0xffffff00));
        QTest::keyClick(view, Qt::Key_End, Qt::ControlModifier);
        window.findChild<QAction *>("pageBreakAction")->trigger();
        QCOMPARE(view->layout().pageCount, std::size_t(2));
        view->undo();
        QCOMPARE(view->layout().pageCount, std::size_t(1));
        auto *styles = window.findChild<QComboBox *>("styleCombo");
        emit styles->activated(2);
        QCOMPARE(QString::fromStdString(view->document().paragraphs.back().style), QString("Heading1"));
    }
    void findBarUsesTheEditingCommandsAndEscReturnsToWriting() {
        wf::MainWindow window;
        window.show();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        window.pageView()->insertText("first draft");
        auto *action = window.findChild<QAction *>("findAction");
        QVERIFY(action);
        action->trigger();
        auto *query = window.findChild<QLineEdit *>("findQuery");
        QVERIFY(query);
        query->setText("draft");
        QTest::keyClick(query, Qt::Key_Return);
        QCOMPARE(window.pageView()->selectedText(), QString("draft"));
        auto *replacement = window.findChild<QLineEdit *>("replacementText");
        QVERIFY(replacement);
        replacement->setText("edition");
        auto *replace = window.findChild<QAction *>("replaceMatchAction");
        QVERIFY(replace);
        replace->trigger();
        QCOMPARE(window.pageView()->document().text(), std::u16string(u"first edition"));
        auto *search = window.findChild<QToolBar *>("searchBar");
        QVERIFY(search);
        QTest::keyClick(query, Qt::Key_Escape);
        QVERIFY(!search->isVisible());
        window.pageView()->undo();
        QCOMPARE(window.pageView()->document().text(), std::u16string(u"first draft"));
    }
    void formattingButtonsAndFocusModeFollowTheEditor() {
        wf::MainWindow window;
        window.show();
        auto *bold = window.findChild<QToolButton *>("boldToolButton");
        QVERIFY(bold);
        auto *focus = window.findChild<QAction *>("focusModeAction");
        QVERIFY(focus);
        auto *toolbar = window.findChild<QToolBar *>("compactToolbar");
        auto *panel = window.findChild<QDockWidget *>("formatPanel");
        QVERIFY(toolbar && panel);
        window.pageView()->insertText("text");
        window.pageView()->selectAll();
        QTest::keyClick(window.pageView(), Qt::Key_B, Qt::ControlModifier);
        QVERIFY(bold->isChecked());
        bold->click();
        QVERIFY(!window.pageView()->document().paragraphs[0].runs[0].style.bold);
        focus->trigger();
        QVERIFY(!toolbar->isVisible() && !panel->isVisible() && !window.menuBar()->isVisible());
        focus->trigger();
        QVERIFY(toolbar->isVisible() && panel->isVisible() && window.menuBar()->isVisible());
        panel->close();
        focus->trigger();
        focus->trigger();
        QVERIFY(!panel->isVisible());
    }
    void findWrapsAndReplacementPreservesUndoAndUnicodeBoundaries() {
        wf::PageView view;
        view.insertText("one two one");
        QVERIFY(view.findNext("one"));
        QCOMPARE(view.selection().anchor.offset, std::size_t(0));
        QVERIFY(view.replaceCurrent("one", "three"));
        QCOMPARE(view.document().text(), std::u16string(u"three two one"));
        view.undo();
        QCOMPARE(view.document().text(), std::u16string(u"one two one"));
        QVERIFY(!view.findNext("absent"));
        view.setDocument({});
        view.insertText(QString::fromUtf8("á"));
        QVERIFY(!view.findNext("a"));
        QCOMPARE(view.document().text(), std::u16string(u"á"));
        view.setDocument({});
        view.insertText("hello");
        QTest::keyClick(&view, Qt::Key_Home);
        QTest::keyClick(&view, Qt::Key_Right);
        QVERIFY(view.findNext("hello"));
        QCOMPARE(view.selectedText(), QString("hello"));
    }
    void caretAndSelectionReuseRasterizedPages() {
        wf::PageView view;
        view.resize(900, 700);
        view.setDocument(wf::sampleDocument());
        view.show();
        view.setFocus();
        view.viewport()->grab();
        QSignalSpy rasters(&view, &wf::PageView::viewportRasterized);
        QTest::keyClick(&view, Qt::Key_Right);
        view.viewport()->grab();
        QCOMPARE(rasters.count(), 0);
        const auto plain = view.viewport()->grab().toImage();
        view.selectAll();
        const auto selected = view.viewport()->grab().toImage();
        QCOMPARE(rasters.count(), 0);
        QVERIFY(plain != selected);
        view.insertText("updated");
        view.viewport()->grab();
        QCOMPARE(rasters.count(), 1);
        view.setZoom(1.25);
        view.viewport()->grab();
        QCOMPARE(rasters.count(), 2);
        view.verticalScrollBar()->setValue(25);
        view.viewport()->grab();
        QCOMPARE(rasters.count(), 3);
    }
    void keyboardClipboardAndUndo() {
        wf::PageView view;
        view.resize(900, 700);
        view.show();
        view.setFocus();
        QTest::keyClicks(&view, "Hello");
        QTest::keyClick(&view, Qt::Key_Return);
        QTest::keyClicks(&view, "world");
        QCOMPARE(view.document().text(), std::u16string(u"Hello\nworld"));
        QTest::keyClick(&view, Qt::Key_A, Qt::ControlModifier);
        QTest::keyClick(&view, Qt::Key_C, Qt::ControlModifier);
        QCOMPARE(QApplication::clipboard()->text(), QString("Hello\nworld"));
        QTest::keyClick(&view, Qt::Key_Backspace);
        QCOMPARE(view.document().text(), std::u16string(u""));
        QTest::keyClick(&view, Qt::Key_Z, Qt::ControlModifier);
        QCOMPARE(view.document().text(), std::u16string(u"Hello\nworld"));
    }
    void formattingAndPdfUseTheDocumentScene() {
        wf::PageView view;
        view.insertText(QString::fromUtf8("Native नमस्ते مرحبا"));
        view.selectAll();
        view.format([](auto &style) {
            style.bold = true;
            style.size = 18;
        });
        QVERIFY(view.document().paragraphs[0].runs[0].style.bold);
        view.setZoom(1.5);
        QCOMPARE(view.zoom(), 1.5);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        auto path = directory.filePath("page.pdf");
        view.exportPdf(path);
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QVERIFY(file.readAll().startsWith("%PDF-"));
    }
    void keyboardFormattingAppliesToSelectedText() {
        wf::PageView view;
        view.insertText("emphasis");
        view.selectAll();
        QTest::keyClick(&view, Qt::Key_B, Qt::ControlModifier);
        QVERIFY(view.document().paragraphs[0].runs[0].style.bold);
        QTest::keyClick(&view, Qt::Key_I, Qt::ControlModifier);
        QVERIFY(view.document().paragraphs[0].runs[0].style.italic);
    }
    void fileSaveAndReopenPreserveFormatting() {
        QTemporaryDir directory;
        wf::MainWindow window;
        window.pageView()->insertText("Saved manuscript");
        window.pageView()->selectAll();
        window.pageView()->format([](auto &style) { style.italic = true; });
        auto path = directory.filePath("manuscript.wfg");
        window.saveFile(path);
        QFile file(path);
        QVERIFY(file.exists());
        wf::MainWindow reopened;
        reopened.openFile(path);
        QCOMPARE(reopened.pageView()->document().text(), std::u16string(u"Saved manuscript"));
        QVERIFY(reopened.pageView()->document().paragraphs[0].runs[0].style.italic);
    }
    void rejectedLayoutPreservesTheOpenDocumentAndUndo() {
        wf::PageView view;
        view.insertText("keep me");
        wf::Document invalid;
        invalid.page = wf::PageStyle::uniform(72, 72, 18);
        invalid.paragraphs.edit(0).runs = {{u"oversize", {}}};
        invalid.paragraphs.edit(0).runs[0].style.size = 200;
        invalid.paragraphs.edit(0).runs[0].direct = wf::SizeField; // valid model, impossible layout
        QVERIFY_THROWS_EXCEPTION(std::runtime_error, view.setDocument(invalid));
        QCOMPARE(view.document().text(), std::u16string(u"keep me"));
        view.undo();
        QCOMPARE(view.document().text(), std::u16string(u""));
    }
    void rejectedFormattingIsAtomic() {
        wf::PageView view;
        wf::Document small;
        small.page = wf::PageStyle::uniform(100, 100, 20);
        view.setDocument(small);
        view.insertText("keep");
        view.selectAll();
        QSignalSpy errors(&view, &wf::PageView::errorOccurred);
        view.format([](auto &style) { style.size = 200; });
        QCOMPARE(errors.count(), 1);
        QCOMPARE(view.document().paragraphs[0].runs[0].style.size, 12.0);
        view.undo();
        QCOMPARE(view.document().text(), std::u16string(u""));
    }
    void tabIsDocumentInputAndPreeditIsNotCommittedEarly() {
        wf::MainWindow window;
        window.show();
        auto &view = *window.pageView();
        view.setFocus();
        view.insertText("a");
        QTest::keyClick(&view, Qt::Key_Tab);
        QCOMPARE(view.document().text(), std::u16string(u"a\t"));
        QInputMethodEvent preedit(QString::fromUtf8("न"), {});
        QApplication::sendEvent(&view, &preedit);
        QCOMPARE(view.document().text(), std::u16string(u"a\t"));
        QInputMethodEvent commit;
        commit.setCommitString(QString::fromUtf8("न"));
        QApplication::sendEvent(&view, &commit);
        QCOMPARE(view.document().text(), std::u16string(u"a\tन"));
    }
    void wordCountShowsSelectionAndDocumentTotals() {
        wf::MainWindow window;
        window.show();
        auto *view = window.pageView();
        view->insertText("one two three\nfour");
        auto *status = window.findChild<QLabel *>("statistics");
        QVERIFY(status);
        QVERIFY(status->text().endsWith("4 words"));
        QTest::keyClick(view, Qt::Key_Home, Qt::ControlModifier);
        for (int i = 0; i < 7; ++i)
            QTest::keyClick(view, Qt::Key_Right, Qt::ShiftModifier);
        QVERIFY2(status->text().endsWith("2 of 4 words"), qPrintable(status->text()));
        view->selectAll();
        QString words, paragraphs;
        QTimer::singleShot(0, &window, [&] {
            auto *dialog = window.findChild<QDialog *>("wordCountDialog");
            if (!dialog)
                return;
            words = dialog->findChild<QLabel *>("countWords")->text();
            paragraphs = dialog->findChild<QLabel *>("countParagraphs")->text();
            dialog->reject();
        });
        window.findChild<QAction *>("wordCountAction")->trigger();
        QCOMPARE(words, QString("4"));
        QCOMPARE(paragraphs, QString("2"));
    }
    void longDocumentsAreCountedOffTheInterfaceThread() {
        const auto document = [](int paragraphs) {
            wf::Document d;
            d.paragraphs.clear();
            for (int i = 0; i < paragraphs; ++i) {
                wf::Paragraph paragraph(d.allocateId());
                paragraph.runs = {{u"one two three", {}}};
                d.paragraphs.push_back(std::move(paragraph));
            }
            return d;
        };
        wf::MainWindow window;
        window.show();
        auto *view = window.pageView();
        auto *status = window.findChild<QLabel *>("statistics");
        QVERIFY(status);
        // Opening does not wait for the count: the status says it is pending. (Nothing here
        // runs the event loop, so the count cannot have been handed back yet.)
        view->setDocument(document(20000));
        QVERIFY2(status->text().endsWith("Counting words…"), qPrintable(status->text()));
        // Editing meanwhile works, and the count that arrives includes the edit.
        view->insertText("four ");
        QTRY_VERIFY2(status->text().endsWith(" 60001 words"), qPrintable(status->text()));
        // A selection is counted at once while the document is still being counted.
        view->setDocument(document(30000));
        QVERIFY(view->findNext("one"));
        QVERIFY2(status->text().endsWith("1 selected, counting words…"),
                 qPrintable(status->text()));
        // The word count dialog waits for the count rather than showing a partial one.
        view->setDocument(document(40000));
        QString words;
        QTimer::singleShot(0, &window, [&] {
            if (auto *dialog = window.findChild<QDialog *>("wordCountDialog")) {
                words = dialog->findChild<QLabel *>("countWords")->text();
                dialog->reject();
            }
        });
        window.findChild<QAction *>("wordCountAction")->trigger();
        QCOMPARE(words, QLocale().toString(120000));
        QVERIFY2(status->text().endsWith(" 120000 words"), qPrintable(status->text()));
        // Closing while a count runs waits for it.
        view->setDocument(document(20000));
    }
    void filesOpenInTheBackgroundWithoutLosingTheCurrentDocument() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto write = [&](const QString &name, const std::string &bytes) {
            const auto path = directory.filePath(name);
            QFile file(path);
            if (file.open(QIODevice::WriteOnly))
                file.write(bytes.data(), static_cast<qint64>(bytes.size()));
            return path;
        };
        const auto document = [](int paragraphs, const std::u16string &text) {
            wf::Document d;
            d.paragraphs.clear();
            for (int i = 0; i < paragraphs; ++i) {
                wf::Paragraph paragraph(d.allocateId());
                paragraph.runs = {{text, {}}};
                d.paragraphs.push_back(std::move(paragraph));
            }
            return d;
        };
        const auto longFile = write("long.wfg", wf::writeDocumentFile(wf::DocumentFormat::Native,
                                                                     document(4000, u"Opened later")));
        const auto other = write("other.docx", wf::writeDocumentFile(wf::DocumentFormat::Docx,
                                                                    document(1, u"Other document")));
        const auto broken = write("broken.docx", "not a package");

        wf::MainWindow window;
        window.show();
        auto *view = window.pageView();
        view->setDocument({});
        view->insertText("Current document");
        // Message boxes are answered with `reply` as they appear.
        auto reply = QMessageBox::Ok;
        QStringList shown;
        QTimer answering;
        answering.setInterval(5);
        connect(&answering, &QTimer::timeout, &window, [&] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                shown << box->text();
                box->button(reply)->click();
            }
        });
        answering.start();

        // The current document stays until the file is read, parsed and validated.
        window.openFileInBackground(longFile);
        QVERIFY(window.opening());
        QCOMPARE(view->document().text(), u"Current document");
        QCOMPARE(window.statusBar()->currentMessage(), QString("Opening long.wfg…"));
        QTRY_VERIFY(!window.opening());
        QCOMPARE(view->document().paragraphs.size(), std::size_t(4000));
        // Its first screen was composed from layout inputs prepared on the worker.
        QVERIFY(view->tookPreparedLayout());
        QVERIFY2(window.windowTitle().startsWith("long.wfg — "), qPrintable(window.windowTitle()));
        QVERIFY(window.statusBar()->currentMessage().isEmpty());
        QVERIFY(shown.isEmpty());

        // A file that cannot be opened leaves the document as it was and says why.
        view->setDocument({});
        QVERIFY(!view->tookPreparedLayout());
        view->insertText("Kept");
        window.openFileInBackground(broken);
        QTRY_VERIFY(!window.opening());
        QTRY_COMPARE(shown.size(), 1);
        QCOMPARE(view->document().text(), u"Kept");

        // Edits made while a file opens are not dropped silently: Cancel keeps them...
        shown.clear();
        reply = QMessageBox::Cancel;
        window.openFileInBackground(other);
        view->insertText(" and edited");
        QTRY_VERIFY(!window.opening());
        QTRY_COMPARE(shown.size(), 1);
        QCOMPARE(shown.front(), QString("Save your changes before closing this document?"));
        QCOMPARE(view->document().text(), u"Kept and edited");
        // ...and Discard opens the file.
        reply = QMessageBox::Discard;
        window.openFileInBackground(other);
        view->insertText("!");
        QTRY_VERIFY(!window.opening());
        QTRY_COMPARE(view->document().text(), u"Other document");

        // Starting another open abandons the first; only the second is adopted.
        shown.clear();
        window.openFileInBackground(other);
        window.openFileInBackground(longFile);
        QTRY_VERIFY(!window.opening());
        QCOMPARE(view->document().paragraphs.size(), std::size_t(4000));
        QTest::qWait(50);
        QCOMPARE(view->document().paragraphs.size(), std::size_t(4000));
        QVERIFY(shown.isEmpty());

        // Closing while a file opens waits for it.
        window.openFileInBackground(longFile);
    }
    void documentsSaveInTheBackgroundWithoutLosingEdits() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        wf::Document document;
        document.paragraphs.clear();
        for (int i = 0; i < 4000; ++i) {
            wf::Paragraph paragraph(document.allocateId());
            paragraph.runs = {{u"A paragraph saved in the background", {}}};
            document.paragraphs.push_back(std::move(paragraph));
        }
        const auto paragraphsIn = [](const QString &path) {
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly))
                return std::size_t(0);
            return wf::readDocumentFile(wf::DocumentFormat::Native, file.readAll().toStdString())
                .document.paragraphs.size();
        };
        QStringList shown;
        QTimer answering;
        answering.setInterval(5);
        connect(&answering, &QTimer::timeout, this, [&] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                shown << box->text();
                for (const auto button : {QMessageBox::Ok, QMessageBox::Discard})
                    if (auto *answer = box->button(button)) {
                        answer->click();
                        break;
                    }
            }
        });
        answering.start();

        wf::MainWindow window;
        window.show();
        auto *view = window.pageView();
        view->setDocument(document);
        view->insertText("Edited ");
        QVERIFY(window.windowTitle().startsWith("Untitled *"));
        // The document is written on the worker while the window keeps responding.
        const auto path = directory.filePath("long.wfg");
        window.saveFileInBackground(path);
        QVERIFY(window.saving());
        QCOMPARE(window.statusBar()->currentMessage(), QString("Saving long.wfg…"));
        QVERIFY(window.windowTitle().startsWith("Untitled *"));
        QTRY_VERIFY(!window.saving());
        QTRY_VERIFY(window.windowTitle().startsWith("long.wfg — "));
        QCOMPARE(window.statusBar()->currentMessage(), QString("Saved long.wfg"));
        QCOMPARE(paragraphsIn(path), std::size_t(4000));

        // Edits made while it is written are not in the file, so it stays unsaved.
        window.saveFileInBackground(path);
        view->insertText("more ");
        QTRY_VERIFY(!window.saving());
        QTRY_VERIFY(window.windowTitle().startsWith("long.wfg *"));
        // Saving again saves them; Ctrl+S saves in the background too.
        window.findChild<QAction *>("saveAction")->trigger();
        QVERIFY(window.saving());
        QTRY_VERIFY(window.windowTitle().startsWith("long.wfg — "));
        {
            QFile file(path);
            QVERIFY(file.open(QIODevice::ReadOnly));
            const auto saved = wf::readDocumentFile(wf::DocumentFormat::Native,
                                                    file.readAll().toStdString());
            QCOMPARE(saved.document.paragraphs[0].text(), view->document().paragraphs[0].text());
        }

        // A file that cannot be written leaves the document unsaved and says why.
        view->insertText("x");
        window.saveFileInBackground(directory.filePath("missing/long.wfg"));
        QTRY_VERIFY(!window.saving());
        QTRY_COMPARE(shown.size(), 1);
        QVERIFY(window.windowTitle().startsWith("long.wfg *"));

        // A plain-text export is written the same way, in the chosen encoding, and leaves the
        // document as it was (still unsaved, still long.wfg).
        {
            wf::PlainTextFormat options;
            options.encoding = "UTF-16LE";
            const auto text = directory.filePath("words.txt");
            window.saveFileInBackground(text, &options);
            QVERIFY(window.saving());
            QTRY_VERIFY(!window.saving());
            QCOMPARE(window.statusBar()->currentMessage(), QString("Exported words.txt"));
            QVERIFY(window.windowTitle().startsWith("long.wfg *"));
            QFile file(text);
            QVERIFY(file.open(QIODevice::ReadOnly));
            const auto bytes = file.readAll();
            QVERIFY(bytes.size() > 4000 * 2 * 30);
            QCOMPARE(bytes.mid(0, 2), QByteArray("E\0", 2));
        }

        // Closing waits for a save in progress instead of asking about its changes.
        shown.clear();
        window.saveFileInBackground(path);
        QVERIFY(window.close());
        QVERIFY(!window.saving());
        QVERIFY(shown.isEmpty());
        QCOMPARE(paragraphsIn(path), std::size_t(4000));
    }
    void savingDoesNotWaitForARecoverySnapshotBeingWritten() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const QDir recovery(wf::RecoveryFile::directory());
        const auto before = recovery.entryList({"*.wfg"}, QDir::Files);
        wf::Document document;
        document.paragraphs.clear();
        for (int i = 0; i < 20000; ++i) {
            wf::Paragraph paragraph(document.allocateId());
            paragraph.runs = {{u"A paragraph of a long unsaved draft.", {}}};
            document.paragraphs.push_back(std::move(paragraph));
        }
        wf::MainWindow window;
        window.pageView()->setDocument(document);
        window.pageView()->insertText("unsaved ");
        auto *timer = window.findChild<QTimer *>("recoveryTimer");
        QVERIFY(timer);
        QMetaObject::invokeMethod(timer, "timeout");
        QVERIFY(window.savingRecovery());
        // Saving clears the snapshot, but does not wait for the one being written: it is
        // removed once written, and its "saved" message is not shown.
        window.saveFile(directory.filePath("saved.wfg"));
        QVERIFY(window.savingRecovery());
        QVERIFY(window.windowTitle().startsWith("saved.wfg — "));
        QTRY_VERIFY(!window.savingRecovery());
        QApplication::processEvents();
        QCOMPARE(recovery.entryList({"*.wfg"}, QDir::Files), before);
        QVERIFY(!window.statusBar()->currentMessage().startsWith("Recovery snapshot"));
        // A later snapshot of new edits is written as usual.
        window.pageView()->insertText("edited ");
        QMetaObject::invokeMethod(timer, "timeout");
        QTRY_VERIFY(!window.savingRecovery());
        QCOMPARE(recovery.entryList({"*.wfg"}, QDir::Files).size(), before.size() + 1);
    }
    void filesNamedOnTheCommandLineOpenOnceTheWindowIsShown() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto write = [&](const QString &name, const std::string &bytes) {
            const auto path = directory.filePath(name);
            QFile file(path);
            if (file.open(QIODevice::WriteOnly))
                file.write(bytes.data(), static_cast<qint64>(bytes.size()));
            return path;
        };
        wf::Document document;
        document.paragraphs.clear();
        for (int i = 0; i < 4000; ++i) {
            wf::Paragraph paragraph(document.allocateId());
            paragraph.runs = {{u"Named on the command line", {}}};
            document.paragraphs.push_back(std::move(paragraph));
        }
        const auto longFile =
            write("long.wfg", wf::writeDocumentFile(wf::DocumentFormat::Native, document));
        const auto broken = write("broken.docx", "not a package");
        QStringList shown;
        QTimer answering;
        answering.setInterval(5);
        connect(&answering, &QTimer::timeout, this, [&] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                shown << box->text();
                box->button(QMessageBox::Ok)->click();
            }
        });
        answering.start();
        {
            // Start-up is not held up: the window is shown while the file opens on the worker,
            // and its first screen uses the layout inputs prepared there.
            wf::MainWindow window;
            window.show();
            window.openOnStartup(longFile, false);
            QVERIFY(window.opening());
            QVERIFY(window.pageView()->document().paragraphs.size() < 4000);
            QTRY_VERIFY(!window.opening());
            QCOMPARE(window.pageView()->document().paragraphs.size(), std::size_t(4000));
            QVERIFY(window.pageView()->tookPreparedLayout());
            QVERIFY(shown.isEmpty());
        }
        {
            // A file that cannot be opened says why in the window, which stays open and empty.
            wf::MainWindow window;
            window.show();
            window.openOnStartup(broken, false);
            QTRY_VERIFY(!window.opening());
            QTRY_COMPARE(shown.size(), 1);
            QVERIFY(window.isVisible());
            QCOMPARE(window.pageView()->document().text(), u"");
        }
        {
            // A snapshot needs the document before the window is shown, so it opens first and
            // an error stops start-up.
            wf::MainWindow window;
            window.openOnStartup(longFile, true);
            QVERIFY(!window.opening());
            QCOMPARE(window.pageView()->document().paragraphs.size(), std::size_t(4000));
            QVERIFY_THROWS_EXCEPTION(std::exception, window.openOnStartup(broken, true));
        }
    }
    void longDocumentsArePrintedAndExportedFromTheShownLayout() {
        // About 100 pages, most of them released once paginated. Exporting and printing
        // restore each page in the shown layout to draw it and release it again, without
        // composing the document again.
        wf::Document document;
        document.paragraphs.clear();
        for (int i = 0; i < 3000; ++i) {
            wf::Paragraph paragraph(document.allocateId());
            paragraph.runs = {{u"A paragraph of a long document printed and exported.", {}}};
            document.paragraphs.push_back(std::move(paragraph));
        }
        wf::MainWindow window;
        auto *view = window.pageView();
        view->setDocument(document);
        window.show();
        QTRY_VERIFY_WITH_TIMEOUT(view->layout().complete, 60000);
        const auto pages = view->layout().pageCount;
        QVERIFY(pages > 50);
        std::vector<bool> released(pages);
        for (std::size_t page = 0; page < pages; ++page)
            released[page] = view->layout().released(page, page);
        QVERIFY(released[pages - 1]);
        const auto generation = view->layout().generation;

        QTemporaryDir directory;
        const auto path = directory.filePath("long.pdf");
        view->exportPdf(path);
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto bytes = file.readAll().toStdString();
        wf::Shaper shaper(wf::systemFontFiles());
        wf::LayoutEngine engine(shaper);
        QVERIFY(bytes == wf::renderPdf(engine.compose(view->document()), view->document()));

        QPrinter printer(QPrinter::HighResolution);
        view->configurePrinter(printer);
        printer.setOutputFormat(QPrinter::PdfFormat);
        printer.setOutputFileName(directory.filePath("printed.pdf"));
        printer.setPrintRange(QPrinter::PageRange);
        printer.setFromTo(static_cast<int>(pages) - 1, static_cast<int>(pages));
        view->print(printer);
        QVERIFY(QFileInfo(directory.filePath("printed.pdf")).size() > 0);

        // The shown layout is the same one, with the same pages released.
        QCOMPARE(view->layout().generation, generation);
        for (std::size_t page = 0; page < pages; ++page)
            QCOMPARE(view->layout().released(page, page), bool(released[page]));
        view->insertText("Still editable ");
        QVERIFY(view->document().paragraphs[0].text().starts_with(u"Still editable A paragraph"));
    }
    void printingWritesEveryPageOrTheChosenRange() {
        wf::MainWindow window;
        auto *view = window.pageView();
        view->insertText("first page");
        view->insertPageBreak();
        view->insertText("second page");
        view->insertPageBreak();
        view->insertText("third page");
        QCOMPARE(view->layout().pageCount, std::size_t(3));
        QTemporaryDir directory;
        auto pages = [&](const QString &name, int from, int to) {
            QPrinter printer(QPrinter::HighResolution);
            view->configurePrinter(printer);
            printer.setOutputFormat(QPrinter::PdfFormat);
            printer.setOutputFileName(directory.filePath(name));
            if (from) {
                printer.setPrintRange(QPrinter::PageRange);
                printer.setFromTo(from, to);
            }
            view->print(printer);
            QFile file(directory.filePath(name));
            if (!file.open(QIODevice::ReadOnly))
                return -1;
            // Count page objects ("/Type /Page", not "/Type /Pages").
            int count = 0;
            const QRegularExpression page(R"(/Type\s*/Page[^s])");
            for (auto it = page.globalMatch(QString::fromLatin1(file.readAll())); it.hasNext();
                 it.next())
                ++count;
            return count;
        };
        QCOMPARE(pages("all.pdf", 0, 0), 3);
        QCOMPARE(pages("range.pdf", 2, 3), 2);
        QVERIFY(window.findChild<QAction *>("printAction"));
        QCOMPARE(window.findChild<QAction *>("printAction")->shortcut(), QKeySequence(QKeySequence::Print));
    }
    void cellAndRowPropertiesDialogUndo() {
        wf::MainWindow window;
        window.show();
        auto *view = window.pageView();
        view->setDocument({});
        auto *action = window.findChild<QAction *>("tableCellPropertiesAction");
        QVERIFY(action);
        QVERIFY(!action->isEnabled());
        QVERIFY(view->insertTable(2, 2));
        QVERIFY(action->isEnabled());
        const auto cell = *view->selectedCell();
        const auto originalWidth = view->writingWidth();
        bool controlsFound = false;
        QTimer::singleShot(0, &window, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            auto *top = dialog->findChild<QDoubleSpinBox *>("cellPaddingTop");
            auto *right = dialog->findChild<QDoubleSpinBox *>("cellPaddingRight");
            auto *bottom = dialog->findChild<QDoubleSpinBox *>("cellPaddingBottom");
            auto *left = dialog->findChild<QDoubleSpinBox *>("cellPaddingLeft");
            auto *alignment = dialog->findChild<QComboBox *>("cellVerticalAlignment");
            auto *rule = dialog->findChild<QComboBox *>("rowHeightRule");
            auto *height = dialog->findChild<QDoubleSpinBox *>("rowHeightValue");
            controlsFound = top && right && bottom && left && alignment && rule && height;
            if (!controlsFound) {
                dialog->reject();
                return;
            }
            controlsFound = !height->isEnabled();
            top->setValue(0.1);
            right->setValue(0.2);
            bottom->setValue(0.3);
            left->setValue(0.4);
            alignment->setCurrentIndex(2);
            rule->setCurrentIndex(1);
            controlsFound = controlsFound && height->isEnabled();
            rule->setCurrentIndex(2);
            height->setValue(1.5);
            dialog->accept();
        });
        action->trigger();
        QVERIFY(controlsFound);
        constexpr double pointsPerCm = 72 / 2.54;
        const auto &table = view->document().tables[0];
        const auto padding = table.paddingAt(cell.row, cell.column);
        QVERIFY(qAbs(padding.top - 0.1 * pointsPerCm) < 0.0001);
        QVERIFY(qAbs(padding.right - 0.2 * pointsPerCm) < 0.0001);
        QVERIFY(qAbs(padding.bottom - 0.3 * pointsPerCm) < 0.0001);
        QVERIFY(qAbs(padding.left - 0.4 * pointsPerCm) < 0.0001);
        QVERIFY(table.alignmentAt(cell.row, cell.column) == wf::CellVerticalAlignment::Bottom);
        QVERIFY(table.rowHeights[cell.row].rule == wf::RowHeightRule::Exact);
        QVERIFY(qAbs(table.rowHeights[cell.row].points - 1.5 * pointsPerCm) < 0.0001);
        QVERIFY(qAbs(view->writingWidth() - (originalWidth + 8 - 0.6 * pointsPerCm)) < 0.0001);
        view->undo();
        const auto &restored = view->document().tables[0];
        QVERIFY(restored.paddingAt(cell.row, cell.column) == wf::CellPadding{});
        QVERIFY(restored.alignmentAt(cell.row, cell.column) == wf::CellVerticalAlignment::Top);
        QVERIFY(restored.rowHeights.empty());
        QCOMPARE(view->writingWidth(), originalWidth);
        view->redo();
        QVERIFY(view->document().tables[0].paddingAt(cell.row, cell.column) == padding);
        // Cancelling must discard edits, including a different row-height rule.
        QTimer::singleShot(0, &window, [] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            dialog->findChild<QComboBox *>("rowHeightRule")->setCurrentIndex(0);
            dialog->findChild<QDoubleSpinBox *>("cellPaddingTop")->setValue(2);
            dialog->reject();
        });
        action->trigger();
        QVERIFY(view->document().tables[0].paddingAt(cell.row, cell.column) == padding);
        QVERIFY(view->document().tables[0].rowHeights[cell.row].rule == wf::RowHeightRule::Exact);
    }
    void cellAndRowPropertiesPreserveMixedSelection() {
        wf::Editor seed;
        seed.insertTable(2, 1);
        seed.setCellPadding({2, 3, 4, 5});
        seed.setRowHeight({wf::RowHeightRule::AtLeast, 30});
        seed.selection = {{1, 0}, {1, 0}};
        seed.setCellPadding({6, 7, 8, 9});
        seed.setCellVerticalAlignment(wf::CellVerticalAlignment::Bottom);
        seed.setRowHeight({wf::RowHeightRule::Exact, 60});
        wf::MainWindow window;
        window.show();
        auto *view = window.pageView();
        view->setDocument(seed.document);
        view->selectRange({{0, 0}, {1, 0}});
        auto *action = window.findChild<QAction *>("tableCellPropertiesAction");
        QVERIFY(action && action->isEnabled());
        const auto initial = view->document().tables[0];
        const auto selection = view->selection();
        auto showDialog = [&](const std::function<void(QDialog *)> &edit) {
            QTimer::singleShot(0, &window, [edit] {
                auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                if (!dialog)
                    return;
                edit(dialog);
                dialog->accept();
            });
            action->trigger();
        };
        auto verifyGeometry = [&] {
            const auto &table = view->document().tables[0];
            return table.paddingAt(0, 0) == initial.paddingAt(0, 0) &&
                   table.paddingAt(1, 0) == initial.paddingAt(1, 0) &&
                   table.rowHeights == initial.rowHeights;
        };
        // Accepting focus values unchanged must not normalize the mixed selection.
        showDialog([](QDialog *) {});
        QVERIFY(verifyGeometry());
        QVERIFY(view->document().tables[0].cellFormats == initial.cellFormats);
        showDialog([](QDialog *dialog) {
            dialog->findChild<QComboBox *>("cellVerticalAlignment")->setCurrentIndex(1);
        });
        QVERIFY(verifyGeometry());
        for (std::size_t row = 0; row < 2; ++row)
            QVERIFY(view->document().tables[0].alignmentAt(row, 0) == wf::CellVerticalAlignment::Center);
        view->undo();
        QVERIFY(view->document().tables[0].cellFormats == initial.cellFormats);
        // Unchanged OK must preserve the redo branch as well as the document.
        showDialog([](QDialog *) {});
        view->redo();
        for (std::size_t row = 0; row < 2; ++row)
            QVERIFY(view->document().tables[0].alignmentAt(row, 0) == wf::CellVerticalAlignment::Center);
        view->undo();
        // A single side and alignment share one undo without copying the other sides.
        showDialog([](QDialog *dialog) {
            dialog->findChild<QDoubleSpinBox *>("cellPaddingLeft")->setValue(0.5);
            dialog->findChild<QComboBox *>("cellVerticalAlignment")->setCurrentIndex(0);
        });
        constexpr double pointsPerCm = 72 / 2.54;
        for (std::size_t row = 0; row < 2; ++row) {
            auto expected = initial.paddingAt(row, 0);
            expected.left = 0.5 * pointsPerCm;
            QVERIFY(view->document().tables[0].paddingAt(row, 0) == expected);
            QVERIFY(view->document().tables[0].alignmentAt(row, 0) == wf::CellVerticalAlignment::Top);
        }
        QVERIFY(view->document().tables[0].rowHeights == initial.rowHeights);
        QCOMPARE(view->selection().anchor.paragraph, selection.anchor.paragraph);
        QCOMPARE(view->selection().focus.paragraph, selection.focus.paragraph);
        view->undo();
        QVERIFY(verifyGeometry());
        QVERIFY(view->document().tables[0].cellFormats == initial.cellFormats);
        view->redo();
        QVERIFY(qAbs(view->document().tables[0].paddingAt(0, 0).left - 0.5 * pointsPerCm) < 0.0001);
        view->undo();
        // Height-only edits must retain each cell's distinct formatting.
        showDialog([](QDialog *dialog) {
            dialog->findChild<QComboBox *>("rowHeightRule")->setCurrentIndex(0);
        });
        QVERIFY(view->document().tables[0].cellFormats == initial.cellFormats);
        for (const auto &height : view->document().tables[0].rowHeights)
            QVERIFY(height == wf::RowHeight{});
        view->undo();
        QVERIFY(verifyGeometry());
    }
    void rowPaginationPropertiesDialogMixedUndo() {
        wf::Editor seed;
        seed.insertTable(3, 1);
        seed.setRowAllowSplit(false);
        seed.setTableHeaderRows(1);
        wf::MainWindow window;
        window.show();
        auto *view = window.pageView();
        view->setDocument(seed.document);
        view->selectRange({{0, 0}, {1, 0}});
        auto *action = window.findChild<QAction *>("tableCellPropertiesAction");
        QVERIFY(action && action->isEnabled());
        const auto initial = view->document().tables[0];
        const auto revision = view->document().revision;
        QSignalSpy changes(view, &wf::PageView::contentChanged);
        bool found = false;
        auto showDialog = [&](const std::function<void(QDialog *, QCheckBox *, QSpinBox *)> &edit,
                              bool accept = true) {
            found = false;
            QTimer::singleShot(0, &window, [&, edit, accept] {
                auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                if (!dialog)
                    return;
                auto *split = dialog->findChild<QCheckBox *>("rowAllowSplit");
                auto *headers = dialog->findChild<QSpinBox *>("tableHeaderRows");
                found = split && headers;
                if (!found) {
                    dialog->reject();
                    return;
                }
                edit(dialog, split, headers);
                if (accept) dialog->accept();
                else dialog->reject();
            });
            action->trigger();
        };
        // Unchanged focus-row values must leave the other selected row intact.
        showDialog([](QDialog *, QCheckBox *split, QSpinBox *headers) {
            QVERIFY(split->isChecked());
            QCOMPARE(headers->minimum(), 0);
            QCOMPARE(headers->maximum(), 3);
            QCOMPARE(headers->value(), 1);
        });
        QVERIFY(found);
        QVERIFY(view->document().tables[0].rowCantSplit == initial.rowCantSplit);
        QCOMPARE(view->document().revision, revision);
        QCOMPARE(changes.count(), 0);
        // Header-only changes must not normalize mixed splitting values.
        showDialog([](QDialog *, QCheckBox *, QSpinBox *headers) { headers->setValue(2); });
        QVERIFY(found);
        QCOMPARE(view->document().tables[0].headerRows, std::size_t{2});
        QVERIFY(view->document().tables[0].rowCantSplit == initial.rowCantSplit);
        view->undo();
        QCOMPARE(view->document().tables[0].headerRows, std::size_t{1});
        showDialog([](QDialog *, QCheckBox *, QSpinBox *) {});
        view->redo(); // Unchanged OK must retain the redo branch.
        QCOMPARE(view->document().tables[0].headerRows, std::size_t{2});
        view->undo();
        // Both pagination controls and geometry form one undoable command.
        showDialog([](QDialog *dialog, QCheckBox *split, QSpinBox *headers) {
            split->setChecked(false);
            headers->setValue(0);
            dialog->findChild<QComboBox *>("cellVerticalAlignment")->setCurrentIndex(2);
        });
        QVERIFY(found);
        const auto &changed = view->document().tables[0];
        QVERIFY(changed.rowCantSplit == std::vector<bool>({true, true, false}));
        QCOMPARE(changed.headerRows, std::size_t{0});
        QVERIFY(changed.alignmentAt(0, 0) == wf::CellVerticalAlignment::Bottom);
        QVERIFY(changed.alignmentAt(1, 0) == wf::CellVerticalAlignment::Bottom);
        QVERIFY(changed.alignmentAt(2, 0) == wf::CellVerticalAlignment::Top);
        view->undo();
        QVERIFY(view->document().tables[0].rowCantSplit == initial.rowCantSplit);
        QCOMPARE(view->document().tables[0].headerRows, initial.headerRows);
        QVERIFY(view->document().tables[0].cellFormats == initial.cellFormats);
        view->redo();
        QVERIFY(view->document().tables[0].rowCantSplit == std::vector<bool>({true, true, false}));
        showDialog([](QDialog *, QCheckBox *split, QSpinBox *headers) {
            split->setChecked(true);
            headers->setValue(3);
        }, false);
        QCOMPARE(view->document().tables[0].headerRows, std::size_t{0});
        QVERIFY(view->document().tables[0].rowCantSplit == std::vector<bool>({true, true, false}));
        showDialog([](QDialog *, QCheckBox *split, QSpinBox *) { split->setChecked(true); });
        QVERIFY(found);
        QVERIFY(view->document().tables[0].rowCantSplit.empty());
        QCOMPARE(view->document().tables[0].headerRows, std::size_t{0});
        view->undo();
        QVERIFY(view->document().tables[0].rowCantSplit == std::vector<bool>({true, true, false}));
    }
    void tableBordersAndShadingDialogs() {
        wf::MainWindow window;
        window.show();
        auto *view = window.pageView();
        view->setDocument({});
        QVERIFY(!window.findChild<QAction *>("tableBordersAction")->isEnabled());
        view->insertTable(2, 2);
        auto *borders = window.findChild<QAction *>("tableBordersAction");
        QVERIFY(borders->isEnabled());
        QTimer::singleShot(0, &window, [] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            auto *style = dialog->findChild<QComboBox *>("borderStyle");
            if (style && style->count() == 4) {
                style->setCurrentIndex(3);
                dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
            } else
                dialog->reject();
        });
        borders->trigger();
        QVERIFY(view->document().tables[0].border.style == wf::BorderStyle::Double);
        QTimer::singleShot(0, &window, [] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            if (auto *width = dialog->findChild<QDoubleSpinBox *>("borderWidth")) {
                width->setValue(0);
                dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
            } else
                dialog->reject();
        });
        borders->trigger();
        QCOMPARE(view->document().tables[0].border.width, 0.0);
        QTimer::singleShot(0, &window, [] {
            auto *dialog = qobject_cast<QColorDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            dialog->setCurrentColor(QColor(10, 20, 30));
            dialog->accept();
        });
        window.findChild<QAction *>("tableShadingAction")->trigger();
        QCOMPARE(view->document().tables[0].shading.size(), std::size_t{1});
        QCOMPARE(view->document().tables[0].shading[0].color, QColor(10, 20, 30).rgb());
        auto *clear = window.findChild<QAction *>("tableNoShadingAction");
        QVERIFY(clear->isEnabled());
        clear->trigger();
        QVERIFY(view->document().tables[0].shading.empty());
    }
    void trackedChangesFromTheReviewMenu() {
        wf::MainWindow window;
        window.show();
        auto *view = window.pageView();
        view->setDocument({});
        view->insertText("Plain text");
        auto *track = window.findChild<QAction *>("trackChangesAction");
        QVERIFY(track && track->isCheckable() && !track->isChecked());
        QCOMPARE(track->shortcut(), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_E));
        track->trigger();
        QVERIFY(view->document().trackChanges);
        QVERIFY(track->isChecked());
        view->selectRange({{0, 0}, {0, 5}});
        view->insertText("Marked");
        QCOMPARE(QString::fromStdU16String(view->document().paragraphs[0].text()),
                 QString("PlainMarked text"));
        QCOMPARE(view->document().revisions.size(), std::size_t{1});
        QVERIFY(!view->document().revisions[0].author.empty());
        QVERIFY(window.findChild<QAction *>("acceptAllChangesAction")->isEnabled());
        view->selectRange({{0, 0}, {0, 0}});
        window.findChild<QAction *>("nextChangeAction")->trigger();
        QCOMPARE(view->selection().focus, (wf::Position{0, 5}));
        auto *accept = window.findChild<QAction *>("acceptChangeAction");
        QVERIFY(accept->isEnabled());
        accept->trigger(); // the deletion of "Plain", then moves to the insertion
        QCOMPARE(QString::fromStdU16String(view->document().paragraphs[0].text()),
                 QString("Marked text"));
        window.findChild<QAction *>("rejectChangeAction")->trigger();
        QCOMPARE(QString::fromStdU16String(view->document().paragraphs[0].text()),
                 QString(" text"));
        QVERIFY(view->document().revisions.empty());
        window.findChild<QAction *>("undoAction")->trigger();
        QCOMPARE(QString::fromStdU16String(view->document().paragraphs[0].text()),
                 QString("Marked text"));
        bool listed = false;
        for (auto *menu : window.menuBar()->actions())
            if (menu->text() == "&Review")
                listed = menu->menu() && menu->menu()->actions().contains(track);
        QVERIFY(listed);
    }
    void trackedFormattingFromTheReviewMenu() {
        wf::MainWindow window;
        window.show();
        auto *view = window.pageView();
        view->setDocument({});
        view->insertText("Plain text");
        QVERIFY(!view->layout().lines[0].changed);
        window.findChild<QAction *>("trackChangesAction")->trigger();
        view->selectRange({{0, 0}, {0, 5}});
        window.findChild<QAction *>("boldAction")->trigger();
        QVERIFY(view->document().paragraphs[0].runs[0].formatChange);
        QVERIFY(view->layout().lines[0].changed);
        QVERIFY(view->changeAt({0, 2}).startsWith("Formatted: Bold\n"));
        QVERIFY(view->changeAt({0, 7}).isEmpty());
        view->selectRange({{0, 9}, {0, 9}});
        window.findChild<QAction *>("nextChangeAction")->trigger();
        QCOMPARE(view->selection().focus, (wf::Position{0, 5}));
        auto *reject = window.findChild<QAction *>("rejectChangeAction");
        QVERIFY(reject->isEnabled());
        reject->trigger();
        QCOMPARE(view->document().paragraphs[0].runs.size(), std::size_t{1});
        QVERIFY(!view->document().paragraphs[0].runs[0].style.bold);
        QVERIFY(!view->layout().lines[0].changed);
        QVERIFY(view->document().revisions.empty());
    }
    void commentsAreAddedListedSelectedAndDeleted() {
        wf::MainWindow window;
        window.show();
        auto *view = window.pageView();
        view->setDocument({});
        view->insertText("Needs review here");
        view->selectRange({{0, 6}, {0, 12}}); // "review"
        QTimer::singleShot(0, &window, [] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            if (auto *text = dialog->findChild<QLineEdit *>("commentText")) {
                text->setText("Is this the right word?");
                dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
            } else
                dialog->reject();
        });
        auto *add = window.findChild<QAction *>("commentAction");
        QVERIFY(add);
        QCOMPARE(add->shortcut(), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_M));
        add->trigger();
        QCOMPARE(view->document().comments.size(), std::size_t{1});
        QCOMPARE(QString::fromStdU16String(view->document().comments[0].text),
                 QString("Is this the right word?"));
        auto *panel = window.findChild<QDockWidget *>("commentsPanel");
        QVERIFY(panel && panel->isVisible()); // shown for the first comment
        auto *list = panel->findChild<QListWidget *>("commentsList");
        QCOMPARE(list->count(), 1);
        QVERIFY(list->item(0)->text().contains("Is this the right word?"));
        view->selectRange({{0, 0}, {0, 0}});
        emit list->itemActivated(list->item(0));
        QCOMPARE(view->selection().anchor, (wf::Position{0, 6}));
        QCOMPARE(view->selection().focus, (wf::Position{0, 12}));
        auto *remove = window.findChild<QAction *>("deleteCommentAction");
        QVERIFY(remove->isEnabled());
        remove->trigger();
        QVERIFY(view->document().comments.empty());
        window.findChild<QAction *>("undoAction")->trigger();
        QCOMPARE(view->document().comments.size(), std::size_t{1});
    }
    void footnoteDialogsInsertEditAndUndo() {
        wf::MainWindow window;
        window.show();
        auto *view = window.pageView();
        view->setDocument({});
        view->insertText("Claim");
        auto answer = [&](const QString &value) {
            QTimer::singleShot(0, &window, [value] {
                auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                if (!dialog)
                    return;
                if (auto *text = dialog->findChild<QLineEdit *>("footnoteText")) {
                    text->setText(value);
                    dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
                } else
                    dialog->reject();
            });
        };
        auto *insert = window.findChild<QAction *>("footnoteAction");
        auto *edit = window.findChild<QAction *>("editFootnoteAction");
        QVERIFY(insert && edit);
        QCOMPARE(insert->shortcut(), QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_F));
        QVERIFY(!edit->isEnabled());
        answer("Where it came from.");
        insert->trigger();
        QCOMPARE(view->document().footnotes.size(), std::size_t{1});
        QCOMPARE(QString::fromStdU16String(view->document().footnotes[0].text),
                 QString("Where it came from."));
        QVERIFY(edit->isEnabled()); // the caret is right after the new reference
        answer("Corrected source.");
        edit->trigger();
        QCOMPARE(QString::fromStdU16String(view->document().footnotes[0].text),
                 QString("Corrected source."));
        window.findChild<QAction *>("undoAction")->trigger(); // undoes only the edit
        QCOMPARE(view->document().footnotes.size(), std::size_t{1});
        QCOMPARE(QString::fromStdU16String(view->document().footnotes[0].text),
                 QString("Where it came from."));
        window.findChild<QAction *>("undoAction")->trigger();
        QVERIFY(view->document().footnotes.empty());
    }
    void headerFooterDialogSetsBandsAndUndoes() {
        wf::MainWindow window;
        window.show();
        auto *view = window.pageView();
        view->setDocument({});
        auto *action = window.findChild<QAction *>("headerFooterAction");
        QVERIFY(action);
        bool edited = false;
        QTimer::singleShot(0, &window, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            auto *left = dialog->findChild<QLineEdit *>("headerLeft");
            auto *centre = dialog->findChild<QLineEdit *>("footerCentre");
            auto *pageField = dialog->findChild<QPushButton *>("insertPageField");
            auto *first = dialog->findChild<QCheckBox *>("differentFirstPage");
            if (left && centre && pageField && first) {
                left->setText("Minutes");
                centre->setText("Page ");
                centre->setCursorPosition(5);
                pageField->click();
                first->setChecked(true);
                dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
                edited = true;
            } else
                dialog->reject();
        });
        action->trigger();
        QVERIFY(edited);
        const auto &page = view->document().page;
        QCOMPARE(QString::fromStdU16String(page.header.left), QString("Minutes"));
        QCOMPARE(QString::fromStdU16String(page.footer.center), QString("Page {PAGE}"));
        QVERIFY(page.differentFirstPage);
        window.findChild<QAction *>("undoAction")->trigger();
        QVERIFY(view->document().page.header.empty());
        QVERIFY(view->document().page.footer.empty());
    }
    void headerFooterDialogSetsEvenPageBands() {
        wf::MainWindow window;
        window.show();
        auto *view = window.pageView();
        view->setDocument({});
        auto *action = window.findChild<QAction *>("headerFooterAction");
        QVERIFY(action);
        bool edited = false, disabledFirst = false;
        QTimer::singleShot(0, &window, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            auto *even = dialog->findChild<QLineEdit *>("evenHeaderRight");
            auto *oddEven = dialog->findChild<QCheckBox *>("differentOddEven");
            if (even && oddEven) {
                disabledFirst = !even->isEnabled(); // until the switch is on
                oddEven->setChecked(true);
                even->setText("Chapter");
                dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
                edited = even->isEnabled();
            } else
                dialog->reject();
        });
        action->trigger();
        QVERIFY(disabledFirst);
        QVERIFY(edited);
        const auto &page = view->document().page;
        QVERIFY(page.differentOddEven);
        QCOMPARE(QString::fromStdU16String(page.evenHeader.right), QString("Chapter"));
    }
    void underlineStyleCommandsSetAndClearTheStyle() {
        wf::MainWindow window;
        auto *view = window.pageView();
        view->setDocument({});
        view->insertText("word");
        view->selectAll();
        auto *wavy = window.findChild<QAction *>("underlineWavyAction");
        auto *underline = window.findChild<QAction *>("underlineAction");
        QVERIFY(wavy && underline);
        wavy->trigger();
        const auto &style = view->document().paragraphs[0].runs[0].style;
        QVERIFY(style.underline);
        QCOMPARE(style.underlineStyle, wf::UnderlineStyle::Wavy);
        QVERIFY(wavy->isChecked());
        QVERIFY(underline->isChecked());
        underline->trigger(); // off: back to a plain underline next time
        const auto &plain = view->document().paragraphs[0].runs[0].style;
        QVERIFY(!plain.underline);
        QCOMPARE(plain.underlineStyle, wf::UnderlineStyle::Single);
        QVERIFY(!wavy->isChecked());
    }
    void capsCommandsToggleCapitals() {
        wf::MainWindow window;
        auto *view = window.pageView();
        view->setDocument({});
        view->insertText("word");
        view->selectAll();
        auto *caps = window.findChild<QAction *>("capsAction");
        auto *small = window.findChild<QAction *>("smallCapsAction");
        QVERIFY(caps && small);
        QCOMPARE(caps->shortcut(), QKeySequence("Ctrl+Shift+A"));
        QVERIFY(small->shortcut().isEmpty()); // Ctrl+Shift+K is the link command
        caps->trigger();
        QVERIFY(view->document().paragraphs[0].runs[0].style.caps);
        QVERIFY(caps->isChecked());
        QCOMPARE(view->document().paragraphs[0].text(), std::u16string(u"word"));
        small->trigger();
        QVERIFY(view->document().paragraphs[0].runs[0].style.smallCaps);
        caps->trigger();
        QVERIFY(!view->document().paragraphs[0].runs[0].style.caps);
        QVERIFY(!caps->isChecked());
        QVERIFY(small->isChecked());
    }
    void lineSpacingDialogSetsAFixedHeight() {
        wf::MainWindow window;
        window.show();
        auto *view = window.pageView();
        view->setDocument({});
        view->insertText("word");
        auto *action = window.findChild<QAction *>("lineSpacingOptionsAction");
        auto *panel = window.findChild<QComboBox *>("panelLineSpacing");
        QVERIFY(action && panel);
        QVERIFY(!action->isChecked());
        bool opened = false;
        QTimer::singleShot(0, &window, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            auto *rule = dialog->findChild<QComboBox *>("lineSpacingRule");
            auto *amount = dialog->findChild<QDoubleSpinBox *>("lineSpacingAmount");
            opened = rule && amount && std::abs(amount->value() - 1.15) < 0.001;
            if (opened) {
                rule->setCurrentIndex(1); // Exactly
                amount->setValue(20);
            }
            dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
        });
        action->trigger();
        QVERIFY(opened);
        const auto height = [&] { return view->document().paragraphs[0].lineHeight; };
        QVERIFY(height() == (wf::LineHeight{wf::LineRule::Exactly, 400}));
        QVERIFY(action->isChecked());
        QCOMPARE(panel->currentText(), QString("Custom…"));
        QVERIFY(!window.findChild<QAction *>("lineSpacing1Action")->isChecked());
        window.findChild<QAction *>("lineSpacing15Action")->trigger(); // back to a multiple
        QVERIFY(height() == wf::LineHeight{});
        QVERIFY(!action->isChecked());
        view->undo();
        QVERIFY(height() == (wf::LineHeight{wf::LineRule::Exactly, 400}));
    }
    void lineSpacingDialogCancelsAndUndoesAcrossSections() {
        wf::MainWindow window;
        window.show();
        auto *view = window.pageView();
        wf::Editor e;
        e.replace(u"long page\nshort page");
        e.document.paragraphs.edit(0).sectionBreak = wf::SectionBreak{e.document.page, false};
        e.document.page.height = 400;
        view->setDocument(e.document);
        view->selectAll();
        auto *action = window.findChild<QAction *>("lineSpacingOptionsAction");
        const auto choose = [&](QDialogButtonBox::StandardButton button) {
            QTimer::singleShot(0, &window, [&window, button] {
                auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                if (!dialog)
                    return;
                dialog->findChild<QComboBox *>("lineSpacingRule")->setCurrentIndex(1);
                dialog->findChild<QDoubleSpinBox *>("lineSpacingAmount")->setValue(600);
                dialog->findChild<QDialogButtonBox *>()->button(button)->click();
            });
            action->trigger();
        };
        choose(QDialogButtonBox::Cancel);
        for (int n = 0; n < 2; ++n)
            QVERIFY(view->document().paragraphs[n].lineHeight == wf::LineHeight{});
        choose(QDialogButtonBox::Ok);
        // Both keep 600 pt; the second section's page is shorter and shows it at its height.
        for (int n = 0; n < 2; ++n)
            QVERIFY(view->document().paragraphs[n].lineHeight ==
                    (wf::LineHeight{wf::LineRule::Exactly, 12000}));
        QCOMPARE(view->layout().lines[0].height, 600.0);
        QCOMPARE(view->layout().lines[1].height, view->document().page.contentHeight());
        view->undo();
        QVERIFY(view->document().paragraphs[0].lineHeight == wf::LineHeight{});
        QVERIFY(view->document().paragraphs[1].lineHeight == wf::LineHeight{});
        view->redo();
        QVERIFY(view->document().paragraphs[1].lineHeight ==
                (wf::LineHeight{wf::LineRule::Exactly, 12000}));
    }
    void headerDialogEditsOneSectionOrAll() {
        wf::MainWindow window;
        window.show();
        auto *view = window.pageView();
        wf::Editor e;
        e.replace(u"one\ntwo");
        e.document.page.header.left = u"both";
        e.document.paragraphs.edit(0).sectionBreak = wf::SectionBreak{};
        view->setDocument(e.document);
        auto *action = window.findChild<QAction *>("headerFooterAction");
        const auto edit = [&](const QString &text, bool own) {
            QTimer::singleShot(0, &window, [=] {
                auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                if (!dialog)
                    return;
                dialog->findChild<QCheckBox *>("ownHeaders")->setChecked(own);
                dialog->findChild<QLineEdit *>("headerLeft")->setText(text);
                dialog->findChild<QCheckBox *>("restartPageNumbers")->setChecked(own);
                dialog->findChild<QSpinBox *>("firstPageNumber")->setValue(9);
                dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
            });
            action->trigger();
        };
        const auto header = [&](std::size_t paragraph) {
            return QString::fromStdU16String(wf::sectionPage(view->document(), paragraph).header.left);
        };
        edit("first only", true); // the cursor is in the first section
        QCOMPARE(header(0), QString("first only"));
        QCOMPARE(header(1), QString("both"));
        QVERIFY(wf::sectionPage(view->document(), 0).firstPageNumber == 9u);
        QVERIFY(!wf::sectionPage(view->document(), 1).firstPageNumber);
        view->undo(); // one step
        QCOMPARE(header(0), QString("both"));
        QVERIFY(!wf::sectionBands(view->document()));
        view->redo();
        edit("all", false);
        QCOMPARE(header(0), QString("all"));
        QCOMPARE(header(1), QString("all"));
        QVERIFY(!wf::sectionBands(view->document()));
    }
    void rapidEditsWhilePaginatingEndWithTheFullLayout() {
        wf::Editor e;
        const std::u16string prose = u"Wrapped text of a long report, typed into while the rest of "
                                     u"it is still being paginated in the background, over and over. ";
        for (int block = 0; block < 60; ++block) {
            for (int n = 0; n < 4; ++n)
                e.replace(prose + prose + prose + u"\n");
            if (block % 5 == 2) {
                e.insertTable(14, 3);
                const auto after = e.document.paragraphs.size() - 1; // go on below the table
                e.selection = {{after, 0}, {after, 0}};
            }
            if (block % 20 == 19)
                e.insertSectionBreak(false);
        }
        e.document.page.header.left = u"{PAGE}";
        for (std::size_t t = 0; t < e.document.tables.size(); ++t) {
            e.document.tables[t].merges = {{1, 0, 9, 1}};
            e.document.tables[t].headerRows = 1;
        }
        e.selection = {{0, 0}, {0, 0}};
        wf::MainWindow window;
        window.resize(900, 700);
        window.show();
        auto *view = window.pageView();
        view->setDocument(e.document);
        const auto count = view->document().paragraphs.size();
        int unfinished = 0;
        for (int round = 0; round < 40; ++round) {
            // Places before, in and after what is being paginated, some in tables.
            const std::size_t at = (static_cast<std::size_t>(round) * 37) % (round % 4 ? 30 : count);
            view->selectRange({{at, 0}, {at, 0}});
            if (round % 7 == 6)
                view->undo();
            else
                view->insertText(round % 3 ? QString("typed words ") : QString(300, 'w'));
            unfinished += !view->layout().complete;
            for (int pass = 0; pass < round % 3; ++pass)
                QApplication::processEvents();
        }
        QVERIFY(unfinished > 5); // edits did overtake the background work
        QTRY_VERIFY_WITH_TIMEOUT(view->layout().complete, 30000);
        wf::Shaper shaper(wf::systemFontFiles());
        const auto full = wf::LayoutEngine(shaper).compose(view->document());
        const auto &shown = view->layout();
        QCOMPARE(shown.pageCount, full.pageCount);
        QCOMPARE(shown.lines.size(), full.lines.size());
        QCOMPARE(shown.cells.size(), full.cells.size());
        for (std::size_t n = 0; n < full.lines.size(); ++n)
            if (shown.lines[n].start != full.lines[n].start || shown.lines[n].end != full.lines[n].end ||
                shown.lines[n].page != full.lines[n].page || shown.lines[n].baseline != full.lines[n].baseline)
                QFAIL(qPrintable(QString("line %1 differs").arg(n)));
        for (std::size_t n = 0; n < full.cells.size(); ++n)
            QVERIFY(shown.cells[n].y == full.cells[n].y && shown.cells[n].page == full.cells[n].page);
        const auto furniture = shown.furniture(), expected = full.furniture();
        QCOMPARE(furniture.size(), expected.size());
        for (std::size_t n = 0; n < expected.size(); ++n)
            QVERIFY(furniture[n].shaped.runs[0].text == expected[n].shaped.runs[0].text);
    }
    void headersAreEditedInPlace() {
        wf::MainWindow window;
        window.resize(1000, 900);
        window.show();
        auto *view = window.pageView();
        wf::Editor e;
        e.replace(u"body text");
        e.document.page.header.left = u"Acme";
        view->setDocument(e.document);
        const auto action = [&](const char *name) {
            auto *found = window.findChild<QAction *>(QString(name) + "Action");
            return found;
        };
        const auto header = [&] { return QString::fromStdU16String(view->document().page.header.left); };
        const auto shown = [&] { return view->caret(); };
        QVERIFY(!action("insertPageNumber")->isEnabled());
        // A double click in the top margin starts it; one in the text ends it.
        const auto at = [&](double x, double y) {
            // Points on the first page to the viewport, through the caret's own rectangle.
            const auto caret = view->caret();
            QInputMethodQueryEvent query(Qt::ImCursorRectangle);
            QApplication::sendEvent(view, &query);
            const auto rectangle = query.value(Qt::ImCursorRectangle).toRectF();
            const auto scale = rectangle.height() / caret.height;
            return QPoint(qRound(rectangle.x() + (x - caret.x) * scale),
                          qRound(rectangle.y() + (y - caret.y) * scale));
        };
        QTest::mouseDClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(300, 28));
        QVERIFY(view->editedBand());
        QVERIFY(view->editedBand()->header);
        QCOMPARE(view->activeSelection().focus, (wf::Position{0, 4})); // the nearest text
        QVERIFY(shown().y < 40);
        QVERIFY(action("insertPageNumber")->isEnabled());
        QVERIFY(!view->document().page.header.content); // nothing changed yet
        QTest::keyClicks(view, " Ltd ");
        QCOMPARE(header(), QString("Acme Ltd "));
        QCOMPARE(QString::fromStdU16String(view->document().paragraphs[0].text()), QString("body text"));
        action("insertPageNumber")->trigger();
        QCOMPARE(header(), QString("Acme Ltd {PAGE}"));
        const auto after = shown().x;
        QTest::keyClick(view, Qt::Key_Left); // over the number in one step
        QCOMPARE(view->activeSelection().focus, (wf::Position{0, 9}));
        QVERIFY(shown().x < after);
        QTest::keyClick(view, Qt::Key_Right);
        QCOMPARE(view->activeSelection().focus, (wf::Position{0, 15}));
        QTest::keyClick(view, Qt::Key_Backspace);
        QCOMPARE(header(), QString("Acme Ltd "));
        // Formatting goes to the header, and the toolbar shows the header's.
        QTest::keyClick(view, Qt::Key_Home);
        for (int n = 0; n < 4; ++n)
            QTest::keyClick(view, Qt::Key_Right, Qt::ShiftModifier);
        QCOMPARE(view->selectedText(), QString("Acme"));
        action("bold")->trigger();
        QVERIFY(action("bold")->isChecked());
        {
            const auto &runs = view->document().page.header.content->paragraphs[0].runs;
            QVERIFY(runs[0].style.bold && runs[0].text() == u"Acme" && !runs[1].style.bold);
        }
        QVERIFY(!view->document().paragraphs[0].runs[0].style.bold);
        action("alignCenter")->trigger();
        QVERIFY(view->document().page.header.content->paragraphs[0].alignment == wf::Alignment::Center);
        QVERIFY(action("alignCenter")->isChecked());
        // Undo goes back through the header's changes and the caret stays in it.
        view->undo();
        view->undo();
        QVERIFY(view->editedBand());
        QVERIFY(!view->document().page.header.content->paragraphs[0].runs[0].style.bold);
        view->redo();
        QVERIFY(view->document().page.header.content->paragraphs[0].runs[0].style.bold);
        // What headers cannot hold is refused, and nothing changes.
        QSignalSpy refused(view, &wf::PageView::editRefused);
        const auto revision = view->document().revision;
        QVERIFY(!view->insertFootnote(u"note"));
        QCOMPARE(refused.size(), 1);
        view->formatParagraph([](auto &p) { p.list = wf::ListKind::Bullet; });
        QCOMPARE(refused.size(), 2);
        QCOMPARE(view->document().revision, revision);
        QVERIFY(view->activeDocument().paragraphs[0].list == wf::ListKind::None);
        // A table in the header: typing, Tab from cell to cell and the table commands.
        QTest::keyClick(view, Qt::Key_End, Qt::ControlModifier);
        QTest::keyClick(view, Qt::Key_Return);
        QVERIFY(view->insertTable(1, 2));
        QVERIFY(action("tableRowBelow")->isEnabled());
        QVERIFY(view->document().tables.empty());
        QTest::keyClicks(view, "left");
        QTest::keyClick(view, Qt::Key_Tab);
        QTest::keyClicks(view, "right");
        QTest::keyClick(view, Qt::Key_Tab); // adds a row
        {
            const auto &content = *view->document().page.header.content;
            QCOMPARE(content.tables.size(), std::size_t{1});
            QCOMPARE(content.tables[0].rows, std::size_t{2});
            QCOMPARE(QString::fromStdU16String(content.paragraphs[2].text()), QString("right"));
            QVERIFY(content.paragraphs[2].cell == (wf::TableCell{1, 0, 1}));
        }
        QVERIFY(view->selectedCell() && view->selectedCell()->row == 1);
        QVERIFY(shown().y > 40);
        QVERIFY(!view->layout().bandCells.empty());
        QVERIFY(view->shadeCells(0xffffeecc));
        QCOMPARE(view->document().page.header.content->tables[0].shading.size(), std::size_t{1});
        QVERIFY(view->writingWidth() < view->document().page.contentWidth() / 2);
        action("tableDeleteRow")->trigger();
        QCOMPARE(view->document().page.header.content->tables[0].rows, std::size_t{1});
        action("tableDelete")->trigger();
        QVERIFY(view->document().page.header.content->tables.empty());
        QVERIFY(!action("tableRowBelow")->isEnabled());
        while (view->document().revision != revision && view->document().page.header.content->paragraphs.size() > 1)
            view->undo();
        // The first page's own header, once there is one.
        auto page = view->sectionPage();
        page.differentFirstPage = true;
        view->setHeaders(page, false);
        QVERIFY(!view->editedBand()); // no page shows the edited one any more
        action("editHeader")->trigger();
        QVERIFY(view->editedBand()->kind == wf::BandKind::First);
        QTest::keyClicks(view, "First");
        QTest::keyClick(view, Qt::Key_Return);
        QTest::keyClicks(view, "second line");
        QCOMPARE(view->document().page.firstHeader.content->paragraphs.size(), std::size_t{2});
        QTest::keyClick(view, Qt::Key_Up);
        QCOMPARE(view->activeSelection().focus.paragraph, std::size_t{0});
        // To the footer with one click, and back to the text.
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, at(300, 90));
        QVERIFY(view->editedBand()->header);
        action("editFooter")->trigger();
        QVERIFY(!view->editedBand()->header);
        QTest::keyClicks(view, "foot");
        QCOMPARE(QString::fromStdU16String(view->document().page.firstFooter.left), QString("foot"));
        QTest::keyClick(view, Qt::Key_Escape);
        QVERIFY(!view->editedBand());
        QTest::keyClicks(view, "X");
        QCOMPARE(QString::fromStdU16String(view->document().paragraphs[0].text()), QString("Xbody text"));
        // A protected document's headers stay closed.
        wf::Protection readOnly;
        readOnly.mode = wf::ProtectionMode::ReadOnly;
        QVERIFY(view->setProtection(readOnly));
        QVERIFY(!view->editBand(0, true));
        QVERIFY(!view->editedBand());
    }
    void headerDialogKeepsFormattedHeadersUntilTheirTextChanges() {
        wf::MainWindow window;
        window.show();
        auto *view = window.pageView();
        wf::Editor e;
        e.replace(u"text");
        wf::Paragraph paragraph;
        wf::CharacterStyle style;
        style.bold = true;
        paragraph.runs = {wf::Run(u"Acme", style)};
        for (auto *band : {&e.document.page.header, &e.document.page.footer}) {
            band->left = u"Acme";
            band->content = std::make_shared<const wf::BandContent>(wf::BandContent{{paragraph}});
        }
        view->setDocument(e.document);
        auto *action = window.findChild<QAction *>("headerFooterAction");
        bool noted = false;
        const auto edit = [&](const QString &header, bool first) {
            QTimer::singleShot(0, &window, [&noted, header, first] {
                auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                if (!dialog)
                    return;
                noted = dialog->findChild<QLabel *>("formattedNote") != nullptr;
                dialog->findChild<QLineEdit *>("headerLeft")->setText(header);
                dialog->findChild<QCheckBox *>("differentFirstPage")->setChecked(first);
                dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
            });
            action->trigger();
        };
        edit("Acme", true); // another setting changed: both stay formatted
        QVERIFY(noted);
        QVERIFY(view->document().page.differentFirstPage);
        QVERIFY(view->document().page.header.content && view->document().page.footer.content);
        edit("Plain", true);
        QVERIFY(!view->document().page.header.content);
        QCOMPARE(QString::fromStdU16String(view->document().page.header.left), QString("Plain"));
        QVERIFY(view->document().page.footer.content);
        view->undo();
        QVERIFY(view->document().page.header.content);
    }
    void marginsDialogSetsEachSide() {
        wf::MainWindow window;
        window.show();
        auto *view = window.pageView();
        view->setDocument({});
        auto *action = window.findChild<QAction *>("marginsCustomAction");
        QVERIFY(action);
        bool blocked = false, edited = false;
        QTimer::singleShot(0, &window, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            auto *left = dialog->findChild<QDoubleSpinBox *>("marginLeft");
            auto *top = dialog->findChild<QDoubleSpinBox *>("marginTop");
            auto *ok = dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok);
            if (!left || !top) {
                dialog->reject();
                return;
            }
            left->setValue(20); // wider than the page: no room to write
            blocked = !ok->isEnabled();
            left->setValue(3.18);
            top->setValue(2.54);
            edited = ok->isEnabled();
            ok->click();
        });
        action->trigger();
        QVERIFY(blocked);
        QVERIFY(edited);
        const auto &page = view->document().page;
        QVERIFY(std::abs(page.marginLeft - 3.18 * 72 / 2.54) < 0.01);
        QVERIFY(std::abs(page.marginTop - 72) < 0.01);
        QCOMPARE(page.marginRight, 56.7);
        // Unequal margins match no preset in the format panel.
        QCOMPARE(window.findChild<QComboBox *>("panelMargins")->currentIndex(), -1);
        view->undo();
        QVERIFY(view->document().page.uniformMargins());
    }
    void headerFooterDialogSetsFirstPageBands() {
        wf::MainWindow window;
        window.show();
        auto *view = window.pageView();
        view->setDocument({});
        auto *action = window.findChild<QAction *>("headerFooterAction");
        QVERIFY(action);
        bool edited = false, disabledFirst = false;
        QTimer::singleShot(0, &window, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            auto *title = dialog->findChild<QLineEdit *>("firstHeaderCentre");
            auto *first = dialog->findChild<QCheckBox *>("differentFirstPage");
            if (title && first) {
                disabledFirst = !title->isEnabled(); // until the switch is on
                first->setChecked(true);
                title->setText("Cover");
                edited = title->isEnabled();
                dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
            } else
                dialog->reject();
        });
        action->trigger();
        QVERIFY(disabledFirst);
        QVERIFY(edited);
        const auto &page = view->document().page;
        QVERIFY(page.differentFirstPage);
        QCOMPARE(QString::fromStdU16String(page.firstHeader.center), QString("Cover"));
    }
    void bookmarksDialogHidesWordsHiddenBookmarks() {
        wf::MainWindow window;
        auto *view = window.pageView();
        view->insertText("text");
        QVERIFY(view->addBookmark("_Toc1"));
        QVERIFY(view->addBookmark("visible"));
        auto *action = window.findChild<QAction *>("bookmarksAction");
        QVERIFY(action);
        int before = -1, after = -1;
        QTimer::singleShot(0, &window, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            auto *list = dialog->findChild<QListWidget *>("bookmarksList");
            auto *hidden = dialog->findChild<QCheckBox *>("hiddenBookmarks");
            if (list && hidden) {
                before = list->count();
                hidden->setChecked(true);
                after = list->count();
            }
            dialog->accept();
        });
        action->trigger();
        QCOMPARE(before, 1);
        QCOMPARE(after, 2);
    }
    void tableDialogEditingStructureAndFileWorkflow() {
        wf::MainWindow window;
        window.show();
        auto *view = window.pageView();
        view->setDocument({});
        auto *action = window.findChild<QAction *>("tableAction");
        QVERIFY(action);
        auto *rowBelow = window.findChild<QAction *>("tableRowBelowAction");
        QVERIFY(rowBelow);
        QVERIFY(!rowBelow->isEnabled());
        bool inserted = false;
        QTimer::singleShot(0, &window, [&] {
            if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
                auto *rows = dialog->findChild<QSpinBox *>("tableRows");
                auto *columns = dialog->findChild<QSpinBox *>("tableColumns");
                if (rows && columns) {
                    rows->setValue(2);
                    columns->setValue(2);
                    dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
                    inserted = true;
                } else
                    dialog->reject();
            }
        });
        action->trigger();
        QVERIFY(inserted);
        QCOMPARE(view->document().tables.size(), std::size_t(1));
        QVERIFY(view->selectedCell());
        QVERIFY(rowBelow->isEnabled());
        // A picture in a two-column cell is limited to the cell's writing width.
        const auto &page = view->document().page;
        QCOMPARE(view->writingWidth(), (page.contentWidth()) / 2 - 8);
        view->insertText("Left");
        QTest::keyClick(view, Qt::Key_Tab);
        view->insertText("Right");
        QCOMPARE(view->selection().focus.paragraph, std::size_t(1));
        QTest::keyClick(view, Qt::Key_Backtab);
        QCOMPARE(view->selection().focus.paragraph, std::size_t(0));
        auto *panelRow = window.findChild<QToolButton *>("panelTableRowBelow");
        QVERIFY(panelRow && panelRow->isEnabled());
        QTest::mouseClick(panelRow, Qt::LeftButton);
        QCOMPARE(view->document().tables[0].rows, std::size_t(3));
        view->undo();
        QCOMPARE(view->document().tables[0].rows, std::size_t(2));
        // Tab from the last cell adds a row, undone in one step.
        for (int i = 0; i < 3; ++i)
            QTest::keyClick(view, Qt::Key_Tab);
        QVERIFY(view->selectedCell());
        const auto last = *view->selectedCell();
        QCOMPARE(last.row, std::size_t(1));
        QCOMPARE(last.column, std::size_t(1));
        QTest::keyClick(view, Qt::Key_Tab);
        QCOMPARE(view->document().tables[0].rows, std::size_t(3));
        view->undo();
        QCOMPARE(view->document().tables[0].rows, std::size_t(2));
        QTemporaryDir directory;
        window.saveFile(directory.path() + "/table.wfg");
        window.saveFile(directory.path() + "/table.docx");
        view->exportPdf(directory.path() + "/table.pdf");
        QVERIFY(QFileInfo(directory.path() + "/table.pdf").size() > 100);
        QVERIFY(QFileInfo(directory.path() + "/table.docx").size() > 100);
        // Keep the DOCX for checking with an independent reader (python-docx).
        if (const auto keep = qEnvironmentVariable("WORDFORGE_EVIDENCE_DIR"); !keep.isEmpty())
            QFile::copy(directory.path() + "/table.docx", keep + "/table.docx");
        wf::MainWindow restored;
        restored.openFile(directory.path() + "/table.wfg");
        QCOMPARE(restored.pageView()->document().tables.size(), std::size_t(1));
        QCOMPARE(restored.pageView()->document().paragraphs[0].text(), std::u16string(u"Left"));
        QCOMPARE(restored.pageView()->document().paragraphs[1].text(), std::u16string(u"Right"));
        window.findChild<QAction *>("tableDeleteAction")->trigger();
        QVERIFY(view->document().tables.empty());
    }
    void pastingHtmlKeepsFormattingAndCopyRoundTrips() {
        wf::MainWindow window;
        auto *view = window.pageView();
        auto *web = new QMimeData;
        web->setText("Title plain bold red item");
        web->setHtml("<html><body style='color:#ffffff;background:#111'>"
                     "<h1>Title</h1><p style='text-align:center'>plain <b>bold</b> "
                     "<span style='color:#cc0000;font-size:18pt;font-family:Georgia'>red</span></p>"
                     "<ul><li>item</li></ul></body></html>");
        QApplication::clipboard()->setMimeData(web);
        view->paste();
        const auto &doc = view->document();
        QCOMPARE(doc.paragraphs.size(), std::size_t(3));
        QCOMPARE(doc.paragraphs[0].text(), std::u16string(u"Title"));
        QCOMPARE(QString::fromStdString(doc.paragraphs[0].style), QString("Heading1"));
        QCOMPARE(doc.paragraphs[1].alignment, wf::Alignment::Center);
        QVERIFY(doc.styleAt({1, 9}).bold);
        const auto red = doc.styleAt({1, 13});
        QCOMPARE(red.color, std::uint32_t(0xffcc0000));
        QCOMPARE(red.size, 18.0);
        QCOMPARE(red.family, std::string("Georgia"));
        // White-on-dark web text is not pasted as invisible white text.
        QCOMPARE(doc.styleAt({1, 3}).color, wf::CharacterStyle{}.color);
        QCOMPARE(doc.styleAt({1, 3}).highlight, std::uint32_t(0));
        QCOMPARE(doc.paragraphs[2].list, wf::ListKind::Bullet);
        view->undo();
        QCOMPARE(view->document().text(), std::u16string(u""));
        view->redo();

        // Copy within Wordforge and paste into another document.
        view->selectAll();
        view->copy();
        QVERIFY(QApplication::clipboard()->mimeData()->hasHtml());
        QCOMPARE(QApplication::clipboard()->text(), QString("Title\nplain bold red\nitem"));
        wf::MainWindow other;
        other.pageView()->paste();
        const auto &copy = other.pageView()->document();
        QCOMPARE(copy.text(), view->document().text());
        QCOMPARE(QString::fromStdString(copy.paragraphs[0].style), QString("Heading1"));
        QCOMPARE(copy.paragraphs[2].list, wf::ListKind::Bullet);
        QVERIFY(copy.styleAt({1, 9}).bold);
        QCOMPARE(copy.styleAt({1, 13}).color, std::uint32_t(0xffcc0000));
    }
    void spellingResultsStayWithinTheirByteBudget() {
        auto &checker = wf::SpellChecker::shared();
        const auto fixtures = QFileInfo(QStringLiteral(__FILE__)).absolutePath() + "/../fixtures/spelling";
        QVERIFY(checker.load("en_TEST", {fixtures}));
        wf::Document document;
        document.paragraphs.clear();
        for (int i = 0; i < 2000; ++i) {
            wf::Paragraph paragraph(document.allocateId());
            paragraph.runs = {{u"the quikc brown fox wrld", {}}};
            document.paragraphs.push_back(std::move(paragraph));
        }
        wf::MainWindow window;
        auto *view = window.pageView();
        view->setDocument(document);
        QCOMPARE(view->spellingBytes(), std::size_t(0));
        // Checking every paragraph once (as scrolling through the document would) keeps at
        // most the budget, dropping the least recently shown first.
        constexpr std::size_t budget = 16 * 1024;
        view->setSpellingBudget(budget);
        const std::vector<std::pair<std::size_t, std::size_t>> expected{{4, 9}, {20, 24}};
        for (std::size_t i = 0; i < 2000; ++i) {
            QCOMPARE(view->misspellings(i), expected);
            QVERIFY2(view->spellingBytes() <= budget, qPrintable(QString::number(i)));
        }
        QVERIFY(view->spellingBytes() > budget / 2);
        // A dropped paragraph is checked again when shown again.
        QCOMPARE(view->misspellings(0), expected);
        QVERIFY(view->spellingBytes() <= budget);
        // Without the budget, every paragraph would have stayed.
        view->setSpellingBudget(wf::PageView::defaultSpellingBudget);
        for (std::size_t i = 0; i < 2000; ++i)
            view->misspellings(i);
        QVERIFY(view->spellingBytes() > budget * 4);
    }
    void spellCheckMarksMisspelledWordsAndOffersSuggestions() {
        auto &checker = wf::SpellChecker::shared();
        const auto fixtures = QFileInfo(QStringLiteral(__FILE__)).absolutePath() + "/../fixtures/spelling";
        QVERIFY(checker.load("en_TEST", {fixtures}));
        QTemporaryDir directory;
        checker.setPersonalDictionary(directory.filePath("personal.txt"));
        wf::MainWindow window;
        auto *view = window.pageView();
        view->insertText("the quikc brown fox NASA 42 नमस्ते wrld");
        // Ranges include the word at the caret; only painting skips it while typing.
        auto marked = [&] {
            QStringList words;
            const auto text = QString::fromStdU16String(view->document().paragraphs[0].text());
            for (const auto &[start, end] : view->misspellings(0))
                words << text.mid(int(start), int(end - start));
            return words;
        };
        QCOMPARE(marked(), QStringList({"quikc", "wrld"}));
        QVERIFY(checker.suggestions("quikc").contains("quick"));
        QVERIFY(view->replaceRange(0, 4, 9, "quick"));
        QCOMPARE(marked(), QStringList({"wrld"}));
        view->undo();
        QCOMPARE(marked(), QStringList({"quikc", "wrld"}));
        checker.addToDictionary("quikc");
        QCOMPARE(marked(), QStringList({"wrld"}));
        QFile personal(directory.filePath("personal.txt"));
        QVERIFY(personal.open(QIODevice::ReadOnly));
        QCOMPARE(personal.readAll().trimmed(), QByteArray("quikc"));
        if (const auto keep = qEnvironmentVariable("WORDFORGE_EVIDENCE_DIR"); !keep.isEmpty()) {
            window.resize(900, 500);
            window.show();
            QTest::keyClick(view, Qt::Key_Home);
            view->grab().save(keep + "/spelling.png");
        }
        checker.ignore("wrld");
        QVERIFY(marked().isEmpty());
        auto *toggle = window.findChild<QAction *>("spellCheckAction");
        QVERIFY(toggle && toggle->isChecked());
        toggle->trigger();
        QVERIFY(!view->spellCheck());
        toggle->trigger();
        // Leave the shared checker as other tests expect: no personal file in a temp dir.
        checker.setPersonalDictionary({});
    }
    void updateStyleFromSelectionRestylesTheDocumentAndPersists() {
        QTemporaryDir directory;
        const auto path = directory.filePath("styled.wfg");
        {
            wf::MainWindow window;
            auto *view = window.pageView();
            view->insertText("One\nTwo\nbody");
            QTest::keyClick(view, Qt::Key_Home, Qt::ControlModifier);
            window.findChild<QAction *>("styleHeading1Action")->trigger();
            QTest::keyClick(view, Qt::Key_Down);
            window.findChild<QAction *>("styleHeading1Action")->trigger();
            QTest::keyClick(view, Qt::Key_Home, Qt::ControlModifier);
            QTest::keyClick(view, Qt::Key_End, Qt::ShiftModifier);
            view->format([](auto &s) { s.family = "Georgia"; });
            QTest::keyClick(view, Qt::Key_Home);
            QTest::keyClick(view, Qt::Key_Right);
            QCOMPARE(view->selection().focus.paragraph, std::size_t(0));
            window.findChild<QAction *>("updateStyleAction")->trigger();
            QCOMPARE(view->document().paragraphs[1].runs[0].style.family, std::string("Georgia"));
            QCOMPARE(view->document().paragraphs[2].runs[0].style.family, std::string("Arial"));
            window.saveFile(path);
        }
        wf::MainWindow reopened;
        reopened.openFile(path);
        const auto &document = reopened.pageView()->document();
        QCOMPARE(wf::resolveStyle(document.styles, "Heading1").character.family,
                 std::string("Georgia"));
        QCOMPARE(document.paragraphs[1].runs[0].direct, std::uint16_t(0));
    }
    void customStylesAppearInTheStyleBoxAndPersist() {
        QTemporaryDir directory;
        const auto path = directory.filePath("custom.wfg");
        {
            wf::MainWindow window;
            auto *view = window.pageView();
            auto *styles = window.findChild<QComboBox *>("styleCombo");
            view->insertText("quote\nbody");
            QTest::keyClick(view, Qt::Key_Home, Qt::ControlModifier);
            QTest::keyClick(view, Qt::Key_End, Qt::ShiftModifier);
            view->format([](auto &s) { s.italic = true; });
            QVERIFY(!window.findChild<QAction *>("renameStyleAction")->isEnabled());
            QVERIFY(view->createStyleFromSelection("Pull quote"));
            QCOMPARE(styles->count(), 5);
            QCOMPARE(styles->currentText(), QString("Pull quote"));
            QVERIFY(window.findChild<QAction *>("renameStyleAction")->isEnabled());
            QVERIFY(window.findChild<QAction *>("deleteStyleAction")->isEnabled());
            // Apply it to the second paragraph from the style box.
            QTest::keyClick(view, Qt::Key_End, Qt::ControlModifier);
            emit styles->activated(styles->findText("Pull quote"));
            QVERIFY(view->document().paragraphs[1].runs[0].style.italic);
            QVERIFY(view->renameStyle("Pullquote", "Quote"));
            QCOMPARE(styles->itemText(4), QString("Quote"));
            window.saveFile(path);
            QVERIFY(view->deleteStyle("Pullquote"));
            QCOMPARE(styles->count(), 4);
            QVERIFY(!view->document().paragraphs[1].runs[0].style.italic);
            view->undo();
            QCOMPARE(styles->count(), 5);
        }
        wf::MainWindow reopened;
        reopened.openFile(path);
        auto *styles = reopened.findChild<QComboBox *>("styleCombo");
        QCOMPARE(styles->count(), 5);
        QCOMPARE(styles->itemText(4), QString("Quote"));
        QCOMPARE(QString::fromStdString(reopened.pageView()->document().paragraphs[0].style),
                 QString("Pullquote"));
    }
    void characterStylesAppearAfterParagraphStylesAndApply() {
        wf::MainWindow window;
        auto *view = window.pageView();
        auto *styles = window.findChild<QComboBox *>("styleCombo");
        view->insertText("alpha beta");
        QTest::keyClick(view, Qt::Key_Home);
        for (int i = 0; i < 5; ++i)
            QTest::keyClick(view, Qt::Key_Right, Qt::ShiftModifier);
        view->format([](auto &s) { s.strike = true; });
        QVERIFY(window.findChild<QAction *>("newCharacterStyleAction")->isEnabled());
        QVERIFY(view->createCharacterStyleFromSelection("Struck"));
        QCOMPARE(styles->count(), 6); // 4 built-ins, separator, Struck
        QCOMPARE(styles->itemText(5), QString("Struck (character)"));
        QCOMPARE(styles->currentText(), QString("Normal"));
        auto *rename = window.findChild<QAction *>("renameStyleAction");
        QVERIFY(rename->isEnabled());
        QVERIFY(rename->text().contains("Struck"));
        QTest::keyClick(view, Qt::Key_End);
        for (int i = 0; i < 4; ++i)
            QTest::keyClick(view, Qt::Key_Left, Qt::ShiftModifier);
        emit styles->activated(5);
        const auto &runs = view->document().paragraphs[0].runs;
        QCOMPARE(QString::fromStdString(runs.back().characterStyle), QString("Struck"));
        QVERIFY(runs.back().style.strike);
        window.findChild<QAction *>("removeCharacterStyleAction")->trigger();
        QVERIFY(view->document().paragraphs[0].runs.back().characterStyle.empty());
        QVERIFY(view->deleteStyle("Struck"));
        QCOMPARE(styles->count(), 4);
    }
    void spellCheckLoadsDictionaryFromUnicodeFolder() {
        // Users unpack the portable build anywhere; Hunspell must open it from such a folder.
        const auto fixtures = QFileInfo(QStringLiteral(__FILE__)).absolutePath() + "/../fixtures/spelling";
        QTemporaryDir directory;
        const auto folder = directory.filePath(QString::fromUtf8("словари ✓ 辞書"));
        QVERIFY(QDir().mkpath(folder));
        for (const auto *extension : {".aff", ".dic"})
            QVERIFY(QFile::copy(fixtures + "/en_TEST" + extension, folder + "/en_TEST" + extension));
        wf::SpellChecker checker;
        QVERIFY(checker.load("en_TEST", {folder}));
        QVERIFY(checker.isCorrect("quick"));
        QVERIFY(!checker.isCorrect("quikc"));
    }
    void themeChoiceIsAppliedRememberedAndDisabledControlsLookDisabled() {
        // Test mode keeps the settings file out of the user's real config folder.
        {
            wf::MainWindow window;
            window.findChild<QAction *>("themeDarkAction")->trigger();
            QVERIFY(window.palette().color(QPalette::Window).lightness() < 128);
            const auto palette = window.palette();
            QVERIFY(palette.color(QPalette::Disabled, QPalette::ButtonText) !=
                    palette.color(QPalette::Active, QPalette::ButtonText));
            window.findChild<QAction *>("themeLightAction")->trigger();
            QVERIFY(window.palette().color(QPalette::Window).lightness() > 128);
        }
        wf::MainWindow reopened;
        QVERIFY(reopened.findChild<QAction *>("themeLightAction")->isChecked());
        QVERIFY(reopened.palette().color(QPalette::Window).lightness() > 128);
        reopened.findChild<QAction *>("themeSystemAction")->trigger();
        QCOMPARE(wf::savedTheme(), wf::Theme::System);
        // The toolbar's Insert button has its own menu, not the menu bar's.
        auto *button = reopened.findChild<QToolButton *>("insertMenuButton");
        QVERIFY(button && button->menu());
        for (auto *action : reopened.menuBar()->actions())
            QVERIFY(action->menu() != button->menu());
        // A font that is not installed is named, not replaced by another family.
        auto *family = reopened.findChild<QComboBox *>("fontFamilyCombo");
        reopened.pageView()->format([](auto &s) { s.family = "No Such Family"; });
        QCOMPARE(family->currentIndex(), -1);
        QCOMPARE(family->placeholderText(), QString("No Such Family"));
    }
};
QTEST_MAIN(DesktopTest)
#include "desktop_test.moc"
