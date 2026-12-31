#pragma once

#include <QColor>
#include <QIcon>
#include <QPicture>
#include <QPixmap>
#include <QString>

class QPainter;

namespace Studio {

// Bundled SVG icons from :/studio/icons/<name>.svg, tinted to `color`. They are
// drawn as vectors at the scale of the screen they appear on: a larger bitmap
// scaled down is jagged.
QIcon icon(const QString &name, const QColor &color, int size = 24);

// For paint code.
void paintIcon(QPainter &painter, const QPointF &topLeft, const QString &name, const QColor &color, int size);

// For QLabel::setPicture, which stays sharp at any scale.
QPicture picture(const QString &name, const QColor &color, int size = 24);

// For APIs that only take a bitmap, at the application's scale.
QPixmap pixmap(const QString &name, const QColor &color, int size = 24);

// A provider's brand mark. Colored marks keep their colors; black ones turn
// into the ink color, so they show on a dark surface.
QPixmap providerPixmap(const QString &providerId, int size);
void paintProviderIcon(QPainter &painter, const QPointF &topLeft, const QString &providerId, int size);

// Convenience: icon tinted with the current palette's ink color.
QIcon inkIcon(const QString &name, int size = 24);

// Convenience: icon tinted with the current palette's secondary color.
QIcon secondaryIcon(const QString &name, int size = 24);

// Convenience: icon tinted with the current palette's rail ink (for dark rail).
QIcon railIcon(const QString &name, int size = 24);

} // namespace Studio
