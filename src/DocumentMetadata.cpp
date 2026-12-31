#include "DocumentMetadata.h"

namespace {

using PageFormat = DocumentPreferences::PageFormat;

template<typename T>
std::optional<T> differing(const T &value, const T &builtIn)
{
    return value == builtIn ? std::nullopt : std::optional<T>(value);
}

} // namespace

void DocumentMetadata::setPreferences(const DocumentPreferences &p, const DocumentPreferences &defaults)
{
    bodyFont = differing(p.bodyFont, defaults.bodyFont);
    headingFont = differing(p.headingFont, defaults.headingFont);
    fontSize = differing(p.fontSize, defaults.fontSize);
    pageFormat = differing(p.pageFormat, defaults.pageFormat);
    rightToLeft = differing(p.rightToLeft, defaults.rightToLeft);
    loadRemoteImages = differing(p.loadRemoteImages, defaults.loadRemoteImages);
}

DocumentPreferences DocumentMetadata::preferences(const DocumentPreferences &defaults) const
{
    DocumentPreferences p;
    p.bodyFont = bodyFont.value_or(defaults.bodyFont);
    p.headingFont = headingFont.value_or(defaults.headingFont);
    p.fontSize = fontSize.value_or(defaults.fontSize);
    p.pageFormat = pageFormat.value_or(defaults.pageFormat);
    p.rightToLeft = rightToLeft.value_or(defaults.rightToLeft);
    p.loadRemoteImages = loadRemoteImages.value_or(defaults.loadRemoteImages);
    return p;
}

bool DocumentMetadata::hasOwnPreferences() const
{
    return bodyFont || headingFont || fontSize || pageFormat || rightToLeft || loadRemoteImages;
}

QJsonObject DocumentMetadata::toJson() const
{
    QJsonObject object;
    if (bodyFont)
        object["bodyFont"] = *bodyFont;
    if (headingFont)
        object["headingFont"] = *headingFont;
    if (fontSize)
        object["fontSize"] = *fontSize;
    if (pageFormat)
        object["pageFormat"] = *pageFormat == PageFormat::Letter ? "Letter" : "A4";
    if (rightToLeft)
        object["rightToLeft"] = *rightToLeft;
    if (loadRemoteImages)
        object["loadRemoteImages"] = *loadRemoteImages;
    if (imageFolder)
        object["imageFolder"] = *imageFolder;
    if (zoom)
        object["zoom"] = *zoom;
    return object;
}

DocumentMetadata DocumentMetadata::fromJson(const QJsonObject &object)
{
    DocumentMetadata m;
    if (const auto value = object["bodyFont"]; value.isString())
        m.bodyFont = value.toString();
    if (const auto value = object["headingFont"]; value.isString())
        m.headingFont = value.toString();
    if (const auto value = object["fontSize"]; value.isDouble())
        m.fontSize = qBound(DocumentPreferences::kMinimumFontSize, value.toDouble(),
                            DocumentPreferences::kMaximumFontSize);
    if (const QString format = object["pageFormat"].toString(); format == QLatin1String("Letter"))
        m.pageFormat = PageFormat::Letter;
    else if (format == QLatin1String("A4"))
        m.pageFormat = PageFormat::A4;
    if (const auto value = object["rightToLeft"]; value.isBool())
        m.rightToLeft = value.toBool();
    if (const auto value = object["loadRemoteImages"]; value.isBool())
        m.loadRemoteImages = value.toBool();
    if (const auto value = object["imageFolder"]; value.isString())
        m.imageFolder = value.toString();
    if (const auto value = object["zoom"]; value.isDouble())
        m.zoom = qBound(0.5, value.toDouble(), 3.0);
    return m;
}
