#pragma once

#include <QSettings>
#include <QString>

// How a document looks. The stored copy holds the defaults that every
// document without its own choices follows.
struct DocumentPreferences
{
    enum class PageFormat { A4, Letter };

    static constexpr double kMinimumFontSize = 8;
    static constexpr double kMaximumFontSize = 72;

    QString bodyFont;    // empty: the system's
    QString headingFont; // empty: same as the body
    double fontSize = 12;
    PageFormat pageFormat = localPageFormat();
    bool rightToLeft = false;
    bool loadRemoteImages = false;

    static PageFormat localPageFormat(); // the paper used where the user is
    static DocumentPreferences defaults();
    void saveAsDefaults() const;

    // The sheet's width in pixels at 96 DPI and 100% zoom.
    int pageWidth() const { return pageFormat == PageFormat::Letter ? 816 : 794; }

    bool operator==(const DocumentPreferences &) const = default;
};

// Choices about the app itself, each read where it is used.
namespace AppPreferences {

struct Toggle
{
    const char *key;
    bool initially;
    // Older builds stored these under the "general/" group, which the INI backend
    // writes as the escaped [%General] section; a fresh process reads that back
    // capitalized ("General/..."), where a case-sensitive lookup never finds it.
    // Read the old spelling until the new key is written.
    const char *legacyKey = nullptr;

    bool isOn() const
    {
        const QSettings settings;
        if (settings.contains(QLatin1String(key)))
            return settings.value(QLatin1String(key)).toBool();
        if (legacyKey != nullptr && settings.contains(QLatin1String(legacyKey)))
            return settings.value(QLatin1String(legacyKey)).toBool();
        return initially;
    }

    void set(bool on) const
    {
        QSettings settings;
        settings.setValue(QLatin1String(key), on);
        if (legacyKey != nullptr)
            settings.remove(QLatin1String(legacyKey));
    }
};

inline constexpr Toggle terminalCursor{"app/terminalCursor", false, "General/terminalCursor"};
inline constexpr Toggle resumeSession{"app/resumeSession", true, "General/resumeSession"};
inline constexpr Toggle hiddenFilesInDialogs{"app/hiddenFilesInDialogs", false, "General/hiddenFilesInDialogs"};
inline constexpr Toggle aiFoldersInWorkspace{"app/aiFoldersInWorkspace", true, "General/aiFoldersInWorkspace"};
inline constexpr Toggle checkSpelling{"app/checkSpelling", true, "General/checkSpelling"};

} // namespace AppPreferences
