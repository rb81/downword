#include "DocumentTab.h"
#include "FileOperations.h"
#include "ai/Session.h"
#include "storage/Storage.h"

#include <QDir>
#include <QTemporaryDir>
#include <QTest>

class FilesTest : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    QString m_error;

    QString at(const QString &name) const { return m_dir->filePath(name); }

    QString file(const QString &name, const QByteArray &text = {}) const
    {
        QDir().mkpath(QFileInfo(at(name)).path());
        QFile f(at(name));
        if (!f.open(QIODevice::WriteOnly) || f.write(text) != text.size())
            qFatal("can't write %s", qPrintable(name));
        return at(name);
    }

    QByteArray contents(const QString &name) const
    {
        QFile f(at(name));
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray("(missing)");
    }

    bool exists(const QString &name) const { return QFileInfo::exists(at(name)); }

    static QString rewritten(const QString &text, const files::Relocation &relocation)
    {
        return files::applied(text, files::linkEdits(text, relocation));
    }

private slots:
    void init()
    {
        m_dir = std::make_unique<QTemporaryDir>();
        storage::setRoot(at(".data"));
        m_error.clear();
    }

    void cleanup() { storage::setRoot({}); }

    // MARK: Links

    void copyRewritesMediaAndSelfLinks()
    {
        const QString text = QStringLiteral("![Chart](My Essay_media/chart 1.png)\n"
                                            "![Encoded](My%20Essay_media/x.png \"Title\")\n"
                                            "[Self](My%20Essay.md#intro) and [Other](other.md) and [Web](https://example.com)\n"
                                            "[Anchor](#intro)\n\n```\n![Code](My Essay_media/in-code.png)\n```\n"
                                            "[^1]: Some footnote\n");
        QString expected = text;
        expected.replace("![Chart](My Essay_media", "![Chart](Final_media")
            .replace("(My%20Essay", "(Final");
        QCOMPARE(rewritten(text, {"/ws/My Essay.md", "/ws/Final.md", {"My Essay_media"}, true,
                                  [](const QString &) { return true; }}), expected);
    }

    void copyRebasesLinksThatLeadSomewhere()
    {
        const QSet<QString> there{"/ws/other.md", "/ws/img/a pic.png"};
        QCOMPARE(rewritten("[Other](other.md) ![Pic](./img/a%20pic.png) [Missing](gone.md) ![Mine](a_media/p.png)\n"
                           "[ref]: other.md \"Title\"\n",
                           {"/ws/a.md", "/ws/sub/deeper/a.md", {"a_media"}, true,
                            [&](const QString &path) { return there.contains(path); }}),
                 QStringLiteral("[Other](../../other.md) ![Pic](../../img/a%20pic.png) [Missing](gone.md) "
                                "![Mine](a_media/p.png)\n[ref]: ../../other.md \"Title\"\n"));
    }

    void onlyLiveAddressesChange_data()
    {
        QTest::addColumn<QString>("text");
        QTest::addColumn<bool>("changes");
        QTest::newRow("inline code") << "`![P](Old_media/p.png)`" << false;
        QTest::newRow("double backticks") << "``a ` ![P](Old_media/p.png)``" << false;
        QTest::newRow("unmatched backtick") << "a ` b\n\n![P](Old_media/p.png) `" << true;
        QTest::newRow("indented code") << "Text\n\n    ![P](Old_media/p.png)" << false;
        QTest::newRow("indented line of a paragraph") << "Text\n    ![P](Old_media/p.png)" << true;
        QTest::newRow("nested list") << "- a\n\n  - b\n\n    ![P](Old_media/p.png)" << true;
        QTest::newRow("tabbed list") << "- a\n\n\t![P](Old_media/p.png)" << true;
        QTest::newRow("code in a list") << "- a\n\n      ![P](Old_media/p.png)" << false;
        QTest::newRow("fence in a list") << "1. a\n   ```\n   ![P](Old_media/p.png)\n   ```" << false;
        QTest::newRow("longer fence") << "````\n```\n![P](Old_media/p.png)\n````" << false;
        QTest::newRow("after a fence") << "~~~\nx\n~~~\n![P](Old_media/p.png)" << true;
        QTest::newRow("quoted fence") << "> ~~~\n> ![P](Old_media/p.png)\n> ~~~" << false;
        QTest::newRow("escaped") << "\\[P](Old_media/p.png)" << false;
        QTest::newRow("image in a link") << "[![P](Old_media/p.png)](other.md)" << true;
        QTest::newRow("link around an image") << "[![P](x.png)](Old_media/p.png)" << true;
        QTest::newRow("angle brackets") << "![P](<Old_media/p (1).png>)" << true;
        QTest::newRow("definition") << "[p]: Old_media/p.png 'Title'" << true;
        QTest::newRow("leads out again") << "![P](Old_media/../other.png)" << false;
        QTest::newRow("other folder") << "![P](Older_media/p.png)" << false;
        QTest::newRow("web") << "![P](https://a.b/Old_media/p.png)" << false;
    }

    void onlyLiveAddressesChange()
    {
        QFETCH(QString, text);
        QFETCH(bool, changes);
        QString expected = text;
        if (changes)
            expected.replace("Old_media", "New%20one_media");
        QCOMPARE(rewritten(text, {"/ws/Old.md", "/ws/New one.md", {"Old_media"}}), expected);
    }

    // MARK: Rename and move

    void renameTakesMediaAlong()
    {
        const QByteArray unchanged = "[Self](Draft.md) [Sibling](other.md) ![Other](pictures/p.png)\n"
                                     "`![Example](Draft_media/p.png)`\n";
        file("Draft.md", "# Draft\n![P](Draft_media/p.png)\n[Download](./Draft_files/f.pdf#page=1)\n" + unchanged);
        file("Draft_media/p.png", "png");
        file("Draft_files/f.pdf", "pdf");
        const auto move = files::rename(at("Draft.md"), "Final", &m_error);
        QVERIFY2(move, qPrintable(m_error));
        QCOMPARE(move->to, at("Final.md"));
        QVERIFY(!exists("Draft.md") && !exists("Draft_media") && !exists("Draft_files"));
        QCOMPARE(contents("Final_media/p.png"), "png");
        QCOMPARE(contents("Final_files/f.pdf"), "pdf");
        QCOMPARE(contents("Final.md"),
                 "# Draft\n![P](Final_media/p.png)\n[Download](./Final_files/f.pdf#page=1)\n" + unchanged);
    }

    void renameKeepsEveryOtherByte()
    {
        const QByteArray mark = "\xEF\xBB\xBF";
        const QByteArray unchanged = "[Self](Old%20Name.md)\r\n\\[Example](Old%20Name_media/p.png)\r\n> ~~~\r\n"
                                     "> ![Code](Old%20Name_media/p.png)\r\n> ~~~\r\n![Unowned](Old%20Name_files/a.pdf)\r\n";
        file("Old Name_media/p.png");
        file("Old Name.md", mark + "![Photo](./Old%20Name_media/p%2Eng(1).png \"Title\")\r\n"
                                   "[asset]: <Old%20Name_media/p.png> 'Title'\r\n" + unchanged);
        QVERIFY(files::rename(at("Old Name.md"), "New Name.markdown", &m_error));
        QCOMPARE(contents("New Name.markdown"),
                 mark + "![Photo](./New%20Name_media/p%2Eng(1).png \"Title\")\r\n"
                        "[asset]: <New%20Name_media/p.png> 'Title'\r\n" + unchanged);
    }

    void nothingMovesWhenANameIsTaken()
    {
        file("a.md", "![P](a_media/p.png)");
        file("a_media/p.png", "old");
        file("b.md");
        file("c_media/p.png", "other");
        for (const QString name : {"b", "c", "", " ", ".hidden", "x/y"}) {
            m_error.clear();
            QVERIFY2(!files::rename(at("a.md"), name, &m_error), qPrintable(name));
            QVERIFY(!m_error.isEmpty());
            QCOMPARE(contents("a.md"), "![P](a_media/p.png)");
            QCOMPARE(contents("a_media/p.png"), "old");
        }
        QCOMPARE(contents("c_media/p.png"), "other");
    }

    void failureIsTakenBack()
    {
        file("sub/keep.md");
        file("a.md", "![P](a_media/p.png)");
        file("a_media/p.png", "png");
        // The document fits in the folder, but its media can't follow.
        file("sub/a_media", "in the way");
        QVERIFY(!files::move(at("a.md"), at("sub"), &m_error));
        QVERIFY(exists("a.md") && exists("a_media/p.png") && !exists("sub/a.md"));
        QCOMPARE(contents("sub/a_media"), "in the way");
    }

    void moveLeavesOtherLinksAlone()
    {
        file("a.md", "[O](other.md) ![P](a_media/p.png)");
        file("a_media/p.png");
        file("Sub/keep.md");
        QVERIFY(files::move(at("a.md"), at("Sub"), &m_error));
        QVERIFY(exists("Sub/a_media/p.png"));
        QCOMPARE(contents("Sub/a.md"), "[O](other.md) ![P](a_media/p.png)");
        QVERIFY(!files::move(at("Sub"), at("Sub/a_media"), &m_error));
        QVERIFY(exists("Sub/a.md"));
    }

    // MARK: New documents

    void duplicateHasItsOwnMedia()
    {
        file("a.md", "![P](a_media/p.png)");
        file("a_media/p.png", "png");
        QCOMPARE(files::duplicate(at("a.md"), &m_error), at("a copy.md"));
        QCOMPARE(contents("a copy_media/p.png"), "png");
        QCOMPARE(contents("a copy.md"), "![P](a%20copy_media/p.png)");
        QCOMPARE(contents("a.md"), "![P](a_media/p.png)");
        QCOMPARE(files::duplicate(at("a.md"), &m_error), at("a copy 2.md"));
    }

    void importLeavesTheOriginal()
    {
        file("out/a.md", "[O](other.md) ![P](a_media/p.png)");
        file("out/a_media/p.png", "png");
        file("out/other.md");
        file("out/p.png");
        file("in/a.md");
        QCOMPARE(files::importDocuments({at("out/a.md"), at("out/p.png")}, at("in"), &m_error),
                 QStringList{at("in/a 2.md")});
        QCOMPARE(contents("in/a 2.md"), "[O](../out/other.md) ![P](a%202_media/p.png)");
        QCOMPARE(contents("in/a 2_media/p.png"), "png");
        QVERIFY(exists("out/a.md") && exists("out/a_media/p.png"));
    }

    void newNamesAreFree()
    {
        file("Untitled_media/kept.png", "png");
        QCOMPARE(files::createDocument(m_dir->path(), &m_error), at("Untitled 2.md"));
        QCOMPARE(files::createDocument(m_dir->path(), &m_error), at("Untitled 3.md"));
        QCOMPARE(files::createFolder(m_dir->path(), &m_error), at("New Folder"));
        QCOMPARE(files::createFolder(m_dir->path(), &m_error), at("New Folder 2"));
        QVERIFY(files::createDocument(at("nowhere"), &m_error).isEmpty());
        QVERIFY(!m_error.isEmpty());
    }

    // MARK: What follows

    void openDocumentFollows_data()
    {
        QTest::addColumn<bool>("source");
        QTest::addColumn<bool>("edited");
        for (const bool source : {false, true})
            for (const bool edited : {false, true})
                QTest::addRow("%s, %s", source ? "source" : "rendered", edited ? "edited" : "clean") << source << edited;
    }

    void openDocumentFollows()
    {
        QFETCH(bool, source);
        QFETCH(bool, edited);
        const QByteArray text = "Intro\n\n![P](Draft_media/p.png) and [f](Draft_files/f.pdf \"T\")\n";
        file("Draft.md", text);
        file("Draft_media/p.png");
        file("Draft_files/f.pdf");
        DocumentTab tab;
        QVERIFY(tab.load(at("Draft.md"), &m_error));
        if (source)
            tab.toggleSourceMode();
        QByteArray expected = QByteArray(text).replace("(Draft", "(Final");
        if (edited) {
            tab.moveCursor(QTextCursor::Start);
            tab.insertPlainText("My ");
        }
        const auto move = files::rename(at("Draft.md"), "Final", &m_error);
        QVERIFY(move);
        QCOMPARE(contents("Final.md"), expected);
        tab.follow(*move);
        if (edited)
            expected.prepend("My ");
        QCOMPARE(tab.filePath(), at("Final.md"));
        QCOMPARE(tab.isDirty(), edited);
        QCOMPARE(tab.document()->isUndoAvailable(), edited);
        QCOMPARE(tab.markdown().toUtf8(), expected);
        QVERIFY2(!tab.changedOnDisk(), "a rename isn't someone else's change");
        QVERIFY(tab.save(&m_error));
        QCOMPARE(contents("Final.md"), expected);
        if (edited) {
            // The addresses from before still find their images.
            tab.undo();
            QVERIFY(tab.save(&m_error));
            QVERIFY(contents("Final.md").contains("![P](Final_media/p.png)"));
        }
    }

    void changesByOthersAreStillNoticed()
    {
        file("Old.md", "# Original\n");
        DocumentTab tab;
        QVERIFY(tab.load(at("Old.md"), &m_error));
        file("Old.md", "# External\n");
        const auto move = files::rename(at("Old.md"), "New", &m_error);
        QVERIFY(move);
        tab.follow(*move);
        QVERIFY(tab.changedOnDisk());
        QCOMPARE(contents("New.md"), "# External\n");
    }

    void mediaOfAnotherDocumentIsNotClaimed()
    {
        file("Draft.md", "![Missing](Draft_media/p.png)\n");
        file("Final_media/p.png", "other");
        QVERIFY(files::rename(at("Draft.md"), "Final", &m_error));
        QCOMPARE(contents("Final.md"), "![Missing](Draft_media/p.png)\n");
    }

    void whatIsKeptFollowsAFolder()
    {
        const QString path = file("Old/doc.md", "# Doc\n"), closed = file("Old/deep/closed.md", "Text\n");
        const storage::MetadataStore metadata;
        QVERIFY(metadata.save({{"mark", 1}}, closed));
        const storage::RecoveryStore drafts;
        QVERIFY(drafts.save({QUuid::createUuid(), closed, "closed.md", "Unsaved\n",
                             QDateTime::currentDateTimeUtc().addSecs(5)}));
        const ai::SessionStore sessions;
        ai::SessionState state;
        ai::Chat chat;
        chat.transcript << ai::Message{};
        state.chats << chat;
        const QString identity = storage::identity::key(closed, {});
        QVERIFY(sessions.save(state, identity));
        sessions.touch(identity, closed);
        DocumentTab tab;
        QVERIFY(tab.load(path, &m_error));

        const auto move = files::rename(at("Old"), "New", &m_error);
        QVERIFY(move);
        files::followMove(*move, {path});
        tab.follow(*move);
        QCOMPARE(tab.filePath(), at("New/doc.md"));
        QVERIFY(tab.save(&m_error));
        const QString moved = at("New/deep/closed.md");
        QCOMPARE(metadata.metadata(moved)["mark"].toInt(), 1);
        QVERIFY(metadata.metadata(closed).isEmpty());
        QCOMPARE(drafts.draft(moved, {})->markdown, "Unsaved\n");
        ai::SessionState found;
        QVERIFY(sessions.load(storage::identity::key(moved, {}), &found));
        QCOMPARE(found.chats.size(), 1);
        QVERIFY(!sessions.identities().contains(identity));
    }

    void missingMediaFolderComesBack()
    {
        QTemporaryDir dir;
        const QString kept = dir.filePath("kept"), expected = dir.filePath("doc_media");
        QVERIFY(QDir().mkpath(kept + "/deep"));
        QFile image(kept + "/deep/a.png");
        QVERIFY(image.open(QIODevice::WriteOnly) && image.write("a") == 1);
        image.close();
        QVERIFY(files::isMediaFolderOf(expected, dir.filePath("doc.md")));
        QVERIFY(!files::isMediaFolderOf(kept, dir.filePath("doc.md")));

        QString error;
        QVERIFY(files::restoreMedia(kept, expected, false, &error));
        QVERIFY(QFile::exists(kept + "/deep/a.png") && QFile::exists(expected + "/deep/a.png"));
        QVERIFY(!files::restoreMedia(kept, expected, true, &error)); // nothing is replaced
        QVERIFY(QFile::exists(kept + "/deep/a.png"));
        QVERIFY(QDir(expected).removeRecursively());
        QVERIFY(files::restoreMedia(kept, expected, true, &error));
        QVERIFY(!QFile::exists(kept) && QFile::exists(expected + "/deep/a.png"));
        QVERIFY(!files::restoreMedia(dir.path(), dir.filePath("other_media"), false, &error));
        QVERIFY(!QFile::exists(dir.filePath("other_media")));
    }
};

QTEST_MAIN(FilesTest)
#include "FilesTest.moc"
