#pragma once

#include <QImage>
#include <QSize>
#include <QSizeF>
#include <QString>

namespace md {

struct ImageInfo
{
    enum State {
        Loaded,
        Loading,
        Blocked,       // on the web, and nothing was asked of its server
        Missing,
        MissingFolder,
        NeedsAccess,   // its folder can't be read
        Unreadable,    // there, but not an image
        Failed,        // the download failed
    };
    State state = Missing;
    QSizeF size; // of a loaded image, in points

    bool operator==(const ImageInfo &) const = default;
};

// Where a document layout gets the pictures it shows. The layout asks again
// whenever it needs one, so answers have to come at once.
class ImageSource
{
public:
    virtual ~ImageSource() = default;
    virtual ImageInfo info(const QString &url) = 0;
    // The picture for a place of `pixels`; null while it isn't ready. Any size
    // will do, since it is drawn to fit.
    virtual QImage image(const QString &url, const QSize &pixels) = 0;
    // What isn't available offers a way to fix that. Paper doesn't.
    virtual bool interactive() const { return true; }
};

} // namespace md
