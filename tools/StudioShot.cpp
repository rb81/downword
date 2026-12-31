#include "MainWindow.h"
#include "DocumentTab.h"
#include "storage/Storage.h"
#include "studio/Banner.h"
#include "studio/PreferencesControls.h"
#include "studio/PreferencesView.h"
#include "studio/SearchPane.h"
#include "studio/WorkspacePane.h"
#include "studio/StudioPaneComponents.h"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QPixmap>
#include <QSettings>
#include <QTimer>

// Renders the MainWindow with a sample document to a PNG.
// Usage: studio_shot <output.png> [width] [height] [paneIndex]
// paneIndex shows that sidebar pane (rail order); omit to leave panes closed.
// DOWNWORD_SHOT_DOCUMENT shows another document.
// Pane 1 (Workspace) stages a sample folder; pane 3 (Search) types a query,
// or the fifth argument, and searches the workspace when there is a sixth.
// Panes 10 to 13 are the Settings pages; a fifth argument opens the setting
// found by that search. DOWNWORD_SHOT_DARK=1 renders the dark appearance,
// DOWNWORD_SHOT_BANNERS=1 the notices above the document.
// Settings are redirected to a scratch directory so the tool never touches
// the developer's real configuration.
int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                       QStringLiteral("/tmp/downword-shot-settings"));

    storage::setRoot(QStringLiteral("/tmp/downword-shot-data"));

    const QString outPath = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QStringLiteral("/tmp/studio.png");
    const int width = argc > 2 ? QString::fromLocal8Bit(argv[2]).toInt() : 1280;
    const int height = argc > 3 ? QString::fromLocal8Bit(argv[3]).toInt() : 860;
    const int pane = argc > 4 ? QString::fromLocal8Bit(argv[4]).toInt() : -1;

    // Stage a sample workspace folder for the Workspace pane.
    const QString workspaceDir = QStringLiteral("/tmp/downword-shot-workspace");
    QDir().mkpath(workspaceDir + QStringLiteral("/notes"));
    QDir().mkpath(workspaceDir + QStringLiteral("/projects/alpha"));
    const auto writeFile = [](const QString &path, const QByteArray &content) {
        QFile f(path);
        if (f.open(QIODevice::WriteOnly)) {
            f.write(content);
            f.close();
        }
    };
    writeFile(workspaceDir + QStringLiteral("/welcome.md"), "# Welcome\n\nStart here.\n");
    writeFile(workspaceDir + QStringLiteral("/notes/meeting.md"), "# Meeting notes\n\n- item\n");
    writeFile(workspaceDir + QStringLiteral("/notes/reading.md"), "# Reading list\n");
    writeFile(workspaceDir + QStringLiteral("/projects/alpha/plan.md"), "# Alpha plan\n");
    writeFile(workspaceDir + QStringLiteral("/projects/alpha/spec.md"), "# Alpha spec\n");
    if (pane == 1 || qEnvironmentVariableIsSet("DOWNWORD_SHOT_WORKSPACE"))
        QSettings().setValue(QStringLiteral("workspace/root"),
                             qEnvironmentVariable("DOWNWORD_SHOT_WORKSPACE", workspaceDir));

    Studio::setCurrentAppearance(qEnvironmentVariableIsSet("DOWNWORD_SHOT_DARK")
                                     ? Studio::Appearance::Dark : Studio::Appearance::Light);
    MainWindow w;
    w.resize(width, height);

    const QString sample = QStringLiteral(
        "# The Work Behind the Work\n"
        "\n"
        "A practical guide to turning good ideas into meaningful progress.\n"
        "\n"
        "> The best work rarely begins with certainty.\n"
        "> It begins with a question worth exploring.\n"
        "\n"
        "## Why beginnings are hard\n"
        "\n"
        "Every meaningful project starts as something small: a flicker of curiosity, "
        "a stubborn itch, a half-formed sketch scribbled in the margin of an ordinary day. "
        "Most of the time, it arrives without a plan, without a timeline, and without any "
        "guarantee that it will go anywhere at all.\n"
        "\n"
        "Some of the best beginnings look like this:\n"
        "\n"
        "- A question you cannot stop thinking about\n"
        "- A problem that deserves a better solution\n"
        "- A rough idea waiting for structure\n"
        "\n"
        "### The question worth exploring\n"
        "\n"
        "Ideas, however, are rarely the scarce resource. Almost everyone has a dozen of them "
        "tucked away in notebooks, folders, and late-night thoughts. The real difference lies "
        "in what happens next.\n"
        "\n"
        "## The shape of a start\n"
        "\n"
        "The challenge is not always finding more ideas. It is creating the clarity and "
        "momentum to develop the ones that matter.\n"
        "\n"
        "```swift\n"
        "let x = 1\n"
        "let y = 2\n"
        "```\n"
        "\n"
        "| left | center | right |\n"
        "| :--- | :----: | ----: |\n"
        "| a | b | c |\n"
        "| longer cell | **bold** | `code` |\n"
        "\n"
        "---\n"
        "\n"
        "Trailing paragraph after the divider.\n");

    const QString path = QStringLiteral("/tmp/studio-sample.md");
    writeFile(path, sample.toUtf8());
    w.openPath(qEnvironmentVariable("DOWNWORD_SHOT_DOCUMENT", path));

    if (qEnvironmentVariableIsSet("DOWNWORD_SHOT_BANNERS")) {
        w.findChild<DocumentTab *>()->setLocked(true);
        auto *usage = w.findChild<Studio::Banner *>(QStringLiteral("usageBanner"));
        usage->setText(QStringLiteral("Downword is storing 312 MB of chats, restore points and settings for your documents."));
        usage->show();
    }

    if (pane >= 10)
        w.showPreferences(Studio::PreferencesCategory(pane - 10));
    else if (pane >= 0)
        w.showPane(pane);

    // Type a query into the Search pane so the shot shows real results.
    if (pane == 3) {
        if (auto *searchPane = w.findChild<SearchPane *>()) {
            const auto fields = searchPane->findChildren<SearchField *>();
            if (!fields.isEmpty())
                fields.first()->setText(argc > 5 ? QString::fromLocal8Bit(argv[5]) : QStringLiteral("work"));
            if (argc > 6)
                emit searchPane->findChild<Studio::SegmentedControl *>()->selected(1);
        }
    }

    w.show();

    if (pane == 1 && argc > 5)
        w.findChild<WorkspacePane *>()->findChild<SearchField *>()->setText(QString::fromLocal8Bit(argv[5]));
    if (qEnvironmentVariableIsSet("DOWNWORD_SHOT_QUICK_OPEN"))
        w.showQuickOpen(qEnvironmentVariable("DOWNWORD_SHOT_QUICK_OPEN"));

    if (pane >= 10 && argc > 5) {
        w.findChild<Studio::PreferencesView *>()->findChild<SearchField *>()->setText(
            QString::fromLocal8Bit(argv[5]));
        if (argc > 6) {
            QTimer::singleShot(200, &w, [&w] {
                if (auto *result = w.findChild<QAbstractButton *>(QStringLiteral("searchResult")))
                    result->click();
            });
        }
    }

    QTimer::singleShot(1500, [&] {
        QPixmap pix(w.size());
        pix.fill(Qt::white);
        w.render(&pix);
        pix.save(outPath);
        app.quit();
    });

    return app.exec();
}
