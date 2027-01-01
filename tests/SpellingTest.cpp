#include "AppPreferences.h"
#include "DocumentTab.h"
#include "MainWindow.h"
#include "SpellChecker.h"
#include "markdown/DocumentLayout.h"
#include "storage/Storage.h"

#include <QLabel>
#include <QMenu>
#include <QTemporaryDir>
#include <QTest>
#include <QTextBlock>

// Spelling in the page: which words are checked, how they are marked, and
// what the context menu does about them.
class SpellingTest : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;

    void write(const QString &name, const QByteArray &bytes) const
    {
        QFile file(m_dir->filePath(name));
        QVERIFY(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size());
    }

    std::unique_ptr<DocumentTab> open(const QString &markdown) const
    {
        write(QStringLiteral("doc.md"), markdown.toUtf8());
        auto tab = std::make_unique<DocumentTab>();
        tab->resize(800, 600);
        QString error;
        if (!tab->load(m_dir->filePath(QStringLiteral("doc.md")), &error))
            qFatal("%s", qPrintable(error));
        tab->show();
        QCoreApplication::processEvents();
        return tab;
    }

    static QStringList marked(const DocumentTab &tab)
    {
        QStringList out;
        for (QTextBlock block = tab.document()->begin(); block.isValid(); block = block.next())
            for (const auto &word : tab.misspelled(block))
                out << block.text().mid(word.start, word.length);
        return out;
    }

    static int redAdded(const QImage &withSpelling, const QImage &withoutSpelling)
    {
        if (withSpelling.size() != withoutSpelling.size())
            return -1;
        const auto red = [](QColor color) {
            return color.red() > 170 && color.green() < 110 && color.blue() < 110;
        };
        int count = 0;
        for (int y = 0; y < withSpelling.height(); ++y)
            for (int x = 0; x < withSpelling.width(); ++x)
                count += red(withSpelling.pixelColor(x, y)) && !red(withoutSpelling.pixelColor(x, y));
        return count;
    }

private slots:
    void init()
    {
        m_dir = std::make_unique<QTemporaryDir>();
        storage::setRoot(m_dir->filePath(QStringLiteral("data")));
        AppPreferences::checkSpelling.set(true);
        write(QStringLiteral("en_GB.aff"), "SET UTF-8\n");
        write(QStringLiteral("en_GB.dic"), "one\ntwo\nthe\ndon't\nword\nwords\nand\n");
        SpellChecker::instance()->setSources(QStringLiteral(FAKE_HUNSPELL), {m_dir->path()}, {QStringLiteral("en-US")});
    }

    void wordsThatAreChecked_data()
    {
        QTest::addColumn<QString>("markdown");
        QTest::addColumn<QStringList>("wrong");
        QTest::newRow("plain") << "One wrod and two\n" << QStringList{"wrod"};
        QTest::newRow("styled") << "**wrod** *the* [lnk](https://exmple.com)\n" << QStringList{"wrod", "lnk"};
        QTest::newRow("split style") << "wr**od** two\n" << QStringList{"wrod"};
        QTest::newRow("apostrophes") << "don't don’t dont\n" << QStringList{"dont"};
        QTest::newRow("code") << "`wrod` two\n\n```\nwrod\n```\n" << QStringList{};
        QTest::newRow("addresses") << "https://wrod.example/abc me@wrod.org wrod.txt /usr/shre #tagg\n" << QStringList{};
        QTest::newRow("not words") << "NASA 3rd iPhone x86 —\n" << QStringList{};
        QTest::newRow("other script") << "слово one كلمة\n" << QStringList{};
        QTest::newRow("table") << "| one | wrod |\n| --- | --- |\n| twoo | two |\n" << QStringList{"wrod", "twoo"};
        QTest::newRow("html") << "<div>wrod</div>\n" << QStringList{};
    }

    void wordsThatAreChecked()
    {
        QFETCH(QString, markdown);
        const auto tab = open(markdown);
        QTEST(marked(*tab), "wrong");
        QCOMPARE(tab->markdown(), markdown);
        QVERIFY(!tab->isDirty());
    }

    void wrongWordsAreUnderlined()
    {
        const auto tab = open(QStringLiteral("one two wrod\n"));
        const QImage enabled = tab->viewport()->grab().toImage();
        AppPreferences::checkSpelling.set(false);
        tab->applySpelling();
        const QImage disabled = tab->viewport()->grab().toImage();
        QVERIFY(redAdded(enabled, disabled) > 5);
        AppPreferences::checkSpelling.set(true);
        tab->applySpelling();
        QVERIFY(redAdded(tab->viewport()->grab().toImage(), disabled) > 5);
        tab->toggleSourceMode();
        const QImage sourceEnabled = tab->viewport()->grab().toImage();
        AppPreferences::checkSpelling.set(false);
        tab->applySpelling();
        const QImage sourceDisabled = tab->viewport()->grab().toImage();
        QCOMPARE(redAdded(sourceEnabled, sourceDisabled), 0);
    }

    void theWordBeingTypedIsLeftAlone()
    {
        const auto tab = open(QStringLiteral("one \n"));
        tab->activateWindow();
        tab->setFocus();
        tab->moveCursor(QTextCursor::End);
        QTest::keyClicks(tab.get(), QStringLiteral(" wro"));
        QCOMPARE(marked(*tab), QStringList());
        QTest::keyClicks(tab.get(), QStringLiteral("d "));
        QCOMPARE(marked(*tab), QStringList{QStringLiteral("wrod")});
        QTest::keyClicks(tab.get(), QStringLiteral("xyz"));
        QCOMPARE(marked(*tab), QStringList{QStringLiteral("wrod")});
        QTest::keyClick(tab.get(), Qt::Key_Left);
        QTest::keyClick(tab.get(), Qt::Key_Right);
        QCOMPARE(marked(*tab), (QStringList{QStringLiteral("wrod"), QStringLiteral("xyz")}));
    }

    void suggestionsReplaceTheWord()
    {
        const auto tab = open(QStringLiteral("One **wrod** two\n"));
        QMenu menu;
        tab->fillSpellingMenu(&menu, tab->document()->toPlainText().indexOf(QLatin1String("rod")));
        QVERIFY(menu.actions().size() >= 4);
        QCOMPARE(menu.actions().first()->text(), QStringLiteral("word"));
        menu.actions().first()->trigger();
        QCOMPARE(tab->markdown(), QStringLiteral("One **word** two\n"));
        tab->undo();
        QCOMPARE(tab->markdown(), QStringLiteral("One **wrod** two\n"));

        QMenu none;
        tab->fillSpellingMenu(&none, 1);
        QVERIFY(none.isEmpty());
    }

    void wordsAreIgnoredAndLearned()
    {
        const auto tab = open(QStringLiteral("Zorb qux Zorb's\n"));
        auto *checker = SpellChecker::instance();
        QCOMPARE(marked(*tab).size(), 3);
        checker->ignore(QStringLiteral("qux"));
        checker->learn(QStringLiteral("Zorb"));
        QCOMPARE(marked(*tab), QStringList());
        checker->setSources(QStringLiteral(FAKE_HUNSPELL), {m_dir->path()}, {QStringLiteral("en")}); // as after a restart
        QCOMPARE(marked(*tab), QStringList{QStringLiteral("qux")});

        QMenu menu;
        tab->fillSpellingMenu(&menu, 1);
        QCOMPARE(menu.actions().size(), 1);
        menu.actions().first()->trigger();
        QVERIFY(!checker->isLearned(QStringLiteral("Zorb")));
    }

    void whatIsMissingIsExplained()
    {
        auto *checker = SpellChecker::instance();
        MainWindow window;
        const auto *note = window.findChild<QLabel *>(QStringLiteral("spellingProblem"));
        QVERIFY(note && note->isHidden());
        checker->setSources(QStringLiteral(FAKE_HUNSPELL), {m_dir->path()}, {QStringLiteral("fr-FR")});
        QVERIFY(!checker->isReady());
        QVERIFY(note->text().contains(QStringLiteral("French")));
        QVERIFY(!note->isHidden());
        checker->setSources(m_dir->filePath(QStringLiteral("none.so")), {m_dir->path()}, {QStringLiteral("en-US")});
        QVERIFY(note->text().contains(QStringLiteral("Hunspell isn't installed")));
        AppPreferences::checkSpelling.set(false);
        checker->reload();
        QVERIFY(note->isHidden());
        QCOMPARE(marked(*open(QStringLiteral("wrod\n"))), QStringList());
    }
};

QTEST_MAIN(SpellingTest)
#include "SpellingTest.moc"
