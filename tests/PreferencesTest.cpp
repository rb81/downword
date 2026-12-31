// App preferences: what is stored, how the Settings page stages changes, and
// that restyling an open document is never an edit.
#include "DisplayPath.h"
#include "AppPreferences.h"
#include "DocumentTab.h"
#include "Export.h"
#include "SettingsMirror.h"
#include "markdown/DocumentLayout.h"
#include "markdown/DocumentRenderer.h"
#include "markdown/Serializer.h"
#include "markdown/Parser.h"
#include "studio/PreferencesSession.h"
#include "studio/StudioTheme.h"

#include <QAbstractTextDocumentLayout>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QScopeGuard>
#include <sys/xattr.h>
#include <QTest>
#include <QTextDocument>
#include <QTextLayout>
#include <QTextTable>

using Studio::PreferenceEntry;
using Studio::PreferencesSession;

namespace {

const QString kSample = QStringLiteral(
    "# Title with `code`\n\nA paragraph with **bold**, a [link](https://example.org) and `code`.\n\n"
    "- One\n- Two\n    1. Nested\n\n- [ ] Task\n\n> A quote\n>\n> - inside\n\n```cpp\nint x;\n```\n\n"
    "| A | B | C |\n| --- | :---: | ---: |\n| one | two | three |\n\n---\n\nLast.\n");

DocumentPreferences changedLook()
{
    DocumentPreferences look;
    look.bodyFont = QStringLiteral("Cantarell");
    look.headingFont = QStringLiteral("Noto Sans");
    look.fontSize = 19;
    return look;
}

struct Shown
{
    QRectF rect;
    QList<QRectF> lines;
    bool operator==(const Shown &) const = default;
};

QList<Shown> shown(const QTextDocument *doc)
{
    const auto *layout = md::DocumentLayout::of(doc);
    QList<Shown> out;
    for (const auto &node : layout->nodes()) {
        Shown item{node.rect, {}};
        if (!node.table && node.block.length() > 1)
            for (int i = 0; i < node.block.layout()->lineCount(); ++i)
                item.lines << node.block.layout()->lineAt(i).naturalTextRect();
        out << item;
    }
    return out;
}

} // namespace

class PreferencesTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QVERIFY(m_settings.isValid());
        QCoreApplication::setOrganizationName(QStringLiteral("downword-test"));
        QCoreApplication::setApplicationName(QStringLiteral("preferences"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settings.path());
    }
    void init() { QSettings().clear(); }

    void savingWorksOnACopyAndReachesTheRealFile()
    {
        QSettings().setValue(QStringLiteral("probe/before"), 1);
        const QString stored = QSettings().fileName();
        const auto restore = qScopeGuard([&] {
            QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settings.path());
        });
        QTemporaryDir fast;
        {
            SettingsMirror mirror(fast.path());
            QVERIFY(QSettings().fileName().startsWith(fast.path()));
            QCOMPARE(SettingsMirror::storedFileName(), stored);
            QCOMPARE(QSettings().value(QStringLiteral("probe/before")).toInt(), 1);

            QSettings().setValue(QStringLiteral("probe/while"), 2);
            // Written without waiting for the app to quit.
            QTRY_COMPARE(QSettings(stored, QSettings::IniFormat).value(QStringLiteral("probe/while")).toInt(), 2);
            QSettings().setValue(QStringLiteral("probe/last"), 3);
        }
        QCOMPARE(QSettings(stored, QSettings::IniFormat).value(QStringLiteral("probe/last")).toInt(), 3);
    }
    void togglesSurviveARelaunch()
    {
        AppPreferences::terminalCursor.set(true);
        AppPreferences::hiddenFilesInDialogs.set(true);
        AppPreferences::resumeSession.set(false);
        AppPreferences::aiFoldersInWorkspace.set(false);
        AppPreferences::checkSpelling.set(false);
        QSettings().sync();

        // Read the file the way the next process does: from disk, into a cache
        // that has never seen this process's writes.
        QTemporaryDir elsewhere;
        const QString copy = elsewhere.filePath(QStringLiteral("relaunch.ini"));
        QVERIFY(QFile::copy(QSettings().fileName(), copy));
        const QSettings relaunched(copy, QSettings::IniFormat);
        QCOMPARE(relaunched.value(QStringLiteral("app/terminalCursor")).toBool(), true);
        QCOMPARE(relaunched.value(QStringLiteral("app/hiddenFilesInDialogs")).toBool(), true);
        QCOMPARE(relaunched.value(QStringLiteral("app/resumeSession")).toBool(), false);
        QCOMPARE(relaunched.value(QStringLiteral("app/aiFoldersInWorkspace")).toBool(), false);
        QCOMPARE(relaunched.value(QStringLiteral("app/checkSpelling")).toBool(), false);
        // The lowercase group that the INI backend mangles must not be written anymore.
        QVERIFY(!relaunched.allKeys().contains(QStringLiteral("general/terminalCursor")));
        QVERIFY(!relaunched.allKeys().contains(QStringLiteral("General/terminalCursor")));
    }

    void legacyGeneralGroupIsStillReadAfterRelaunch()
    {
        // What older builds wrote: the escaped [%General] section parses as "General/...".
        QTemporaryDir legacy;
        const QString ini = legacy.filePath(QStringLiteral("downword-test/preferences.ini"));
        QVERIFY(QDir().mkpath(QFileInfo(ini).absolutePath()));
        QFile file(ini);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("[%General]\nterminalCursor=true\nhiddenFilesInDialogs=true\nresumeSession=false\n");
        file.close();

        const auto restore = qScopeGuard([&] {
            QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settings.path());
        });
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, legacy.path());
        QVERIFY(AppPreferences::terminalCursor.isOn());
        QVERIFY(AppPreferences::hiddenFilesInDialogs.isOn());
        QVERIFY(!AppPreferences::resumeSession.isOn()); // stored false beats the default true
        QVERIFY(AppPreferences::aiFoldersInWorkspace.isOn()); // not stored: the default
    }

    void defaultsSurviveAReload()
    {
        QCOMPARE(DocumentPreferences::defaults(), DocumentPreferences());
        DocumentPreferences look = changedLook();
        look.rightToLeft = look.loadRemoteImages = true;
        look.pageFormat = DocumentPreferences::localPageFormat() == DocumentPreferences::PageFormat::A4
            ? DocumentPreferences::PageFormat::Letter : DocumentPreferences::PageFormat::A4;
        look.saveAsDefaults();
        QCOMPARE(DocumentPreferences::defaults(), look);
        DocumentPreferences().saveAsDefaults();
        QVERIFY(QSettings().allKeys().isEmpty());

        QSettings().setValue(QStringLiteral("document/fontSize"), 400);
        QCOMPARE(DocumentPreferences::defaults().fontSize, 72.0);
        QSettings().setValue(QStringLiteral("document/fontSize"), QStringLiteral("large"));
        QCOMPARE(DocumentPreferences::defaults().fontSize, 12.0);
    }

    void thePaperIsTheSystemsAndA4WhenItIsUnknown()
    {
        using Format = DocumentPreferences::PageFormat;
        const QByteArray all = qgetenv("LC_ALL"), paper = qgetenv("LC_PAPER"), lang = qgetenv("LANG");
        const auto restore = qScopeGuard([&] {
            qputenv("LC_ALL", all);
            qputenv("LC_PAPER", paper);
            qputenv("LANG", lang);
        });
        qunsetenv("LC_ALL");
        qputenv("LANG", "en_US.UTF-8");
        qunsetenv("LC_PAPER");
        QCOMPARE(DocumentPreferences::localPageFormat(), Format::Letter);
        qputenv("LC_PAPER", "de_DE.UTF-8");
        QCOMPARE(DocumentPreferences::localPageFormat(), Format::A4);
        qputenv("LC_PAPER", "en_CA.UTF-8"); // metric, on Letter
        QCOMPARE(DocumentPreferences::localPageFormat(), Format::Letter);
        qputenv("LC_PAPER", "C.UTF-8");
        QCOMPARE(DocumentPreferences::localPageFormat(), Format::A4);
    }

    void onlyThePortalsPathsAreRenamed()
    {
        const QByteArray runtime = qgetenv("XDG_RUNTIME_DIR");
        const auto restore = qScopeGuard([&] { qputenv("XDG_RUNTIME_DIR", runtime); });
        QTemporaryDir dir;
        qputenv("XDG_RUNTIME_DIR", QFile::encodeName(dir.path()));
        const QString shared = dir.filePath(QStringLiteral("doc/1a2b3c"));
        QVERIFY(QDir().mkpath(shared));
        const QString file = shared + QStringLiteral("/note.md");
        QFile written(file);
        QVERIFY(written.open(QIODevice::WriteOnly));
        written.close();

        QCOMPARE(paths::folderName(dir.filePath(QStringLiteral("note.md"))), QDir(dir.path()).dirName());
        // An older portal names nothing: its number is still not shown.
        QCOMPARE(paths::folderName(file), QStringLiteral("Folder"));
        QVERIFY(!paths::location(file).contains(QStringLiteral("1a2b3c")));

        const QByteArray host = "/srv/Projects/note.md";
        if (::setxattr(QFile::encodeName(file).constData(), "user.document-portal.host-path", host.constData(),
                       size_t(host.size()), 0) != 0)
            QSKIP("This file system keeps no user attributes");
        QCOMPARE(paths::folderName(file), QStringLiteral("Projects"));
        QCOMPARE(paths::location(file), QString::fromLatin1(host));
    }

    void thePortalMountedByFlatpakIsNeverShown()
    {
        const QString shared = QStringLiteral("/run/flatpak/doc/1a2b3c/Notes");
        QCOMPARE(paths::location(shared), QStringLiteral("Notes"));
        QCOMPARE(paths::location(shared + QStringLiteral("/Drafts")), QStringLiteral("Notes/Drafts"));
        QCOMPARE(paths::folderName(shared + QStringLiteral("/a.md")), QStringLiteral("Notes"));
        QCOMPARE(paths::folderName(QStringLiteral("/run/flatpak/doc/1a2b3c/a.md")), QStringLiteral("Folder"));
    }

    void navigationWaitsForAnExplicitDraftDecision()
    {
        PreferencesSession session;
        session.begin({});
        DocumentPreferences draft = session.draft();
        draft.fontSize = 18;
        session.setDraft(draft);
        int navigations = 0;

        session.requestNavigation([&] { ++navigations; });
        QCOMPARE(navigations, 0);
        QVERIFY(session.isConfirmingNavigation());
        session.cancelNavigation();
        QCOMPARE(session.draft().fontSize, 18.0);
        QCOMPARE(navigations, 0);

        session.requestNavigation([&] { ++navigations; });
        session.discardAndContinue();
        QCOMPARE(navigations, 1);
        QVERIFY(!session.hasPendingChanges());
        QVERIFY(!session.isConfirmingNavigation());
    }

    void profileEditAlsoGuardsNavigation()
    {
        PreferencesSession session;
        session.begin({});
        session.setUnsavedProfile(true);
        bool left = false;
        session.requestNavigation([&] { left = true; });
        QVERIFY(!left);
        session.cancelNavigation();
        QVERIFY(session.hasUnsavedProfile());
        session.requestNavigation([&] { left = true; });
        session.discardAndContinue();
        QVERIFY(left);
        QVERIFY(!session.hasUnsavedProfile());
    }

    void draftMergesOnlyEditedFields()
    {
        using Format = DocumentPreferences::PageFormat;
        DocumentPreferences start;
        start.pageFormat = Format::A4;
        PreferencesSession session;
        session.begin(start);
        DocumentPreferences draft = start;
        draft.loadRemoteImages = true;
        draft.fontSize = 20;
        session.setDraft(draft);

        DocumentPreferences elsewhere = start;
        elsewhere.pageFormat = Format::Letter;
        elsewhere.rightToLeft = true;
        session.adoptDefaults(elsewhere);
        QVERIFY(session.hasDocumentChanges());
        QVERIFY(!session.baseline().loadRemoteImages);
        QVERIFY(session.draft().loadRemoteImages);
        const DocumentPreferences merged = session.mergedOver(elsewhere);
        QCOMPARE(merged.pageFormat, Format::Letter);
        QVERIFY(merged.rightToLeft);
        QCOMPARE(merged.fontSize, 20.0);
        QVERIFY(merged.loadRemoteImages);
        session.didApply(merged);
        QVERIFY(!session.hasPendingChanges());
    }

    void searchFindsSettingsByEveryWord()
    {
        const auto found = [](const QString &query) {
            QStringList ids;
            for (const PreferenceEntry &entry : PreferenceEntry::all())
                if (entry.matches(query))
                    ids << entry.id;
            return ids;
        };
        const QList<std::pair<QString, QString>> cases = {
            {QStringLiteral("startup"), QStringLiteral("resume")},
            {QStringLiteral("hidden files"), QStringLiteral("hidden-files")},
            {QStringLiteral("font family"), QStringLiteral("body-font")},
            {QStringLiteral("API key"), QStringLiteral("ai-key")},
            {QStringLiteral("max rounds"), QStringLiteral("ai-rounds")},
            {QStringLiteral("context tokens"), QStringLiteral("ai-context")},
            {QStringLiteral("restore points"), QStringLiteral("history")},
        };
        for (const auto &[query, id] : cases)
            QVERIFY2(found(query).contains(id), qPrintable(query));
        QVERIFY(found(QStringLiteral("font nonexistentterm")).isEmpty());
    }

    void restylingMatchesAFreshRenderAndKeepsUndo()
    {
        DocumentTab tab;
        tab.resize(1000, 800);
        tab.show();
        QTextCursor cursor(tab.document());
        QVERIFY(md::replaceContent(tab.document(), md::parseDocument(kSample), md::RenderStyle::system(), false));
        cursor.movePosition(QTextCursor::End);
        cursor.insertText(QStringLiteral(" More."));
        tab.document()->setModified(false);
        const QString markdown = tab.markdown();
        const int steps = tab.document()->availableUndoSteps();
        QVERIFY(steps > 0);

        DocumentPreferences look = changedLook();
        const auto compareWithFresh = [&](const char *when) {
            QTextDocument fresh;
            fresh.setDocumentMargin(tab.document()->documentMargin());
            md::renderToDocument(md::documentToModel(tab.document()), &fresh, md::RenderStyle::system(look));
            fresh.documentLayout()->setPaintDevice(tab.document()->documentLayout()->paintDevice());
            fresh.setPageSize(tab.document()->pageSize());
            md::DocumentLayout::of(&fresh)->setTopGutter(Studio::Metrics::pageGutter);
            const auto live = shown(tab.document()), expected = shown(&fresh);
            QVERIFY2(live.size() == expected.size(), when);
            for (int i = 0; i < live.size(); ++i)
                if (live[i] != expected[i]) {
                    qWarning() << when << i << live[i].rect << live[i].lines << "expected" << expected[i].rect
                               << expected[i].lines;
                    QVERIFY(false);
                }
        };

        tab.setPreferences(look);
        compareWithFresh("restyled");
        QCOMPARE(tab.document()->availableUndoSteps(), steps);
        QVERIFY(!tab.document()->isModified());
        QCOMPARE(tab.markdown(), markdown);

        cursor.insertText(QStringLiteral(" Typed."));
        compareWithFresh("typed");
        cursor.insertBlock();
        tab.undo();
        tab.undo();
        compareWithFresh("undone");
        tab.redo();
        compareWithFresh("redone");
        look = DocumentPreferences();
        tab.setPreferences(look);
        compareWithFresh("back");
    }

    void aNewDocumentTakesTheNewLineHeight()
    {
        DocumentTab tab, fresh;
        tab.setPreferences(changedLook());
        const auto caret = [](const DocumentTab &t) { return t.document()->begin().layout()->lineAt(0).height(); };
        const qreal empty = caret(tab);
        QTextCursor(tab.document()).insertText(QStringLiteral("Text"));
        QCOMPARE(empty, caret(tab));
        QVERIFY(empty > caret(fresh));
    }

    void terminalCursorWidensTheCaretInBothViews()
    {
        DocumentTab tab;
        const auto width = [&] { return tab.document()->documentLayout()->property("cursorWidth").toInt(); };
        QCOMPARE(width(), 1);
        AppPreferences::terminalCursor.set(true);
        tab.applyCaretWidth();
        QCOMPARE(width(), 3);
        tab.toggleSourceMode();
        QCOMPARE(width(), 3);
        AppPreferences::terminalCursor.set(false);
        tab.applyCaretWidth();
        QCOMPARE(width(), 1);
    }

    void rightToLeftMirrorsTheDocument()
    {
        DocumentPreferences rtl;
        rtl.rightToLeft = true;
        QTextDocument left, right;
        md::renderToDocument(md::parseDocument(kSample), &left, md::RenderStyle::system());
        md::renderToDocument(md::parseDocument(kSample), &right, md::RenderStyle::system(rtl));
        const auto *a = md::DocumentLayout::of(&left), *b = md::DocumentLayout::of(&right);
        const QList<md::DocumentLayout::Node> ltr = a->nodes(), mirrored = b->nodes();
        QCOMPARE(mirrored.size(), ltr.size());
        const qreal sum = ltr.first().rect.left() + ltr.first().rect.right();
        const auto flip = [sum](const QRectF &r) { return QRectF(sum - r.right(), r.top(), r.width(), r.height()); };
        for (int i = 0; i < ltr.size(); ++i) {
            QCOMPARE(mirrored[i].rect, flip(ltr[i].rect));
            if (ltr[i].table) {
                for (int column = 0; column < 3; ++column)
                    QCOMPARE(b->cellRect(mirrored[i].table, 1, column), flip(a->cellRect(ltr[i].table, 1, column)));
                for (int column = 0; column < 3; ++column) {
                    const QTextCursor cell = mirrored[i].table->cellAt(1, column).firstCursorPosition();
                    const QRectF rect = b->cellRect(mirrored[i].table, 1, column);
                    QVERIFY(rect.contains(b->blockBoundingRect(cell.block()).center()));
                    const int hit = b->hitTest(rect.center(), Qt::FuzzyHit);
                    QCOMPARE(mirrored[i].table->cellAt(hit).column(), column);
                }
                continue;
            }
            QCOMPARE(b->checkboxRect(mirrored[i].block).isEmpty(), a->checkboxRect(ltr[i].block).isEmpty());
            if (!a->checkboxRect(ltr[i].block).isEmpty())
                QCOMPARE(b->checkboxRect(mirrored[i].block), flip(a->checkboxRect(ltr[i].block)));
            // Text after a list marker starts at the mirrored content edge.
            const QString text = ltr[i].block.text();
            const int tab = int(text.indexOf(QLatin1Char('\t')));
            if (tab < 0)
                continue;
            const QTextLine from = ltr[i].block.layout()->lineAt(0), to = mirrored[i].block.layout()->lineAt(0);
            const qreal expected = sum - from.cursorToX(tab + 1);
            // Latin text sits left of that edge and runs away from it.
            qreal edge = 0;
            for (int at = tab + 1; at <= text.size(); ++at)
                edge = qMax(edge, to.cursorToX(at));
            QVERIFY2(qAbs(edge - expected) < 1, qPrintable(QStringLiteral("%1: %2 expected %3").arg(text).arg(edge).arg(expected)));
        }
        const auto surfacesA = a->surfaces(), surfacesB = b->surfaces();
        QCOMPARE(surfacesB.size(), surfacesA.size());
        for (int i = 0; i < surfacesA.size(); ++i) {
            QCOMPARE(surfacesB[i].band, flip(surfacesA[i].band));
            if (!surfacesA[i].bar.isEmpty())
                QCOMPARE(surfacesB[i].bar, flip(surfacesA[i].bar));
        }
        QCOMPARE(md::serializeDocument(md::documentToModel(&right)), md::serializeDocument(md::documentToModel(&left)));
    }

    void wordExportFollowsThePreferences()
    {
        const md::Document doc = md::parseDocument(kSample);
        DocumentPreferences look = changedLook();
        look.fontSize = 24;
        look.pageFormat = DocumentPreferences::PageFormat::Letter;
        look.rightToLeft = true;
        const QByteArray word = Export::word(doc, look);
        QVERIFY(word.contains("w:w=\"12240\" w:h=\"15840\""));
        QVERIFY(word.contains("<w:pPr><w:bidi/>"));
        QVERIFY(word.contains("<w:bidiVisual/>"));
        QVERIFY(word.contains("w:ascii=\"Cantarell\""));
        QVERIFY(word.contains("w:cs=\"Noto Sans\"/><w:b/><w:sz w:val=\"128\"/>"));
        QVERIFY(!Export::word(doc, DocumentPreferences()).contains("<w:bidi/>"));
    }

private:
    QTemporaryDir m_settings;
};

QTEST_MAIN(PreferencesTest)
#include "PreferencesTest.moc"
