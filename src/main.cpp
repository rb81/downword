#include "MainWindow.h"
#include "SettingsMirror.h"
#include "SingleInstance.h"
#include "Timing.h"

#include <QApplication>
#include <QFileInfo>
#include <QIcon>
#include <QMetaEnum>
#include <QSize>
#include <QStandardPaths>
#include <QTimer>

#include <optional>

namespace {

class Application : public QApplication
{
public:
    using QApplication::QApplication;

    bool notify(QObject *receiver, QEvent *event) override
    {
        if (!timingLog().isInfoEnabled())
            return QApplication::notify(receiver, event);
        // Taken first: handling the event may delete either of them.
        const QByteArray name = receiver->metaObject()->className();
        const int type = event->type();
        QElapsedTimer timer;
        timer.start();
        const bool handled = QApplication::notify(receiver, event);
        if (timer.elapsed() >= 50)
            qCInfo(timingLog).noquote() << "slow event" << QMetaEnum::fromType<QEvent::Type>().valueToKey(type)
                                        << "on" << name << timer.elapsed() << "ms";
        return handled;
    }
};

} // namespace

int main(int argc, char *argv[])
{
    Application app(argc, argv);
    QApplication::setApplicationName("Downword");
    QApplication::setApplicationDisplayName("Downword");
    QApplication::setOrganizationDomain("downword.app");
    QApplication::setDesktopFileName("io.github.rb81.downword");
    QApplication::setApplicationVersion(APP_VERSION);

    // Window-bar icon from the bundled artwork: the installed theme icon only
    // covers launchers and the Wayland app-id lookup, not _NET_WM_ICON.
    QIcon appIcon;
    for (const int size : {64, 128, 256, 512})
        appIcon.addFile(QStringLiteral(":/appicon/%1.png").arg(size), QSize(size, size));
    QApplication::setWindowIcon(appIcon);

    // Files passed on the command line (e.g. from the file manager).
    QStringList paths;
    for (const QString &path : app.arguments().mid(1))
        paths << QFileInfo(path).absoluteFilePath();

    SingleInstance instance;
    if (instance.handOver(paths, qgetenv("XDG_ACTIVATION_TOKEN")))
        return 0;
    const bool primary = instance.listen();

    // Before the window, so that it outlives it and catches its last save.
    std::optional<SettingsMirror> settings;
    const QString runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (primary && !runtime.isEmpty())
        settings.emplace(runtime + QStringLiteral("/downword-settings"));

    MainWindow window;
    QObject::connect(&instance, &SingleInstance::opened, &window, &MainWindow::openFromLaunch);
    window.show();
    // Once the window is up, so questions about unsaved work appear over it.
    QTimer::singleShot(0, &window, [&] {
        if (primary) {
            window.startSession(paths);
            return;
        }
        // Another process owns the recovery data.
        for (const QString &path : std::as_const(paths))
            window.openPath(path);
    });

    return app.exec();
}
