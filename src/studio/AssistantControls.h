#pragma once

#include "PreferencesControls.h"
#include "ai/Session.h"
#include "ai/Settings.h"

#include <QFrame>
#include <QTextEdit>
#include <QWheelEvent>

#include <optional>

class QTextCharFormat;

// The pieces a conversation is built from.
namespace Studio {

constexpr int kChatGlyph = 14;

// A rounded, bordered area behind other widgets.
class Surface : public QWidget
{
    Q_OBJECT
public:
    explicit Surface(Tint fill, Tint border = nullptr, QWidget *parent = nullptr);
    void setBorder(Tint border);

protected:
    void paintEvent(QPaintEvent *) override;

private:
    Tint m_fill;
    Tint m_border;
};

// Wrapped text that can be selected and copied. It breaks inside a word that
// is wider than the pane, which a label can't do.
class SelectableText : public QTextEdit
{
    Q_OBJECT
public:
    explicit SelectableText(Tint tint = &Palette::ink, qreal size = Typography::body, QWidget *parent = nullptr);

    void setPlain(const QString &text);
    void setCode(const QString &text);
    // Inline Markdown. Links stay plain text: a model wrote this after
    // reading content nobody vouches for.
    void setMarkdown(const QString &text, bool bold = false);

    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override;
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return {24, 0}; }

protected:
    void wheelEvent(QWheelEvent *event) override { event->ignore(); }
    void changeEvent(QEvent *event) override;

private:
    enum Mode { Plain, Code, Markdown, BoldMarkdown };
    void set(Mode mode, const QString &text);
    void render();
    Tint m_tint;
    qreal m_size;
    Mode m_mode = Plain;
    QString m_text;
    QColor m_applied;
    mutable int m_measuredWidth = -1;
    mutable int m_measuredHeight = 0;
};

// A borderless button with an icon and a short label. The icon goes first when
// room runs out.
class QuietButton : public QAbstractButton
{
    Q_OBJECT
public:
    QuietButton(const QString &iconName, const QString &text, const QString &help = {}, QWidget *parent = nullptr);
    void setContent(const QString &iconName, const QString &text, const QString &help);
    void setTint(Tint tint);
    void setMenuArrow(bool shown);
    // No inset or wash, for lining up with the text around it.
    void setFlush(bool flush);
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent *) override;

private:
    QString m_icon;
    Tint m_tint = &Palette::secondary;
    bool m_menuArrow = false;
    bool m_flush = false;
};

// Added and removed line counts in the diff colors.
class ChangeCounts : public QWidget
{
    Q_OBJECT
public:
    explicit ChangeCounts(QWidget *parent = nullptr);
    void setCounts(int insertions, int deletions);
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent *) override;

private:
    QString m_added, m_removed;
};

class AttachmentThumbnail : public QWidget
{
    Q_OBJECT
public:
    AttachmentThumbnail(const ai::Attachment &attachment, const QByteArray &imageData, int size,
                        QWidget *parent = nullptr);

protected:
    void paintEvent(QPaintEvent *) override;

private:
    QPixmap m_image;
};

// A file that goes with a message. Without removeHelp it can't be removed.
class AttachmentChip : public Surface
{
    Q_OBJECT
public:
    AttachmentChip(const ai::Attachment &attachment, const QByteArray &imageData, const QString &removeHelp = {},
                   QWidget *parent = nullptr);

signals:
    void removed();
};

// How much of the context window the last request used, worked out once for
// everything that shows it.
struct ContextReading
{
    ContextReading(const ai::Settings &settings, const ai::Configuration &configuration,
                   const std::optional<ai::TokenUsage> &usage);

    ai::ContextResolution resolution;
    int available = 0; // for input
    int reserved = 0;  // for the reply
    std::optional<ai::TokenUsage> usage;

    bool isAssumed() const { return resolution.source == ai::ContextResolution::Assumed; }
    double fraction() const; // 0 to 1, or -1 before the first request
    bool isNearLimit() const { return !isAssumed() && fraction() >= .75; }
    Tint tint() const;
    QString label() const; // “42%”, “?” for an unknown window, or empty
    QString usedLine() const;
    QString explanation() const;
    QString tooltip() const;
};

void drawContextRing(QPainter &painter, const QRectF &rect, qreal lineWidth, const ContextReading &reading);

// A small window under or over the control that opened it.
class Popover : public QFrame
{
    Q_OBJECT
public:
    explicit Popover(QWidget *anchor, int width);
    QVBoxLayout *body() const { return m_body; }
    void openBelow();
    void openAbove();
    void fit(); // after the content changed

protected:
    void paintEvent(QPaintEvent *) override;

private:
    void place();
    QWidget *m_anchor;
    QVBoxLayout *m_body;
    bool m_above = false;
};

// A full-width row in a popover.
class PopoverRow : public QAbstractButton
{
    Q_OBJECT
public:
    explicit PopoverRow(const QString &name, QWidget *parent = nullptr);
    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent *) override;
};

} // namespace Studio
