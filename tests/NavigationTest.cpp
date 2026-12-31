#include "RecentsStore.h"
#include "markdown/DocumentRenderer.h"
#include "markdown/Navigation.h"
#include "markdown/Parser.h"

#include <QSettings>
#include <QTemporaryDir>
#include <QTest>
#include <QTextCursor>
#include <QTextDocument>

using namespace md;

namespace {

void render(const QString &source, QTextDocument *doc)
{
    renderToDocument(parseDocument(source), doc, RenderStyle::system());
}

// Selected text uses U+2029 between blocks; normalize to '\n' so
// expectations can be written the way the macOS tests write them.
QString selectedText(QTextDocument *doc, int from, int to)
{
    QTextCursor cursor(doc);
    cursor.setPosition(from);
    cursor.setPosition(to, QTextCursor::KeepAnchor);
    QString text = cursor.selectedText();
    text.replace(QChar(0x2029), QLatin1Char('\n'));
    return text;
}

} // namespace

class NavigationTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QCoreApplication::setOrganizationName(QStringLiteral("downword-test"));
        QCoreApplication::setApplicationName(QStringLiteral("navigation-test"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                           m_settingsDir.filePath(QStringLiteral("settings")));
    }

    // Port of testOutlineExtractsHeadingHierarchyAndSectionRanges.
    void outlineHierarchyAndSectionRanges()
    {
        QTextDocument doc;
        render(QStringLiteral("# Chapter\nIntro\n### Detail\nBody\n## Next\nEnd\n# Appendix\nTail"),
               &doc);

        const QList<OutlineItem> items = outline(&doc);
        QCOMPARE(items.size(), 4);

        QStringList titles;
        QList<int> levels;
        for (const OutlineItem &item : items) {
            titles.append(item.title);
            levels.append(item.level);
        }
        QCOMPARE(titles, QStringList({QStringLiteral("Chapter"), QStringLiteral("Detail"),
                                      QStringLiteral("Next"), QStringLiteral("Appendix")}));
        QCOMPARE(levels, QList<int>({1, 3, 2, 1}));

        QCOMPARE(items[0].parentId, -1);
        QCOMPARE(items[1].parentId, items[0].id);
        QCOMPARE(items[2].parentId, items[0].id);
        QCOMPARE(items[3].parentId, -1);

        QCOMPARE(selectedText(&doc, items[1].headingPos, items[1].sectionEnd),
                 QStringLiteral("Detail\nBody\n"));
        QCOMPARE(selectedText(&doc, items[0].headingPos, items[0].sectionEnd),
                 QStringLiteral("Chapter\nIntro\nDetail\nBody\nNext\nEnd\n"));
        QCOMPARE(items[3].sectionEnd, doc.characterCount() - 1);
    }

    // Port of testOutlineHandlesUnicodeAndEmptyHeading.
    void outlineUnicodeAndEmptyHeading()
    {
        QTextDocument doc;
        render(QString::fromUtf8("## Café ☕️\nText\n###\nMore"), &doc);

        const QList<OutlineItem> items = outline(&doc);
        QCOMPARE(items.size(), 2);
        QCOMPARE(items[0].title, QString::fromUtf8("Café ☕️"));
        QVERIFY(!items[0].isUntitled);
        QVERIFY(items[1].isUntitled);
        QCOMPARE(items[1].level, 3);
    }

    void outlineIncludesQuoteAndListHeadings()
    {
        QTextDocument doc;
        render(QStringLiteral("> # Quoted heading\n\n- # Listed heading\n\n# Top\n"), &doc);

        const QList<OutlineItem> items = outline(&doc);
        QStringList titles;
        for (const OutlineItem &item : items)
            titles.append(item.title);
        QCOMPARE(titles, QStringList({QStringLiteral("Quoted heading"),
                                      QStringLiteral("Listed heading"),
                                      QStringLiteral("Top")}));
    }

    void outlineEmptyWithoutHeadings()
    {
        QTextDocument doc;
        render(QStringLiteral("Just body text.\n\n- a\n- b\n"), &doc);
        QVERIFY(outline(&doc).isEmpty());
    }

    // Port of testLiteralSearchSupportsCaseAndWholeWords.
    void literalSearchCaseAndWholeWords()
    {
        QTextDocument doc;
        render(QStringLiteral("Draft drafting DRAFT draft.\n"), &doc);

        QList<int> locations;
        for (const SearchMatch &m : matches(&doc, QStringLiteral("draft")))
            locations.append(m.pos);
        QCOMPARE(locations, QList<int>({0, 6, 15, 21}));

        SearchOptions options;
        options.caseSensitive = true;
        options.wholeWords = true;
        locations.clear();
        for (const SearchMatch &m : matches(&doc, QStringLiteral("draft"), options))
            locations.append(m.pos);
        QCOMPARE(locations, QList<int>({21}));
    }

    // Port of testLiteralSearchProducesSingleLineExcerptsAndHandlesEmptyQuery.
    void searchExcerptsAndEmptyQuery()
    {
        QTextDocument doc;
        QTextCursor cursor(&doc);
        cursor.insertText(QStringLiteral("First paragraph"));
        cursor.insertBlock();
        cursor.insertText(QStringLiteral("A useful target appears here"));
        cursor.insertBlock();
        cursor.insertText(QStringLiteral("Last paragraph"));

        const QList<SearchMatch> found = matches(&doc, QStringLiteral("target"));
        QCOMPARE(found.size(), 1);
        QCOMPARE(found.first().excerpt, QStringLiteral("A useful target appears here"));

        QVERIFY(matches(&doc, QString()).isEmpty());
    }

    // Port of testSearchResultHighlightingUsesTheSearchOptionsAndPreservesUnicode.
    void matchRangesHighlighting()
    {
        const QString text = QString::fromUtf8("☕ Café café cafeteria");
        SearchOptions options;
        options.caseSensitive = true;
        options.wholeWords = true;

        const auto ranges = matchRanges(text, QString::fromUtf8("café"), options);
        QCOMPARE(ranges.size(), 1);
        QCOMPARE(text.mid(ranges.first().first, ranges.first().second),
                 QString::fromUtf8("café"));

        SearchOptions wholeWords;
        wholeWords.wholeWords = true;
        const auto whole = matchRanges(QStringLiteral("Draft drafting DRAFT"),
                                       QStringLiteral("draft"), wholeWords);
        QCOMPARE(whole.size(), 2);
        QCOMPARE(QStringLiteral("Draft drafting DRAFT").mid(whole[0].first, whole[0].second),
                 QStringLiteral("Draft"));
        QCOMPARE(QStringLiteral("Draft drafting DRAFT").mid(whole[1].first, whole[1].second),
                 QStringLiteral("DRAFT"));

        QVERIFY(matchRanges(text, QString(), options).isEmpty());
    }

    void searchIncludesTableCells()
    {
        QTextDocument doc;
        render(QStringLiteral("| a | target |\n| --- | --- |\n| 1 | 2 |\n"), &doc);

        const QList<SearchMatch> found = matches(&doc, QStringLiteral("target"));
        QCOMPARE(found.size(), 1);
        QCOMPARE(found.first().excerpt, QStringLiteral("target"));
    }

    void recentsNoteDedupesAndCaps()
    {
        RecentsStore store;
        store.clear();

        store.note(QStringLiteral("/tmp/a.md"));
        store.note(QStringLiteral("/tmp/b.md"));
        store.note(QStringLiteral("/tmp/a.md"));
        QCOMPARE(store.documents(),
                 QStringList({QStringLiteral("/tmp/a.md"), QStringLiteral("/tmp/b.md")}));

        for (int i = 0; i < 15; ++i)
            store.note(QStringLiteral("/tmp/file%1.md").arg(i));
        QCOMPARE(store.documents().size(), RecentsStore::limit);
        QCOMPARE(store.documents().first(), QStringLiteral("/tmp/file14.md"));
    }

    void recentsRemoveAndClear()
    {
        RecentsStore store;
        store.clear();
        store.note(QStringLiteral("/tmp/a.md"));
        store.note(QStringLiteral("/tmp/b.md"));

        store.remove(QStringLiteral("/tmp/a.md"));
        QCOMPARE(store.documents(), QStringList({QStringLiteral("/tmp/b.md")}));

        store.clear();
        QVERIFY(store.documents().isEmpty());

        // A fresh store reads what the previous one persisted.
        store.note(QStringLiteral("/tmp/c.md"));
        RecentsStore fresh;
        QCOMPARE(fresh.documents(), QStringList({QStringLiteral("/tmp/c.md")}));
        fresh.clear();
    }

private:
    QTemporaryDir m_settingsDir;
};

QTEST_MAIN(NavigationTest)
#include "NavigationTest.moc"
