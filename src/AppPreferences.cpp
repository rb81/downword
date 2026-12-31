#include "AppPreferences.h"

#include <QLocale>

namespace {

// Keeps a value that equals the built-in one out of the file, so it follows
// later changes of the built-in one.
template<typename T>
void store(QSettings &settings, const char *key, const T &value, const T &builtIn)
{
    if (value == builtIn)
        settings.remove(QLatin1String(key));
    else
        settings.setValue(QLatin1String(key), value);
}

} // namespace

DocumentPreferences::PageFormat DocumentPreferences::localPageFormat()
{
    // The system's paper setting, in the order the C library reads it.
    QString name;
    for (const char *variable : {"LC_ALL", "LC_PAPER", "LANG"}) {
        name = qEnvironmentVariable(variable);
        if (!name.isEmpty())
            break;
    }
    // Where Letter is the paper, as listed by CLDR.
    static const QList<QLocale::Territory> letter{
        QLocale::UnitedStates, QLocale::UnitedStatesOutlyingIslands, QLocale::Canada, QLocale::Mexico,
        QLocale::Belize, QLocale::Chile, QLocale::Colombia, QLocale::CostaRica, QLocale::Guatemala,
        QLocale::Nicaragua, QLocale::Panama, QLocale::Philippines, QLocale::PuertoRico, QLocale::ElSalvador,
        QLocale::Venezuela};
    return !name.isEmpty() && letter.contains(QLocale(name).territory()) ? PageFormat::Letter : PageFormat::A4;
}

DocumentPreferences DocumentPreferences::defaults()
{
    const QSettings settings;
    DocumentPreferences p;
    p.bodyFont = settings.value(QStringLiteral("document/bodyFont")).toString().trimmed();
    p.headingFont = settings.value(QStringLiteral("document/headingFont")).toString().trimmed();
    bool valid = false;
    const double size = settings.value(QStringLiteral("document/fontSize"), p.fontSize).toDouble(&valid);
    if (valid)
        p.fontSize = qBound(kMinimumFontSize, size, kMaximumFontSize);
    const QString format = settings.value(QStringLiteral("document/pageFormat")).toString();
    if (format == QLatin1String("Letter") || format == QLatin1String("A4"))
        p.pageFormat = format == QLatin1String("A4") ? PageFormat::A4 : PageFormat::Letter;
    p.rightToLeft = settings.value(QStringLiteral("document/rightToLeft"), false).toBool();
    p.loadRemoteImages = settings.value(QStringLiteral("document/loadRemoteImages"), false).toBool();
    return p;
}

void DocumentPreferences::saveAsDefaults() const
{
    QSettings settings;
    store(settings, "document/bodyFont", bodyFont, QString());
    store(settings, "document/headingFont", headingFont, QString());
    store(settings, "document/fontSize", fontSize, DocumentPreferences().fontSize);
    const auto name = [](PageFormat format) {
        return format == PageFormat::Letter ? QStringLiteral("Letter") : QStringLiteral("A4");
    };
    store(settings, "document/pageFormat", name(pageFormat), name(localPageFormat()));
    store(settings, "document/rightToLeft", rightToLeft, false);
    store(settings, "document/loadRemoteImages", loadRemoteImages, false);
}
