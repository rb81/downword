#include "EditorSurface.h"
#include "StudioTheme.h"

#include <QPaintEvent>
#include <QPainter>
#include <QTextEdit>
#include <QVBoxLayout>

EditorSurface::EditorSurface(QWidget *parent) : QWidget(parent)
{
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
}

void EditorSurface::setEditor(QTextEdit *editor)
{
    m_editor = editor;
    layout()->addWidget(editor);
}

void EditorSurface::paintEvent(QPaintEvent *event)
{
    QPainter(this).fillRect(event->rect(), Studio::currentPalette().canvas);
}
