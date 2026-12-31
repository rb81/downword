#pragma once

#include "ai/Workspace.h"
#include "studio/ChatComposer.h"
#include "studio/ChatList.h"
#include "studio/CheckpointsDialog.h"
#include "studio/MessageView.h"
#include "studio/StudioPaneComponents.h"

class QScrollArea;
class QStackedWidget;

namespace Studio {
class ModelPicker;
}

// The writing assistant of the document in front: its conversation, the
// field to ask in, and what the assistant changed.
class AssistantPane : public StudioPane
{
    Q_OBJECT
public:
    explicit AssistantPane(ai::Settings *settings, QWidget *parent = nullptr);

    void setWorkspace(ai::Workspace *workspace);
    void focusInput();
    // From the editor's menu. Nothing leaves before the consent.
    void send(const QString &instruction);

    Studio::ChatComposer *composer() const { return m_composer; }
    QList<Studio::MessageView *> messageViews() const { return m_views; }
    void showCheckpoints(const QUuid &checkpointId = {});
    void showChats();
    void showModels(bool shown);

signals:
    void settingsRequested();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private:
    QWidget *buildConsent();
    QWidget *buildConversation();
    void refresh();
    void refreshMessages();
    void refreshMessage(const QUuid &id);
    void refreshAround(); // everything but the messages
    void workingChanged();
    Studio::MessageOptions optionsFor(const ai::Message &message) const;
    // The checkpoint whose changes can be shown in the document as it is.
    const ai::Checkpoint *shownCheckpoint() const;
    void updateHighlightable();
    void toggleHighlight();
    void hideHighlight();
    void revert(const QUuid &checkpointId);
    void placeOverlays();
    void scrollToLatest();
    void announce(const QString &text, bool isUrgent = false);
    void prepareModel();

    ai::Settings *m_settings;
    QPointer<ai::Workspace> m_workspace;
    QPointer<DocumentTab> m_document;
    QUuid m_chatId;
    bool m_wasWorking = false;

    QWidget *m_titleBox;
    QAbstractButton *m_chatTitle;
    Studio::IconButton *m_checkpoints;
    Studio::IconButton *m_newChat;
    QStackedWidget *m_pages;
    QAbstractButton *m_continue = nullptr;

    QWidget *m_problem = nullptr;
    Studio::SelectableText *m_problemText = nullptr;
    QWidget *m_threadArea = nullptr;
    QScrollArea *m_scroll = nullptr;
    QVBoxLayout *m_thread = nullptr;
    QList<Studio::MessageView *> m_views;
    QWidget *m_welcome = nullptr;
    QAbstractButton *m_latest = nullptr;
    QWidget *m_nudge = nullptr;
    Studio::ChatComposer *m_composer = nullptr;
    QPointer<Studio::ModelPicker> m_models;
    QPointer<Studio::ChatList> m_chats;
    QWidget *m_drop = nullptr;

    bool m_follows = true; // new text keeps the end in view
    bool m_canHighlight = false;
    QTimer m_highlightTimer;
};
