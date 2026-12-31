#include "DocumentImages.h"
#include "DisplayPath.h"

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPointer>
#include <QRegularExpression>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>
#include <QtEndian>

#include <algorithm>
#include <cmath>
#include <memory>

using md::ImageInfo;

namespace {

constexpr qint64 kCacheBytes = 256ll * 1024 * 1024;
constexpr int kTimeoutMs = 30000;

// Pixels per inch from the header: PNG pHYs or JPEG JFIF. 72 when unknown.
QSizeF density(const QByteArray &head)
{
    const auto *bytes = reinterpret_cast<const uchar *>(head.constData());
    const QSizeF unknown(72, 72);
    const auto checked = [&](qreal x, qreal y) {
        return x >= 1 && y >= 1 && x < 1e5 && y < 1e5 ? QSizeF(x, y) : unknown;
    };
    if (head.startsWith("\x89PNG\r\n\x1a\n")) {
        for (qsizetype at = 8; at + 12 <= head.size();) {
            const qsizetype length = qFromBigEndian<quint32>(bytes + at);
            const QByteArrayView type(head.constData() + at + 4, 4);
            if (type == "IDAT")
                break;
            if (type == "pHYs" && length == 9 && at + 17 <= head.size()) {
                if (bytes[at + 16] != 1)
                    break; // only a ratio
                return checked(qFromBigEndian<quint32>(bytes + at + 8) * 0.0254,
                               qFromBigEndian<quint32>(bytes + at + 12) * 0.0254);
            }
            at += length + 12;
        }
    } else if (head.startsWith("\xff\xd8\xff\xe0") && head.size() > 18 && head.mid(6, 5) == QByteArray("JFIF\0", 5)) {
        const qreal x = qFromBigEndian<quint16>(bytes + 14), y = qFromBigEndian<quint16>(bytes + 16);
        if (bytes[13] == 1)
            return checked(x, y);
        if (bytes[13] == 2)
            return checked(x * 2.54, y * 2.54);
    }
    return unknown;
}

// The picture's size in pixels and points, from its header alone.
bool measure(QIODevice *device, QSize *pixels, QSizeF *points, bool *vector)
{
    const QByteArray head = device->peek(64 * 1024);
    QImageReader reader(device);
    reader.setDecideFormatFromContent(true);
    *pixels = reader.size();
    if (!reader.canRead() || pixels->isEmpty())
        return false;
    *vector = reader.format().startsWith("svg");
    QSizeF perInch = density(head);
    if (reader.transformation() & QImageIOHandler::TransformationRotate90) {
        pixels->transpose();
        perInch.transpose();
    }
    *points = QSizeF(pixels->width() * 72 / perInch.width(), pixels->height() * 72 / perInch.height());
    return true;
}

QImage decode(QIODevice *device, const QSize &pixels)
{
    QImageReader reader(device);
    reader.setDecideFormatFromContent(true);
    reader.setAutoTransform(true);
    QSize whole = reader.size(), wanted = pixels;
    if (reader.transformation() & QImageIOHandler::TransformationRotate90)
        wanted.transpose();
    const bool vector = reader.format().startsWith("svg");
    if (!wanted.isEmpty() && (vector || wanted.width() < whole.width() || wanted.height() < whole.height()))
        reader.setScaledSize(wanted);
    return reader.read();
}

QImage decode(const QString &path, QByteArray data, const QSize &pixels)
{
    if (path.isEmpty()) {
        QBuffer buffer(&data);
        buffer.open(QIODevice::ReadOnly);
        return decode(&buffer, pixels);
    }
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? decode(&file, pixels) : QImage();
}

} // namespace

DocumentImages::DocumentImages(QObject *parent) : QObject(parent), m_announcer(new QTimer(this))
{
    // A layout may be asking right now, so the news waits for the event loop.
    m_announcer->setSingleShot(true);
    m_announcer->setInterval(0);
    connect(m_announcer, &QTimer::timeout, this, [this] {
        if (std::exchange(m_sizesChanged, false))
            emit sizesChanged();
        emit statusChanged();
    });
}

DocumentImages::~DocumentImages()
{
    for (Item &item : m_items)
        drop(item);
}

bool DocumentImages::isRemote(const QString &url)
{
    return url.startsWith(QLatin1String("http://"), Qt::CaseInsensitive)
        || url.startsWith(QLatin1String("https://"), Qt::CaseInsensitive);
}

QString DocumentImages::localPath(const QString &url, const QString &baseDirectory)
{
    QString path = url;
    if (url.startsWith(QLatin1String("file:"), Qt::CaseInsensitive)) {
        const QUrl parsed(url);
        if (!parsed.isLocalFile() || !parsed.host().isEmpty())
            return {};
        path = parsed.toLocalFile();
        return QDir::cleanPath(path);
    }
    const auto resolved = [&](const QString &name) {
        if (name.isEmpty() || (QDir::isRelativePath(name) && baseDirectory.isEmpty()))
            return QString();
        return QDir::cleanPath(QDir(baseDirectory).absoluteFilePath(name));
    };
    // An address is percent-encoded, but a name that only looks like one, or
    // that holds a “#” or “?”, still counts.
    const QString decoded = QUrl::fromPercentEncoding(path.toUtf8());
    const qsizetype suffix = path.indexOf(QRegularExpression(QStringLiteral("[?#]")));
    for (const QString &name : {decoded, path})
        if (const QString file = resolved(name); !file.isEmpty() && QFileInfo::exists(file))
            return file;
    return resolved(suffix < 0 ? decoded : QUrl::fromPercentEncoding(path.left(suffix).toUtf8()));
}

QString DocumentImages::file(const QString &url) const
{
    const QString path = localPath(url, m_base);
    const auto moved = m_moved.constFind(url);
    return moved == m_moved.cend() || QFileInfo::exists(path) ? path : localPath(*moved, m_base);
}

QSizeF DocumentImages::naturalSize(const QString &path)
{
    QFile opened(path);
    QSize pixels;
    QSizeF points;
    bool vector = false;
    return opened.open(QIODevice::ReadOnly) && measure(&opened, &pixels, &points, &vector) ? points : QSizeF();
}

void DocumentImages::setBaseDirectory(const QString &directory)
{
    if (m_base == directory)
        return;
    m_base = directory;
    for (auto it = m_items.begin(); it != m_items.end();) {
        if (isRemote(it.key())) {
            ++it;
            continue;
        }
        drop(*it);
        it = m_items.erase(it);
    }
    announce(true);
}

void DocumentImages::setRemoteAllowed(bool allowed)
{
    if (m_remoteAllowed == allowed)
        return;
    m_remoteAllowed = allowed;
    for (auto it = m_items.begin(); it != m_items.end();) {
        // What is already here stays; nothing new is fetched.
        const bool undecided = isRemote(it.key())
            && (allowed ? it->info.state == ImageInfo::Blocked : it->info.state != ImageInfo::Loaded);
        if (!undecided) {
            ++it;
            continue;
        }
        drop(*it);
        it = m_items.erase(it);
    }
    announce(true);
}

void DocumentImages::loadRemote(const QString &url)
{
    m_allowed.insert(url);
    retry(url);
}

void DocumentImages::retry(const QString &url)
{
    if (const auto it = m_items.find(url); it != m_items.end()) {
        drop(*it);
        m_items.erase(it);
    }
    announce(true);
}

void DocumentImages::retryFailed()
{
    for (const QString &url : m_items.keys())
        if (m_items[url].info.state == ImageInfo::Failed)
            retry(url);
}

void DocumentImages::clear()
{
    for (Item &item : m_items)
        drop(item);
    m_items.clear();
    m_references.clear();
    m_allowed.clear();
    m_remoteAllowed = false;
    announce(true);
}

void DocumentImages::refit()
{
    for (Item &item : m_items)
        item.decoded = {};
}

void DocumentImages::recheck()
{
    bool changed = false;
    for (const QString &url : m_items.keys()) {
        if (isRemote(url))
            continue;
        Item &item = m_items[url];
        Item now;
        const QFileInfo file(item.path);
        const bool same = item.info.state == ImageInfo::Loaded || item.info.state == ImageInfo::Unreadable
            ? file.exists() && file.lastModified() == item.modified && file.size() == item.bytes
            : (resolveLocal(url, now), now.info.state == item.info.state);
        if (same)
            continue;
        drop(item);
        m_items.remove(url);
        changed = true;
    }
    if (changed)
        announce(true);
}

void DocumentImages::setReferences(const QSet<QString> &urls)
{
    if (m_references == urls)
        return;
    m_references = urls;
    for (const QString &url : urls)
        itemFor(url);
    announce(false);
}

int DocumentImages::count(ImageInfo::State state) const
{
    return int(std::count_if(m_references.begin(), m_references.end(), [&](const QString &url) {
        const auto it = m_items.constFind(url);
        return it != m_items.cend() && it->info.state == state;
    }));
}

void DocumentImages::announce(bool sizes)
{
    m_sizesChanged |= sizes;
    m_announcer->start();
}

DocumentImages::Item &DocumentImages::itemFor(const QString &url)
{
    auto it = m_items.find(url);
    if (it == m_items.end()) {
        it = m_items.insert(url, Item());
        resolve(url, *it);
        m_announcer->start();
    }
    return *it;
}

void DocumentImages::resolve(const QString &url, Item &item)
{
    if (!isRemote(url)) {
        resolveLocal(url, item);
    } else if (m_remoteAllowed || m_allowed.contains(url)) {
        download(url, item);
    } else {
        item.info.state = ImageInfo::Blocked;
    }
}

void DocumentImages::resolveLocal(const QString &url, Item &item)
{
    item.path = file(url);
    if (item.path.isEmpty()) {
        item.info.state = ImageInfo::Missing;
        return;
    }
    const QFileInfo file(item.path);
    if (!file.exists()) {
        const QFileInfo folder(file.absolutePath());
        // A sandboxed app opens a document without its neighbours.
        if (paths::isPortal(item.path))
            item.info.state = ImageInfo::NeedsAccess;
        else if (!folder.exists())
            item.info.state = ImageInfo::MissingFolder;
        else
            item.info.state = folder.isExecutable() ? ImageInfo::Missing : ImageInfo::NeedsAccess;
        return;
    }
    item.modified = file.lastModified();
    item.bytes = file.size();
    if (!file.isReadable()) {
        item.info.state = ImageInfo::NeedsAccess;
        return;
    }
    QFile opened(item.path);
    const bool readable = file.isFile() && opened.open(QIODevice::ReadOnly)
        && measure(&opened, &item.pixels, &item.info.size, &item.vector);
    item.info.state = readable ? ImageInfo::Loaded : ImageInfo::Unreadable;
}

void DocumentImages::download(const QString &url, Item &item)
{
    item.info.state = ImageInfo::Loading;
    const QUrl address(url);
    if (!address.isValid() || address.host().isEmpty()) {
        item.info.state = ImageInfo::Failed;
        return;
    }
    if (!m_network) {
        m_network = new QNetworkAccessManager(this);
        m_network->setAutoDeleteReplies(false);
    }
    QNetworkRequest request(address);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setMaximumRedirectsAllowed(kMaximumRedirects);
    request.setTransferTimeout(kTimeoutMs);
    // Nothing that would let a server recognize the reader.
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::AuthenticationReuseAttribute, QNetworkRequest::Manual);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Downword"));
    request.setRawHeader("Accept", "image/*");
    QNetworkReply *reply = m_network->get(request);
    item.reply = reply;
    connect(reply, &QNetworkReply::downloadProgress, reply, [reply](qint64 received, qint64 total) {
        if (received > kMaximumBytes || total > kMaximumBytes)
            reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [this, url, reply] { finishDownload(url, reply); });
}

void DocumentImages::finishDownload(const QString &url, QNetworkReply *reply)
{
    reply->deleteLater();
    const auto it = m_items.find(url);
    if (it == m_items.end() || it->reply != reply)
        return;
    it->reply = nullptr;
    it->info.state = ImageInfo::Failed;
    if (reply->error() == QNetworkReply::NoError) {
        it->data = reply->readAll();
        QBuffer buffer(&it->data);
        buffer.open(QIODevice::ReadOnly);
        const bool readable = measure(&buffer, &it->pixels, &it->info.size, &it->vector);
        it->info.state = readable ? ImageInfo::Loaded : ImageInfo::Unreadable;
        if (it->info.state != ImageInfo::Loaded)
            it->data.clear();
    }
    announce(true);
}

void DocumentImages::drop(Item &item)
{
    if (QNetworkReply *reply = std::exchange(item.reply, nullptr)) {
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
}

ImageInfo DocumentImages::info(const QString &url)
{
    return itemFor(url).info;
}

QImage DocumentImages::image(const QString &url, const QSize &pixels)
{
    Item &item = itemFor(url);
    item.used = ++m_clock;
    // One picture serves every place that shows it, so it only grows.
    const auto covers = [&item](const QSize &size) {
        return item.decoded.width() >= size.width() && item.decoded.height() >= size.height();
    };
    if (item.info.state != ImageInfo::Loaded || item.decoding || pixels.isEmpty()
        || (!item.image.isNull() && (covers(pixels) || (!item.vector && covers(item.pixels)))))
        return item.image;

    item.decoding = true;
    item.generation = int(++m_clock);
    const QPointer<DocumentImages> self(this);
    QThreadPool::globalInstance()->start(
        [self, url, pixels, path = item.path, data = item.data, generation = item.generation] {
            const QImage image = decode(path, data, pixels);
            QMetaObject::invokeMethod(qApp, [self, url, pixels, image, generation] {
                if (!self)
                    return;
                const auto it = self->m_items.find(url);
                if (it == self->m_items.end() || it->generation != generation)
                    return;
                it->decoding = false;
                it->decoded = pixels;
                it->image = image;
                if (image.isNull()) {
                    it->info.state = ImageInfo::Unreadable;
                    self->announce(true);
                    return;
                }
                self->trimCache(url);
                emit self->picturesChanged();
            }, Qt::QueuedConnection);
        });
    return item.image;
}

// Forgets the pictures drawn longest ago. They are decoded again when needed.
void DocumentImages::trimCache(const QString &keep)
{
    qint64 total = 0;
    QList<QString> drawn;
    for (auto it = m_items.cbegin(); it != m_items.cend(); ++it) {
        total += it->image.sizeInBytes();
        if (!it->image.isNull() && it.key() != keep)
            drawn.append(it.key());
    }
    std::sort(drawn.begin(), drawn.end(),
              [this](const QString &a, const QString &b) { return m_items[a].used < m_items[b].used; });
    for (const QString &url : std::as_const(drawn)) {
        if (total <= kCacheBytes)
            break;
        Item &item = m_items[url];
        total -= item.image.sizeInBytes();
        item.image = {};
        item.decoded = {};
    }
}

QImage DocumentImages::read(const QString &url, const QSize &pixels)
{
    const Item &item = itemFor(url);
    return item.info.state == ImageInfo::Loaded ? decode(item.path, item.data, pixels) : QImage();
}

QByteArray DocumentImages::downloaded(const QString &url)
{
    const Item &item = itemFor(url);
    return item.info.state == ImageInfo::Loaded ? item.data : QByteArray();
}

QByteArray DocumentImages::encoded(const QString &url, QByteArray *format)
{
    const Item &item = itemFor(url);
    if (item.info.state != ImageInfo::Loaded)
        return {};
    QByteArray bytes = item.data;
    if (!item.path.isEmpty()) {
        QFile file(item.path);
        if (!file.open(QIODevice::ReadOnly))
            return {};
        bytes = file.readAll();
    }
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer);
    *format = reader.format();
    if (*format == "jpg")
        *format = "jpeg";
    // A turned photo needs its turn applied.
    const bool common = *format == "png" || *format == "jpeg" || *format == "gif";
    return common && reader.transformation() == QImageIOHandler::TransformationNone ? bytes : QByteArray();
}
