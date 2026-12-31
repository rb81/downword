#include "DocumentTab.h"
#include "ScriptedClient.h"
#include "ai/ModelCatalog.h"
#include "ai/SecretStore.h"
#include "ai/Workspace.h"
#include "storage/Storage.h"
#include "studio/AssistantPane.h"

#include <QApplication>
#include <QDir>
#include <QPainter>
#include <QScreen>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>

// Renders the assistant pane and its windows in their various states.
// Usage: assistant_shot <directory> [width] [height]
// DOWNWORD_SHOT_DARK=1 renders the dark appearance.
int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    QTemporaryDir scratch;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, scratch.path());
    storage::setRoot(scratch.filePath(QStringLiteral("data")));
    Studio::setCurrentAppearance(qEnvironmentVariableIsSet("DOWNWORD_SHOT_DARK") ? Studio::Appearance::Dark
                                                                                 : Studio::Appearance::Light);
    app.setStyleSheet(Studio::styleSheet(Studio::currentPalette()));
    const QDir out(argc > 1 ? QString::fromLocal8Bit(argv[1]) : QStringLiteral("/tmp"));
    out.mkpath(QStringLiteral("."));
    const int width = argc > 2 ? QByteArray(argv[2]).toInt() : 320;
    const int height = argc > 3 ? QByteArray(argv[3]).toInt() : 760;

    ai::EphemeralSecretStore secrets;
    ai::ModelCatalog catalog;
    catalog.setFetch([](const ai::Request &, auto done) {
        done(ai::ModelCatalog::Response{0, {}, QStringLiteral("offline")});
    });
    ai::Settings settings(&secrets, &catalog);
    settings.addProvider(ai::ProviderKind::Ollama);
    settings.selectModel(QStringLiteral("gemma3:27b"));
    settings.makeSelectedDefault();

    DocumentTab document;
    document.replaceMarkdown(QStringLiteral("# The Work Behind the Work\n\nA practical guide to turning good ideas into "
                                        "progress.\n\n## Beginnings\n\nEvery project starts small.\n\n- A question\n"
                                        "- A problem\n- An idea\n\n## Next\n\nMomentum matters.\n"));
    ScriptedClient client;
    ai::Workspace workspace(&settings, &document, &client);
    AssistantPane pane(&settings);
    pane.setWorkspace(&workspace);
    pane.resize(width, height);
    pane.show();

    QList<QImage> shots;
    const auto shoot = [&](const QString &name) {
        QTest::qWait(120);
        QImage image(pane.size(), QImage::Format_RGB32);
        pane.render(&image);
        // Popups are windows of their own.
        QPainter painter(&image);
        for (QWidget *window : QApplication::topLevelWidgets())
            if (window->isVisible() && window->windowType() == Qt::Popup)
                window->render(&painter, window->pos() - pane.mapToGlobal(QPoint()));
        painter.end();
        image.save(out.filePath(name + QStringLiteral(".png")));
        shots.append(image);
    };
    const auto closePopups = [] {
        while (QWidget *popup = QApplication::activePopupWidget())
            popup->close();
    };
    const auto ask = [&](const QString &text) {
        pane.composer()->field()->setPlainText(text);
        QTest::keyClick(pane.composer()->field(), Qt::Key_Return);
        QTest::qWait(50);
    };

    shoot(QStringLiteral("consent"));
    settings.setConsent(true);
    shoot(QStringLiteral("welcome"));

    QImage photo(300, 200, QImage::Format_RGB32);
    photo.fill(QColor(120, 160, 200));
    photo.save(scratch.filePath(QStringLiteral("reference-photo.png")));
    QFile notes(scratch.filePath(QStringLiteral("a rather long name for meeting notes.md")));
    if (notes.open(QIODevice::WriteOnly))
        notes.write(QByteArray("Notes from the meeting. ").repeated(40));
    notes.close();
    pane.composer()->field()->setPlainText(QStringLiteral("Compare these with the introduction, then suggest a better "
                                                          "opening that keeps the tone."));
    pane.composer()->addFiles({scratch.filePath(QStringLiteral("reference-photo.png")), notes.fileName()});
    QTest::qWait(300);
    shoot(QStringLiteral("composing"));
    client.script = {say(QStringLiteral(
        "The introduction is **clear** but a little flat. Three things would help:\n\n"
        "- Open with the *tension*, not the definition\n    - The notes already do this in their second line\n"
        "- Keep `progress` for the end\n- See [the guide](https://example.com)\n\n"
        "1. Start with the question\n2. Name the problem\n\n### A possible opening\n\n"
        "```\nGood ideas are common.\nFinished ones are not.\n```"))};
    QTest::keyClick(pane.composer()->field(), Qt::Key_Return);
    shoot(QStringLiteral("reply"));

    settings.setContextOverride(24'000);
    client.script = {edit(3, QStringLiteral("A practical guide to turning good ideas into progress."),
                          QStringLiteral("Good ideas are common. Finished ones are not.")),
                     edit(7, QStringLiteral("Every project starts small."), QStringLiteral("Every project starts small.\n\nThen it grows.")),
                     say(QStringLiteral("I rewrote the opening and added a line on growth."))};
    ask(QStringLiteral("Use it"));
    shoot(QStringLiteral("changes"));
    if (!pane.messageViews().isEmpty())
        for (auto *button : pane.messageViews().last()->findChildren<QAbstractButton *>())
            if (button->text().contains(QStringLiteral("tool call")))
                button->click();
    shoot(QStringLiteral("activities"));

    client.hold = true;
    ask(QStringLiteral("Now check the rest"));
    shoot(QStringLiteral("thinking"));
    emit client.contentReceived(QStringLiteral("Looking at the remaining sections"));
    shoot(QStringLiteral("streaming"));
    client.hold = false;
    client.script.clear();
    client.answer();
    shoot(QStringLiteral("failed"));

    pane.showChats();
    shoot(QStringLiteral("chats"));
    closePopups();
    pane.showModels(true);
    shoot(QStringLiteral("models"));
    pane.showModels(false);
    for (auto *button : pane.composer()->findChildren<Studio::ContextButton *>())
        button->click();
    shoot(QStringLiteral("context"));
    closePopups();
    workspace.newChat();
    for (auto *button : pane.composer()->findChildren<Studio::IconButton *>())
        if (button->iconName() == QStringLiteral("paperclip"))
            button->click();
    shoot(QStringLiteral("attachments"));
    closePopups();

    // Everything at a glance.
    constexpr int kColumns = 5, kGap = 8;
    const int rows = (int(shots.size()) + kColumns - 1) / kColumns;
    QImage sheet(kColumns * (width + kGap), rows * (height + kGap), QImage::Format_RGB32);
    sheet.fill(Qt::darkGray);
    QPainter painter(&sheet);
    for (int i = 0; i < shots.size(); ++i)
        painter.drawImage(i % kColumns * (width + kGap), i / kColumns * (height + kGap), shots[i]);
    painter.end();
    sheet.save(out.filePath(QStringLiteral("sheet.png")));

    Studio::CheckpointsDialog dialog(&workspace, {});
    dialog.show();
    QTest::qWait(100);
    dialog.grab().save(out.filePath(QStringLiteral("checkpoints.png")));
    return 0;
}
