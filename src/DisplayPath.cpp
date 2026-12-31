#include "DisplayPath.h"

#include "Timing.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <optional>
#include <sys/xattr.h>

namespace {

// What follows the portal's mount and its number for the document: the real
// names of the shared file or folder and what is inside it.
std::optional<QString> portalTail(const QString &path)
{
    QStringList mounts{QStringLiteral("/run/flatpak/doc/")};
    if (const QString runtime = qEnvironmentVariable("XDG_RUNTIME_DIR"); !runtime.isEmpty())
        mounts << runtime + QStringLiteral("/doc/");
    for (const QString &mount : std::as_const(mounts)) {
        if (!path.startsWith(mount))
            continue;
        QString rest = path.mid(mount.size());
        if (rest.startsWith(QLatin1String("by-app/")))
            rest = rest.section(QLatin1Char('/'), 2);
        return rest.section(QLatin1Char('/'), 1);
    }
    return std::nullopt;
}

// Set by the document portal (xdg-desktop-portal 1.19 and later).
QString hostPath(const QString &path)
{
    const SlowStep step(QStringLiteral("folder name lookup"), 10);
    QByteArray value(4096, '\0');
    const ssize_t length = ::getxattr(QFile::encodeName(path).constData(), "user.document-portal.host-path",
                                      value.data(), size_t(value.size()));
    if (length <= 0)
        return {};
    value.truncate(length);
    while (value.endsWith('\0'))
        value.chop(1);
    return QFile::decodeName(value);
}

} // namespace

namespace paths {

bool isPortal(const QString &path)
{
    return portalTail(path).has_value();
}

QString shown(const QString &path)
{
    return isPortal(path) ? hostPath(path) : path;
}

QString location(const QString &path)
{
    QString place = shown(path);
    if (place.isEmpty()) {
        const QString tail = *portalTail(path);
        return tail.isEmpty() ? QCoreApplication::translate("paths", "Location not shared by the system") : tail;
    }
    // Home is reached through a link on some systems, and either name may come up.
    const QString home = QDir::homePath();
    for (const QString &start : {home, QFileInfo(home).canonicalFilePath()})
        if (!start.isEmpty() && (place == start || place.startsWith(start + QLatin1Char('/'))))
            return place.replace(0, start.size(), QStringLiteral("~"));
    return place;
}

QString folderLocation(const QString &file)
{
    const QString host = shown(file);
    return location(QFileInfo(host.isEmpty() ? file : host).absolutePath());
}

QString folderName(const QString &file)
{
    const QString host = shown(file);
    const QString folder = QFileInfo(host.isEmpty() ? file : host).absolutePath();
    // The folder of a single shared file is only the portal's number for it.
    if (host.isEmpty() && isPortal(file) && !portalTail(file)->contains(QLatin1Char('/')))
        return QCoreApplication::translate("paths", "Folder");
    const QString name = QDir(folder).dirName();
    return name.isEmpty() ? folder : name;
}

} // namespace paths
