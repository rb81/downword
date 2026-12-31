#pragma once

#include <QWidget>

class QButtonGroup;
class QVBoxLayout;
class QToolButton;

// The always-dark icon rail: pane selectors and Preferences.
// Fixed width, icons centered, active pane gets an accent indicator bar
// on the leading edge and a subtle fill. Ported from StudioRail.swift.
class StudioRail : public QWidget
{
    Q_OBJECT
public:
    explicit StudioRail(QWidget *parent = nullptr);

    int addPane(const QString &label, const QString &themeIcon);
    // Sets the next panes apart. Hidden when the pane at `index` is.
    void addDivider(int index);
    void addPreferences(const QString &label, const QString &themeIcon);

    int activePane() const { return m_activePane; }
    void setActivePane(int index);
    // The preferences cover the document, so their button takes over the
    // indicator and every pane button leads back to its pane.
    void setPreferencesOpen(bool open);
    void setPaneAvailable(int index, bool available);
    void refreshTheme();

signals:
    // Emitted with the pane index, or -1 when the active pane is toggled off.
    void paneSelected(int index);
    void preferencesRequested();

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    void updateButtons();
    QToolButton *makeButton(const QString &label, const QString &themeIcon, int iconSize);

    QButtonGroup *m_group;
    QVBoxLayout *m_layout;
    QWidget *m_divider = nullptr;
    int m_dividedPane = -1;
    QToolButton *m_preferencesButton = nullptr;
    int m_activePane = -1;
    bool m_preferencesOpen = false;
};
