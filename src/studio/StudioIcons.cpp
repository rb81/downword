#include "StudioIcons.h"
#include "StudioTheme.h"

#include <QFile>
#include <QGuiApplication>
#include <QHash>
#include <QIconEngine>
#include <QPaintDevice>
#include <QPainter>
#include <QPixmapCache>
#include <QSvgRenderer>

#include <memory>

namespace Studio {

namespace {

std::shared_ptr<QSvgRenderer> renderer(const QString &name, const QColor &color)
{
    static QHash<QString, std::shared_ptr<QSvgRenderer>> cache;
    const QString key = name + color.name();
    if (const auto found = cache.constFind(key); found != cache.constEnd())
        return *found;

    QFile file(QStringLiteral(":/studio/icons/") + name + QStringLiteral(".svg"));
    if (!file.open(QIODevice::ReadOnly))
        return nullptr;
    QString svg = QString::fromUtf8(file.readAll());
    svg.replace(QStringLiteral("currentColor"), color.name());

    auto result = std::make_shared<QSvgRenderer>(svg.toUtf8());
    if (!result->isValid())
        return nullptr;
    result->setAspectRatioMode(Qt::KeepAspectRatio);
    cache.insert(key, result);
    return result;
}

void render(QPainter &painter, const QRectF &rect, const QString &name, const QColor &color)
{
    if (const auto svg = renderer(name, color)) {
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing);
        svg->render(&painter, rect);
        painter.restore();
    }
}

QPixmap rasterize(const QString &name, const QColor &color, const QSize &size, qreal scale, qreal opacity = 1.0)
{
    // Buttons ask again on every repaint, so each drawing is made once.
    const QString key = QStringLiteral("icon:%1:%2:%3x%4@%5:%6")
                            .arg(name, color.name()).arg(size.width()).arg(size.height()).arg(scale).arg(opacity);
    QPixmap result;
    if (QPixmapCache::find(key, &result))
        return result;
    result = QPixmap(size * scale);
    result.setDevicePixelRatio(scale);
    result.fill(Qt::transparent);
    QPainter painter(&result);
    painter.setOpacity(opacity);
    render(painter, QRectF(QPointF(), size), name, color);
    painter.end();
    QPixmapCache::insert(key, result);
    return result;
}

class SvgIconEngine : public QIconEngine
{
public:
    SvgIconEngine(const QString &name, const QColor &color) : m_name(name), m_color(color) {}

    void paint(QPainter *painter, const QRect &rect, QIcon::Mode mode, QIcon::State) override
    {
        painter->save();
        painter->setOpacity(painter->opacity() * opacity(mode));
        render(*painter, rect, m_name, m_color);
        painter->restore();
    }
    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State) override
    {
        return rasterize(m_name, m_color, size, 1.0, opacity(mode));
    }
    QPixmap scaledPixmap(const QSize &size, QIcon::Mode mode, QIcon::State, qreal scale) override
    {
        return rasterize(m_name, m_color, size, scale, opacity(mode));
    }
    QIconEngine *clone() const override { return new SvgIconEngine(*this); }

private:
    static qreal opacity(QIcon::Mode mode) { return mode == QIcon::Disabled ? 0.35 : 1.0; }

    QString m_name;
    QColor m_color;
};

QPixmap providerImage(const QString &providerId, int size, qreal scale)
{
    const QPixmap image(QStringLiteral(":/studio/icons/providers/") + providerId + QStringLiteral(".png"));
    if (image.isNull())
        return image;
    QPixmap scaled = image.scaled(QSize(size, size) * scale, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    scaled.setDevicePixelRatio(scale);
    return scaled;
}

} // namespace

void paintIcon(QPainter &painter, const QPointF &topLeft, const QString &name, const QColor &color, int size)
{
    render(painter, QRectF(topLeft, QSizeF(size, size)), name, color);
}

QPicture picture(const QString &name, const QColor &color, int size)
{
    QPicture result;
    {
        QPainter painter(&result);
        render(painter, QRectF(0, 0, size, size), name, color);
    }
    result.setBoundingRect(QRect(0, 0, size, size));
    return result;
}

QPixmap pixmap(const QString &name, const QColor &color, int size)
{
    if (!renderer(name, color))
        return QPixmap();
    return rasterize(name, color, QSize(size, size), qGuiApp->devicePixelRatio());
}

QPixmap providerPixmap(const QString &providerId, int size)
{
    const QPixmap image = providerImage(providerId, size, qGuiApp->devicePixelRatio());
    if (!image.isNull())
        return image;
    return pixmap(QStringLiteral("providers/") + providerId, currentPalette().ink, size);
}

void paintProviderIcon(QPainter &painter, const QPointF &topLeft, const QString &providerId, int size)
{
    const QPixmap image = providerImage(providerId, size, painter.device()->devicePixelRatio());
    if (image.isNull())
        paintIcon(painter, topLeft, QStringLiteral("providers/") + providerId, currentPalette().ink, size);
    else
        painter.drawPixmap(topLeft, image);
}

QIcon icon(const QString &name, const QColor &color, int)
{
    if (!renderer(name, color))
        return QIcon();
    return QIcon(new SvgIconEngine(name, color));
}

QIcon inkIcon(const QString &name, int size)
{
    return icon(name, currentPalette().ink, size);
}

QIcon secondaryIcon(const QString &name, int size)
{
    return icon(name, currentPalette().secondary, size);
}

QIcon railIcon(const QString &name, int size)
{
    return icon(name, currentPalette().railInk, size);
}

} // namespace Studio
