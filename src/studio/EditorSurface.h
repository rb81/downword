#pragma once

#include <QWidget>

class QTextEdit;

// The editor surface: a page on a tinted canvas. The editor fills the whole
// surface, so its scroll bar sits at the edge of the canvas; its viewport is
// the page and its border, centred and flush with the bottom edge.
class EditorSurface : public QWidget
{
    Q_OBJECT
public:
    explicit EditorSurface(QWidget *parent = nullptr);

    void setEditor(QTextEdit *editor);
    QTextEdit *editor() const { return m_editor; }

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    QTextEdit *m_editor = nullptr;
};
