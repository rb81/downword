#include "PreferencesControls.h"

#include "StudioIcons.h"

#include <QFontDatabase>
#include <QStyledItemDelegate>
#include <QAbstractItemView>
#include <QFontInfo>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSpinBox>
#include <QTextLayout>
#include <QTextOption>
#include <QTimer>
#include <QWheelEvent>

#include <cmath>

namespace Studio {

namespace {

constexpr int kButtonHeight = 32;

void focusRing(QPainter &p, const QWidget *widget, const QRectF &rect, qreal radius)
{
    if (!widget->hasFocus())
        return;
    p.setPen(QPen(currentPalette().accent, 1.5));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(rect.adjusted(.75, .75, -.75, -.75), radius, radius);
}

void surface(QPainter &p, const QRectF &rect, qreal radius, const QColor &fill, const QColor &border)
{
    p.setPen(border.isValid() ? QPen(border, 1) : QPen(Qt::NoPen));
    p.setBrush(fill);
    p.drawRoundedRect(rect.adjusted(.5, .5, -.5, -.5), radius, radius);
}

QColor faded(QColor color, qreal opacity)
{
    color.setAlphaF(float(color.alphaF() * opacity));
    return color;
}

void prepare(QAbstractButton *button, const QString &name)
{
    button->setAccessibleName(name);
    button->setCursor(Qt::PointingHandCursor);
    button->setFocusPolicy(Qt::StrongFocus);
    button->setAttribute(Qt::WA_Hover);
}

void drawIcon(QPainter &p, const QString &name, const QColor &color, const QRect &rect)
{
    paintIcon(p, rect.topLeft(), name, color, rect.width());
}

// Wrapped text from the top of `rect`; returns where the next block starts.
qreal drawParagraph(QPainter &p, const QString &text, const QFont &font, const QColor &color,
                    const QRectF &rect, bool rightToLeft)
{
    QTextLayout layout(text, font, p.device());
    QTextOption option(rightToLeft ? Qt::AlignRight : Qt::AlignLeft);
    option.setTextDirection(rightToLeft ? Qt::RightToLeft : Qt::LeftToRight);
    layout.setTextOption(option);
    qreal y = 0;
    layout.beginLayout();
    for (QTextLine line = layout.createLine(); line.isValid(); line = layout.createLine()) {
        line.setLineWidth(rect.width());
        line.setPosition({0, y});
        y += line.height();
    }
    layout.endLayout();
    p.setPen(color);
    layout.draw(&p, rect.topLeft());
    return rect.top() + y;
}

} // namespace

void confirm(QWidget *parent, const QString &title, const QString &text, const QString &actionLabel,
             std::function<void()> action, const QString &cancelLabel, std::function<void()> cancelled)
{
    auto *box = new QMessageBox(QMessageBox::Warning, title, title, QMessageBox::NoButton, parent);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setInformativeText(text);
    QPushButton *yes = box->addButton(actionLabel, QMessageBox::DestructiveRole);
    QPushButton *no = box->addButton(cancelLabel.isEmpty() ? QMessageBox::tr("Cancel") : cancelLabel,
                                     QMessageBox::RejectRole);
    box->setDefaultButton(no);
    box->setEscapeButton(no);
    QObject::connect(box, &QMessageBox::finished, parent,
                     [box, yes, action = std::move(action), cancelled = std::move(cancelled)] {
                         if (box->clickedButton() == yes)
                             action();
                         else if (cancelled)
                             cancelled();
                     });
    box->open();
}

void inform(QWidget *parent, const QString &title, const QString &text)
{
    auto *box = new QMessageBox(QMessageBox::Information, title, title, QMessageBox::Ok, parent);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setInformativeText(text);
    box->open();
}

QString relativeTime(const QDateTime &when)
{
    const qint64 minutes = when.secsTo(QDateTime::currentDateTimeUtc()) / 60;
    const auto ago = [](qint64 count, const QString &one, const QString &many) {
        return count == 1 ? one : many.arg(count);
    };
    if (minutes < 1)
        return IconView::tr("just now");
    if (minutes < 60)
        return ago(minutes, IconView::tr("1 minute ago"), IconView::tr("%1 minutes ago"));
    if (minutes < 24 * 60)
        return ago(minutes / 60, IconView::tr("1 hour ago"), IconView::tr("%1 hours ago"));
    if (minutes < 14 * 24 * 60)
        return ago(minutes / (24 * 60), IconView::tr("yesterday"), IconView::tr("%1 days ago"));
    return QLocale().toString(when.toLocalTime().date(), QLocale::LongFormat);
}

QString compactCount(int value)
{
    const QLocale locale;
    if (value >= 1'000'000)
        return locale.toString(value / 1e6, 'g', 3) + QLatin1Char('M');
    return value >= 1'000 ? locale.toString(value / 1e3, 'g', 3) + QLatin1Char('K') : locale.toString(value);
}

// ------------------------------------------------------------- icons and text

IconView::IconView(const QString &name, Tint tint, int size, QWidget *parent)
    : QWidget(parent), m_name(name), m_tint(tint)
{
    setFixedSize(size, size);
}

IconView *IconView::provider(const QString &providerId, int size, QWidget *parent)
{
    auto *view = new IconView(providerId, &Palette::ink, size, parent);
    view->m_provider = true;
    return view;
}

void IconView::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    if (m_provider)
        paintProviderIcon(p, {}, m_name, width());
    else
        paintIcon(p, {}, m_name, currentPalette().*m_tint, width());
}

Spinner::Spinner(int size, QWidget *parent) : QWidget(parent)
{
    setFixedSize(size, size);
}

void Spinner::timerEvent(QTimerEvent *)
{
    m_angle = (m_angle + 14) % 360;
    update();
}

void Spinner::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(currentPalette().accent, 1.8, Qt::SolidLine, Qt::RoundCap));
    p.drawArc(QRectF(rect()).adjusted(1.5, 1.5, -1.5, -1.5), -m_angle * 16, 260 * 16);
}

void Card::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    surface(p, rect(), Metrics::cardRadius, faded(currentPalette().fill, .5), {});
}

Text::Text(const QString &text, Tint tint, qreal size, int weight, QWidget *parent)
    : QLabel(text, parent), m_tint(tint)
{
    setTextFormat(Qt::PlainText);
    setFont(Typography::ui(size, weight));
    setProperty("pointSize", size);
    setProperty("weight", weight);
    applyTint();
}

Text *Text::note(const QString &text, QWidget *parent)
{
    auto *label = new Text(text, &Palette::secondary, Typography::small, QFont::Normal, parent);
    label->setWordWrap(true);
    return label;
}

Text *Text::title(const QString &text, QWidget *parent)
{
    return new Text(text, &Palette::ink, Typography::rowTitle, QFont::DemiBold, parent);
}

Text *Text::warning(const QString &text, QWidget *parent)
{
    Text *label = note(text, parent);
    label->setTint(&Palette::warning);
    return label;
}

void Text::setTint(Tint tint)
{
    m_tint = tint;
    applyTint();
}

void Text::applyTint()
{
    const QColor color = currentPalette().*m_tint;
    if (m_applied == color)
        return;
    m_applied = color;
    setStyleSheet(QStringLiteral("color: %1; background: transparent; font-size: %2pt; font-weight: %3;")
                      .arg(color.name())
                      .arg(property("pointSize").toReal())
                      .arg(property("weight").toInt()));
}

void Text::changeEvent(QEvent *event)
{
    QLabel::changeEvent(event);
    if (event->type() == QEvent::StyleChange)
        applyTint();
}

// -------------------------------------------------------------------- buttons

ActionButton::ActionButton(const QString &text, Kind kind, const QString &iconName, QWidget *parent)
    : QAbstractButton(parent), m_kind(kind), m_icon(iconName)
{
    setText(text);
    prepare(this, text);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
}

void ActionButton::setCompact(bool compact)
{
    m_compact = compact;
    updateGeometry();
}

QSize ActionButton::sizeHint() const
{
    const QFont font = Typography::ui(m_compact ? Typography::small : Typography::body, QFont::Medium);
    const int padding = m_kind == Link ? 4 : m_compact ? Spacing::control : Spacing::group;
    const int icon = m_icon.isEmpty() ? 0 : Metrics::compactIcon + (text().isEmpty() ? 0 : 6);
    return {QFontMetrics(font).horizontalAdvance(text()) + icon + 2 * padding + 1,
            m_compact || m_kind == Link ? Metrics::compactSize : kButtonHeight};
}

void ActionButton::paintEvent(QPaintEvent *)
{
    const Palette c = currentPalette();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const bool hover = underMouse() && isEnabled();
    QColor ink = m_kind == Primary ? c.onAccent : m_kind == Destructive ? c.removed : c.ink;
    if (m_kind == Link)
        ink = hover ? c.accentHover : c.accent;
    if (!isEnabled()) {
        p.setOpacity(m_kind == Primary ? .45 : 1);
        if (m_kind != Primary)
            ink = c.tertiary;
    }
    if (m_kind == Primary)
        surface(p, rect(), Metrics::controlRadius, hover ? c.accentHover : c.accent, {});
    else if (m_kind != Link)
        surface(p, rect(), Metrics::controlRadius, isDown() ? c.fill : c.page, hover ? c.lineStrong : c.line);
    p.setFont(Typography::ui(m_compact ? Typography::small : Typography::body, QFont::Medium));
    const int textWidth = p.fontMetrics().horizontalAdvance(text());
    const int icon = m_icon.isEmpty() ? 0 : Metrics::compactIcon + (text().isEmpty() ? 0 : 6);
    int x = (width() - textWidth - icon) / 2;
    if (icon) {
        drawIcon(p, m_icon, ink, QRect(x, (height() - Metrics::compactIcon) / 2, Metrics::compactIcon, Metrics::compactIcon));
        x += icon;
    }
    p.setPen(ink);
    p.drawText(QRect(x, 0, textWidth + 1, height()), Qt::AlignVCenter | Qt::AlignLeft, text());
    focusRing(p, this, rect(), Metrics::controlRadius);
}

IconButton::IconButton(const QString &iconName, const QString &help, QWidget *parent, int size, int iconSize)
    : QAbstractButton(parent), m_size(size), m_iconSize(iconSize)
{
    prepare(this, help);
    setIconName(iconName, help);
    setFixedSize(size, size);
}

void IconButton::setIconName(const QString &iconName, const QString &help)
{
    m_icon = iconName;
    setAccessibleName(help);
    setToolTip(help);
    update();
}

void IconButton::setTint(Tint tint)
{
    m_tint = tint;
    update();
}

void IconButton::paintEvent(QPaintEvent *)
{
    const Palette c = currentPalette();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const bool hover = underMouse() && isEnabled();
    if (hover || isChecked())
        surface(p, rect(), Metrics::controlRadius, isDown() || isChecked() ? c.selected : c.hover, {});
    const QColor ink = !isEnabled() ? c.tertiary : isChecked() ? c.accent
        : hover && m_tint == &Palette::secondary ? c.ink : c.*m_tint;
    drawIcon(p, m_icon, ink, QRect((width() - m_iconSize) / 2, (height() - m_iconSize) / 2, m_iconSize, m_iconSize));
    focusRing(p, this, rect(), Metrics::controlRadius);
}

Toggle::Toggle(const QString &name, QWidget *parent) : QAbstractButton(parent)
{
    setCheckable(true);
    prepare(this, name);
    setFixedSize(36, 20);
}

void Toggle::paintEvent(QPaintEvent *)
{
    const Palette c = currentPalette();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    if (!isEnabled())
        p.setOpacity(.45);
    const QRectF track = QRectF(rect()).adjusted(1, 1, -1, -1);
    p.setPen(Qt::NoPen);
    p.setBrush(isChecked() ? (underMouse() ? c.accentHover : c.accent) : c.lineStrong);
    p.drawRoundedRect(track, track.height() / 2, track.height() / 2);
    const qreal knob = track.height() - 4;
    const bool right = isChecked() != isRightToLeft();
    p.setBrush(isChecked() ? c.onAccent : c.page);
    p.drawEllipse(QRectF(right ? track.right() - 2 - knob : track.left() + 2, track.top() + 2, knob, knob));
    if (hasFocus()) {
        p.setPen(QPen(c.ink, 1.5));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(rect()).adjusted(.75, .75, -.75, -.75), height() / 2., height() / 2.);
    }
}

CheckBox::CheckBox(const QString &text, QWidget *parent) : QAbstractButton(parent)
{
    setText(text);
    setCheckable(true);
    prepare(this, text);
}

QSize CheckBox::sizeHint() const
{
    return {24 + QFontMetrics(Typography::ui(Typography::body)).horizontalAdvance(text()) + 6, Metrics::compactSize};
}

void CheckBox::paintEvent(QPaintEvent *)
{
    const Palette c = currentPalette();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRect box(1, (height() - 16) / 2, 16, 16);
    surface(p, box, 3, isChecked() ? c.accent : c.page, isChecked() ? c.accent : c.lineStrong);
    if (isChecked())
        drawIcon(p, QStringLiteral("check"), c.onAccent, box.adjusted(2, 2, -2, -2));
    p.setFont(Typography::ui(Typography::body));
    p.setPen(c.ink);
    p.drawText(rect().adjusted(24, 0, 0, 0), Qt::AlignVCenter | Qt::AlignLeft, text());
    focusRing(p, this, rect(), Metrics::controlRadius);
}

// --------------------------------------------------------------------- fields

SegmentedControl::SegmentedControl(const QString &name, const QStringList &options, QWidget *parent)
    : QWidget(parent), m_options(options)
{
    setAccessibleName(name);
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::PointingHandCursor);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
}

void SegmentedControl::setCurrent(int index)
{
    m_current = index;
    setAccessibleDescription(m_options.value(index));
    update();
}

QSize SegmentedControl::sizeHint() const
{
    const QFontMetrics metrics(Typography::ui(Typography::body, QFont::Medium));
    int widest = 0;
    for (const QString &option : m_options)
        widest = qMax(widest, metrics.horizontalAdvance(option));
    return {(widest + 2 * Spacing::group) * int(m_options.size()) + 4, kButtonHeight};
}

QRect SegmentedControl::segment(int index) const
{
    const int width = (this->width() - 4) / int(m_options.size());
    return {2 + index * width, 2, width, height() - 4};
}

void SegmentedControl::paintEvent(QPaintEvent *)
{
    const Palette c = currentPalette();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    surface(p, rect(), Metrics::rowRadius, c.fill, c.line);
    for (int i = 0; i < m_options.size(); ++i) {
        const bool current = i == m_current;
        if (current)
            surface(p, segment(i), Metrics::controlRadius, c.page, c.lineStrong);
        p.setFont(Typography::ui(Typography::body, QFont::Medium));
        p.setPen(current ? c.accent : c.secondary);
        p.drawText(segment(i), Qt::AlignCenter, m_options[i]);
    }
    focusRing(p, this, rect(), Metrics::rowRadius);
}

void SegmentedControl::choose(int index)
{
    if (index < 0 || index >= m_options.size() || index == m_current)
        return;
    setCurrent(index);
    emit selected(index);
}

void SegmentedControl::mousePressEvent(QMouseEvent *event)
{
    for (int i = 0; i < m_options.size(); ++i)
        if (segment(i).contains(event->position().toPoint()))
            choose(i);
}

void SegmentedControl::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Left || event->key() == Qt::Key_Up)
        choose(m_current - 1);
    else if (event->key() == Qt::Key_Right || event->key() == Qt::Key_Down)
        choose(m_current + 1);
    else
        QWidget::keyPressEvent(event);
}

namespace {

// A symbol font can't write its own name.
QFont itemFont(const QVariant &family)
{
    QFont font = Typography::ui(Typography::body);
    const QString name = family.toString();
    if (!name.isEmpty() && QFontDatabase::hasFamily(name)
        && QFontDatabase::writingSystems(name).contains(QFontDatabase::Latin))
        font.setFamily(name);
    return font;
}

class FontDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    // Not measured: that would load every font there is.
    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override { return {200, Metrics::actionSize}; }

protected:
    void initStyleOption(QStyleOptionViewItem *option, const QModelIndex &index) const override
    {
        QStyledItemDelegate::initStyleOption(option, index);
        option->font = itemFont(index.data(Qt::UserRole));
    }
};

} // namespace

SelectBox::SelectBox(const QString &name, QWidget *parent) : QComboBox(parent)
{
    setAccessibleName(name);
    setFixedHeight(kButtonHeight);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_Hover);
    setMaxVisibleItems(14);
    setFont(Typography::ui(Typography::body));
    setObjectName(QStringLiteral("selectBox"));
}

void SelectBox::paintEvent(QPaintEvent *)
{
    const Palette c = currentPalette();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    surface(p, rect(), Metrics::controlRadius, c.page, underMouse() ? c.lineStrong : c.line);
    const QRect text = rect().adjusted(10, 0, -28, 0);
    p.setFont(itemFont(currentData()));
    p.setPen(c.ink);
    p.drawText(text, Qt::AlignVCenter | Qt::AlignLeft, p.fontMetrics().elidedText(currentText(), Qt::ElideRight, text.width()));
    drawIcon(p, QStringLiteral("chevron"), c.secondary, QRect(width() - 24, (height() - 14) / 2, 14, 14));
    focusRing(p, this, rect(), Metrics::controlRadius);
}

void SelectBox::wheelEvent(QWheelEvent *event)
{
    event->ignore();
}

FontBox::FontBox(const QString &name, const QString &initial, QWidget *parent) : SelectBox(name, parent)
{
    setItemDelegate(new FontDelegate(this));
    setSizeAdjustPolicy(AdjustToMinimumContentsLengthWithIcon);
    view()->setMinimumWidth(240);
    addItem(initial, QString());
    for (const QString &family : QFontDatabase::families())
        if (!QFontDatabase::isPrivateFamily(family))
            addItem(family, family);
}

void FontBox::setFamily(const QString &family)
{
    int index = findData(family);
    if (index < 0) { // chosen on a computer that had the font
        addItem(family, family);
        index = count() - 1;
    }
    setCurrentIndex(index);
}

namespace {

// The number gets the whole field: how much a style keeps for itself varies,
// and on some desktops it cut the digits off.
class NumberField : public QSpinBox
{
public:
    using QSpinBox::QSpinBox;

protected:
    bool event(QEvent *event) override
    {
        const bool handled = QSpinBox::event(event);
        switch (event->type()) {
        case QEvent::Resize:
        case QEvent::Show:
        case QEvent::StyleChange:
        case QEvent::FontChange:
            lineEdit()->setGeometry(rect());
            break;
        default:
            break;
        }
        return handled;
    }
};

} // namespace

Stepper::Stepper(const QString &name, int minimum, int maximum, QWidget *parent) : QWidget(parent)
{
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(2, 2, 2, 2);
    layout->setSpacing(0);
    m_less = new IconButton(QStringLiteral("minus"), tr("Decrease"), this, 28, 14);
    m_more = new IconButton(QStringLiteral("plus"), tr("Increase"), this, 28, 14);
    m_field = new NumberField(this);
    m_field->setAccessibleName(name);
    m_field->setRange(minimum, maximum);
    m_field->setButtonSymbols(QAbstractSpinBox::NoButtons);
    m_field->setAlignment(Qt::AlignCenter);
    m_field->setFrame(false);
    m_field->setKeyboardTracking(false); // typing "18" isn't first a "1"
    m_field->setObjectName(QStringLiteral("bareField"));
    m_field->installEventFilter(this);
    m_field->ensurePolished();
    const int digits = m_field->fontMetrics().horizontalAdvance(QStringLiteral("0000"));
    setFixedSize(qMax(112, m_less->width() + m_more->width() + digits + 8), kButtonHeight);
    layout->addWidget(m_less);
    layout->addWidget(m_field, 1);
    layout->addWidget(m_more);
    for (IconButton *button : {m_less, m_more}) {
        button->setAutoRepeat(true);
        button->setFocusPolicy(Qt::NoFocus);
        connect(button, &QAbstractButton::clicked, m_field, [this, button] { m_field->stepBy(button == m_more ? 1 : -1); });
    }
    connect(m_field, &QSpinBox::valueChanged, this, [this](int value) {
        updateButtons();
        emit valueChanged(value);
    });
    updateButtons();
}

int Stepper::value() const
{
    return m_field->value();
}

void Stepper::setValue(int value)
{
    const QSignalBlocker blocker(m_field);
    m_field->setValue(value);
    updateButtons();
}

void Stepper::updateButtons()
{
    m_less->setEnabled(m_field->value() > m_field->minimum());
    m_more->setEnabled(m_field->value() < m_field->maximum());
}

void Stepper::paintEvent(QPaintEvent *)
{
    const Palette c = currentPalette();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    surface(p, rect(), Metrics::controlRadius, c.page, m_field->hasFocus() ? c.accent : c.line);
}

bool Stepper::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::FocusIn || event->type() == QEvent::FocusOut)
        update();
    if (event->type() == QEvent::Wheel) {
        event->ignore();
        return true;
    }
    return QWidget::eventFilter(watched, event);
}

TextField::TextField(const QString &name, const QString &placeholder, QWidget *parent) : QWidget(parent)
{
    setFixedHeight(Metrics::fieldHeight);
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(10, 2, 10, 2);
    m_edit = new QLineEdit(this);
    m_edit->setAccessibleName(name);
    m_edit->setPlaceholderText(placeholder);
    m_edit->setFrame(false);
    m_edit->setObjectName(QStringLiteral("bareField"));
    m_edit->installEventFilter(this);
    layout->addWidget(m_edit);
    setFocusProxy(m_edit);
}

void TextField::paintEvent(QPaintEvent *)
{
    const Palette c = currentPalette();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    surface(p, rect(), Metrics::rowRadius, c.page, m_edit->hasFocus() ? c.accent : c.lineStrong);
}

bool TextField::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::FocusIn || event->type() == QEvent::FocusOut)
        update();
    return QWidget::eventFilter(watched, event);
}

// ------------------------------------------------------------------ structure

SettingSection::SettingSection(const QString &id, const QString &title, QWidget *parent) : QWidget(parent)
{
    setObjectName(id);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, Spacing::group, 0, Spacing::group);
    layout->setSpacing(Spacing::group);
    if (!title.isEmpty())
        layout->addWidget(Text::title(title, this));
    m_body = new QVBoxLayout;
    m_body->setSpacing(0);
    layout->addLayout(m_body);
}

FoundOutline::FoundOutline(QWidget *target, QWidget *page) : QWidget(page), m_target(target)
{
    setObjectName(QStringLiteral("foundOutline"));
    setAttribute(Qt::WA_TransparentForMouseEvents);
    target->installEventFilter(this);
    connect(target, &QObject::destroyed, this, &QObject::deleteLater);
    QTimer::singleShot(3000, this, &QObject::deleteLater);
    follow();
    show();
}

void FoundOutline::follow()
{
    raise();
    setGeometry(QRect(m_target->mapTo(parentWidget(), QPoint(0, 0)), m_target->size()).adjusted(-12, -6, 12, 6));
}

bool FoundOutline::eventFilter(QObject *, QEvent *event)
{
    if (event->type() == QEvent::Resize || event->type() == QEvent::Move)
        follow();
    return false;
}

void FoundOutline::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(currentPalette().accent, 2));
    p.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), Metrics::cardRadius, Metrics::cardRadius);
}

SettingRow::SettingRow(const QString &title, const QString &detail, QWidget *control, QWidget *parent) : QWidget(parent)
{
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, Spacing::control, 0, Spacing::control);
    layout->setSpacing(Spacing::block);
    auto *text = new QVBoxLayout;
    text->setSpacing(Spacing::detail);
    text->addStretch(1);
    auto *name = new Text(title, &Palette::ink, Typography::body, QFont::Medium, this);
    name->setWordWrap(true);
    text->addWidget(name);
    if (!detail.isEmpty()) {
        text->addWidget(Text::note(detail, this));
        control->setAccessibleDescription(detail);
    }
    text->addStretch(1);
    layout->addLayout(text, 1);
    layout->addWidget(control, 0, Qt::AlignVCenter);
    setMinimumHeight(Metrics::settingRowHeight);
}

namespace {

class DisclosureHeader : public QAbstractButton
{
public:
    DisclosureHeader(const QString &title, QWidget *parent) : QAbstractButton(parent)
    {
        setText(title);
        setCheckable(true);
        prepare(this, title);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }
    QSize sizeHint() const override { return {120, 36}; }

protected:
    void paintEvent(QPaintEvent *) override
    {
        const Palette c = currentPalette();
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        if (underMouse())
            surface(p, rect(), Metrics::rowRadius, c.hover, {});
        const QRect icon(Spacing::control, (height() - Metrics::compactIcon) / 2, Metrics::compactIcon, Metrics::compactIcon);
        drawIcon(p, isChecked() ? QStringLiteral("chevron") : QStringLiteral("chevron-right"), c.secondary, icon);
        p.setFont(Typography::ui(Typography::rowTitle, QFont::DemiBold));
        p.setPen(c.ink);
        p.drawText(rect().adjusted(icon.right() + 1 + Spacing::control, 0, 0, 0), Qt::AlignVCenter | Qt::AlignLeft, text());
        focusRing(p, this, rect(), Metrics::rowRadius);
    }
};

} // namespace

Disclosure::Disclosure(const QString &title, QWidget *parent) : QWidget(parent)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(Spacing::control);
    m_header = new DisclosureHeader(title, this);
    layout->addWidget(m_header);
    auto *content = new QWidget(this);
    m_body = new QVBoxLayout(content);
    m_body->setContentsMargins(0, 0, 0, 0);
    content->hide();
    layout->addWidget(content);
    // Showing the body lays out only this widget's own layout. Every level above
    // has to follow before anything is painted, or a squeezed frame shows.
    connect(m_header, &QAbstractButton::toggled, this, [this, content](bool open) {
        QWidget *top = window();
        const bool updates = top->updatesEnabled();
        top->setUpdatesEnabled(false);
        content->setVisible(open);
        for (QWidget *widget = this; widget; widget = widget->isWindow() ? nullptr : widget->parentWidget())
            if (widget->layout())
                widget->layout()->activate();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
        top->setUpdatesEnabled(updates);
    });
    connect(m_header, &QAbstractButton::toggled, this, &Disclosure::toggled);
}

AdaptiveGrid::AdaptiveGrid(int minimumColumn, int maximumColumns)
    : m_minimumColumn(minimumColumn), m_maximumColumns(maximumColumns)
{
    setContentsMargins(0, 0, 0, 0);
    setSpacing(Spacing::group);
}

AdaptiveGrid::~AdaptiveGrid()
{
    qDeleteAll(m_items);
}

QLayoutItem *AdaptiveGrid::takeAt(int index)
{
    return index >= 0 && index < m_items.size() ? m_items.takeAt(index) : nullptr;
}

QSize AdaptiveGrid::minimumSize() const
{
    int height = 0;
    for (const QLayoutItem *item : m_items)
        height = qMax(height, item->sizeHint().height());
    return {m_minimumColumn, height};
}

void AdaptiveGrid::setGeometry(const QRect &rect)
{
    QLayout::setGeometry(rect);
    arrange(rect, true);
}

int AdaptiveGrid::arrange(const QRect &rect, bool apply) const
{
    if (m_items.isEmpty())
        return 0;
    int columns = qMax(1, (rect.width() + spacing()) / (m_minimumColumn + spacing()));
    if (m_maximumColumns)
        columns = qMin(columns, m_maximumColumns);
    const int cell = (rect.width() - (columns - 1) * spacing()) / columns;
    int y = rect.y();
    for (int first = 0; first < m_items.size(); first += columns) {
        int height = 0;
        const int last = qMin(first + columns, int(m_items.size()));
        for (int i = first; i < last; ++i)
            height = qMax(height, m_items[i]->sizeHint().height());
        for (int i = first; apply && i < last; ++i)
            m_items[i]->setGeometry(QRect(rect.x() + (i - first) * (cell + spacing()), y, cell, height));
        y += height + spacing();
    }
    return y - spacing() - rect.y();
}

// ---------------------------------------------------------------------- cards

ChoiceCard::ChoiceCard(const QString &name, QWidget *parent) : QAbstractButton(parent)
{
    setText(name);
    prepare(this, name);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

void ChoiceCard::paintEvent(QPaintEvent *)
{
    const Palette c = currentPalette();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const bool strong = isEmphasized();
    QColor border = underMouse() ? c.lineStrong : QColor();
    if (hasBorder())
        border = strong ? c.accent : underMouse() ? c.lineStrong : c.line;
    surface(p, rect(), Metrics::cardRadius, strong ? c.accentSoft : c.fill, border);
    p.save();
    paintContent(p, c);
    p.restore();
    focusRing(p, this, rect(), Metrics::cardRadius);
}

AppearanceCard::AppearanceCard(Appearance appearance, const QString &name, const QString &iconName, QWidget *parent)
    : ChoiceCard(name, parent), m_appearance(appearance), m_icon(iconName)
{
    setCheckable(true);
}

QSize AppearanceCard::sizeHint() const
{
    return {120, Metrics::preferencesAppearanceHeight + 3 * Spacing::group + Metrics::compactIcon};
}

void AppearanceCard::paintContent(QPainter &p, const Palette &c)
{
    const QRectF frame(Spacing::group, Spacing::group, width() - 2 * Spacing::group, Metrics::preferencesAppearanceHeight);
    QPainterPath outline;
    outline.addRoundedRect(frame, Metrics::controlRadius, Metrics::controlRadius);

    const auto miniature = [&](bool dark) {
        const QColor ink = dark ? Qt::white : Qt::black;
        p.fillRect(frame, QColor::fromRgbF(dark ? .12f : .9f, dark ? .12f : .9f, dark ? .12f : .9f));
        p.fillRect(QRectF(frame.topLeft(), QSizeF(24, frame.height())), QColor(43, 38, 36));
        for (int i = 0; i < 4; ++i)
            p.fillRect(QRectF(frame.x() + 8, frame.y() + 12 + i * 16, 8, 8), i == 0 ? c.accent : faded(Qt::white, .25));
        const QRectF body = frame.adjusted(24, 0, 0, 0);
        p.fillRect(QRectF(body.topLeft(), QSizeF(body.width(), 12)), faded(ink, dark ? .08 : .04));
        const QRectF page = body.adjusted(12, 20, -12, -8);
        p.fillRect(page, dark ? QColor(48, 48, 48) : QColor(Qt::white));
        p.fillRect(QRectF(page.x() + 8, page.y() + 8, 32, 3), c.accent);
        for (int i = 0; i < 3; ++i)
            p.fillRect(QRectF(page.x() + 8, page.y() + 15 + i * 6, i == 2 ? qMin(44., page.width() - 16) : page.width() - 16, 2),
                       faded(ink, dark ? .18 : .13));
    };
    p.save();
    p.setClipPath(outline);
    miniature(m_appearance == Appearance::Dark);
    if (m_appearance == Appearance::System) {
        p.setClipRect(frame.adjusted(frame.width() / 2, 0, 0, 0), Qt::IntersectClip);
        miniature(true);
    }
    p.restore();
    p.setPen(faded(c.lineStrong, .5));
    p.setBrush(Qt::NoBrush);
    p.drawPath(outline);

    const QColor ink = isChecked() ? c.accent : c.ink;
    const int y = int(frame.bottom()) + Spacing::group;
    const QRect icon(Spacing::group, y, Metrics::compactIcon, Metrics::compactIcon);
    drawIcon(p, m_icon, ink, icon);
    p.setFont(Typography::ui(Typography::body, QFont::Medium));
    p.setPen(ink);
    p.drawText(QRect(icon.right() + 1 + Spacing::control, y - 4, width(), icon.height() + 8), Qt::AlignVCenter | Qt::AlignLeft, text());
    if (isChecked())
        drawIcon(p, QStringLiteral("circle-check"), ink, icon.translated(width() - 2 * Spacing::group - icon.width(), 0));
}

ThemeCard::ThemeCard(Theme theme, const QString &name, QWidget *parent) : ChoiceCard(name, parent), m_theme(theme)
{
    setCheckable(true);
}

QSize ThemeCard::sizeHint() const
{
    return {132, 56 + 3 * Spacing::control + Metrics::compactIcon};
}

void ThemeCard::paintContent(QPainter &p, const Palette &c)
{
    const Palette theme = paletteFor(m_theme, currentAppearance());
    const QRectF frame(Spacing::control, Spacing::control, width() - 2 * Spacing::control, 56);
    QPainterPath outline;
    outline.addRoundedRect(frame, Metrics::controlRadius, Metrics::controlRadius);
    p.save();
    p.setClipPath(outline);
    p.fillRect(frame, c.page);
    p.fillRect(QRectF(frame.topLeft(), QSizeF(20, frame.height())), paletteFor(m_theme, Appearance::Dark).rail);
    p.setPen(Qt::NoPen);
    p.setBrush(theme.accent);
    p.drawRoundedRect(QRectF(frame.x() + 32, frame.y() + 16, 44, 5), 2, 2);
    p.setBrush(theme.textSelection);
    p.drawRoundedRect(QRectF(frame.x() + 32, frame.y() + 27, frame.width() - 44, 12), 2, 2);
    p.restore();

    const int y = int(frame.bottom()) + Spacing::control;
    p.setFont(Typography::ui(Typography::body, QFont::Medium));
    p.setPen(c.ink);
    p.drawText(QRect(Spacing::control, y - 4, width() - 2 * Spacing::control, Metrics::compactIcon + 8), Qt::AlignVCenter | Qt::AlignLeft, text());
    if (isChecked())
        drawIcon(p, QStringLiteral("check"), c.accent,
                 QRect(width() - Spacing::control - Metrics::compactIcon, y, Metrics::compactIcon, Metrics::compactIcon));
}

ProviderCard::ProviderCard(const Content &content, QWidget *parent) : ChoiceCard(content.name, parent), m_content(content)
{
    setObjectName(QStringLiteral("providerCard"));
    setAccessibleDescription(content.summary);
}

QSize ProviderCard::sizeHint() const
{
    return {Metrics::preferencesProviderWidth, Metrics::preferencesProviderHeight + 2 * Spacing::block};
}

void ProviderCard::paintContent(QPainter &p, const Palette &c)
{
    const QRect area = rect().adjusted(Spacing::block, Spacing::block, -Spacing::block, -Spacing::block);
    paintProviderIcon(p, area.topLeft(), m_content.providerId, Metrics::preferencesHeroIcon);
    const auto line = [&](int y, const QString &text, const QFont &font, const QColor &color, int right = 0) {
        p.setFont(font);
        p.setPen(color);
        const QRect box(area.x(), y, area.width() - right, p.fontMetrics().height());
        p.drawText(box, Qt::AlignVCenter | Qt::AlignLeft, p.fontMetrics().elidedText(text, Qt::ElideRight, box.width()));
        return y + box.height();
    };
    if (m_content.isDefault) {
        const QString label = tr("Default");
        p.setFont(Typography::ui(Typography::small));
        const int width = p.fontMetrics().horizontalAdvance(label);
        p.setPen(c.accent);
        const QRect box(area.right() + 1 - width, area.y(), width + 1, Metrics::preferencesHeroIcon);
        p.drawText(box, Qt::AlignVCenter | Qt::AlignLeft, label);
        drawIcon(p, QStringLiteral("check"), c.accent, QRect(box.x() - 4 - 16, box.center().y() - 7, 16, 16));
    }
    int y = area.y() + Metrics::preferencesHeroIcon + Spacing::group;
    y = line(y, m_content.name, Typography::ui(Typography::rowTitle, QFont::DemiBold), c.ink);
    if (m_content.providerName != m_content.name)
        line(y + Spacing::detail, m_content.providerName, Typography::ui(Typography::small), c.secondary);

    const int bottom = area.bottom() - 8;
    p.setPen(Qt::NoPen);
    p.setBrush(c.*m_content.status);
    p.drawEllipse(QRect(area.x(), bottom - 3, 6, 6));
    p.setFont(Typography::ui(Typography::small));
    p.setPen(c.secondary);
    const QRect summary(area.x() + 14, bottom - 10, area.width() - 14 - 20, 20);
    p.drawText(summary, Qt::AlignVCenter | Qt::AlignLeft, p.fontMetrics().elidedText(m_content.summary, Qt::ElideRight, summary.width()));
    drawIcon(p, QStringLiteral("chevron-right"), c.secondary, QRect(area.right() - 15, bottom - 8, 16, 16));
}

// ------------------------------------------------------------------- previews

PagePreview::PagePreview(QWidget *parent) : QWidget(parent)
{
    setAccessibleName(tr("Document style preview"));
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
}

void PagePreview::setPreferences(const DocumentPreferences &preferences)
{
    m_preferences = preferences;
    updateGeometry();
    update();
}

QRect PagePreview::pageRect() const
{
    const qreal ratio = m_preferences.pageFormat == DocumentPreferences::PageFormat::A4 ? 297. / 210 : 11 / 8.5;
    return {Spacing::block, Spacing::block, Metrics::preferencesPagePreview, qRound(Metrics::preferencesPagePreview * ratio)};
}

QSize PagePreview::sizeHint() const
{
    const QRect page = pageRect();
    return {page.width() + 2 * Spacing::block, page.height() + 2 * Spacing::block};
}

void PagePreview::paintEvent(QPaintEvent *)
{
    const Palette c = currentPalette();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    surface(p, rect(), Metrics::cardRadius, c.fill, {});
    const QRect page = pageRect();
    surface(p, page, Metrics::controlRadius, c.page, c.line);
    const QRectF text = page.adjusted(Spacing::block, Spacing::block, -Spacing::block, -Spacing::block);
    p.setClipRect(page.adjusted(1, 1, -1, -1));

    // Shown at three quarters, so that the largest sizes still read as text.
    const qreal size = m_preferences.fontSize * .75;
    QFont body = Typography::ui(size);
    if (!m_preferences.bodyFont.isEmpty())
        body.setFamily(m_preferences.bodyFont);
    QFont heading = body;
    if (!m_preferences.headingFont.isEmpty())
        heading.setFamily(m_preferences.headingFont);
    heading.setPointSizeF(size * 1.4);
    heading.setWeight(QFont::DemiBold);
    const bool rtl = m_preferences.rightToLeft;
    qreal y = drawParagraph(p, tr("A space for ideas"), heading, c.ink, text, rtl) + Spacing::group;
    y = drawParagraph(p, tr("Every good thought begins with a little room to grow. Make this page your own."), body,
                      c.bodyInk, QRectF(text.x(), y, text.width(), text.height()), rtl) + Spacing::group;
    p.fillRect(QRectF(rtl ? text.right() - 28 : text.x(), y, 28, 2), faded(c.accent, .4));
}

QString formattedBytes(qint64 bytes)
{
    return QLocale().formattedDataSize(bytes, bytes < 1000 ? 0 : 1, QLocale::DataSizeSIFormat);
}

namespace {
constexpr int kFigureHeight = 34, kCountHeight = 18, kBarHeight = 12, kLegendRow = 26;
}

StorageOverview::StorageOverview(QWidget *parent) : QWidget(parent)
{
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

void StorageOverview::setUsage(const storage::Usage &usage)
{
    m_usage = usage;
    QStringList lines{tr("%1 in total").arg(formattedBytes(usage.total()))};
    for (const auto &category : usage.categories)
        lines << category.title + QStringLiteral(": ") + formattedBytes(category.bytes);
    setAccessibleName(lines.join(QStringLiteral(", ")));
    updateGeometry();
    update();
}

QList<qreal> StorageOverview::segments(const storage::Usage &usage, qreal width)
{
    const qint64 total = usage.total();
    const auto used = std::count_if(usage.categories.begin(), usage.categories.end(), [](const auto &c) { return c.bytes > 0; });
    const qreal available = qMax(0., width - 2. * qMax<qsizetype>(0, used - 1));
    QList<qreal> widths;
    for (const auto &category : usage.categories)
        widths << (total > 0 ? available * qreal(category.bytes) / qreal(total) : 0);
    return widths;
}

QColor StorageOverview::color(const QString &id, const Palette &c)
{
    if (id == QLatin1String("chats"))
        return c.accent;
    if (id == QLatin1String("checkpoints"))
        return faded(c.accent, .65);
    if (id == QLatin1String("attachments"))
        return faded(c.accent, .35);
    if (id == QLatin1String("recovery"))
        return c.secondary;
    if (id == QLatin1String("metadata"))
        return faded(c.secondary, .65);
    if (id == QLatin1String("models"))
        return faded(c.tertiary, .45);
    return c.lineStrong;
}

QSize StorageOverview::sizeHint() const
{
    const int rows = int(m_usage.categories.size() + 1) / 2;
    return {320, kFigureHeight + kCountHeight + Spacing::block + kBarHeight + Spacing::block + rows * kLegendRow};
}

void StorageOverview::paintEvent(QPaintEvent *)
{
    const Palette c = currentPalette();
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setFont(Typography::ui(Typography::preferencesFigure, QFont::Medium));
    p.setPen(c.ink);
    p.drawText(QRect(0, 0, width(), kFigureHeight), Qt::AlignVCenter | Qt::AlignLeft, formattedBytes(m_usage.total()));
    p.setFont(Typography::ui(Typography::small));
    p.setPen(c.secondary);
    p.drawText(QRect(0, kFigureHeight, width(), kCountHeight), Qt::AlignVCenter | Qt::AlignLeft,
               m_usage.documentCount == 1 ? tr("1 document stored.") : tr("%1 documents stored.").arg(QLocale().toString(m_usage.documentCount)));

    const QRectF bar(0, kFigureHeight + kCountHeight + Spacing::block, width(), kBarHeight);
    QPainterPath outline;
    outline.addRoundedRect(bar, Metrics::controlRadius, Metrics::controlRadius);
    p.save();
    p.setClipPath(outline);
    p.fillRect(bar, c.fill);
    qreal x = 0;
    const QList<qreal> widths = segments(m_usage, bar.width());
    for (int i = 0; i < widths.size(); ++i) {
        if (widths[i] <= 0)
            continue;
        p.fillRect(QRectF(x, bar.y(), widths[i], bar.height()), color(m_usage.categories[i].id, c));
        x += widths[i] + 2;
    }
    p.restore();

    const int column = (width() - Spacing::section) / 2;
    for (int i = 0; i < m_usage.categories.size(); ++i) {
        const auto &category = m_usage.categories[i];
        const QRect row((i % 2) * (column + Spacing::section), int(bar.bottom()) + Spacing::block + (i / 2) * kLegendRow, column, kLegendRow);
        p.setPen(Qt::NoPen);
        p.setBrush(color(category.id, c));
        p.drawRoundedRect(QRect(row.x(), row.center().y() - 3, 8, 8), 2, 2);
        const QString size = formattedBytes(category.bytes);
        const int sizeWidth = p.fontMetrics().horizontalAdvance(size);
        p.setPen(c.ink);
        p.drawText(row.adjusted(16, 0, -sizeWidth - 8, 0), Qt::AlignVCenter | Qt::AlignLeft,
                   p.fontMetrics().elidedText(category.title, Qt::ElideRight, row.width() - sizeWidth - 24));
        p.setPen(c.secondary);
        p.drawText(row, Qt::AlignVCenter | Qt::AlignRight, size);
    }
}

} // namespace Studio
