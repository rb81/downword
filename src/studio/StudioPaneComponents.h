#pragma once

class QFileDialog;

namespace Studio {
// For every file dialog, so that they all follow the setting.
void showHiddenFilesIfWanted(QFileDialog &dialog);
}

#include "StudioTheme.h"

#include <QPointer>
#include <QLabel>
#include <QLayout>
#include <QPushButton>
#include <QWidget>

class QEnterEvent;
class QHBoxLayout;
class QLineEdit;
class QMouseEvent;
class QPaintEvent;
class QToolButton;
class QVBoxLayout;

// Shared sidebar pane chrome, ported from macOS StudioPaneComponents.swift
// and StudioControls.swift. Widgets paint their own surfaces (field borders,
// row washes, hairlines) from the Studio palette instead of relying on QSS
// specificity, the way StudioRail paints its indicator.
//
// These classes live in the global namespace like the other Studio widget
// classes (StudioRail, StudioHeader, ...): the application stylesheet
// selects them by unqualified class name, which only matches global classes.

// The look of the small borderless icon buttons inside panes.
void stylePaneIconButton(QToolButton *button);

// Base class for pane pages. The application stylesheet paints the panel
// background and trailing rule through the `StudioPane` selector; this
// class builds the shared header (title, close button, bottom hairline)
// and leaves the content area to the pane.
class StudioPane : public QWidget
{
    Q_OBJECT
public:
    explicit StudioPane(const QString &title, QWidget *parent = nullptr);

    // Content area below the header. Panes add their regions here; the
    // layout has no margins — each region pads itself with paneGutter the
    // way the macOS panes do.
    QVBoxLayout *contentLayout() const { return m_content; }

    void setTitle(const QString &title);
    // Goes where the title is, and is shown instead of it.
    void setHeaderWidget(QWidget *widget, int padding = 0);
    void setTitleShown(bool shown);
    // Before the close button.
    void addHeaderAction(QWidget *widget);
    virtual void refreshTheme();

signals:
    void closeRequested();

private:
    QHBoxLayout *m_header;
    QLabel *m_titleLabel;
    QToolButton *m_closeButton = nullptr;
    QVBoxLayout *m_content;
};

// The bordered filter field: leading glyph, plain input, clear button when
// non-empty, optional extra trailing widgets (search navigation chevrons).
// Paints its own surface: page fill, rowRadius, line border turning accent
// while the input has focus (macOS studioField).
class SearchField : public QWidget
{
    Q_OBJECT
public:
    explicit SearchField(const QString &placeholder, QWidget *parent = nullptr);

    QString text() const;
    void setText(const QString &text);
    void clear();
    QLineEdit *lineEdit() const { return m_edit; }

    // Appended after the clear button, inside the field surface.
    void addTrailingWidget(QWidget *widget);

    // The leading glyph (hidden for the replace field, which has none).
    void setIconVisible(bool visible);

    void focusField();
    void refreshTheme();

signals:
    void textChanged(const QString &text);
    void returnPressed();

protected:
    void paintEvent(QPaintEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void updateClearVisibility();

    QLabel *m_icon;
    QLineEdit *m_edit;
    QToolButton *m_clear;
    bool m_focused = false;
};

// A label that middle-elides plain text to the available width on resize
// (macOS truncationMode: .middle); Qt's QLabel only clips. The size hint is
// computed from the FULL text so layouts never ratchet the width down as
// the text elides. Rich text (setRichText) bypasses elision and wraps or
// clips like a plain QLabel.
class ElidedLabel : public QLabel
{
    Q_OBJECT
public:
    explicit ElidedLabel(QWidget *parent = nullptr);

    void setFullText(const QString &text);
    QString fullText() const { return m_full; }
    void setElideMode(Qt::TextElideMode mode);
    void setRichText(const QString &html);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void resizeEvent(QResizeEvent *event) override;
    void changeEvent(QEvent *event) override;

private:
    void updateElided();

    Qt::TextElideMode m_mode = Qt::ElideMiddle;
    QString m_full;
};

// A clickable list row: leading icon or number, title with an optional
// edited dot, subtitle, and an optional trailing button revealed on hover.
// Paints the hover wash / selected fill (macOS StudioRowButtonStyle).
// Fonts and colors are the pane's to set through the label accessors;
// setSelected only paints the fill and emits selectionChanged so the pane
// can restyle (weight, tint) the way macOS rows do.
class PaneRow : public QWidget
{
    Q_OBJECT
public:
    explicit PaneRow(QWidget *parent = nullptr);

    QLabel *leadingLabel() const { return m_leading; }
    QLabel *titleLabel() const { return m_title; }
    QLabel *subtitleLabel() const { return m_subtitle; }
    QToolButton *trailingButton() const { return m_trailing; }

    // Leading icon (tinted by the pane) or leading text (outline numbers,
    // search match numbers). Clears the other mode.
    void setLeadingIcon(const QString &iconName, const QColor &color,
                        int size = Studio::Metrics::actionIcon);
    void setLeadingText(const QString &text);

    void setTitle(const QString &title);
    void setTitleHtml(const QString &html);
    void setSubtitle(const QString &subtitle); // empty hides the label
    void setEdited(bool edited);               // accent dot after the title

    // Extra leading indent (outline depth), on top of Spacing::control.
    void setIndent(int px);

    // Trailing button (close/remove), shown while the row is hovered or has the
    // keyboard focus. Its room is always reserved, so nothing in the row moves.
    void setTrailingIcon(const QString &iconName, const QString &help);

    // Room kept free at the end of the row, and what shows there for now.
    void setControlsRoom(int px);
    void setControls(QWidget *controls);

    bool isSelected() const { return m_selected; }
    void setSelected(bool selected);

signals:
    void clicked();
    void trailingClicked();
    void selectionChanged(bool selected);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void updateTrailingVisibility();

    QHBoxLayout *m_titleRow = nullptr;
    QHBoxLayout *m_layout;
    QLabel *m_leading;
    ElidedLabel *m_title;
    QLabel *m_dot;
    ElidedLabel *m_subtitle;
    QToolButton *m_trailing = nullptr;
    QPointer<QWidget> m_controls;
    int m_controlsRoom = 0;
    bool m_hover = false;
    bool m_selected = false;
    bool m_pressed = false;
    int m_indent = 0;
};

// Caption over a pane section (macOS StudioSectionTitle).
class SectionTitle : public QLabel
{
    Q_OBJECT
public:
    explicit SectionTitle(const QString &text, QWidget *parent = nullptr);
    void refreshTheme();
};

// Plain secondary copy for empty and instructional states
// (macOS StudioEmptyNote). standalone adds the region's paneGutter above
// and below; inside an already-inset stack, pass false.
class EmptyNote : public QLabel
{
    Q_OBJECT
public:
    explicit EmptyNote(const QString &text, bool standalone = true, QWidget *parent = nullptr);
    void refreshTheme();

private:
    bool m_standalone = true;
};

// A 1px rule in the line color (macOS StudioHairline).
class Hairline : public QWidget
{
    Q_OBJECT
public:
    explicit Hairline(QWidget *parent = nullptr);

protected:
    void paintEvent(QPaintEvent *event) override;
};

// The neutral bordered button (macOS StudioSecondaryButtonStyle): page
// fill, line border (lineStrong on hover), ink label, controlRadius.
class SecondaryButton : public QPushButton
{
    Q_OBJECT
public:
    explicit SecondaryButton(const QString &text, QWidget *parent = nullptr);
    void setLeadingIcon(const QString &iconName);
    void refreshTheme();
};

// A layout that flows widgets left to right and wraps to a new line when
// the width runs out — the Qt equivalent of the macOS pane's ViewThatFits
// (option chips stack when the pane is narrow). Adapted from Qt's flow
// layout example.
class FlowLayout : public QLayout
{
    Q_OBJECT
public:
    // No widget parent: the layout is added to another layout with
    // addLayout (constructing a QLayout with a widget parent would install
    // it as that widget's top-level layout).
    explicit FlowLayout(int margin = -1, int hSpacing = 6, int vSpacing = 6);
    ~FlowLayout() override;

    void addItem(QLayoutItem *item) override;
    int count() const override;
    QLayoutItem *itemAt(int index) const override;
    QLayoutItem *takeAt(int index) override;
    QSize sizeHint() const override;
    QSize minimumSize() const override;
    void setGeometry(const QRect &rect) override;
    Qt::Orientations expandingDirections() const override;
    bool hasHeightForWidth() const override;
    int heightForWidth(int width) const override;

private:
    int doLayout(const QRect &rect, bool testOnly) const;

    QList<QLayoutItem *> m_items;
    int m_hSpace;
    int m_vSpace;
};
