#include "ImageCard.h"

#include <QFontMetricsF>
#include <QPainter>
#include <QPainterPath>
#include <QUrl>

#include <cmath>

namespace md {

namespace {

constexpr qreal kWidth = 280, kPadding = 12, kIcon = 20, kIconGap = 10, kRowGap = 2, kActionGap = 6;
constexpr int kWrap = Qt::TextWordWrap;

void paintPicture(QPainter &painter, const QRectF &rect, const QColor &color, qreal scale)
{
    const auto at = [&rect](qreal x, qreal y) {
        return QPointF(rect.left() + rect.width() * x, rect.top() + rect.height() * y);
    };
    painter.setPen(QPen(color, 1.25 * scale, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(QRectF(at(0.08, 0.14), at(0.92, 0.86)), 2 * scale, 2 * scale);
    painter.drawEllipse(at(0.32, 0.36), rect.width() * 0.07, rect.height() * 0.07);
    QPainterPath hills(at(0.08, 0.74));
    hills.lineTo(at(0.34, 0.54));
    hills.lineTo(at(0.5, 0.68));
    hills.lineTo(at(0.68, 0.46));
    hills.lineTo(at(0.92, 0.7));
    painter.drawPath(hills);
}

} // namespace

ImageCard::ImageCard(ImageInfo::State state, const ImageReference &image, bool interactive,
                     const RenderStyle &style, qreal width, qreal scale)
    : m_style(style), m_scale(scale)
{
    switch (state) {
    case ImageInfo::Loaded:
    case ImageInfo::Loading:
        m_title = tr("Loading image…");
        break;
    case ImageInfo::Blocked:
        m_title = tr("Image not loaded");
        m_action = tr("Load image");
        break;
    case ImageInfo::Missing:
        m_title = tr("Image not found");
        m_detail = tr("The file isn't available at its saved location.");
        m_action = tr("Choose image…");
        break;
    case ImageInfo::MissingFolder:
        m_title = tr("Image folder missing");
        m_detail = tr("The folder containing this image isn't available.");
        m_action = tr("Choose folder…");
        break;
    case ImageInfo::NeedsAccess:
        m_title = tr("Image folder access needed");
        m_detail = tr("Downword needs access to the folder containing this image.");
        m_action = tr("Choose folder…");
        break;
    case ImageInfo::Unreadable:
        m_title = tr("Image unavailable");
        m_detail = tr("This file couldn't be opened as an image.");
        m_action = tr("Choose image…");
        break;
    case ImageInfo::Failed:
        m_title = tr("Image couldn't be loaded");
        m_detail = tr("The image couldn't be downloaded from its web address.");
        m_action = tr("Try again");
        break;
    }
    if (!interactive) {
        m_title = tr("Image not available");
        m_detail.clear();
        m_action.clear();
    }
    m_name = image.alt.isEmpty() ? QUrl(image.url).fileName() : image.alt;
    if (m_name.isEmpty())
        m_name = image.url;

    const auto sized = [&](qreal points, QFont::Weight weight) {
        QFont font = m_style.body;
        font.setPixelSize(qMax(1, qRound(points * scale)));
        font.setWeight(weight);
        return font;
    };
    m_titleFont = sized(10, QFont::DemiBold);
    m_font = sized(9, QFont::Normal);

    const auto px = [scale](qreal points) { return qreal(qRound(points * scale)); };
    m_size.setWidth(std::floor(qMin(px(kWidth), qMax(1.0, width))));
    // In a narrow column the text needs all the room there is.
    const bool roomy = m_size.width() >= px(150);
    const qreal padding = roomy ? px(kPadding) : px(kPadding / 2);
    const qreal left = padding + (roomy ? px(kIcon + kIconGap) : 0);
    const qreal room = qMax(1.0, m_size.width() - left - padding);
    if (roomy)
        m_iconRect = QRectF(padding, padding, px(kIcon), px(kIcon));
    qreal y = padding;
    const auto row = [&](const QString &text, const QFont &font, bool wraps) {
        if (text.isEmpty())
            return QRectF();
        const QFontMetricsF metrics(font);
        const qreal line = std::ceil(metrics.height());
        const qreal height = !wraps ? line
            : qMin(4 * line, std::ceil(metrics.boundingRect(QRectF(0, 0, room, 1e6), kWrap, text).height()));
        const QRectF rect(left, y, room, height);
        y += height + px(kRowGap);
        return rect;
    };
    m_titleRect = row(m_title, m_titleFont, true);
    m_nameRect = row(m_name, m_font, false);
    m_detailRect = row(m_detail, m_font, true);
    if (!m_action.isEmpty()) {
        y += px(kActionGap - kRowGap);
        m_actionRect = row(m_action, m_titleFont, false);
        m_actionRect.setWidth(qMin(room, std::ceil(QFontMetricsF(m_titleFont).horizontalAdvance(m_action))));
    }
    m_size.setHeight(qMax(y - px(kRowGap), m_iconRect.bottom()) + padding);
}

void ImageCard::paint(QPainter &painter, const QPointF &at, bool rightToLeft) const
{
    const auto place = [&](QRectF rect) {
        if (rightToLeft)
            rect.moveLeft(m_size.width() - rect.right());
        return rect.translated(at);
    };
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    const qreal line = qMax(1.0, std::round(0.75 * m_scale));
    const qreal radius = 6 * m_scale;
    painter.setPen(QPen(m_style.imageBorder, line));
    painter.setBrush(m_style.imageSurface);
    painter.drawRoundedRect(QRectF(at, m_size).adjusted(line / 2, line / 2, -line / 2, -line / 2),
                            radius, radius);
    if (!m_iconRect.isEmpty())
        paintPicture(painter, place(m_iconRect), m_style.imageDetail, m_scale);

    const int side = int(rightToLeft ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignTop;
    const auto text = [&](const QRectF &rect, const QString &what, const QFont &font, const QColor &color,
                          int flags) {
        if (what.isEmpty())
            return;
        painter.setFont(font);
        painter.setPen(color);
        painter.drawText(place(rect), side | flags, what);
    };
    text(m_titleRect, m_title, m_titleFont, m_style.imageText, kWrap);
    text(m_nameRect, QFontMetricsF(m_font).elidedText(m_name, Qt::ElideMiddle, m_nameRect.width()), m_font,
         m_style.imageDetail, Qt::TextSingleLine);
    text(m_detailRect, m_detail, m_font, m_style.imageDetail, kWrap);
    text(m_actionRect, QFontMetricsF(m_titleFont).elidedText(m_action, Qt::ElideRight, m_actionRect.width() + 1),
         m_titleFont, m_style.accent, Qt::TextSingleLine);
    painter.restore();
}

} // namespace md
