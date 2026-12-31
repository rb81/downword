#include "DocumentTab.h"
#include "MainWindow.h"
#include "markdown/DocumentRenderer.h"
#include "markdown/Model.h"
#include "markdown/Parser.h"
#include "markdown/Serializer.h"
#include "studio/EditorSurface.h"

#include <QFile>
#include <QSettings>
#include <QStackedWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTextCursor>
#include <QTextEdit>
#include <QToolButton>

// Source mode gate (F1). Ports the macOS isSourceMode semantics
// (AppDocumentController.toggleSourceMode: serialize on entry, re-parse on
// leave, session-only flag) within the Qt two-document design; save in
// source mode writes the raw text exactly as typed.
class SourceModeTest : public QObject
{
    Q_OBJECT

    static QString canonical(const QString &source)
    {
        QTextDocument doc;
        md::renderToDocument(md::parseDocument(source), &doc,
                             md::RenderStyle::system());
        return md::serializeDocument(md::documentToModel(&doc));
    }

    static void write(const QString &path, const QByteArray &data)
    {
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly))
            qFatal("cannot write test file");
        f.write(data);
    }

    static QByteArray readFile(const QString &path)
    {
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly))
            qFatal("cannot read test file");
        return f.readAll();
    }

    static void replaceAll(QTextEdit &edit, const QString &text)
    {
        QTextCursor c = edit.textCursor();
        c.select(QTextCursor::Document);
        c.insertText(text);
    }

    static DocumentTab *currentTab(MainWindow &w)
    {
        auto *stack = w.findChild<QStackedWidget *>(QStringLiteral("editorStack"));
        auto *surface = stack ? qobject_cast<EditorSurface *>(stack->currentWidget()) : nullptr;
        return surface ? qobject_cast<DocumentTab *>(surface->editor()) : nullptr;
    }

    static QToolButton *buttonWithText(QWidget *root, const QString &text)
    {
        for (auto *button : root->findChildren<QToolButton *>()) {
            if (button->text() == text)
                return button;
        }
        return nullptr;
    }

    static QToolButton *buttonWithTooltip(QWidget *root, const QString &tooltip)
    {
        for (auto *button : root->findChildren<QToolButton *>()) {
            if (button->toolTip() == tooltip)
                return button;
        }
        return nullptr;
    }

private slots:
    void initTestCase()
    {
        QCoreApplication::setOrganizationName(QStringLiteral("downword-test"));
        QCoreApplication::setApplicationName(QStringLiteral("sourcemode-test"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                           m_settingsDir.filePath(QStringLiteral("settings")));
    }

    void toggleShowsCanonicalMarkdown()
    {
        DocumentTab tab;
        const QString source = QStringLiteral(
            "# Title\n\n- one\n- two\n\n> quote\n\n```\ncode\n```\n\n"
            "| a | b |\n| --- | --- |\n| 1 | 2 |\n");
        md::renderToDocument(md::parseDocument(source), tab.document(),
                             md::RenderStyle::system());
        tab.document()->setModified(false);

        tab.toggleSourceMode();
        QVERIFY(tab.isSourceMode());
        QCOMPARE(tab.toPlainText(), canonical(source));

        tab.toggleSourceMode();
        QVERIFY(!tab.isSourceMode());
        QCOMPARE(md::serializeDocument(md::documentToModel(tab.document())),
                 canonical(source));
    }

    void roundTripByteExact()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("doc.md"));
        const QByteArray bytes = canonical(QStringLiteral(
            "# T\n\npara *em* and **strong**\n\n- a\n- b\n\n"
            "| x | y |\n| --- | --- |\n| 1 | 2 |\n")).toUtf8();
        write(path, bytes);

        DocumentTab tab;
        QVERIFY(tab.load(path, nullptr));
        tab.toggleSourceMode();
        QCOMPARE(tab.toPlainText().toUtf8(), bytes);
        tab.toggleSourceMode();
        QVERIFY(tab.save(nullptr));
        QCOMPARE(readFile(path), bytes);
    }

    void sourceSaveWritesAsTyped()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("typed.md"));
        DocumentTab tab;
        tab.toggleSourceMode();
        // Deliberately non-canonical: setext heading, ")" ordered marker,
        // runs of spaces. Save must not normalize any of it.
        const QString typed = QStringLiteral(
            "Title\n=====\n\n1) one\n1) two\n\nweird   spacing\n");
        replaceAll(tab, typed);
        QVERIFY(tab.saveAs(path, nullptr));
        QCOMPARE(readFile(path), typed.toUtf8());
    }

    void sourceEditsRenderOnToggleBack()
    {
        DocumentTab tab;
        tab.toggleSourceMode();
        replaceAll(tab, QStringLiteral("# Hello\n\nworld\n"));
        tab.toggleSourceMode();
        QVERIFY(!tab.isSourceMode());

        const md::Document model = md::documentToModel(tab.document());
        QCOMPARE(model.blocks.size(), size_t(2));
        QCOMPARE(model.blocks[0].kind, md::Block::Heading);
        QCOMPARE(model.blocks[0].level, 1);
        QCOMPARE(model.blocks[1].kind, md::Block::Paragraph);
        QCOMPARE(md::serializeDocument(model), QStringLiteral("# Hello\n\nworld\n"));
    }

    void dirtyTrackingSurvivesToggles()
    {
        DocumentTab tab;
        tab.document()->setModified(false);
        tab.toggleSourceMode();
        QVERIFY(!tab.isDirty());
        tab.toggleSourceMode();
        QVERIFY(!tab.isDirty());

        tab.toggleSourceMode();
        QTest::keyClick(&tab, Qt::Key_X);
        QVERIFY(tab.isDirty());
        tab.toggleSourceMode();
        QVERIFY(tab.isDirty());
    }

    void sourceModeBehavesLikePlainEditor()
    {
        DocumentTab tab;
        md::renderToDocument(md::parseDocument(QStringLiteral("- item\n")),
                             tab.document(), md::RenderStyle::system());
        tab.document()->setModified(false);

        // Positive control: in rendered mode Enter continues the list.
        QTextCursor c = tab.textCursor();
        c.movePosition(QTextCursor::End);
        tab.setTextCursor(c);
        QTest::keyClick(&tab, Qt::Key_Return);
        QTest::keyClick(&tab, Qt::Key_X);
        QVERIFY(md::serializeDocument(md::documentToModel(tab.document()))
                    .contains(QStringLiteral("- x")));

        // Source mode: the same keys must behave exactly like a plain
        // QTextEdit — no list continuation, no Markdown clipboard.
        DocumentTab source2;
        md::renderToDocument(md::parseDocument(QStringLiteral("- item\n")),
                             source2.document(), md::RenderStyle::system());
        source2.toggleSourceMode();
        QTextEdit plain;
        plain.setPlainText(source2.toPlainText());

        for (QTextEdit *edit : {static_cast<QTextEdit *>(&source2), &plain}) {
            QTextCursor cur = edit->textCursor();
            cur.movePosition(QTextCursor::End);
            edit->setTextCursor(cur);
            QTest::keyClick(edit, Qt::Key_Return);
            QTest::keyClick(edit, Qt::Key_X);
        }
        QCOMPARE(source2.toPlainText(), plain.toPlainText());
        QVERIFY(!source2.toPlainText().contains(QStringLiteral("- x")));
    }

    void undoInSourceModeKeepsModeAndText()
    {
        DocumentTab tab;
        tab.toggleSourceMode();
        replaceAll(tab, QStringLiteral("abc\n"));
        QTest::keyClick(&tab, Qt::Key_Z, Qt::ControlModifier);
        QVERIFY(tab.isSourceMode());
        QCOMPARE(tab.toPlainText(), QString());
        QVERIFY(!tab.isDirty());
    }

    void loadLeavesSourceMode()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("file.md"));
        write(path, "# File\n");

        DocumentTab tab;
        tab.toggleSourceMode();
        replaceAll(tab, QStringLiteral("draft text\n"));
        QVERIFY(tab.load(path, nullptr));
        QVERIFY(!tab.isSourceMode());
        QCOMPARE(md::serializeDocument(md::documentToModel(tab.document())),
                 QStringLiteral("# File\n"));
    }

    void statusBarToggleDrivesChrome()
    {
        MainWindow w;
        DocumentTab *tab = currentTab(w);
        QVERIFY(tab);
        QToolButton *toggle = buttonWithText(&w, QStringLiteral("Markdown"));
        QVERIFY(toggle);
        QToolButton *bold = buttonWithTooltip(&w, QStringLiteral("Bold"));
        QVERIFY(bold);
        QVERIFY(bold->isEnabled());

        QTest::mouseClick(toggle, Qt::LeftButton);
        QVERIFY(tab->isSourceMode());
        QVERIFY(buttonWithText(&w, QStringLiteral("Document")));
        QVERIFY(!bold->isEnabled());

        QTest::mouseClick(buttonWithText(&w, QStringLiteral("Document")),
                          Qt::LeftButton);
        QVERIFY(!tab->isSourceMode());
        QVERIFY(buttonWithText(&w, QStringLiteral("Markdown")));
        QVERIFY(bold->isEnabled());
    }

    void modeSwitchKeepsZoomInHiddenWindow()
    {
        MainWindow w;
        DocumentTab *tab = currentTab(w);
        tab->setFocusMode(true);
        QCOMPARE(tab->zoom(), 1.0);
        tab->toggleSourceMode();
        tab->toggleSourceMode();
        QCOMPARE(tab->zoom(), 1.0);
    }

private:
    QTemporaryDir m_settingsDir;
};

QTEST_MAIN(SourceModeTest)
#include "SourceModeTest.moc"
