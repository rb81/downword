#pragma once

#include "AppPreferences.h"

#include <QJsonObject>
#include <QString>

#include <optional>

// The choices made for one document. Anything not chosen follows the defaults,
// including when those change later.
struct DocumentMetadata
{
    std::optional<QString> bodyFont;
    std::optional<QString> headingFont;
    std::optional<double> fontSize;
    std::optional<DocumentPreferences::PageFormat> pageFormat;
    std::optional<bool> rightToLeft;
    std::optional<bool> loadRemoteImages;
    std::optional<QString> imageFolder; // where relative images start, if not beside the file
    std::optional<double> zoom; // none: fitted to the window

    // Keeps only what differs from the defaults.
    void setPreferences(const DocumentPreferences &preferences, const DocumentPreferences &defaults);
    DocumentPreferences preferences(const DocumentPreferences &defaults) const;
    bool hasOwnPreferences() const;

    QJsonObject toJson() const;
    static DocumentMetadata fromJson(const QJsonObject &object);

    bool operator==(const DocumentMetadata &) const = default;
};
