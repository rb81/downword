#pragma once

#include "AssistantControls.h"

#include <QPointer>
#include <QUuid>

class QScrollArea;
class SearchField;

namespace ai {
class Workspace;
}

namespace Studio {

// The chats of a document: switch, rename, delete.
class ChatList : public Popover
{
    Q_OBJECT
public:
    ChatList(ai::Workspace *workspace, QWidget *anchor);

    static constexpr int kSearchFrom = 8;

private:
    enum Mode { Showing, Renaming, Deleting };
    void rebuild();
    void setMode(Mode mode, const QUuid &id);
    void focusRow(const QUuid &id);
    void remove(const QUuid &id);
    QWidget *chatRow(const QUuid &id, const QString &title, const QString &time);
    QWidget *renameRow(const QUuid &id, const QString &title);
    QWidget *deleteRow(const QUuid &id);

    QPointer<ai::Workspace> m_workspace;
    SearchField *m_search;
    QWidget *m_list = nullptr;
    QScrollArea *m_scroll;
    Text *m_empty;
    Mode m_mode = Showing;
    QUuid m_target;
};

} // namespace Studio
