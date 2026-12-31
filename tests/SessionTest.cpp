#include "AppPreferences.h"
#include "DocumentTab.h"
#include "MainWindow.h"
#include "SingleInstance.h"
#include "storage/Storage.h"
#include "studio/Banner.h"
#include "studio/EditorSurface.h"
#include "studio/WorkspacePane.h"

#include <QApplication>
#include <QMessageBox>
#include <QPointer>
#include <QSettings>
#include <QSignalSpy>
#include <QSplitter>
#include <QStackedWidget>
#include <QTabBar>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QTimer>

// What survives between runs: unsaved work, the open document and folder,
// and the choices made for one document.
class SessionTest : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;

    QString file(const QString &name, const QByteArray &text = "Hello\n") const
    {
        const QString path = m_dir->filePath(name);
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly) || f.write(text) != text.size())
            qFatal("can't write %s", qPrintable(path));
        return path;
    }

    static QByteArray contents(const QString &path)
    {
        QFile f(path);
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    }

    static QList<DocumentTab *> tabs(MainWindow &w)
    {
        QList<DocumentTab *> out;
        auto *stack = w.findChild<QStackedWidget *>(QStringLiteral("editorStack"));
        for (int i = 0; i < stack->count(); ++i)
            out << qobject_cast<DocumentTab *>(static_cast<EditorSurface *>(stack->widget(i))->editor());
        return out;
    }

    static void type(DocumentTab *tab, const QString &text)
    {
        tab->moveCursor(QTextCursor::End);
        tab->insertPlainText(text);
        QVERIFY(tab->isDirty());
    }

    static QStringList drafts()
    {
        return QDir(storage::recovery()).entryList({QStringLiteral("*.json")}, QDir::Files);
    }

    // Presses the named button of the next questions. The last text is kept.
    void answer(const QString &button, int times = 1)
    {
        m_question.clear();
        delete m_answers;
        m_answers = new QTimer(this);
        connect(m_answers, &QTimer::timeout, this, [this, button, left = times]() mutable {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!box)
                return;
            if (--left == 0)
                m_answers->stop();
            m_question = box->text();
            for (QAbstractButton *b : box->buttons()) {
                if (b->text().remove(u'&') == button)
                    return b->click();
            }
            box->reject();
            QFAIL("No such button");
        });
        m_answers->start(5);
    }

    QString m_question;
    QPointer<QTimer> m_answers;

private slots:
    void init()
    {
        m_dir = std::make_unique<QTemporaryDir>();
        QCoreApplication::setOrganizationName(QStringLiteral("DownwordTest"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_dir->filePath("config"));
        QSettings().clear();
        QSettings().setValue("storage/hasSeenUsageHint", true);
        storage::setRoot(m_dir->filePath("data"));
    }

    void cleanup() { storage::setRoot({}); }

    // MARK: One document's choices

    void ownChoicesSurviveReload()
    {
        const QString path = file("a.md"), moved = m_dir->filePath("b.md"), copy = m_dir->filePath("c.md");
        DocumentPreferences look = DocumentPreferences::defaults();
        look.fontSize = 18;
        look.rightToLeft = true;
        {
            DocumentTab tab;
            QVERIFY(tab.load(path, nullptr));
            tab.setOwnPreferences(look);
            QVERIFY(!tab.isDirty());
        }
        DocumentTab tab;
        QVERIFY(tab.load(path, nullptr));
        QCOMPARE(tab.preferences(), look);
        QCOMPARE(contents(path), QByteArray("Hello\n"));
        const auto move = files::rename(path, "b.md", nullptr);
        QVERIFY(move);
        files::followMove(*move, {path});
        tab.follow(*move);
        QVERIFY(tab.saveAs(copy, nullptr));
        for (const QString &other : {moved, copy}) {
            DocumentTab again;
            QVERIFY(QFile::exists(other) && again.load(other, nullptr));
            QCOMPARE(again.preferences(), look);
        }
        QVERIFY(storage::MetadataStore().metadata(path).isEmpty());
        // Another document doesn't inherit them.
        QVERIFY(tab.load(file("d.md"), nullptr));
        QCOMPARE(tab.preferences(), DocumentPreferences::defaults());
    }

    void unchosenValuesFollowTheDefaults()
    {
        DocumentTab tab;
        QVERIFY(tab.load(file("a.md"), nullptr));
        DocumentPreferences look = DocumentPreferences::defaults();
        look.fontSize = 18;
        tab.setOwnPreferences(look);
        DocumentPreferences defaults;
        defaults.fontSize = 14;
        defaults.rightToLeft = true;
        defaults.saveAsDefaults();
        tab.adoptDefaults();
        QCOMPARE(tab.preferences().fontSize, 18.0);
        QVERIFY(tab.preferences().rightToLeft);
        // Choosing the default again gives the choice up.
        tab.setOwnPreferences(defaults);
        QVERIFY(!tab.metadata().hasOwnPreferences());
    }

    void zoomIsKeptForEachDocument()
    {
        const QString a = file("a.md"), b = file("b.md");
        {
            DocumentTab tab;
            QVERIFY(tab.load(a, nullptr));
            tab.setFixedZoom(1.5);
            QVERIFY(tab.load(b, nullptr));
            QVERIFY(tab.fitsWidth());
        }
        DocumentTab tab;
        QVERIFY(tab.load(a, nullptr));
        QVERIFY(!tab.fitsWidth());
        QCOMPARE(tab.zoom(), 1.5);
        tab.setFitWidth();
        QVERIFY(tab.load(a, nullptr));
        QVERIFY(tab.fitsWidth());
    }

    void openingRenewsTheRetentionDate()
    {
        const QString path = file("a.md");
        const storage::MetadataStore store;
        QVERIFY(store.save({{"fontSize", 18}}, path));
        const QDateTime before = QDateTime::currentDateTimeUtc();
        QTest::qSleep(5);
        DocumentTab tab;
        QVERIFY(tab.load(path, nullptr));
        QCOMPARE(store.prune(before.addMSecs(2), false, {}), 0);
    }

    // MARK: Unsaved work

    void draftsFollowTheUnsavedWork()
    {
        const QString path = file("a.md");
        DocumentTab tab;
        QVERIFY(tab.load(path, nullptr));
        QVERIFY(tab.saveRecoveryDraft());
        QVERIFY(drafts().isEmpty());
        type(&tab, " there");
        QVERIFY(tab.saveRecoveryDraft());
        QCOMPARE(storage::RecoveryStore().draft(path, {})->markdown, QStringLiteral("Hello there\n"));
        const auto move = files::rename(path, "b.md", nullptr);
        QVERIFY(move);
        files::followMove(*move, {path});
        tab.follow(*move);
        QCOMPARE(drafts().size(), 1);
        QVERIFY(storage::RecoveryStore().draft(m_dir->filePath("b.md"), {}));
        QVERIFY(tab.save(nullptr));
        QVERIFY(drafts().isEmpty());
        type(&tab, "!");
        QVERIFY(tab.saveRecoveryDraft());
        tab.undo();
        QVERIFY(!tab.isDirty());
        QVERIFY(tab.saveRecoveryDraft());
        QVERIFY(drafts().isEmpty());
    }

    void openingOffersTheDraft_data()
    {
        QTest::addColumn<bool>("recover");
        QTest::newRow("recover") << true;
        QTest::newRow("discard") << false;
    }

    void openingOffersTheDraft()
    {
        QFETCH(bool, recover);
        const QString path = file("a.md");
        const QUuid id = QUuid::createUuid();
        QVERIFY(storage::RecoveryStore().save(
            {id, path, "a.md", "Unsaved\n", QDateTime::currentDateTimeUtc().addSecs(5)}));
        MainWindow w;
        answer(recover ? "Recover" : "Discard");
        w.openPath(path);
        QCOMPARE(m_question, QStringLiteral("Recover unsaved changes?"));
        DocumentTab *tab = tabs(w).first();
        QCOMPARE(tab->markdown(), recover ? "Unsaved\n" : "Hello\n");
        QCOMPARE(tab->isDirty(), recover);
        QCOMPARE(tab->documentId() == id, recover);
        QCOMPARE(int(drafts().size()), recover ? 1 : 0);
        QVERIFY(!tab->changedOnDisk());
        if (recover) {
            QVERIFY(tab->save(nullptr));
            QCOMPARE(contents(path), QByteArray("Unsaved\n"));
            QVERIFY(drafts().isEmpty());
        }
    }

    void untitledWorkComesBack()
    {
        QUuid id;
        {
            MainWindow w;
            type(tabs(w).first(), "First");
            id = tabs(w).first()->documentId();
            w.saveRecoveryDrafts();
        }
        const QUuid second = QUuid::createUuid();
        QVERIFY(storage::RecoveryStore().save(
            {second, {}, "Untitled", "Second\n", QDateTime::currentDateTimeUtc().addSecs(5)}));
        MainWindow w;
        answer("Recover");
        w.startSession({});
        QCOMPARE(m_question, QStringLiteral("Recover 2 unsaved documents?"));
        QCOMPARE(tabs(w).size(), 2);
        QCOMPARE(tabs(w)[0]->documentId(), id);
        QCOMPARE(tabs(w)[0]->markdown().trimmed(), QStringLiteral("First"));
        QCOMPARE(tabs(w)[1]->documentId(), second);
        QVERIFY(tabs(w)[1]->isDirty());
        answer("Discard", 2);
        QVERIFY(w.close());
        QVERIFY(drafts().isEmpty());
    }

    void discardingUntitledWorkRemovesIt()
    {
        QVERIFY(storage::RecoveryStore().save(
            {QUuid::createUuid(), {}, "Untitled", "Old\n", QDateTime::currentDateTimeUtc()}));
        MainWindow w;
        answer("Discard");
        w.startSession({});
        QVERIFY(drafts().isEmpty());
        QVERIFY(tabs(w).first()->isBlank());
    }

    void savingAsksAboutOutsideChanges()
    {
        const QString path = file("a.md");
        MainWindow w;
        w.openPath(path);
        DocumentTab *tab = tabs(w).first();
        type(tab, "!");
        file("a.md", "Changed elsewhere\n");
        QVERIFY(tab->changedOnDisk());
        const auto save = [&] { QTest::keySequence(&w, QKeySequence::Save); };
        w.show();
        QVERIFY(QTest::qWaitForWindowActive(&w));
        answer("Cancel");
        save();
        QCOMPARE(m_question, QStringLiteral("The document changed on disk"));
        QCOMPARE(contents(path), QByteArray("Changed elsewhere\n"));
        QVERIFY(tab->isDirty());
        w.activateWindow();
        QTRY_VERIFY(w.isActiveWindow());
        answer("Save Anyway");
        save();
        QCOMPARE(m_question, QStringLiteral("The document changed on disk"));
        QCOMPARE(contents(path), QByteArray("Hello!\n"));
        QVERIFY(!tab->changedOnDisk());
    }

    void otherEncodingsAreRefused()
    {
        MainWindow w;
        w.openPath(file("a.md"));
        answer("OK");
        w.openPath(file("latin1.md", "caf\xe9\n"));
        QCOMPARE(m_question, QStringLiteral("The file isn’t UTF-8 text."));
        QCOMPARE(tabs(w).size(), 1);
    }

    // MARK: Picking up again

    void lastDocumentAndFolderComeBack()
    {
        const QString path = file("a.md"), other = file("b.md");
        QSettings().setValue("workspace/root", m_dir->path());
        {
            MainWindow w;
            w.openPath(path);
        }
        const auto opened = [](MainWindow &w) {
            QStringList out;
            for (DocumentTab *tab : tabs(w))
                out << tab->filePath();
            return out;
        };
        {
            MainWindow w;
            w.startSession({});
            QCOMPARE(opened(w), QStringList{path});
        }
        {
            MainWindow w;
            w.startSession({other});
            QCOMPARE(opened(w), QStringList{other});
        }
        AppPreferences::resumeSession.set(false);
        {
            MainWindow w;
            w.startSession({});
            QCOMPARE(opened(w), QStringList{QString()});
        }
        AppPreferences::resumeSession.set(true);
        QVERIFY(QFile::remove(other));
        MainWindow w;
        w.startSession({});
        QCOMPARE(opened(w), QStringList{QString()});
    }

    void aClosedDocumentStaysClosed()
    {
        const QString a = file("a.md"), b = file("b.md");
        const auto opened = [] {
            MainWindow w;
            w.startSession({});
            return tabs(w).first()->filePath();
        };
        const auto closeFront = [](MainWindow &w) {
            QVERIFY(QMetaObject::invokeMethod(w.findChild<QTabBar *>(), "tabCloseRequested",
                                              Q_ARG(int, w.findChild<QTabBar *>()->currentIndex())));
        };
        {
            MainWindow w;
            w.startSession({a});
            closeFront(w);
            QVERIFY(w.close());
        }
        QCOMPARE(opened(), QString());
        {
            MainWindow w;
            w.startSession({a, b});
            closeFront(w);
            QVERIFY(w.close());
        }
        QCOMPARE(opened(), a); // the other one was still open
    }

    void theWindowComesBackAsItWasLeft()
    {
        int width = 0;
        {
            MainWindow w;
            w.resize(780, 640);
            w.show();
            w.showPane(2);
            auto *splitter = w.findChild<QSplitter *>();
            splitter->setSizes({330, 450});
            width = splitter->sizes().first();
            w.showPane(-1);
            QVERIFY(w.close());
        }
        {
            MainWindow w;
            w.show();
            QCOMPARE(w.size(), QSize(780, 640));
            auto *splitter = w.findChild<QSplitter *>();
            QVERIFY(!splitter->widget(0)->isVisible());
            w.showPane(2);
            QApplication::processEvents();
            QCOMPARE(splitter->sizes().first(), width);
            QVERIFY(w.close());
        }
        MainWindow w;
        w.show();
        QVERIFY(w.findChild<QSplitter *>()->widget(0)->isVisible());
        QCOMPARE(w.findChild<QSplitter *>()->sizes().first(), width);
    }

    void focusModeDoesNotForgetTheSidebar()
    {
        {
            MainWindow w;
            w.show();
            w.showPane(2);
            QVERIFY(QTest::qWaitForWindowActive(&w));
            QTest::keySequence(&w, QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_F));
            auto *panes = w.findChild<QSplitter *>()->widget(0);
            QVERIFY(!panes->isVisible());
        }
        QCOMPARE(QSettings().value("window/activePane").toInt(), 2);
    }

    void launchCleansUpOnceADay()
    {
        const auto orphan = [] {
            return QDir().mkpath(storage::mediaStaging() + "/orphan");
        };
        const auto exists = [] { return QDir(storage::mediaStaging() + "/orphan").exists(); };
        QVERIFY(orphan());
        {
            MainWindow w;
            w.startSession({});
            QTRY_VERIFY(!exists());
            QTRY_VERIFY(storage::CleanupPreferences::load().lastSweep.isValid());
        }
        QVERIFY(orphan());
        {
            MainWindow w;
            w.startSession({});
        } // waits for the worker
        QVERIFY(exists());
    }

    void largeStorageIsMentionedOnce()
    {
        QSettings().remove("storage/hasSeenUsageHint");
        QVERIFY(QDir().mkpath(storage::recovery()));
        QFile big(storage::recovery() + "/saved-big.json"); // sparse
        QVERIFY(big.open(QIODevice::WriteOnly) && big.resize(300LL * 1024 * 1024));
        for (const bool first : {true, false}) {
            MainWindow w;
            w.show();
            w.startSession({});
            auto *banner = w.findChild<Studio::Banner *>("usageBanner");
            if (first) {
                QTRY_VERIFY(banner->isVisible());
            } else {
                QTest::qWait(100);
                QVERIFY(!banner->isVisible());
            }
        }
    }

    void editingLockShowsABanner()
    {
        MainWindow w;
        w.show();
        auto *banner = w.findChild<Studio::Banner *>("lockBanner");
        QVERIFY(!banner->isVisible());
        tabs(w).first()->setLocked(true);
        QVERIFY(banner->isVisible());
        tabs(w).first()->setLocked(false);
        QVERIFY(!banner->isVisible());
    }

    // MARK: One running app

    void laterLaunchHandsItsFilesOver()
    {
        const QString socket = m_dir->filePath("app.sock");
        SingleInstance first(socket);
        QVERIFY(!first.handOver({"/a.md"}, {}));
        file("app.sock"); // left behind by a crash
        QVERIFY(first.listen());
        QSignalSpy opened(&first, &SingleInstance::opened);
        bool accepted = false;
        std::unique_ptr<QThread> launch(QThread::create([&] {
            accepted = SingleInstance(socket).handOver({"/tmp/a b.md", "/tmp/ü.md"}, "token");
        }));
        launch->start();
        QTRY_COMPARE(opened.size(), 1);
        QTRY_VERIFY(launch->isFinished());
        QVERIFY(accepted);
        QCOMPARE(opened[0][0].toStringList(), (QStringList{"/tmp/a b.md", "/tmp/ü.md"}));
        QCOMPARE(opened[0][1].toByteArray(), QByteArray("token"));
    }
};

QTEST_MAIN(SessionTest)
#include "SessionTest.moc"
