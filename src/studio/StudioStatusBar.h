#pragma once

#include "DocumentStatistics.h"

#include <QWidget>

class QHBoxLayout;
class QLabel;
class QToolButton;
class QTextEdit;

// The footer: statistics on the left, view switch and zoom on the right.
// Ported from StudioStatusBar.swift.
class StudioStatusBar : public QWidget
{
    Q_OBJECT
public:
    explicit StudioStatusBar(QWidget *parent = nullptr);

    void setEditor(QTextEdit *editor);
    void refreshStatistics();
    void setSourceMode(bool active);
    void setZoom(qreal zoom, bool fitWidth);
    void setFocusMode(bool active);
    void refreshTheme();
    // Something that needs attention but stops nothing. Empty clears it.
    void setProblem(const QString &title, const QString &detail);
    // Images being downloaded, and those that couldn't be.
    void setImages(int loading, int failed);

signals:
    void sourceModeToggled();
    void zoomInRequested();
    void zoomOutRequested();
    void zoomFitRequested();
    void zoomLevelRequested(qreal zoom);
    void statisticsClicked();
    void statisticsChanged(const DocumentStatistics &statistics);
    void imageRetryRequested();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    QTextEdit *m_editor = nullptr;
    QLabel *m_words;
    QLabel *m_characters;
    QLabel *m_readingTime;
    QWidget *m_problem;
    QLabel *m_problemTitle;
    QLabel *m_imagesLoading;
    QToolButton *m_imagesFailed;
    QToolButton *m_modeToggle;
    QLabel *m_zoomLabel;
    QToolButton *m_zoomOut;
    QToolButton *m_zoomIn;
    bool m_sourceMode = false;
    qreal m_zoom = 1.0;
    bool m_fitWidth = true;
};
