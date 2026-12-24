// Interface tests with Qt Test. Windows are shown with WA_DontShowOnScreen, so nothing appears on the desktop.
// Set A2_SHOTS to a folder to also write screenshots of every state.
#ifdef _WIN32
#include <windows.h>
#endif

#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QLabel>
#include <QListView>
#include <QMetaMethod>
#include <QMimeData>
#include <QPushButton>
#include <QScrollBar>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QTableWidget>
#include <QTest>
#include <QTreeWidget>

#include "../test_util.h"
#include "ui/bulk_rename_dialog.h"
#include "ui/command_palette.h"
#include "ui/filter_bar.h"
#include "ui/format.h"
#include "ui/hotkey.h"
#include "ui/main_window.h"
#include "ui/quick_window.h"
#include "ui/results_view.h"
#include "ui/search_field.h"
#include "ui/settings_dialog.h"
#include "ui/tools_window.h"

using a2::test::kWindows;
using a2::test::utf8;
using namespace a2;
using namespace a2::ui;
using a2::test::TempDir;
using a2::test::writeFile;

// Makes the protected connection check available.
struct ActionProbe : QAction { using QObject::isSignalConnected; };

class UiTest : public QObject {
    Q_OBJECT
    std::unique_ptr<TempDir> files_, data_;
    std::unique_ptr<AppContext> ctx_;
    std::unique_ptr<MainWindow> w_;
    QString clipboard_;  // put back at the end

    void shot(QWidget* w, const QString& name) {
        const QString dir = qEnvironmentVariable("A2_SHOTS");
        if (dir.isEmpty()) return;
        QDir().mkpath(dir);
        QVERIFY(w->grab().save(dir + '/' + name + ".png"));
    }
    QString path(const wchar_t* p) const { return QString::fromStdString(utf8(*files_ / p)); }
    QStringList shown() const { QStringList r; auto& m = w_->view().results(); for (int i = 0; i < m.rowCount(); ++i) r << m.index(i, 0).data().toString(); return r; }
    bool search(const QString& t) {
        w_->setQuery(t);
        return QTest::qWaitFor([&] { const auto& r = w_->view().results().response(); return r && r->request.text == t.toStdString() && r->request.filter == w_->filters().state().toQuery().toStdString(); }, 5000);
    }

private Q_SLOTS:
    void initTestCase() {
        clipboard_ = QGuiApplication::clipboard()->text();
        files_ = std::make_unique<TempDir>();
        data_ = std::make_unique<TempDir>();
        for (const wchar_t* n : {L"Projects\\Website\\Homepage design.png", L"Projects\\Website\\index.html", L"Projects\\Website\\styles.css", L"Projects\\Budget 2024.xlsx", L"Projects\\Budget 2025 final.xlsx",
                                 L"Documents\\Invoice 1041.pdf", L"Documents\\Invoice 1042.pdf", L"Documents\\فاتورة يناير.pdf", L"Documents\\Meeting notes.md", L"Documents\\Invoice template.docx",
                                 L"Pictures\\Holiday 01.jpg", L"Pictures\\Holiday 02.jpg", L"Music\\Morning.mp3", L"Downloads\\setup-tool.exe", L"Downloads\\archive.zip"})
            writeFile(*files_ / n, std::string(n[0] == L'M' ? 5'400'000 : 24'000, 'x'));
        writeFile(*files_ / L"Documents\\Meeting notes.md", "# Meeting notes\n\nThe budget review moves to Thursday.\nInvoice 1041 is approved.\n");
        ctx_ = std::make_unique<AppContext>(DataLocation::detect(QString::fromStdWString(data_->path().wstring())));
        ctx_->settings.indexing.discoverDrives = false;
        ctx_->settings.indexing.extraFolders = {files_->utf8()};
        ctx_->settings.closeToTray = false;
        ctx_->settings.favorites = {path(L"Projects")};
        ctx_->settings.saved = {{"Large videos", "kind:video", {}, false, false, false, false}};
        ctx_->applySettings();
        w_ = std::make_unique<MainWindow>(*ctx_);
        w_->setAttribute(Qt::WA_DontShowOnScreen);
        w_->resize(1240, 780);
        w_->show();
        ctx_->start();
        QVERIFY(QTest::qWaitFor([&] { return !ctx_->indexing().indexing() && !ctx_->indexing().volumes.empty() && ctx_->indexing().volumes[0].entries == 22; }, 10000));
        QCOMPARE(ctx_->indexing().volumes[0].entries, 22u);
        Theme::instance().setMode(Theme::Mode::Light);
        shot(w_.get(), "start_light");
    }
    void cleanupTestCase() {
        QGuiApplication::clipboard()->setText(clipboard_);
        w_->prepareToQuit();
        w_.reset();
        ctx_->shutdown();
        ctx_.reset();
    }
    void init() { w_->filters().setState({}); w_->filters().setContentMode(false); w_->field().setSwitches(false, false, false); w_->setQuery({}); }

    void typingSearches() {
        auto& e = w_->field().edit();
        QTest::keyClicks(&e, "invoice");
        QTRY_COMPARE(w_->view().results().rowCount(), 3);
        QVERIFY(shown().contains("Invoice 1041.pdf"));
        w_->view().selectRow(0);
        shot(w_.get(), "results_light");
        QTest::keyClicks(&e, " 1042");
        QTRY_COMPARE(shown(), QStringList{"Invoice 1042.pdf"});
        QTest::keyClick(&e, Qt::Key_Escape);
        QVERIFY(e.text().isEmpty());
        QTRY_COMPARE(w_->view().results().rowCount(), 0);
    }
    void arabicIsFoundAndMarked() {
        QVERIFY(search("فاتوره"));
        QCOMPARE(shown(), QStringList{"فاتورة يناير.pdf"});
        const auto s = matchSpans("فاتورة يناير.pdf", {foldText("فاتوره")});
        QCOMPARE(s.size(), 1);
        QCOMPARE(s[0].start, 0);
        QCOMPARE(s[0].length, 6);
        QCOMPARE(matchSpans("Report report", {"report"}).size(), 2);
        QCOMPARE(matchSpans("abc", {"zz"}).size(), 0);
        QCOMPARE(matchSpans("IMG_12", {}, {"\\d+"})[0].start, 4);
    }
    void keyboardOnly() {
        auto& e = w_->field().edit();
        QVERIFY(search("holiday"));
        w_->activateWindow();
        e.setFocus();
        QTest::keyClick(&e, Qt::Key_Down);
        QCOMPARE(w_->view().currentRow(), 0);
        QTest::keyClick(&w_->view(), Qt::Key_Down);
        QCOMPARE(w_->view().currentRow(), 1);
        QTest::keyClick(&w_->view(), Qt::Key_Home);
        QCOMPARE(w_->view().currentRow(), 0);
        QTest::keyClick(&w_->view(), Qt::Key_End, Qt::ShiftModifier);
        QCOMPARE(w_->view().selectedRows().size(), 2);
        w_->action("copyPath")->trigger();
        QCOMPARE(QGuiApplication::clipboard()->text().split(kWindows ? "\r\n" : "\n").size(), 2);
        w_->action("copyFiles")->trigger();
        QCOMPARE(QGuiApplication::clipboard()->mimeData()->urls().size(), 2);
        w_->action("invert")->trigger();
        QCOMPARE(w_->view().selectedRows().size(), 0);
        QTest::keyClicks(&w_->view(), "x");  // typing continues the query
        QCOMPARE(e.text(), QString("holidayx"));
    }
    // A real window makes the first row current as soon as the list gets the focus, which is not the same as selecting it.
    void enteringTheListSelects() {
        auto& e = w_->field().edit();
        auto& v = w_->view();
        QVERIFY(search("morning"));
        e.setFocus();
        QVERIFY(v.selectedRows().isEmpty());
        QFocusEvent in(QEvent::FocusIn, Qt::OtherFocusReason);
        QApplication::sendEvent(&v, &in);
        QCOMPARE(v.selectedRows(), QList<int>{0});
        QVERIFY(search("holiday"));
        v.setCurrentIndex(v.results().index(1, 0));
        v.clearSelection();
        v.selectionModel()->setCurrentIndex(v.results().index(1, 0), QItemSelectionModel::NoUpdate);
        QTest::keyClick(&e, Qt::Key_Down);
        QCOMPARE(v.selectedRows(), QList<int>{1});
    }
    // On an Arabic keyboard the comma key types a letter, so Ctrl+comma has to be recognised by the key itself.
    void shortcutsWorkOnOtherKeyboardLayouts() {
#ifdef _WIN32
        auto* a = w_->action("sidebar");
        auto* settings = w_->action("settings");
        const auto old = a->shortcut(), comma = settings->shortcut();
        settings->setShortcut({});
        a->setShortcut(comma);
        QSignalSpy spy(a, &QAction::triggered);
        for (QWidget* to : {static_cast<QWidget*>(&w_->field().edit()), static_cast<QWidget*>(&w_->view())}) {
            QKeyEvent press(QEvent::KeyPress, 0x648, Qt::ControlModifier, 0x33, 0xBC, 0, QString());
            QApplication::sendEvent(to, &press);
        }
        QCOMPARE(spy.size(), 2);
        QKeyEvent plain(QEvent::KeyPress, 0x648, Qt::NoModifier, 0x33, 0xBC, 0, QString(QChar(0x648)));
        QApplication::sendEvent(&w_->field().edit(), &plain);
        QCOMPARE(spy.size(), 2);
        QCOMPARE(w_->field().edit().text(), QString(QChar(0x648)));
        a->setShortcut(old);
        settings->setShortcut(comma);
#else
        QSKIP("the desktop translates the keys here");
#endif
    }
    // At the first start (no saved columns) and at a later one.
    void newWindowShowsNoEmptyColumn() {
        const auto saved = ctx_->settings.headerState;
        for (const auto& state : {QByteArray(), w_->view().headerState()}) {
            ctx_->settings.headerState = state;
            MainWindow w(*ctx_);
            w.setAttribute(Qt::WA_DontShowOnScreen);
            w.resize(1242, 812);
            w.show();
            w.setQuery("budget");
            QTRY_COMPARE(w.view().results().rowCount(), 2);
            QTest::qWait(300);
            auto& v = w.view();
            const auto d = QString("columns %1, view %2, scroll %3").arg(v.horizontalHeader()->length()).arg(v.viewport()->width()).arg(v.horizontalScrollBar()->maximum());
            qInfo().noquote() << (state.isEmpty() ? "first start:" : "later start:") << d;
            QVERIFY2(v.isColumnHidden(ResultsModel::Match), qPrintable(d));
            QVERIFY2(v.horizontalHeader()->length() <= v.viewport()->width() && v.horizontalScrollBar()->maximum() == 0, qPrintable(d));
            // The list follows a change on the disk.
            writeFile(*files_ / L"Projects\\Budget new.txt");
            QTRY_COMPARE_WITH_TIMEOUT(w.view().results().rowCount(), 3, 12000);
            QTest::qWait(300);
            const auto after = QString("after a change: columns %1, view %2, scroll %3, shown %4").arg(v.horizontalHeader()->length()).arg(v.viewport()->width()).arg(v.horizontalScrollBar()->maximum()).arg(v.horizontalScrollBar()->isVisible());
            qInfo().noquote() << after;
            std::filesystem::remove(*files_ / L"Projects\\Budget new.txt");
            QTRY_COMPARE_WITH_TIMEOUT(w.view().results().rowCount(), 2, 12000);
            QVERIFY2(v.horizontalHeader()->length() <= v.viewport()->width() && v.horizontalScrollBar()->maximum() == 0, qPrintable(after));
            w.prepareToQuit();
        }
        ctx_->settings.headerState = saved;
    }
    void filtersCombineWithTextAndRegex() {
        FilterState f;
        f.extensions = "xlsx";
        w_->filters().setState(f);
        QVERIFY(search("budget"));
        QCOMPARE(shown().size(), 2);
        w_->field().setSwitches(false, true, false);
        QVERIFY(search("\\d{4}\\.xlsx$"));
        QCOMPARE(shown(), QStringList{"Budget 2024.xlsx"});
        w_->field().setSwitches(false, false, false);
        f = {};
        f.location = path(L"Pictures");
        w_->filters().setState(f);
        QVERIFY(search(""));
        QCOMPARE(shown().size(), 2);
        shot(w_.get(), "filter_location");
    }
    void problemsAreExplained() {
        QVERIFY(search("size:>lots invoice"));
        QVERIFY(w_->view().results().response()->query->diagnostics.size() == 1);
        shot(w_.get(), "diagnostic");
        QVERIFY(search("nothing has this name"));
        QCOMPARE(w_->view().results().rowCount(), 0);
        shot(w_.get(), "no_results");
    }
    void sortingThroughTheHeader() {
        QVERIFY(search("ext:pdf;mp3;md"));
        auto* h = w_->view().horizontalHeader();
        const auto click = [&] { QTest::mouseClick(h->viewport(), Qt::LeftButton, {}, QPoint(h->sectionViewportPosition(ResultsModel::Size) + 20, h->height() / 2)); };
        click();
        QTRY_COMPARE(shown().first(), QString("Morning.mp3"));
        click();
        QTRY_COMPARE(shown().first(), QString("Meeting notes.md"));
        click();
        QTRY_VERIFY(!h->isSortIndicatorShown());
    }
    void resultsFollowTheDiskAndKeepTheSelection() {
        QVERIFY(search("invoice"));
        const int row = static_cast<int>(shown().indexOf("Invoice template.docx"));
        std::filesystem::remove(*files_ / L"Documents\\aab invoice.txt");
        w_->view().selectRow(row);
        writeFile(*files_ / L"Documents\\Invoice 1000.pdf");
        QTRY_VERIFY_WITH_TIMEOUT(shown().contains("Invoice 1000.pdf"), 12000);
        QCOMPARE(w_->view().selectedPaths(), QStringList{path(L"Documents\\Invoice template.docx")});
        std::filesystem::remove(*files_ / L"Documents\\Invoice 1000.pdf");
        QTRY_VERIFY_WITH_TIMEOUT(!shown().contains("Invoice 1000.pdf"), 12000);
    }
    void selectionSurvivesRenumbering() {
        writeFile(*files_ / L"Documents\\aaa invoice.txt");
        QVERIFY(search("invoice"));
        QTRY_VERIFY_WITH_TIMEOUT(shown().contains("aaa invoice.txt"), 12000);
        w_->view().selectRow(static_cast<int>(shown().indexOf("Invoice template.docx")));
        const QStringList want{path(L"Documents\\Invoice template.docx")};
        QCOMPARE(w_->view().selectedPaths(), want);
        std::filesystem::remove(*files_ / L"Documents\\aaa invoice.txt");
        const auto before = ctx_->index.epoch();
        QTRY_VERIFY_WITH_TIMEOUT(ctx_->index.compact(0) || ctx_->index.epoch() != before, 12000);
        QCOMPARE(w_->view().selectedPaths(), want);  // before the list was refreshed
        QTRY_COMPARE_WITH_TIMEOUT(w_->view().results().response()->result.epoch, ctx_->index.epoch(), 12000);
        QCOMPARE(w_->view().selectedPaths(), want);
    }
    void resultsStayUsableRightAfterRenumbering() {
        writeFile(*files_ / L"Documents\\aab invoice.txt");
        QVERIFY(search("invoice"));
        QTRY_VERIFY_WITH_TIMEOUT(shown().contains("aab invoice.txt"), 12000);
        QTest::qWait(2500);  // the new entry causes a clean-up of its own in this small index
        QTRY_COMPARE_WITH_TIMEOUT(w_->view().results().response()->result.epoch, ctx_->index.epoch(), 12000);
        const int row = static_cast<int>(shown().indexOf("Invoice template.docx"));
        std::filesystem::remove(*files_ / L"Documents\\aab invoice.txt");
        const auto before = ctx_->index.epoch();
        for (int i = 0; i < 600 && !ctx_->index.compact(0) && ctx_->index.epoch() == before; ++i) QThread::msleep(20);  // the list is not refreshed meanwhile
        QVERIFY(ctx_->index.epoch() != before);
        w_->view().clearSelection();
        w_->view().selectRow(row);  // selected only now, while the list still has the old numbers
        QCOMPARE(w_->view().selectedPaths(), QStringList{path(L"Documents\\Invoice template.docx")});
        QTRY_COMPARE_WITH_TIMEOUT(w_->view().results().response()->result.epoch, ctx_->index.epoch(), 12000);
        QCOMPARE(w_->view().selectedPaths(), QStringList{path(L"Documents\\Invoice template.docx")});
    }
    void contentSearchAsksFirstThenFinds() {
        w_->filters().setContentMode(true);
        shot(w_.get(), "content_off");
        QVERIFY(!ctx_->contentStatus().enabled);
        ctx_->settings.content.enabled = true;
        ctx_->settings.content.folders = {path(L"Documents")};
        ctx_->settings.content.extensions = {"md"};
        ctx_->applySettings();
        QTRY_COMPARE_WITH_TIMEOUT(ctx_->contentStatus().indexed, 1u, 30000);
        QTest::qWait(2500);
        QVERIFY(search("thursday"));
        QCOMPARE(shown(), QStringList{"Meeting notes.md"});
        QTRY_VERIFY(w_->view().results().index(0, ResultsModel::Match).data().toString().contains("Thursday"));
        w_->action("preview")->trigger();
        w_->view().selectRow(0);
        QTest::qWait(1500);
        shot(w_.get(), "content_preview");
        w_->action("preview")->trigger();
    }
    void previewShowsPictures() {
        QFile::copy(QStringLiteral(A2_TEST_DATA "/two_pages.pdf"), path(L"Documents\\Inspection report.pdf"));
        QVERIFY(search("inspection"));
        QTRY_COMPARE_WITH_TIMEOUT(shown().size(), 1, 10000);  // appears by itself
        QVERIFY(w_->view().isColumnHidden(ResultsModel::Match));
        QCOMPARE(w_->view().columnWidth(ResultsModel::Match), 0);
        w_->action("preview")->trigger();
        w_->view().selectRow(0);
        QTest::qWait(2500);
        shot(w_.get(), "pdf_preview");
        w_->action("preview")->trigger();
    }
    void darkTheme() {
        Theme::instance().setMode(Theme::Mode::Dark);
        QVERIFY(search("invoice"));
        w_->view().selectRow(1);
        shot(w_.get(), "results_dark");
        w_->setQuery({});
        shot(w_.get(), "start_dark");
        Theme::instance().setMode(Theme::Mode::Light);
    }
    void smallWindowKeepsEverythingReachable() {
        QVERIFY(search("invoice"));
        w_->resize(w_->minimumSize());
        QTest::qWait(50);
        shot(w_.get(), "small");
        QVERIFY(w_->field().edit().width() > 150);
        QVERIFY(w_->view().width() > 300);
        w_->resize(1240, 780);
    }
    void commandPalette() {
        QVERIFY(CommandPalette::score("Copy full path", "copy") > CommandPalette::score("Copy full path", "path"));
        QVERIFY(CommandPalette::score("Copy full path", "cfp") > 0);
        QVERIFY(CommandPalette::score("Copy full path", "xyz") < 0);
        bool ran = false;
        QAction a("Find duplicates"), b("Settings");
        connect(&a, &QAction::triggered, [&] { ran = true; });
        auto* p = new CommandPalette({&b, &a}, w_.get());
        p->setAttribute(Qt::WA_DontShowOnScreen);
        p->show();
        QTest::keyClicks(p->focusWidget() ? p->focusWidget() : p->findChild<QLineEdit*>(), "dupl");
        shot(p, "palette");
        QTest::keyClick(p->findChild<QLineEdit*>(), Qt::Key_Return);
        QVERIFY(ran);
    }
    void everyCommandIsConnected() {
        for (const char* id : {"open", "folder", "openWith", "copyPath", "copyName", "copyFiles", "copyTo", "moveTo", "rename", "recycle", "delete", "properties", "favorite", "selectAll", "invert", "exportSelected", "export", "focusSearch",
                               "contents", "filters", "saveSearch", "quick", "preview", "sidebar", "usage", "duplicates", "large", "old", "empty", "similar", "pause", "rescan", "palette", "settings", "quit"}) {
            QAction* a = w_->action(id);
            QVERIFY2(a, id);
            QVERIFY2(static_cast<ActionProbe*>(a)->isSignalConnected(QMetaMethod::fromSignal(&QAction::triggered)), id);
            QVERIFY2(!a->text().isEmpty(), id);
        }
    }
    void settingsDialogPages() {
        SettingsDialog d(*ctx_, {{"rename", "Rename", QKeySequence("F2"), QKeySequence("F2")}, {"palette", "Commands", QKeySequence("Ctrl+K"), QKeySequence("Ctrl+K")}}, w_.get());
        d.setAttribute(Qt::WA_DontShowOnScreen);
        d.show();
        for (const char* p : {"general", "indexing", "content", "privacy", "shortcuts", "about"}) { d.showPage(p); QTest::qWait(30); shot(&d, QString("settings_") + p); }
    }
    void bulkRenamePreview() {
        BulkRenameDialog d({path(L"Pictures\\Holiday 01.jpg"), path(L"Pictures\\Holiday 02.jpg")}, w_.get());
        d.setAttribute(Qt::WA_DontShowOnScreen);
        d.show();
        auto* pattern = d.findChildren<QLineEdit*>().first();
        pattern->setText("Beach {n:3}");
        auto* table = d.findChild<QTableWidget*>();
        QTRY_COMPARE(table->item(1, 1)->text(), QString("Beach 002.jpg"));
        shot(&d, "bulk_rename");
        pattern->setText("same");
        QTRY_VERIFY(!table->item(0, 2)->text().isEmpty());
        for (auto* b : d.findChildren<QPushButton*>()) if (b->text().startsWith("Rename")) QVERIFY(!b->isEnabled());
    }
    void storageTools() {
        ToolsWindow t(*ctx_, w_.get());
        t.setAttribute(Qt::WA_DontShowOnScreen);
        auto* tree = t.findChild<QTreeWidget*>();
        t.open(ToolsWindow::Usage, files_->utf8().c_str());
        QTRY_VERIFY(tree->topLevelItemCount() >= 5);
        QCOMPARE(tree->topLevelItem(0)->text(0), QString("Music"));
        shot(&t, "tools_usage");
        t.open(ToolsWindow::Duplicates, {});
        for (auto* b : t.findChildren<QPushButton*>()) if (b->text() == "Find") b->click();
        QTest::qWait(500);
        shot(&t, "tools_duplicates");
    }
    void quickWindow() {
        QuickWindow q(*ctx_);
        q.setAttribute(Qt::WA_DontShowOnScreen);
        q.show();
        auto* e = q.findChild<QLineEdit*>();
        e->setText("budget");
        auto* list = q.findChild<QListView*>();
        QTRY_COMPARE(list->model()->rowCount(), 2);
        shot(&q, "quick");
        QSignalSpy spy(&q, &QuickWindow::showInMainWindow);
        QTest::keyClick(e, Qt::Key_Tab);
        QCOMPARE(spy.size(), 1);
        QVERIFY(!q.isVisible());
    }
    void hotkeys() {
        QVERIFY(GlobalHotkey::usable(QKeySequence("Ctrl+Shift+Space")));
        QVERIFY(GlobalHotkey::usable(QKeySequence("F9")));
        QVERIFY(!GlobalHotkey::usable(QKeySequence("A")));
        QVERIFY(!GlobalHotkey::usable(QKeySequence("Shift+A")));
        QVERIFY(!GlobalHotkey::usable(QKeySequence()));
#ifdef _WIN32
        // A combination already taken by another registration is reported, not silently ignored.
        QVERIFY(RegisterHotKey(nullptr, 77, MOD_CONTROL | MOD_ALT | MOD_SHIFT, VK_F23));
        GlobalHotkey h;
        QVERIFY(!h.set("Ctrl+Alt+Shift+F23"));
        UnregisterHotKey(nullptr, 77);
        QVERIFY(h.set("Ctrl+Alt+Shift+F23"));
#else
        GlobalHotkey h;
        if (GlobalHotkey::supported() && QGuiApplication::platformName() != "offscreen") QVERIFY(h.set("Ctrl+Alt+Shift+F9"));
#endif
    }
    void pausingShowsInTheStatus() {
        w_->action("pause")->trigger();
        QTRY_COMPARE(w_->action("pause")->text(), QString("Resume indexing"));
        w_->action("pause")->trigger();
        QTRY_COMPARE(w_->action("pause")->text(), QString("Pause indexing"));
    }
    // The interface thread must stay free while a million rows arrive and while the index is being written to.
    void largeResultsDoNotBlock() {
        auto r = std::make_shared<SearchResponse>();
        { const auto l = ctx_->index.read(); r->result.epoch = ctx_->index.epoch(); r->result.refs.assign(1'000'000, ctx_->index.findPath(utf8(*files_ / L"Projects"))); }
        r->query = SearchService::prepare({});
        QElapsedTimer t;
        t.start();
        w_->view().results().setResponse(r);
        w_->view().scrollToBottom();
        QCoreApplication::processEvents();
        const auto ms = t.elapsed();
        qInfo() << "one million rows shown in" << ms << "ms";
        QVERIFY2(ms < 250, "too slow");
        std::atomic<bool> stop{false};
        std::thread writer([&] { while (!stop) { auto w = ctx_->index.write(); w.touch(); std::this_thread::sleep_for(std::chrono::milliseconds(20)); } });
        // A busy machine can hold up one step by itself; an interface that waits for the index stalls in every round.
        qint64 worst = 1000;
        for (int round = 0; round < 3 && worst >= 100; ++round) {
        worst = 0;
        for (int i = 0; i < 60; ++i) { QElapsedTimer f; f.start(); w_->view().verticalScrollBar()->setValue(i * 4000); w_->view().viewport()->repaint(); QCoreApplication::processEvents(); worst = qMax(worst, f.elapsed()); }
        qInfo() << "slowest scroll step while the index is written:" << worst << "ms";
        }
        stop = true;
        writer.join();
        QVERIFY2(worst < 100, "scrolling stalled");
        w_->view().results().setResponse({});
    }
    void historyAndSettingsSurviveARestart() {
        QVERIFY(search("budget"));
        QTest::keyClick(&w_->field().edit(), Qt::Key_Down);
        QCOMPARE(ctx_->history.items().first(), QString("budget"));
        QVERIFY(ctx_->saveSettings());
        const Settings again = SettingsStore(ctx_->data.file("settings.json")).load();
        QCOMPARE(again.favorites, ctx_->settings.favorites);
        QCOMPARE(SearchHistory(ctx_->data.file("history.json")).items().first(), QString("budget"));
    }
};

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QApplication::setQuitOnLastWindowClosed(false);
    Theme::instance().install(app);
    UiTest t;
    return QTest::qExec(&t, argc, argv);
}
#include "ui_test.moc"
