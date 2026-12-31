#pragma once

#include "markdown/ImageSource.h"

#include <QByteArray>
#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QSet>
#include <QStringList>

class QNetworkAccessManager;
class QNetworkReply;
class QTimer;

// The images one document refers to: finds local files next to it, downloads
// those on the web when that is allowed, and decodes both at the size shown.
// Decoding happens in the background; the size comes from the file's header.
class DocumentImages : public QObject, public md::ImageSource
{
    Q_OBJECT
public:
    explicit DocumentImages(QObject *parent = nullptr);
    ~DocumentImages() override;

    // Where relative addresses start; empty for an untitled document.
    void setBaseDirectory(const QString &directory);
    QString baseDirectory() const { return m_base; }
    // Without permission, no server hears of the document.
    void setRemoteAllowed(bool allowed);
    bool remoteAllowed() const { return m_remoteAllowed; }
    // One image, without allowing the others.
    void loadRemote(const QString &url);
    void retry(const QString &url);
    void retryFailed();
    // Another document takes over: forgets every image and permission.
    void clear();
    // The document is shown at another scale: pictures read for a larger one
    // are read again.
    void refit();
    // Looks for local files that changed, appeared or went away.
    void recheck();
    // The addresses in the document now. Only these count below.
    void setReferences(const QSet<QString> &urls);

    int blockedCount() const { return count(md::ImageInfo::Blocked); }
    int loadingCount() const { return count(md::ImageInfo::Loading); }
    int failedCount() const { return count(md::ImageInfo::Failed); }

    md::ImageInfo info(const QString &url) override;
    QImage image(const QString &url, const QSize &pixels) override;

    // Reads the picture now, no larger than `pixels` when that isn't empty.
    QImage read(const QString &url, const QSize &pixels = {});
    // The file or downloaded bytes, when their format is one others can read
    // too; otherwise empty.
    QByteArray encoded(const QString &url, QByteArray *format);
    // The bytes of a web image that has been loaded, otherwise empty.
    QByteArray downloaded(const QString &url);

    // The file a local address stands for. One that moved is found by its old
    // address too.
    QString file(const QString &url) const;
    void setMoved(const QHash<QString, QString> &addresses) { m_moved = addresses; }

    static bool isRemote(const QString &url);
    // In points; empty when the file isn't an image.
    static QSizeF naturalSize(const QString &path);
    // The file a local address names; empty when it can't name one.
    static QString localPath(const QString &url, const QString &baseDirectory);

    static constexpr int kMaximumRedirects = 3;
    static constexpr qint64 kMaximumBytes = 50 * 1024 * 1024;

signals:
    void sizesChanged();   // the document has to be laid out again
    void picturesChanged(); // only what is painted changed
    void statusChanged();

private:
    struct Item
    {
        md::ImageInfo info;
        QString path;       // local
        QDateTime modified; // of the file when it was read
        qint64 bytes = 0;
        QByteArray data; // remote
        QImage image;
        QSize decoded; // the size asked for `image`
        QSize pixels;  // of the whole picture
        bool vector = false;
        bool decoding = false;
        int generation = 0; // later answers for an older one are dropped
        quint64 used = 0;
        QNetworkReply *reply = nullptr;
    };

    Item &itemFor(const QString &url);
    void resolve(const QString &url, Item &item);
    void resolveLocal(const QString &url, Item &item);
    void download(const QString &url, Item &item);
    void finishDownload(const QString &url, QNetworkReply *reply);
    void drop(Item &item);
    void trimCache(const QString &keep);
    int count(md::ImageInfo::State state) const;
    void announce(bool sizes);

    QHash<QString, Item> m_items;
    QSet<QString> m_references;
    QSet<QString> m_allowed; // loaded one by one
    QString m_base;
    QHash<QString, QString> m_moved; // old address to new
    bool m_remoteAllowed = false;
    bool m_sizesChanged = false;
    quint64 m_clock = 0;
    QNetworkAccessManager *m_network = nullptr;
    QTimer *m_announcer;
};

// The same images on paper: read in full and at once, with nothing to click.
class PrintedImages : public md::ImageSource
{
public:
    explicit PrintedImages(DocumentImages &images) : m_images(images) {}
    md::ImageInfo info(const QString &url) override { return m_images.info(url); }
    QImage image(const QString &url, const QSize &pixels) override { return m_images.read(url, pixels); }
    bool interactive() const override { return false; }

private:
    DocumentImages &m_images;
};
