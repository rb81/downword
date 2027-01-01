#include "DocumentTab.h"
#include "MainWindow.h"
#include "studio/EditorSurface.h"
#include "studio/PreferencesView.h"
#include "studio/StudioRail.h"
#include "studio/StudioRibbon.h"
#include "studio/StudioTheme.h"
#include "studio/WorkspacePane.h"

#include <QAbstractButton>

#include <QFile>
#include <QFileDialog>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QTabBar>
#include <QTemporaryDir>
#include <QTimer>
#include "markdown/DocumentLayout.h"

#include <QTest>
#include <QTextFrame>
#include <QToolButton>

class ShellTest : public QObject
{
    Q_OBJECT

    static void write(const QString &path, const QByteArray &data)
    {
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(data);
    }

    static QTabBar *tabBar(MainWindow &w)
    {
        return w.findChild<QTabBar *>(QStringLiteral("documentTabBar"));
    }

    static DocumentTab *tabAt(MainWindow &w, int index)
    {
        auto *stack = w.findChild<QStackedWidget *>(QStringLiteral("editorStack"));
        auto *surface = stack ? qobject_cast<EditorSurface *>(stack->widget(index)) : nullptr;
        return surface ? qobject_cast<DocumentTab *>(surface->editor()) : nullptr;
    }

private slots:
    void startsWithOneUntitledTab()
    {
        MainWindow w;
        auto *tabs = tabBar(w);
        QVERIFY(tabs);
        QCOMPARE(tabs->count(), 1);
        QCOMPARE(tabs->tabText(0), QStringLiteral("Untitled"));
    }

    void theFolderCrumbShowsTheWorkspace()
    {
        QTemporaryDir dir;
        QFile file(dir.filePath(QStringLiteral("a.md")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("a\n");
        file.close();
        MainWindow w;
        w.show();
        w.openPath(file.fileName());
        w.showPane(-1);
        auto *crumb = w.findChild<QAbstractButton *>(QStringLiteral("studioHeaderFolder"));
        QVERIFY(crumb && crumb->isVisible());
        crumb->click();
        QVERIFY(w.findChild<WorkspacePane *>()->isVisible());
        w.showPane(-1); // the pane column is remembered
    }

    void tabStripSitsAboveFormattingRibbon()
    {
        MainWindow w;
        w.resize(1200, 800);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        auto *strip = w.findChild<QWidget *>(QStringLiteral("documentTabStrip"));
        auto *ribbon = w.findChild<StudioRibbon *>();
        QVERIFY(strip && ribbon);
        const int stripY = strip->mapTo(&w, QPoint(0, 0)).y();
        const int ribbonY = ribbon->mapTo(&w, QPoint(0, 0)).y();
        QVERIFY2(stripY < ribbonY, "Document tab bar must sit above the formatting ribbon");

        auto *addBtn = w.findChild<QToolButton *>(QStringLiteral("tabAdd"));
        QVERIFY(addBtn);
        QTest::mouseClick(addBtn, Qt::LeftButton);
        QCOMPARE(tabBar(w)->count(), 2);
    }

    void ribbonOverflowKeepsCommandsAvailable()
    {
        StudioRibbon ribbon;
        DocumentTab editor;
        editor.replaceMarkdown(QStringLiteral("# Title\n\nText\n"));
        ribbon.setEditor(&editor);
        ribbon.resize(600, 50);
        ribbon.show();
        QTest::qWait(50);
        auto *more = ribbon.findChild<QToolButton *>(QStringLiteral("ribbonOverflow"));
        QVERIFY(more && more->isVisible());
        QSignalSpy commands(&ribbon, &StudioRibbon::formatRequested);
        more->click();
        auto *menu = more->findChild<QMenu *>();
        QVERIFY(menu);
        QAction *lineBreak = nullptr;
        for (QAction *action : menu->actions())
            if (action->text() == QStringLiteral("Line Break"))
                lineBreak = action;
        QVERIFY(lineBreak && lineBreak->isEnabled());
        lineBreak->trigger();
        QCOMPARE(commands.takeFirst().at(0).toString(), QStringLiteral("line-break"));
        menu->hide();
        ribbon.resize(1200, 50);
        QTRY_VERIFY(!more->isVisible());
    }

    void highlightButtonTracksSelection()
    {
        MainWindow w;
        auto *tab = tabAt(w, 0);
        QVERIFY(tab);
        tab->replaceMarkdown(QStringLiteral("# Heading text\n"));
        QTextCursor cursor = tab->textCursor();
        cursor.setPosition(0);
        cursor.setPosition(7, QTextCursor::KeepAnchor);
        tab->setTextCursor(cursor);
        auto *ribbon = w.findChild<StudioRibbon *>();
        QVERIFY(ribbon);
        QToolButton *highlight = nullptr;
        for (auto *button : ribbon->findChildren<QToolButton *>())
            if (button->accessibleName() == QStringLiteral("Highlight"))
                highlight = button;
        QVERIFY(highlight);
        highlight->click();
        ribbon->refreshState();
        QVERIFY(highlight->isChecked());
        QCOMPARE(tab->markdown(), QStringLiteral("# ==Heading== text\n"));
        highlight->click();
        ribbon->refreshState();
        QVERIFY(!highlight->isChecked());
        QCOMPARE(tab->markdown(), QStringLiteral("# Heading text\n"));
    }

    void ribbonDoesNotForceWideMainWindow()
    {
        MainWindow w;
        w.resize(760, 700);
        w.show();
        QTest::qWait(50);
        QCOMPARE(w.width(), 760);
        QVERIFY(w.findChild<QToolButton *>(QStringLiteral("ribbonOverflow"))->isVisible());
    }

    void pageSheetUsesZeroTopViewportMarginAndDocumentGutter()
    {
        MainWindow w;
        w.resize(1200, 800);
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        auto *tab = tabAt(w, 0);
        QVERIFY(tab);
        QCOMPARE(tab->viewport()->geometry().top(), 0);
        const qreal top = md::DocumentLayout::of(tab->document())->nodes().first().rect.top();
        QCOMPARE(top, qreal(Studio::Metrics::pageGutter + qRound(Studio::Metrics::pagePadding * tab->zoom())));
    }

    void preferencesHaveFourPagesAndLiveThemeCards()
    {
        const auto savedTheme = Studio::currentTheme();
        const auto savedApp = Studio::currentAppearance();

        MainWindow w;
        w.resize(1200, 800);
        w.show();
        auto *prefs = w.findChild<Studio::PreferencesView *>();
        QVERIFY(prefs);
        const auto navItems = prefs->findChildren<QAbstractButton *>(QStringLiteral("prefsNavItem"));
        QCOMPARE(navItems.size(), 4);

        QSignalSpy spy(prefs, &Studio::PreferencesView::themeChanged);
        const auto swatches = prefs->findChildren<QAbstractButton *>(QStringLiteral("themeCard"));
        QCOMPARE(swatches.size(), 7);
        swatches[1]->click(); // Ocean
        QCOMPARE(spy.count(), 1);
        QCOMPARE(Studio::currentTheme(), Studio::Theme::Ocean);

        // Restore original settings
        Studio::setCurrentTheme(savedTheme);
        Studio::setCurrentAppearance(savedApp);
    }

    void previewPathReusesCleanTabAndPromotesOnEdit()
    {
        QTemporaryDir dir;
        const QString a = dir.filePath("a.md");
        const QString b = dir.filePath("b.md");
        const QString c = dir.filePath("c.md");
        write(a, "alpha\n");
        write(b, "beta\n");
        write(c, "gamma\n");

        MainWindow w;
        auto *tabs = tabBar(w);
        w.previewPath(a);
        QCOMPARE(tabs->count(), 1);
        QCOMPARE(tabs->tabText(0), QStringLiteral("a.md"));

        // Previewing another file reuses the clean preview tab.
        w.previewPath(b);
        QCOMPARE(tabs->count(), 1);
        QCOMPARE(tabs->tabText(0), QStringLiteral("b.md"));

        // Editing promotes the preview tab so the next preview opens a new tab.
        auto *tab = tabAt(w, 0);
        QVERIFY(tab);
        tab->moveCursor(QTextCursor::End);
        tab->insertPlainText("!");
        QVERIFY(tab->isDirty());

        w.previewPath(c);
        QCOMPARE(tabs->count(), 2);
        QCOMPARE(tabs->tabText(1), QStringLiteral("c.md"));
    }

    void openReplacesPristineTabAndDedupes()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("a.md");
        write(path, "# Hi\n\nbody\n");

        MainWindow w;
        auto *tabs = tabBar(w);
        w.openPath(path);
        QCOMPARE(tabs->count(), 1);
        QCOMPARE(tabs->tabText(0), QStringLiteral("a.md"));

        w.openPath(path);
        QCOMPARE(tabs->count(), 1);
    }

    void editMarksDirtyAndSaveRoundTrips()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("b.md");
        write(path, "one\n");

        MainWindow w;
        w.openPath(path);
        auto *tabs = tabBar(w);
        auto *tab = tabAt(w, tabs->currentIndex());
        QVERIFY(tab);
        QVERIFY(!tab->isDirty());
        tab->moveCursor(QTextCursor::End);
        tab->insertPlainText("two");
        QVERIFY(tab->isDirty());
        QVERIFY(tab->title().endsWith(QStringLiteral("•")));

        QString err;
        QVERIFY2(tab->save(&err), qPrintable(err));
        QVERIFY(!tab->isDirty());

        QFile f(path);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QVERIFY(f.readAll().contains("two"));
    }

    void exportFromHeader_data()
    {
        QTest::addColumn<QString>("format");
        QTest::addColumn<QString>("extension");
        QTest::addColumn<QByteArray>("signature");
        QTest::newRow("word") << QStringLiteral("Word") << QStringLiteral("docx") << QByteArray("PK");
        QTest::newRow("text") << QStringLiteral("Plain Text") << QStringLiteral("txt") << QByteArray("Unsaved content");
        QTest::newRow("pdf") << QStringLiteral("PDF") << QStringLiteral("pdf") << QByteArray("%PDF-");
    }

    void exportFromHeader()
    {
        QFETCH(QString, format);
        QFETCH(QString, extension);
        QFETCH(QByteArray, signature);

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("source.md"));
        write(path, "Original content\n");

        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        w.openPath(path);
        DocumentTab *tab = tabAt(w, tabBar(w)->currentIndex());
        QVERIFY(tab);
        tab->replaceMarkdown(QStringLiteral("Unsaved content\n"));
        QVERIFY(tab->isDirty());

        QToolButton *button = nullptr;
        for (auto *candidate : w.findChildren<QToolButton *>()) {
            if (candidate->accessibleName() == QStringLiteral("Export")) {
                button = candidate;
                break;
            }
        }
        QVERIFY(button);
        QTest::mouseClick(button, Qt::LeftButton);
        auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
        QVERIFY(menu);
        QAction *chosen = nullptr;
        for (QAction *action : menu->actions()) {
            if (action->text().contains(format)) {
                chosen = action;
                break;
            }
        }
        QVERIFY(chosen);
        const QString output = dir.filePath(QStringLiteral("output.") + extension);
        bool dialogShown = false;
        QTimer::singleShot(0, &w, [&] {
            auto *dialog = w.findChild<QFileDialog *>();
            if (!dialog)
                return;
            dialogShown = true;
            dialog->selectFile(output);
            static_cast<QDialog *>(dialog)->accept();
        });
        QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(chosen).center());
        QVERIFY(dialogShown);
        QFile result(output);
        QVERIFY(result.open(QIODevice::ReadOnly));
        QVERIFY(result.readAll().startsWith(signature));
    }

    void exportUntitled_data()
    {
        exportFromHeader_data();
    }

    void exportUntitled()
    {
        QFETCH(QString, format);
        QFETCH(QString, extension);
        QFETCH(QByteArray, signature);

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        DocumentTab *tab = tabAt(w, 0);
        QVERIFY(tab);
        tab->replaceMarkdown(QStringLiteral("Unsaved content\n"));
        QVERIFY(tab->filePath().isEmpty());

        QMenu *menu = nullptr;
        for (auto *candidate : w.findChildren<QMenu *>()) {
            if (candidate->title() == QStringLiteral("&Export")) {
                menu = candidate;
                break;
            }
        }
        QVERIFY(menu);
        QAction *chosen = nullptr;
        for (QAction *action : menu->actions()) {
            if (action->text().contains(format)) {
                chosen = action;
                break;
            }
        }
        QVERIFY(chosen);
        const QString source = dir.filePath(QStringLiteral("source.md"));
        const QString output = dir.filePath(QStringLiteral("output.") + extension);
        bool prompted = false;
        bool saved = false;
        bool exportDialogShown = false;
        QTimer::singleShot(0, &w, [&] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!box) {
                if (auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget()))
                    dialog->reject();
                return;
            }
            prompted = true;
            QTimer::singleShot(0, &w, [&] {
                auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
                if (!dialog)
                    return;
                saved = true;
                QTimer::singleShot(0, &w, [&] {
                    auto *exportDialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
                    if (!exportDialog)
                        return;
                    exportDialogShown = true;
                    exportDialog->selectFile(output);
                    static_cast<QDialog *>(exportDialog)->accept();
                });
                dialog->selectFile(source);
                static_cast<QDialog *>(dialog)->accept();
            });
            box->button(QMessageBox::Save)->click();
        });
        chosen->trigger();
        QVERIFY(prompted);
        QVERIFY(saved);
        QVERIFY(exportDialogShown);
        QCOMPARE(tab->filePath(), source);
        QVERIFY(QFile::exists(source));
        QFile result(output);
        QVERIFY(result.open(QIODevice::ReadOnly));
        QVERIFY(result.readAll().startsWith(signature));
    }

    void cancelUntitledExport_data()
    {
        QTest::addColumn<bool>("cancelSaveDialog");
        QTest::newRow("prompt") << false;
        QTest::newRow("save-dialog") << true;
    }

    void cancelUntitledExport()
    {
        QFETCH(bool, cancelSaveDialog);
        MainWindow w;
        w.show();
        QVERIFY(QTest::qWaitForWindowExposed(&w));
        DocumentTab *tab = tabAt(w, 0);
        QVERIFY(tab);
        tab->replaceMarkdown(QStringLiteral("Unsaved content\n"));
        QMenu *menu = nullptr;
        for (auto *candidate : w.findChildren<QMenu *>())
            if (candidate->title() == QStringLiteral("&Export"))
                menu = candidate;
        QVERIFY(menu);
        bool prompted = false;
        bool saveDialogShown = false;
        QTimer::singleShot(0, &w, [&] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!box) {
                if (auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget()))
                    dialog->reject();
                return;
            }
            prompted = true;
            if (!cancelSaveDialog) {
                box->button(QMessageBox::Cancel)->click();
                return;
            }
            QTimer::singleShot(0, &w, [&] {
                auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
                if (!dialog)
                    return;
                saveDialogShown = true;
                dialog->reject();
            });
            box->button(QMessageBox::Save)->click();
        });
        menu->actions().first()->trigger();
        QVERIFY(prompted);
        QCOMPARE(saveDialogShown, cancelSaveDialog);
        QVERIFY(tab->filePath().isEmpty());
        QVERIFY(tab->isDirty());
    }

    void railTogglesPane()
    {
        MainWindow w;
        w.show();
        auto *rail = w.findChild<StudioRail *>();
        QVERIFY(rail);
        auto buttons = rail->findChildren<QToolButton *>();
        // 5 pane buttons + 1 preferences button
        QVERIFY(buttons.size() >= 5);
        QSignalSpy spy(rail, &StudioRail::paneSelected);

        buttons[1]->click();
        QCOMPARE(spy.takeLast().at(0).toInt(), 1);
        buttons[1]->click();
        QCOMPARE(spy.takeLast().at(0).toInt(), -1);
    }

    void renameMovesFileAndNeverOverwrites()
    {
        QTemporaryDir dir;
        write(dir.filePath("a.md"), "one\n");
        write(dir.filePath("taken.md"), "keep\n");
        DocumentTab tab;
        QString err;
        QVERIFY(tab.load(dir.filePath("a.md"), &err));

        QVERIFY(!files::rename(tab.filePath(), "taken", &err));
        QVERIFY(!files::rename(tab.filePath(), "../x", &err));
        QCOMPARE(tab.filePath(), dir.filePath("a.md"));

        const auto move = files::rename(tab.filePath(), "b", &err);
        QVERIFY2(move, qPrintable(err));
        tab.follow(*move);
        QCOMPARE(tab.filePath(), dir.filePath("b.md"));
        QVERIFY(QFile::exists(dir.filePath("b.md")));
        QVERIFY(!QFile::exists(dir.filePath("a.md")));
    }

    void missingFileDoesNotCrash()
    {
        DocumentTab tab;
        QString err;
        QVERIFY(!tab.load("/nonexistent/x.md", &err));
        QVERIFY(!err.isEmpty());
    }
};

QTEST_MAIN(ShellTest)
#include "ShellTest.moc"
