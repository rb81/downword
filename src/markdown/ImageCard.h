#pragma once

#include "DocumentRenderer.h"
#include "ImageSource.h"

#include <QCoreApplication>
#include <QRectF>

class QPainter;

namespace md {

// What stands in for an image that can't be shown: its name, why, and what to
// do about it.
class ImageCard
{
    Q_DECLARE_TR_FUNCTIONS(ImageCard)
public:
    // `width` is what the content leaves free, and `scale` pixels per point.
    ImageCard(ImageInfo::State state, const ImageReference &image, bool interactive,
              const RenderStyle &style, qreal width, qreal scale);

    QSizeF size() const { return m_size; }
    QRectF actionRect() const { return m_actionRect; } // within the card
    void paint(QPainter &painter, const QPointF &at, bool rightToLeft) const;

private:
    const RenderStyle &m_style;
    qreal m_scale;
    QString m_title, m_name, m_detail, m_action;
    QFont m_titleFont, m_font;
    QSizeF m_size;
    QRectF m_iconRect, m_titleRect, m_nameRect, m_detailRect, m_actionRect;
};

} // namespace md
