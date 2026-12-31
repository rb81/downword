#include "WorkspaceIndex.h"

#include "markdown/DocumentRenderer.h"
#include "markdown/Parser.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTextDocument>

using namespace workspace;

class WorkspaceIndexTest : public QObject
{
    Q_OBJECT

    static void write(const QTemporaryDir &root, const QString &name, const QByteArray &text = {})
    {
        const QString path = root.filePath(name);
        QDir().mkpath(QFileInfo(path).path());
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(text);
    }

    static void render(QTextDocument &document, const QByteArray &text)
    {
        md::renderToDocument(md::parseDocument(QString::fromUtf8(text)), &document, md::RenderStyle{});
    }

    static QStringList names(const QList<Candidate> &documents)
    {
        QStringList names;
        for (const Candidate &document : documents)
            names << document.searchText;
        names.sort();
        return names;
    }

    static std::optional<Matches> searchIn(const QTemporaryDir &root, const QString &query,
                                           const md::SearchOptions &options = {},
                                           const QHash<QString, QString> &open = {}, TextCache *cache = nullptr)
    {
        TextCache own;
        return search(query, options, list(root.path(), true).documents, open, cache ? *cache : own);
    }

private slots:
    void listsNestedDocumentsAndSkipsTheRest()
    {
        QTemporaryDir root;
        for (const char *name : {"a.md", "Deep/Deeper/b.markdown", "Deep/c.txt", "Deep/picture.png", "Essay.md",
                                 "Essay_media/inside.md", "Essay_files/inside.md", "Orphan_media/kept.md",
                                 "node_modules/x/readme.md", "build/out.md", ".hidden/d.md", ".note.md",
                                 ".claude/CLAUDE.md"})
            write(root, QString::fromLatin1(name));
        QStringList expected{"Deep/Deeper/b.markdown", "Deep/c.txt", "Essay.md", "Orphan_media/kept.md", "a.md"};
        QCOMPARE(names(list(root.path(), false).documents), expected);
        expected.prepend(".claude/CLAUDE.md");
        QCOMPARE(names(list(root.path(), true).documents), expected);
    }

    void followsLinkedFoldersOnce()
    {
        QTemporaryDir root, elsewhere;
        write(elsewhere, "far.md");
        write(root, "sub/near.md");
        QVERIFY(QFile::link(elsewhere.path(), root.filePath("linked")));
        QVERIFY(QFile::link(root.path(), root.filePath("sub/loop")));
        QCOMPARE(names(list(root.path(), false).documents), (QStringList{"linked/far.md", "sub/near.md"}));
    }

    void reportsTruncationAndFailure()
    {
        QTemporaryDir root;
        for (const char *name : {"a.md", "b.md", "c.md"})
            write(root, QString::fromLatin1(name));
        const Listing limited = list(root.path(), false, 2);
        QCOMPARE(limited.documents.size(), 2);
        QVERIFY(limited.isTruncated);
        QVERIFY(!list(root.path(), false, 3).isTruncated);
        QVERIFY(!list(root.filePath("missing"), false).error.isEmpty());
    }

    void ranksNamesAndRecentsFirst()
    {
        const QList<Candidate> candidates{{"/w/Chapters/Introduction.md", "Chapters"}, {"/w/Notes/index.md", "Notes"},
                                          {"/w/Interviews/one.md", "Interviews"}, {"/w/zzz.md", {}, 0},
                                          {"/w/Notes/note 10.md", "Notes"}, {"/w/Notes/note 9.md", "Notes"}};
        QCOMPARE(ranked("intro", candidates).first().name(), QString("Introduction"));
        QCOMPARE(ranked("Ch In", candidates).first().name(), QString("Introduction"));
        QVERIFY(ranked("qqq", candidates).isEmpty());
        const auto all = ranked({}, candidates);
        QCOMPARE(all.first().name(), QString("zzz"));
        QCOMPARE(all.at(4).name(), QString("note 9"));
        QCOMPARE(all.at(5).name(), QString("note 10"));
        QCOMPARE(ranked({}, candidates, 2).size(), 2);
    }

    void searchesTheTextAsItReads()
    {
        QTemporaryDir root;
        write(root, "b.md", "alpha **be**ta\n\n[link](https://example.com/hidden)\n");
        write(root, "Notes/a.md", "Beta first\n\n| beta |\n|---|\n| cell |\n\n```\nbeta code\n```\n");
        write(root, "c.md", "nothing\n");
        const auto found = searchIn(root, "beta");
        QCOMPARE(found->files.size(), 2);
        QCOMPARE(found->files[0].location, QString());
        QCOMPARE(found->files[0].matches.size(), 1);
        QCOMPARE(found->files[1].location, QString("Notes"));
        QCOMPARE(found->files[1].matches.size(), 3);
        QCOMPARE(found->files[1].matches[0].excerpt, QString("Beta first"));
        QCOMPARE(found->count(), 4);
        QVERIFY(searchIn(root, "hidden")->files.isEmpty());
        QCOMPARE(searchIn(root, "alpha beta")->count(), 1);
    }

    void searchAgreesWithTheOpenDocument()
    {
        const QByteArray text = "# One *two* one\n\n- one\n  one more\n\n> one `one`\n\n| one | b |\n|---|---|\n| c | one |\n";
        QTemporaryDir root;
        write(root, "a.md", text);
        QTextDocument document;
        render(document, text);
        QCOMPARE(searchIn(root, "one")->count(), md::matches(&document, "one").size());
    }

    void honoursSearchOptions()
    {
        QTemporaryDir root;
        write(root, "a.md", "Beta beta better");
        QCOMPARE(searchIn(root, "Beta", {.caseSensitive = true})->count(), 1);
        QCOMPARE(searchIn(root, "bet")->count(), 3);
        QCOMPARE(searchIn(root, "bet", {.wholeWords = true})->count(), 0);
    }

    void unsavedTextReplacesTheFile()
    {
        QTemporaryDir root;
        write(root, "a.md", "saved beta");
        write(root, "b.md", "beta");
        const auto found = searchIn(root, "beta", {}, {{root.filePath("a.md"), "unsaved beta, more beta"}});
        QCOMPARE(found->count(), 3);
        QCOMPARE(found->files.first().matches.first().excerpt, QString("unsaved beta, more beta"));
    }

    void stopsAtItsLimits()
    {
        QTemporaryDir root;
        write(root, "a.md", QByteArray("hit\n\n").repeated(kMatchLimit + 200));
        write(root, "b.md", "hit");
        write(root, "large.md", "needle " + QByteArray(2'000'000, 'x'));
        const auto found = searchIn(root, "hit");
        QCOMPARE(found->count(), kMatchLimit);
        QCOMPARE(found->files.size(), 1);
        QVERIFY(found->isLimited);
        QVERIFY(searchIn(root, "needle")->files.isEmpty());
        TextCache cache;
        QVERIFY(!search("hit", {}, list(root.path(), false).documents, {}, cache, [] { return true; }));
    }

    void rereadsChangedFiles()
    {
        QTemporaryDir root;
        write(root, "a.md", "old text");
        TextCache cache;
        QCOMPARE(searchIn(root, "old", {}, {}, &cache)->count(), 1);
        write(root, "a.md", "new text");
        QFile file(root.filePath("a.md"));
        QVERIFY(file.open(QIODevice::ReadWrite));
        QVERIFY(file.setFileTime(QDateTime::currentDateTime().addSecs(60), QFileDevice::FileModificationTime));
        file.close();
        QCOMPARE(searchIn(root, "old", {}, {}, &cache)->count(), 0);
        QCOMPARE(searchIn(root, "new", {}, {}, &cache)->count(), 1);
    }

    void largeFolderStaysQuick()
    {
        QTemporaryDir root;
        const QByteArray body = QByteArray("Markdown stays portable while writing feels like a word processor. ").repeated(50);
        for (int folder = 0; folder < 200; ++folder)
            for (int file = 0; file < 10; ++file)
                write(root, QString("Folder %1/Doc %2.md").arg(folder).arg(file), body + (file ? "" : "needle"));
        QElapsedTimer timer;
        timer.start();
        QCOMPARE(searchIn(root, "needle")->count(), 200);
        QVERIFY2(timer.elapsed() < 3000, qPrintable(QString::number(timer.elapsed())));
    }

    void indexWorksInTheBackground()
    {
        QTemporaryDir root, other;
        write(root, "a.md", "beta");
        write(other, "b.md", "beta");
        WorkspaceIndex index;
        QSignalSpy found(&index, &WorkspaceIndex::found);
        index.setRoot(root.path());
        index.setRoot(other.path()); // the first listing no longer matters
        QTRY_VERIFY(index.isReady());
        QCOMPARE(names(index.listing().documents), QStringList{"b.md"});
        index.search("nothing", {}, {});
        index.search("beta", {}, {});
        QTRY_COMPARE(found.size(), 1);
        QCOMPARE(found.first().first().value<Matches>().query, QString("beta"));
        write(other, "c.md");
        index.refresh();
        QTRY_COMPARE(index.listing().documents.size(), 2);
    }

    void resolvesLinks()
    {
        const QString document = "/tmp/ws/sub/here.md";
        const auto path = [&](const char *address) { return linkTarget(address, document).value_or(LinkTarget{}).path; };
        QCOMPARE(path("../other.md#part-two"), QString("/tmp/ws/other.md"));
        QCOMPARE(linkTarget("../other.md#part-two", document)->anchor, QString("part-two"));
        QCOMPARE(path("My%20Notes.markdown"), QString("/tmp/ws/sub/My Notes.markdown"));
        QCOMPARE(path("#caf%C3%A9"), document);
        QCOMPARE(linkTarget("#caf%C3%A9", {})->anchor, QString("café"));
        QCOMPARE(path("other.md?raw=1"), QString("/tmp/ws/sub/other.md"));
        QCOMPARE(path("file:///etc/a%20b.txt"), QString("/etc/a b.txt"));
        for (const char *address : {"https://example.com/a.md", "mailto:a@example.com", "//example.com/a.md", "", "#"})
            QVERIFY2(!linkTarget(address, document), address);
        QVERIFY(!linkTarget("other.md", {}));
    }

    void writesLinks()
    {
        QCOMPARE(markdownLink("A [draft] \\ note", "Notes%20(old)/a.md"),
                 QString("[A \\[draft\\] \\\\ note](Notes%20%28old%29/a.md)"));
        QTemporaryDir root;
        write(root, "a.md", "intro\n# The Title #\n## Sub");
        write(root, "b.md", "no heading");
        QCOMPARE(documentTitle(root.filePath("a.md")), QString("The Title"));
        QCOMPARE(documentTitle(root.filePath("b.md")), QString("b"));
    }

    void namesSections()
    {
        QHash<QString, int> seen;
        QCOMPARE(md::slug("Part Two!", seen), QString("part-two"));
        QCOMPARE(md::slug("part_two", seen), QString("part-two-1"));
        QCOMPARE(md::slug("Été & 夏", seen), QString("été-夏"));
        QCOMPARE(md::slug("!!!", seen), QString("section"));
        QTextDocument document;
        render(document, "# A\n\ntext\n\n## B c\n\n## B c\n");
        QVERIFY(md::sectionPosition(&document, "b-c") > 0);
        QVERIFY(md::sectionPosition(&document, "B-C-1") > md::sectionPosition(&document, "b-c"));
        QCOMPARE(md::sectionPosition(&document, "none"), -1);
    }
};

QTEST_MAIN(WorkspaceIndexTest)
#include "WorkspaceIndexTest.moc"
