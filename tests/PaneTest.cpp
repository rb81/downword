#include "DocumentTab.h"
#include "MainWindow.h"
#include "studio/ContentsPane.h"
#include "studio/DocumentPane.h"
#include "studio/IdentityHeader.h"
#include "studio/PreferencesControls.h"
#include "studio/QuickOpen.h"
#include "studio/RenamePopover.h"
#include "studio/StudioStatusBar.h"
#include "studio/DocumentsPane.h"
#include "studio/EditorSurface.h"
#include "studio/SearchPane.h"
#include "studio/StudioPaneComponents.h"
#include "AppPreferences.h"
#include "studio/WorkspacePane.h"
#include "studio/WorkspaceTree.h"

#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QEnterEvent>
#include <QFile>
#include <QFileSystemModel>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPointer>
#include <QSettings>
#include <QStackedWidget>
#include <QTabBar>
#include <QTemporaryDir>
#include <QTest>
#include <QTextBlock>
#include <QTimer>
#include <QToolButton>
#include <QTreeView>

// Interaction tests for the sidebar panes. Widget-level: constructs the
// real MainWindow offscreen, drives the panes the way a user would, and
// asserts the editor state that results.
class PaneTest : public QObject
{
    Q_OBJECT

    static void write(const QString &path, const QByteArray &data)
    {
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly))
            qFatal("cannot write test file");
        f.write(data);
    }

    static DocumentTab *currentTab(MainWindow &w)
    {
        auto *stack = w.findChild<QStackedWidget *>(QStringLiteral("editorStack"));
        auto *surface = stack ? qobject_cast<EditorSurface *>(stack->currentWidget()) : nullptr;
        return surface ? qobject_cast<DocumentTab *>(surface->editor()) : nullptr;
    }

    static SearchField *fieldWithPlaceholder(QWidget *root, const QString &placeholder)
    {
        for (auto *field : root->findChildren<SearchField *>()) {
            if (field->lineEdit()->placeholderText() == placeholder)
                return field;
        }
        return nullptr;
    }

    static QToolButton *buttonWithText(QWidget *root, const QString &text)
    {
        for (auto *button : root->findChildren<QToolButton *>()) {
            if (button->text() == text)
                return button;
        }
        return nullptr;
    }

private slots:
    void initTestCase()
    {
        QCoreApplication::setOrganizationName(QStringLiteral("downword-test"));
        QCoreApplication::setApplicationName(QStringLiteral("pane-test"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                           m_settingsDir.filePath(QStringLiteral("settings")));
    }

    void documentsPaneListsTabsAndActivates()
    {
        QTemporaryDir dir;
        const QString a = dir.filePath(QStringLiteral("a.md"));
        const QString b = dir.filePath(QStringLiteral("b.md"));
        write(a, "# A\n");
        write(b, "# B\n");

        MainWindow w;
        w.openPath(a);
        w.openPath(b);
        w.show();
        w.showPane(0);
        QTest::qWait(50);

        auto *pane = w.findChild<DocumentsPane *>();
        QVERIFY(pane);
        const auto rows = pane->findChildren<PaneRow *>();
        QCOMPARE(rows.size(), 2);

        // Clicking the first row activates that tab.
        auto *tabs = w.findChild<QTabBar *>(QStringLiteral("documentTabBar"));
        QVERIFY(tabs);
        QTest::mouseClick(rows[0], Qt::LeftButton);
        QCOMPARE(tabs->currentIndex(), 0);
        QTest::mouseClick(rows[1], Qt::LeftButton);
        QCOMPARE(tabs->currentIndex(), 1);
    }

    void aWrappingRowTitleUsesTheWholeRow()
    {
        PaneRow row;
        row.setTitleHtml(QStringLiteral("The garden was quiet and the roses in the garden were red."));
        row.titleLabel()->setWordWrap(true);
        row.resize(320, 60);
        row.show();
        QVERIFY(QTest::qWaitForWindowExposed(&row));
        QVERIFY2(row.titleLabel()->width() > 250, qPrintable(QString::number(row.titleLabel()->width())));
    }

    void documentsPaneFilterNarrowsRows()
    {
        QTemporaryDir dir;
        const QString a = dir.filePath(QStringLiteral("alpha.md"));
        const QString b = dir.filePath(QStringLiteral("beta.md"));
        write(a, "# A\n");
        write(b, "# B\n");

        MainWindow w;
        w.openPath(a);
        w.openPath(b);
        w.show();
        w.showPane(0);
        QTest::qWait(50);

        auto *pane = w.findChild<DocumentsPane *>();
        auto *filter = fieldWithPlaceholder(pane, QStringLiteral("Find a document…"));
        QVERIFY(filter);
        filter->setText(QStringLiteral("alph"));
        QTest::qWait(50);
        QCOMPARE(pane->findChildren<PaneRow *>().size(), 1);
        filter->setText(QStringLiteral("zzz"));
        QTest::qWait(50);
        QCOMPARE(pane->findChildren<PaneRow *>().size(), 0);
    }

    void contentsPaneMovesSections()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("doc.md"));
        const QString before = QStringLiteral(
            "Preamble\n\n# One\n\na\n\n## Inner\n\n> # Quoted\n\n# Two\n\n- b\n\n# Three\n\nc\n");
        write(path, before.toUtf8());
        MainWindow w;
        w.openPath(path);
        w.show();
        w.showPane(2);
        auto *pane = w.findChild<ContentsPane *>();
        DocumentTab *tab = currentTab(w);
        const auto current = [&]() -> PaneRow * {
            for (PaneRow *row : pane->findChildren<PaneRow *>())
                if (row->isVisible() && row->isSelected())
                    return row;
            return nullptr;
        };
        const auto button = [&](const char *name) -> QAbstractButton * {
            if (current())
                for (auto *candidate : current()->findChildren<QAbstractButton *>(QLatin1String(name)))
                    if (candidate->isVisible())
                        return candidate;
            return nullptr;
        };
        const auto goTo = [&](const QString &title) {
            tab->setTextCursor(tab->document()->find(title));
            QTRY_VERIFY(current() && current()->accessibleName() == title);
        };
        QTRY_VERIFY(pane->findChildren<PaneRow *>().size() >= 5);

        goTo(QStringLiteral("Inner")); // no other section inside One
        QVERIFY(!button("moveSectionUp")->isEnabled() && !button("moveSectionDown")->isEnabled());
        goTo(QStringLiteral("Quoted"));
        QVERIFY(!button("moveSectionUp")->isEnabled() && !button("moveSectionDown")->isEnabled());

        goTo(QStringLiteral("One"));
        QVERIFY(!button("moveSectionUp")->isEnabled());
        tab->setLocked(true);
        QVERIFY(!button("moveSectionDown")->isEnabled());
        tab->setLocked(false);
        QVERIFY(button("moveSectionDown")->isEnabled());
        QVERIFY(!tab->moveSection(tab->textCursor().position(), false));
        QVERIFY(!tab->moveSection(-1, false));
        button("moveSectionDown")->click();
        QCOMPARE(tab->markdown(), QStringLiteral(
            "Preamble\n\n# Two\n\n- b\n\n# One\n\na\n\n## Inner\n\n> # Quoted\n\n# Three\n\nc\n"));
        QCOMPARE(tab->textCursor().block().text(), QStringLiteral("One"));
        QCOMPARE(current()->accessibleName(), QStringLiteral("One"));
        button("moveSectionDown")->click();
        QVERIFY(!button("moveSectionDown")->isEnabled());
        QVERIFY(tab->markdown().endsWith(QStringLiteral("# Three\n\nc\n\n# One\n\na\n\n## Inner\n\n> # Quoted\n")));
        button("moveSectionUp")->click();
        button("moveSectionUp")->click();
        QCOMPARE(tab->markdown(), before);
        for (int i = 0; i < 4; ++i)
            tab->undo();
        QCOMPARE(tab->markdown(), before);
        QVERIFY(!tab->document()->isUndoAvailable());
    }

    void contentsPaneKeepsTheCurrentRowWhileTyping()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("doc.md"));
        write(path, "# One\n\nbody\n");
        MainWindow w;
        w.openPath(path);
        w.show();
        w.showPane(2);
        auto *pane = w.findChild<ContentsPane *>();
        currentTab(w)->setTextCursor(currentTab(w)->document()->find(QStringLiteral("body")));
        QTest::qWait(400);
        QTest::keyClicks(currentTab(w), QStringLiteral("x"));
        QTest::qWait(500);
        int selected = 0;
        for (PaneRow *row : pane->findChildren<PaneRow *>())
            selected += row->isVisible() && row->isSelected();
        QCOMPARE(selected, 1);
    }

    void contentsPaneListsHeadingsAndNavigates()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("doc.md"));
        write(path, "# First\n\nbody\n\n## Second\n\nmore\n");

        MainWindow w;
        w.openPath(path);
        w.show();
        w.showPane(2);
        QTest::qWait(400); // 180ms outline rebuild debounce after load

        auto *pane = w.findChild<ContentsPane *>();
        QVERIFY(pane);
        const auto rows = pane->findChildren<PaneRow *>();
        QCOMPARE(rows.size(), 2);

        // Clicking the second row moves the caret to that heading.
        QTest::mouseClick(rows[1], Qt::LeftButton);
        const int pos = currentTab(w)->textCursor().position();
        QVERIFY(pos > 0);
        QCOMPARE(currentTab(w)->textCursor().block().text(), QStringLiteral("Second"));
    }

    void searchPaneFindsAndNavigates()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("doc.md"));
        write(path, "alpha target beta\n\ngamma target delta\n");

        MainWindow w;
        w.openPath(path);
        w.show();
        w.showPane(3);
        QTest::qWait(50);

        auto *pane = w.findChild<SearchPane *>();
        QVERIFY(pane);
        auto *field = fieldWithPlaceholder(pane, QStringLiteral("Find in document"));
        QVERIFY(field);
        field->setText(QStringLiteral("target"));
        QTest::qWait(400); // 180ms debounce

        const auto rows = pane->findChildren<PaneRow *>();
        QCOMPARE(rows.size(), 2);

        // Clicking the second match selects it in the editor.
        QTest::mouseClick(rows[1], Qt::LeftButton);
        const QTextCursor cursor = currentTab(w)->textCursor();
        QVERIFY(cursor.hasSelection());
        QCOMPARE(cursor.selectedText(), QStringLiteral("target"));
        QVERIFY(cursor.selectionStart() > 0);
    }

    void searchFindsTextInTheWorkspace()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkdir(QStringLiteral("deep"));
        write(dir.filePath("a.md"), "Nothing here\n");
        write(dir.filePath("b.md"), "The **heron** one\n\n| x | y |\n|---|---|\n| heron | two |\n\nThe heron one\n");
        write(dir.filePath("deep/c.md"), "A heron\n");
        QSettings().setValue(QStringLiteral("workspace/root"), dir.path());
        MainWindow w;
        w.resize(1280, 820);
        w.show();
        w.openPath(dir.filePath("a.md"));
        w.showPane(3);
        auto *pane = w.findChild<SearchPane *>();
        auto *scope = pane->findChild<Studio::SegmentedControl *>("searchScope");
        QTRY_VERIFY(scope->isVisible());
        const auto visibleRows = [pane] {
            QList<PaneRow *> rows;
            for (PaneRow *row : pane->findChildren<PaneRow *>())
                if (row->isVisible())
                    rows << row;
            return rows;
        };
        const auto summary = [pane] {
            QString text;
            for (auto *label : pane->findChildren<QLabel *>("searchSummary"))
                if (label->isVisible())
                    text = label->text();
            return text;
        };
        auto *field = fieldWithPlaceholder(pane, QStringLiteral("Find in document"));
        QTest::mouseClick(scope, Qt::LeftButton, {}, scope->segment(1).center());
        QCOMPARE(field->lineEdit()->placeholderText(), QStringLiteral("Find in workspace"));
        QVERIFY(!buttonWithText(pane, QStringLiteral("Replace"))->isVisible());
        field->setText(QStringLiteral("heron"));
        QTRY_COMPARE(summary(), QStringLiteral("4 matches in 2 documents"));
        QCOMPARE(visibleRows().size(), 4);

        // The third match of b.md reads like its first: the right one is chosen.
        QTest::mouseClick(visibleRows()[2], Qt::LeftButton);
        QCOMPARE(currentTab(w)->filePath(), dir.filePath("b.md"));
        QTextCursor found = currentTab(w)->textCursor();
        QCOMPARE(found.selectedText(), QStringLiteral("heron"));
        QCOMPARE(found.block(), currentTab(w)->document()->lastBlock());
        QCOMPARE(visibleRows().size(), 4);
        QVERIFY(visibleRows()[2]->isSelected());

        // Unsaved text counts.
        currentTab(w)->moveCursor(QTextCursor::End);
        QTest::keyClicks(currentTab(w), QStringLiteral(" heron"));
        QTRY_COMPARE(summary(), QStringLiteral("5 matches in 2 documents"));
        currentTab(w)->undo();

        // Ctrl+F is about the document again.
        w.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&w));
        QTest::keyClick(&w, Qt::Key_F, Qt::ControlModifier);
        QCOMPARE(scope->current(), 0);
        QVERIFY(field->lineEdit()->hasFocus());
        QTest::keyClick(&w, Qt::Key_H, Qt::ControlModifier);
        QVERIFY(fieldWithPlaceholder(pane, QStringLiteral("Replace with"))->isVisible());
        QSettings().remove(QStringLiteral("workspace/root"));
    }

    void longSearchResultsLoadAsTheyAreScrolled()
    {
        QTemporaryDir dir;
        write(dir.filePath("long.md"), QByteArray("word here\n\n").repeated(400));
        MainWindow w;
        w.resize(1280, 820);
        w.show();
        w.openPath(dir.filePath("long.md"));
        w.showPane(3);
        auto *pane = w.findChild<SearchPane *>();
        fieldWithPlaceholder(pane, QStringLiteral("Find in document"))->setText(QStringLiteral("word"));
        QTRY_VERIFY(!pane->findChildren<PaneRow *>().isEmpty());
        QVERIFY(pane->findChildren<PaneRow *>().size() < 200);
        // Backwards from the start is the last match, which has no row yet.
        const auto buttons = pane->findChildren<QToolButton *>();
        const auto previous = std::find_if(buttons.begin(), buttons.end(), [](QToolButton *button) {
            return button->accessibleName() == QStringLiteral("Previous match");
        });
        (*previous)->click();
        QCOMPARE(pane->findChildren<PaneRow *>().size(), 400);
        PaneRow *last = pane->findChildren<PaneRow *>().last();
        QVERIFY(last->isSelected());
        QTRY_VERIFY(!last->visibleRegion().isEmpty());
    }

    void searchPaneReplaceAllIsOneUndoStep()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("doc.md"));
        write(path, "foo one\n\nfoo two\n");

        MainWindow w;
        w.openPath(path);
        w.show();
        w.showPane(3);
        QTest::qWait(50);

        auto *pane = w.findChild<SearchPane *>();
        auto *field = fieldWithPlaceholder(pane, QStringLiteral("Find in document"));
        field->setText(QStringLiteral("foo"));
        QTest::qWait(400);

        // Reveal the replace region, then fill the replacement field.
        auto *replaceToggle = buttonWithText(pane, QStringLiteral("Replace"));
        QVERIFY(replaceToggle);
        replaceToggle->setChecked(true);
        QTest::qWait(50);
        auto *replaceField = fieldWithPlaceholder(pane, QStringLiteral("Replace with"));
        QVERIFY(replaceField);
        replaceField->setText(QStringLiteral("bar"));

        SecondaryButton *replaceAll = nullptr;
        for (auto *button : pane->findChildren<SecondaryButton *>()) {
            if (button->text() == QStringLiteral("Replace All"))
                replaceAll = button;
        }
        QVERIFY(replaceAll);
        QTest::mouseClick(replaceAll, Qt::LeftButton);
        QTest::qWait(50);

        DocumentTab *tab = currentTab(w);
        QVERIFY(tab->document()->toPlainText().contains(QStringLiteral("bar one")));
        QVERIFY(tab->document()->toPlainText().contains(QStringLiteral("bar two")));
        QVERIFY(!tab->document()->toPlainText().contains(QStringLiteral("foo")));

        // One undo returns the whole document.
        tab->undo();
        QVERIFY(tab->document()->toPlainText().contains(QStringLiteral("foo one")));
        QVERIFY(tab->document()->toPlainText().contains(QStringLiteral("foo two")));
    }

    void documentPaneSetsThisDocumentOnly()
    {
        QTemporaryDir dir;
        write(dir.filePath("a.md"), "One two three.\n");
        write(dir.filePath("b.md"), "Other\n");
        MainWindow w;
        w.openPath(dir.filePath("b.md"));
        w.openPath(dir.filePath("a.md"));
        w.show();
        emit w.findChild<StudioStatusBar *>()->statisticsClicked();
        auto *pane = w.findChild<DocumentPane *>();
        QVERIFY(pane->isVisible());
        QCOMPARE(pane->findChild<IdentityHeader *>()->name(), QStringLiteral("a"));
        QCOMPARE(pane->findChild<QLabel *>("documentWords")->text(), QStringLiteral("3"));
        QCOMPARE(pane->findChild<QLabel *>("documentCharacters")->text(), QStringLiteral("14"));
        auto *reset = pane->findChild<QAbstractButton *>("resetDocument");
        QVERIFY(!reset->isEnabled());

        DocumentTab *tab = currentTab(w);
        auto *size = pane->findChild<Studio::Stepper *>();
        const double initial = tab->preferences().fontSize;
        emit size->valueChanged(20);
        pane->findChild<QAbstractButton *>("documentRemoteImages")->click();
        QCOMPARE(tab->preferences().fontSize, 20.0);
        QVERIFY(tab->preferences().loadRemoteImages);
        QVERIFY2(!tab->isDirty(), "the look isn't part of the file");
        QVERIFY(reset->isEnabled());

        auto *bar = w.findChild<QTabBar *>("documentTabBar");
        bar->setCurrentIndex(1 - bar->currentIndex());
        QCOMPARE(size->value(), qRound(initial));
        QVERIFY(!reset->isEnabled());
        QCOMPARE(pane->findChild<QLabel *>("documentWords")->text(), QStringLiteral("1"));
        bar->setCurrentIndex(1 - bar->currentIndex());
        QCOMPARE(size->value(), 20);
        reset->click();
        QCOMPARE(size->value(), qRound(initial));
        QCOMPARE(tab->preferences().fontSize, initial);
        QVERIFY(!tab->preferences().loadRemoteImages);
        QVERIFY(!reset->isEnabled());
    }

    void renamePopoverNamesProblems()
    {
        QTemporaryDir dir;
        write(dir.filePath("a.b.md"), "![P](a.b_media/p.png)\n");
        QDir(dir.path()).mkdir("a.b_media");
        write(dir.filePath("a.b_media/p.png"), "png");
        write(dir.filePath("taken.md"), "\n");
        MainWindow w;
        w.openPath(dir.filePath("a.b.md"));
        w.show();
        w.showPane(5);
        auto *pane = w.findChild<DocumentPane *>();
        emit pane->renameRequested(pane);
        auto *popover = w.findChild<Studio::RenamePopover *>();
        QVERIFY(popover);
        auto *field = popover->findChild<QLineEdit *>();
        auto *rename = popover->findChild<QAbstractButton *>("renameButton");
        QCOMPARE(field->text(), QStringLiteral("a.b"));
        for (const QString name : {"a.b", "", "taken", ".x", "x/y"}) {
            field->setText(name);
            QVERIFY2(!rename->isEnabled(), qPrintable(name));
        }
        field->setText("v1.2");
        QTest::keyClick(field, Qt::Key_Return);
        QCOMPARE(currentTab(w)->filePath(), dir.filePath("v1.2.md"));
        QVERIFY(currentTab(w)->markdown().contains("(v1.2_media/p.png)"));
        QCOMPARE(pane->findChild<IdentityHeader *>()->name(), QStringLiteral("v1.2"));
    }

    void workspacePaneTreeAndFilter()
    {
        QTemporaryDir dir;
        write(dir.filePath(QStringLiteral("one.md")), "# One\n");
        write(dir.filePath(QStringLiteral("two.md")), "# Two\n");
        QDir().mkpath(dir.filePath(QStringLiteral("sub")));
        write(dir.filePath(QStringLiteral("sub/three.md")), "# Three\n");
        QSettings().setValue(QStringLiteral("workspace/root"), dir.path());

        MainWindow w;
        w.show();
        w.showPane(1);
        QTest::qWait(50);

        auto *pane = w.findChild<WorkspacePane *>();
        QVERIFY(pane);
        auto *tree = pane->findChild<QTreeView *>();
        QVERIFY(tree);
        auto *model = qobject_cast<QFileSystemModel *>(tree->model());
        QVERIFY(model);
        // QFileSystemModel loads on a background thread.
        QTRY_VERIFY_WITH_TIMEOUT(model->rowCount(tree->rootIndex()) >= 2, 5000);

        // One click on a file opens it.
        const QModelIndex one = model->index(dir.filePath(QStringLiteral("one.md")));
        QTRY_VERIFY(!tree->visualRect(one).isEmpty());
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, {}, tree->visualRect(one).center());
        QCOMPARE(currentTab(w)->filePath(), dir.filePath(QStringLiteral("one.md")));

        // The filter switches to a flat result list across subfolders.
        auto *filter = fieldWithPlaceholder(pane, QStringLiteral("Find in workspace…"));
        QVERIFY(filter);
        filter->setText(QStringLiteral("three"));
        QList<PaneRow *> rows;
        const auto shownRows = [&] {
            rows = pane->findChildren<PaneRow *>();
            rows.removeIf([](PaneRow *row) { return !row->isVisible(); });
            return rows.size();
        };
        QTRY_COMPARE(shownRows(), 1);

        // Clicking the result opens the file in a tab.
        QTest::mouseClick(rows[0], Qt::LeftButton);
        QTest::qWait(50);
        QCOMPARE(currentTab(w)->filePath(), dir.filePath(QStringLiteral("sub/three.md")));

        QSettings().remove(QStringLiteral("workspace/root"));
    }

    // AI folders follow their setting; other hidden entries never show.
    void aiFoldersFollowTheirSetting()
    {
        QTemporaryDir dir;
        for (const char *name : {".claude", ".git", "node_modules", "sub"}) {
            QDir(dir.path()).mkdir(QLatin1String(name));
            write(dir.filePath(QLatin1String(name) + QStringLiteral("/note.md")), "note\n");
        }
        write(dir.filePath(QStringLiteral(".note.md")), "note\n");
        QSettings().setValue(QStringLiteral("workspace/root"), dir.path());

        MainWindow w;
        w.resize(1280, 820);
        w.showPane(1);
        w.show();
        auto *pane = w.findChild<WorkspacePane *>();
        auto *tree = w.findChild<WorkspaceTree *>();
        auto *model = qobject_cast<QFileSystemModel *>(tree->model());
        const auto shown = [&](const char *name) {
            const QModelIndex index = model->index(dir.filePath(QLatin1String(name)));
            return index.isValid() && !tree->visualRect(index).isEmpty();
        };
        auto *filter = fieldWithPlaceholder(pane, QStringLiteral("Find in workspace…"));
        const auto found = [&] {
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            const auto rows = pane->findChildren<PaneRow *>();
            return int(std::count_if(rows.begin(), rows.end(), [](PaneRow *row) { return row->isVisible(); }));
        };

        QTRY_VERIFY(shown("sub") && shown(".claude"));
        QVERIFY(!shown(".git") && !shown(".note.md"));
        filter->setText(QStringLiteral("note"));
        QTRY_COMPARE(found(), 2);
        filter->clear();

        AppPreferences::aiFoldersInWorkspace.set(false);
        pane->applyHiddenFiles();
        QTRY_VERIFY(shown("sub") && !shown(".claude"));
        filter->setText(QStringLiteral("note"));
        QTRY_COMPARE(found(), 1);
        filter->clear();

        AppPreferences::aiFoldersInWorkspace.set(true);
        pane->applyHiddenFiles();
        QTRY_VERIFY(shown("sub") && shown(".claude"));
        QVERIFY(!shown(".git") && !shown(".note.md"));
        QSettings().remove(QStringLiteral("workspace/root"));
    }

    // Files change on disk, and the open document goes along.
    void workspaceFileCommands()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkdir(QStringLiteral("sub"));
        write(dir.filePath("one.md"), "# First one\n");
        write(dir.filePath("two.md"), "two\n");
        QSettings().setValue(QStringLiteral("workspace/root"), dir.path());
        MainWindow w;
        w.resize(1280, 820);
        w.showPane(1);
        w.show();
        auto *pane = w.findChild<WorkspacePane *>();
        auto *tree = w.findChild<WorkspaceTree *>();
        auto *model = qobject_cast<QFileSystemModel *>(tree->model());
        const auto at = [&](const QString &name) { return model->index(dir.filePath(name)); };
        const auto shown = [&](const QString &name) { return at(name).isValid() && !tree->visualRect(at(name)).isEmpty(); };
        const auto type = [&](const QString &name) {
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            auto *field = tree->findChild<QLineEdit *>(QStringLiteral("treeRename"));
            QVERIFY(field);
            field->setText(name);
            QTest::keyClick(field, Qt::Key_Return);
        };
        QTRY_VERIFY(shown("one.md") && shown("two.md") && shown("sub"));

        // F2, with the document open.
        w.openPath(dir.filePath("one.md"));
        tree->setFocus();
        tree->setCurrentIndex(at("one.md"));
        QTest::keyClick(tree, Qt::Key_F2);
        QVERIFY(tree->isRenaming());
        QTest::keyClick(tree->findChild<QLineEdit *>("treeRename"), Qt::Key_Escape);
        QVERIFY(!tree->isRenaming());
        QCOMPARE(tree->currentIndex(), at("one.md"));
        QTest::keyClick(tree, Qt::Key_F2);
        type(QStringLiteral("first.md"));
        QVERIFY(QFile::exists(dir.filePath("first.md")) && !QFile::exists(dir.filePath("one.md")));
        QCOMPARE(currentTab(w)->filePath(), dir.filePath("first.md"));

        // Into a folder, which is then renamed itself.
        emit tree->moveRequested({dir.filePath("first.md")}, dir.filePath("sub"));
        QCOMPARE(currentTab(w)->filePath(), dir.filePath("sub/first.md"));
        QTRY_VERIFY(shown("sub/first.md"));
        pane->beginRename(dir.filePath("sub"));
        type(QStringLiteral("notes"));
        QCOMPARE(currentTab(w)->filePath(), dir.filePath("notes/first.md"));

        // A new document in it opens with its name ready to be typed.
        emit pane->newDocumentRequested(dir.filePath("notes"));
        QTRY_VERIFY(tree->isRenaming());
        QCOMPARE(QFileInfo(currentTab(w)->filePath()).absolutePath(), dir.filePath("notes"));
        type(QStringLiteral("idea.md"));
        QCOMPARE(currentTab(w)->filePath(), dir.filePath("notes/idea.md"));

        emit pane->copyLinkRequested(dir.filePath("notes/first.md"));
        QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("[First one](first.md)"));

        emit pane->duplicateRequested(dir.filePath("two.md"));
        QTRY_COMPARE(QDir(dir.path()).entryList({"two*.md"}).size(), 2);

        // Documents dropped from elsewhere are copied.
        QTemporaryDir other;
        write(other.filePath("guest.md"), "guest\n");
        emit tree->importRequested({other.filePath("guest.md")}, dir.path());
        QVERIFY(QFile::exists(other.filePath("guest.md")));
        QCOMPARE(currentTab(w)->filePath(), dir.filePath("guest.md"));
        QSettings().remove(QStringLiteral("workspace/root"));
    }

    // Unsaved changes are asked about once, and then nothing asks to save.
    void trashingAnOpenDocument()
    {
        // The trash has to be on the same disk.
        QTemporaryDir dir(QDir::currentPath() + QStringLiteral("/trash-XXXXXX"));
        const QString path = dir.filePath("gone.md");
        write(path, "gone\n");
        QSettings().setValue(QStringLiteral("workspace/root"), dir.path());
        MainWindow w;
        w.resize(1280, 820);
        w.showPane(1);
        w.show();
        w.openPath(path);
        currentTab(w)->textCursor().insertText(QStringLiteral("more "));
        QVERIFY(currentTab(w)->isDirty());

        auto *pane = w.findChild<WorkspacePane *>();
        const auto answer = [](bool yes, int *asked) {
            QTimer::singleShot(0, qApp, [yes, asked] {
                for (QWidget *widget : QApplication::topLevelWidgets()) {
                    auto *box = qobject_cast<QMessageBox *>(widget);
                    if (!box || !box->isVisible())
                        continue;
                    ++*asked;
                    for (QAbstractButton *button : box->buttons())
                        if ((box->buttonRole(button) == QMessageBox::RejectRole) != yes)
                            button->click();
                }
            });
        };
        int asked = 0;
        answer(false, &asked);
        emit pane->trashRequested(path);
        QTRY_COMPARE(asked, 1);
        QVERIFY(QFile::exists(path));
        QCOMPARE(currentTab(w)->filePath(), path);

        answer(true, &asked);
        emit pane->trashRequested(path);
        QTRY_VERIFY(!QFile::exists(path));
        QTRY_VERIFY(currentTab(w)->filePath().isEmpty());
        QCOMPARE(asked, 2);
        QSettings().remove(QStringLiteral("workspace/root"));
    }

    // A folder that is gone says so, and is only forgotten on request.
    void missingWorkspaceFolder()
    {
        QTemporaryDir dir;
        const QString root = dir.filePath("work");
        QDir().mkdir(root);
        QSettings().setValue(QStringLiteral("workspace/root"), root);
        MainWindow w;
        w.showPane(1);
        w.show();
        auto *pane = w.findChild<WorkspacePane *>();
        auto *tree = pane->findChild<WorkspaceTree *>();
        const auto issue = [&] {
            auto *title = pane->findChild<QWidget *>(QStringLiteral("workspaceIssue"));
            return title && title->isVisible();
        };
        // Empty, which it says without taking the tree away.
        QTRY_VERIFY(tree->isVisible());
        const auto notes = pane->findChildren<EmptyNote *>();
        QTRY_VERIFY(std::any_of(notes.begin(), notes.end(), [](EmptyNote *note) { return note->isVisible(); }));
        write(root + "/a.md", "a\n");
        QTRY_VERIFY(std::none_of(notes.begin(), notes.end(), [](EmptyNote *note) { return note->isVisible(); }));

        QVERIFY(QDir().rename(root, dir.filePath("elsewhere")));
        pane->checkFolder();
        QVERIFY(issue() && !tree->isVisible());
        QVERIFY(QDir().rename(dir.filePath("elsewhere"), root));
        pane->checkFolder();
        QVERIFY(!issue());
        QTRY_VERIFY(tree->isVisible());

        QDir(root).removeRecursively();
        MainWindow later;
        later.showPane(1);
        later.show();
        pane = later.findChild<WorkspacePane *>();
        QVERIFY(issue());
        QCOMPARE(QSettings().value(QStringLiteral("workspace/root")).toString(), root);
        for (auto *button : pane->findChildren<QAbstractButton *>())
            if (button->text() == QStringLiteral("Close Workspace"))
                button->click();
        QVERIFY(!issue());
        QVERIFY(QSettings().value(QStringLiteral("workspace/root")).toString().isEmpty());
        QVERIFY(!QSettings().value(QStringLiteral("workspace/saved")).toStringList().contains(root));
    }

    void quickOpenFindsDocuments()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkdir(QStringLiteral("deep"));
        write(dir.filePath("alpha.md"), "a\n");
        write(dir.filePath("deep/alpine.md"), "b\n");
        write(dir.filePath("beta.md"), "c\n");
        QSettings().setValue(QStringLiteral("workspace/root"), dir.path());
        MainWindow w;
        w.resize(1280, 820);
        w.show();
        w.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&w));
        QTest::keyClick(&w, Qt::Key_O, Qt::ControlModifier | Qt::ShiftModifier);
        QPointer<QuickOpen> quick = w.findChild<QuickOpen *>();
        QVERIFY(quick);
        auto *list = quick->findChild<QListWidget *>();
        QTRY_COMPARE(list->count() >= 3, true);
        auto *field = quick->findChild<QLineEdit *>();
        QVERIFY(field->hasFocus());
        field->setText(QStringLiteral("alp"));
        QCOMPARE(list->count(), 2);
        field->setText(QStringLiteral("zzz"));
        QCOMPARE(list->count(), 0);
        QVERIFY(quick->findChild<QLabel *>("quickOpenMessage")->isVisible());
        field->setText(QStringLiteral("alp"));
        QTest::keyClick(field, Qt::Key_Down);
        const QString second = list->item(1)->data(Qt::UserRole).toString();
        QTest::keyClick(field, Qt::Key_Return);
        QCOMPARE(currentTab(w)->filePath(), second);
        QTRY_VERIFY(!quick);
        QTRY_VERIFY(currentTab(w)->hasFocus());

        w.showQuickOpen();
        quick = w.findChild<QuickOpen *>();
        QTest::keyClick(quick->findChild<QLineEdit *>(), Qt::Key_Escape);
        QTRY_VERIFY(!quick);
        QCOMPARE(currentTab(w)->filePath(), second);
        QSettings().remove(QStringLiteral("workspace/root"));
    }

    void linksLeadToDocuments()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkdir(QStringLiteral("sub"));
        const QString start = dir.filePath("start.md");
        write(start, "Go [there](sub/other.md#part-two), [down](#last-part) or [gone](sub/new%20one.md).\n\n## Last part\n\nEnd\n");
        write(dir.filePath("sub/other.md"), "# Part one\n\ntext\n\n# Part two\n\ntext\n");
        MainWindow w;
        w.resize(1280, 820);
        w.show();
        w.openPath(start);
        DocumentTab *tab = currentTab(w);
        const auto at = [tab](const QString &text) {
            const QTextCursor found = tab->document()->find(text);
            QTextCursor middle(tab->document());
            middle.setPosition((found.selectionStart() + found.selectionEnd()) / 2);
            return tab->cursorRect(middle).center();
        };
        QTRY_COMPARE(tab->linkAt(at("there")), QStringLiteral("sub/other.md#part-two"));
        QVERIFY(tab->linkAt(at("Go")).isEmpty());
        QVERIFY(tab->linkAt(QPoint(tab->viewport()->width() / 2, tab->viewport()->height() - 5)).isEmpty());

        // Without Ctrl, a click places the caret as always.
        QTest::mouseClick(tab->viewport(), Qt::LeftButton, {}, at("down"));
        QCOMPARE(tab->textCursor().blockNumber(), 0);
        QTest::mouseClick(tab->viewport(), Qt::LeftButton, Qt::ControlModifier, at("down"));
        QCOMPARE(tab->textCursor().block().text(), QStringLiteral("Last part"));

        QTest::mouseClick(tab->viewport(), Qt::LeftButton, Qt::ControlModifier, at("there"));
        QCOMPARE(currentTab(w)->filePath(), dir.filePath("sub/other.md"));
        QCOMPARE(currentTab(w)->textCursor().block().text(), QStringLiteral("Part two"));

        // A document that isn't there can be made.
        w.openPath(start);
        tab = currentTab(w);
        emit tab->linkActivated(QStringLiteral("sub/new%20one.md"));
        auto *box = w.findChild<QMessageBox *>();
        QVERIFY(box);
        for (QAbstractButton *button : box->buttons())
            if (box->buttonRole(button) == QMessageBox::AcceptRole)
                button->click();
        QCOMPARE(currentTab(w)->filePath(), dir.filePath("sub/new one.md"));
        QVERIFY(QFile::exists(dir.filePath("sub/new one.md")));
    }

    // The arrow and the rest of a folder's row both open and close it.
    void folderRowsToggle()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkdir(QStringLiteral("sub"));
        write(dir.filePath(QStringLiteral("sub/three.md")), "three\n");
        write(dir.filePath(QStringLiteral("one.md")), "one\n");
        QSettings().setValue(QStringLiteral("workspace/root"), dir.path());
        MainWindow w;
        w.resize(1280, 820);
        w.showPane(1);
        w.show();
        auto *tree = w.findChild<WorkspaceTree *>();
        QVERIFY(tree);
        auto *model = qobject_cast<QFileSystemModel *>(tree->model());
        const QModelIndex sub = model->index(dir.filePath(QStringLiteral("sub")));
        const QModelIndex one = model->index(dir.filePath(QStringLiteral("one.md")));
        QTRY_VERIFY(!tree->visualRect(sub).isEmpty() && !tree->visualRect(one).isEmpty());

        const auto parts = tree->partsOf(sub);
        for (const QPoint &at : {parts.arrow.center(), parts.icon.center(), parts.text.center()}) {
            QTest::mouseClick(tree->viewport(), Qt::LeftButton, {}, at);
            QVERIFY(tree->isExpanded(sub));
            QTest::mouseClick(tree->viewport(), Qt::LeftButton, {}, at);
            QVERIFY(!tree->isExpanded(sub));
        }

        // The arrow is really there, and differs between the two states.
        const auto arrow = [&] {
            return tree->viewport()->grab(tree->partsOf(sub).arrow).toImage();
        };
        const QImage closed = arrow();
        tree->expand(sub);
        const QImage opened = arrow();
        QImage blank(closed.size(), closed.format());
        blank.fill(closed.pixelColor(0, 0));
        QVERIFY(closed != blank);
        QVERIFY(opened != blank);
        QVERIFY(opened != closed);
    }

    // The open document has one wash of one color, and nothing beside it.
    void openDocumentWash()
    {
        QTemporaryDir dir;
        QDir(dir.path()).mkdir(QStringLiteral("sub"));
        const QString nested = dir.filePath(QStringLiteral("sub/three.md"));
        write(nested, "three\n");
        QSettings().setValue(QStringLiteral("workspace/root"), dir.path());
        MainWindow w;
        w.resize(1280, 820);
        w.showPane(1);
        w.show();
        w.openPath(nested);
        auto *tree = w.findChild<WorkspaceTree *>();
        auto *model = qobject_cast<QFileSystemModel *>(tree->model());
        const QModelIndex index = model->index(nested);
        QTRY_VERIFY(!tree->visualRect(index).isEmpty()); // revealed in its folder

        const auto parts = tree->partsOf(index);
        const QImage row = tree->viewport()->grab().toImage();
        const int y = parts.wash.top() + 3; // above the icon and the name
        const QColor panel = row.pixelColor(0, y);
        const QColor wash = row.pixelColor(parts.wash.center().x(), y);
        QVERIFY(wash != panel);
        for (int x = 0; x < row.width(); ++x) {
            const bool inside = x >= parts.wash.left() && x <= parts.wash.right();
            if (qAbs(x - parts.wash.left()) < 4 || qAbs(x - parts.wash.right()) < 4)
                continue; // rounded corners
            if (qAbs(x - (parts.arrow.center().x() - tree->indentation())) < 2)
                continue; // the line down from the folder
            QCOMPARE(row.pixelColor(x, y), inside ? wash : panel);
        }
    }

    // Hovering a row reveals its button without moving anything.
    void rowHoverKeepsGeometry()
    {
        for (const bool subtitle : {false, true}) {
            PaneRow row;
            row.setLeadingIcon(QStringLiteral("folder"), Qt::black);
            row.setTitle(QStringLiteral("A name long enough to be cut off in the row"));
            if (subtitle)
                row.setSubtitle(QStringLiteral("/some/folder"));
            row.setTrailingIcon(QStringLiteral("close"), QStringLiteral("Remove"));
            row.resize(240, row.sizeHint().height());
            row.show();
            const QSize hint = row.sizeHint();
            const QRect title = row.titleLabel()->geometry();
            const QString text = row.titleLabel()->text();
            QVERIFY(!row.trailingButton()->isVisible());

            QEnterEvent enter(QPointF(5, 5), QPointF(5, 5), QPointF(5, 5));
            QApplication::sendEvent(&row, &enter);
            QTest::qWait(20);
            QVERIFY(row.trailingButton()->isVisible());
            QCOMPARE(row.sizeHint(), hint);
            QCOMPARE(row.titleLabel()->geometry(), title);
            QCOMPARE(row.titleLabel()->text(), text);
            const QRect button = row.trailingButton()->geometry();
            QVERIFY(qAbs(button.top() - (row.height() - 1 - button.bottom())) <= 1);
            QVERIFY(button.left() > title.right());
        }
    }

private:
    QTemporaryDir m_settingsDir;
};

QTEST_MAIN(PaneTest)
#include "PaneTest.moc"
