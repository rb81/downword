#pragma once

#include "AppPreferences.h"
#include "StudioTheme.h"
#include "storage/Storage.h"

#include <QAbstractButton>
#include <QBasicTimer>
#include <QComboBox>
#include <QLabel>
#include <QVBoxLayout>
#include <QWidget>

#include <functional>

class QLineEdit;
class QSpinBox;

// The controls of the settings pages, also used by the assistant. Each one
// paints itself from the current palette, so a theme change needs no more
// than a repaint.
namespace Studio {

// Which palette color to use, looked up when painting.
using Tint = QColor Palette::*;

// Asks before something that can't be undone. `action` runs only on yes.
void confirm(QWidget *parent, const QString &title, const QString &text, const QString &actionLabel,
             std::function<void()> action, const QString &cancelLabel = {},
             std::function<void()> cancelled = {});
void inform(QWidget *parent, const QString &title, const QString &text);

QString relativeTime(const QDateTime &when); // “3 hours ago”
QString compactCount(int value);            // “16.4K”

class IconView : public QWidget
{
    Q_OBJECT
public:
    explicit IconView(const QString &name, Tint tint, int size = Metrics::compactIcon, QWidget *parent = nullptr);
    // A provider's mark, in its own colors.
    static IconView *provider(const QString &providerId, int size, QWidget *parent = nullptr);

protected:
    void paintEvent(QPaintEvent *) override;

private:
    QString m_name;
    Tint m_tint;
    bool m_provider = false;
};

// A turning arc for work of unknown length.
class Spinner : public QWidget
{
    Q_OBJECT
public:
    explicit Spinner(int size = Metrics::compactIcon, QWidget *parent = nullptr);

protected:
    void paintEvent(QPaintEvent *) override;
    void showEvent(QShowEvent *) override { m_timer.start(33, this); }
    void hideEvent(QHideEvent *) override { m_timer.stop(); }
    void timerEvent(QTimerEvent *) override;

private:
    QBasicTimer m_timer;
    int m_angle = 0;
};

// A rounded fill behind a group of controls.
class Card : public QWidget
{
    Q_OBJECT
public:
    using QWidget::QWidget;

protected:
    void paintEvent(QPaintEvent *) override;
};

// Text that keeps to a palette color through theme changes.
class Text : public QLabel
{
    Q_OBJECT
public:
    explicit Text(const QString &text, Tint tint = &Palette::ink, qreal size = Typography::body,
                  int weight = QFont::Normal, QWidget *parent = nullptr);
    void setTint(Tint tint);
    static Text *note(const QString &text, QWidget *parent = nullptr);  // small and secondary
    static Text *title(const QString &text, QWidget *parent = nullptr); // names a section
    static Text *warning(const QString &text, QWidget *parent = nullptr);

protected:
    void changeEvent(QEvent *event) override;

private:
    void applyTint();
    Tint m_tint;
    QColor m_applied;
};

class ActionButton : public QAbstractButton
{
    Q_OBJECT
public:
    enum Kind { Secondary, Primary, Destructive, Link };
    explicit ActionButton(const QString &text, Kind kind = Secondary, const QString &iconName = {},
                          QWidget *parent = nullptr);
    void setCompact(bool compact); // small text and a lower button
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent *) override;

private:
    Kind m_kind;
    QString m_icon;
    bool m_compact = false;
};

// Borderless, with a wash under the pointer.
class IconButton : public QAbstractButton
{
    Q_OBJECT
public:
    explicit IconButton(const QString &iconName, const QString &help, QWidget *parent = nullptr,
                        int size = Metrics::actionSize, int iconSize = Metrics::compactIcon);
    void setIconName(const QString &iconName, const QString &help);
    QString iconName() const { return m_icon; }
    void setTint(Tint tint);
    QSize sizeHint() const override { return {m_size, m_size}; }

protected:
    void paintEvent(QPaintEvent *) override;

private:
    QString m_icon;
    Tint m_tint = &Palette::secondary;
    int m_size;
    int m_iconSize;
};

class Toggle : public QAbstractButton
{
    Q_OBJECT
public:
    explicit Toggle(const QString &name, QWidget *parent = nullptr);
    QSize sizeHint() const override { return {36, 20}; }

protected:
    void paintEvent(QPaintEvent *) override;
};

class CheckBox : public QAbstractButton
{
    Q_OBJECT
public:
    explicit CheckBox(const QString &text, QWidget *parent = nullptr);
    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent *) override;
};

// Two or three exclusive choices side by side.
class SegmentedControl : public QWidget
{
    Q_OBJECT
public:
    SegmentedControl(const QString &name, const QStringList &options, QWidget *parent = nullptr);
    int current() const { return m_current; }
    void setCurrent(int index); // doesn't emit
    QRect segment(int index) const;
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return sizeHint(); }

signals:
    void selected(int index); // by the user

protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;

private:
    void choose(int index);
    QStringList m_options;
    int m_current = 0;
};

class SelectBox : public QComboBox
{
    Q_OBJECT
public:
    explicit SelectBox(const QString &name, QWidget *parent = nullptr);

protected:
    void paintEvent(QPaintEvent *) override;
    void wheelEvent(QWheelEvent *event) override; // scrolls the page instead
};

// The installed typefaces, each in its own face. The first item stands for no
// choice.
class FontBox : public SelectBox
{
    Q_OBJECT
public:
    FontBox(const QString &name, const QString &initial, QWidget *parent = nullptr);
    QString family() const { return currentData().toString(); }
    void setFamily(const QString &family); // doesn't emit activated()
};

// A number with − and + beside it.
class Stepper : public QWidget
{
    Q_OBJECT
public:
    Stepper(const QString &name, int minimum, int maximum, QWidget *parent = nullptr);
    int value() const;
    void setValue(int value); // doesn't emit
    QSpinBox *field() const { return m_field; }

signals:
    void valueChanged(int value);

protected:
    void paintEvent(QPaintEvent *) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void updateButtons();
    QSpinBox *m_field;
    IconButton *m_less;
    IconButton *m_more;
};

// A bordered one-line field.
class TextField : public QWidget
{
    Q_OBJECT
public:
    explicit TextField(const QString &name, const QString &placeholder = {}, QWidget *parent = nullptr);
    QLineEdit *edit() const { return m_edit; }

protected:
    void paintEvent(QPaintEvent *) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    QLineEdit *m_edit;
};

// A titled group of settings. Search scrolls to it by its id.
class SettingSection : public QWidget
{
    Q_OBJECT
public:
    SettingSection(const QString &id, const QString &title, QWidget *parent = nullptr);
    QVBoxLayout *body() const { return m_body; }

private:
    QVBoxLayout *m_body;
};

// Outlines the setting a search led to, for a moment.
class FoundOutline : public QWidget
{
    Q_OBJECT
public:
    explicit FoundOutline(QWidget *target, QWidget *page);

protected:
    void paintEvent(QPaintEvent *) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void follow();
    QWidget *m_target;
};

class SettingRow : public QWidget
{
    Q_OBJECT
public:
    SettingRow(const QString &title, const QString &detail, QWidget *control, QWidget *parent = nullptr);
};

// A header that shows and hides what is below it. The whole header is the target.
class Disclosure : public QWidget
{
    Q_OBJECT
public:
    explicit Disclosure(const QString &title, QWidget *parent = nullptr);
    QVBoxLayout *body() const { return m_body; }
    QAbstractButton *header() const { return m_header; }
    bool isExpanded() const { return m_header->isChecked(); }
    void setExpanded(bool expanded) { m_header->setChecked(expanded); }

signals:
    void toggled(bool expanded);

private:
    QAbstractButton *m_header;
    QVBoxLayout *m_body;
};

// Lays its children out in equal columns, as many as fit.
class AdaptiveGrid : public QLayout
{
    Q_OBJECT
public:
    explicit AdaptiveGrid(int minimumColumn, int maximumColumns = 0);
    ~AdaptiveGrid() override;
    void addItem(QLayoutItem *item) override { m_items << item; }
    int count() const override { return int(m_items.size()); }
    QLayoutItem *itemAt(int index) const override { return m_items.value(index); }
    QLayoutItem *takeAt(int index) override;
    QSize sizeHint() const override { return minimumSize(); }
    QSize minimumSize() const override;
    Qt::Orientations expandingDirections() const override { return Qt::Horizontal; }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override { return arrange(QRect(0, 0, width, 0), false); }
    void setGeometry(const QRect &rect) override;

private:
    int arrange(const QRect &rect, bool apply) const;
    QList<QLayoutItem *> m_items;
    int m_minimumColumn;
    int m_maximumColumns;
};

// The frame shared by the appearance, theme and provider cards.
class ChoiceCard : public QAbstractButton
{
    Q_OBJECT
public:
    explicit ChoiceCard(const QString &name, QWidget *parent = nullptr);

protected:
    void paintEvent(QPaintEvent *) final;
    virtual void paintContent(QPainter &painter, const Palette &palette) = 0;
    virtual bool isEmphasized() const { return isChecked(); }
    virtual bool hasBorder() const { return true; }
};

class AppearanceCard : public ChoiceCard
{
    Q_OBJECT
public:
    AppearanceCard(Appearance appearance, const QString &name, const QString &iconName, QWidget *parent = nullptr);
    QSize sizeHint() const override;

protected:
    void paintContent(QPainter &painter, const Palette &palette) override;

private:
    Appearance m_appearance;
    QString m_icon;
};

class ThemeCard : public ChoiceCard
{
    Q_OBJECT
public:
    ThemeCard(Theme theme, const QString &name, QWidget *parent = nullptr);
    Theme theme() const { return m_theme; }
    QSize sizeHint() const override;

protected:
    void paintContent(QPainter &painter, const Palette &palette) override;

private:
    Theme m_theme;
};

class ProviderCard : public ChoiceCard
{
    Q_OBJECT
public:
    struct Content
    {
        QString providerId, name, providerName, summary;
        Tint status = &Palette::secondary;
        bool isDefault = false;
    };
    explicit ProviderCard(const Content &content, QWidget *parent = nullptr);
    QSize sizeHint() const override;

protected:
    void paintContent(QPainter &painter, const Palette &palette) override;
    bool isEmphasized() const override { return m_content.isDefault; }
    bool hasBorder() const override { return false; }

private:
    Content m_content;
};

// A miniature page in the chosen typefaces, size, format and direction.
class PagePreview : public QWidget
{
    Q_OBJECT
public:
    explicit PagePreview(QWidget *parent = nullptr);
    void setPreferences(const DocumentPreferences &preferences);
    QSize sizeHint() const override;
    QRect pageRect() const;

protected:
    void paintEvent(QPaintEvent *) override;

private:
    DocumentPreferences m_preferences;
};

// How the stored data divides up: a proportional bar and its legend.
class StorageOverview : public QWidget
{
    Q_OBJECT
public:
    explicit StorageOverview(QWidget *parent = nullptr);
    void setUsage(const storage::Usage &usage);
    // One width per category, zero for an empty one.
    static QList<qreal> segments(const storage::Usage &usage, qreal width);
    static QColor color(const QString &categoryId, const Palette &palette);
    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent *) override;

private:
    storage::Usage m_usage;
};

QString formattedBytes(qint64 bytes);

} // namespace Studio
