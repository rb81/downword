#pragma once

#include "AssistantControls.h"

#include <QHash>
#include <QPointer>

class FlowLayout;

namespace ai {
class Workspace;
}

namespace Studio {

// The message field: grows from one line to eight, then scrolls.
class MessageField : public QTextEdit
{
    Q_OBJECT
public:
    explicit MessageField(QWidget *parent = nullptr);

signals:
    void sendRequested();
    void filesPasted(const QStringList &paths);

protected:
    void keyPressEvent(QKeyEvent *event) override;
    void changeEvent(QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    // The pane takes files dropped anywhere on it.
    void dragEnterEvent(QDragEnterEvent *event) override;
    bool canInsertFromMimeData(const QMimeData *source) const override;
    void insertFromMimeData(const QMimeData *source) override;

private:
    void fitHeight();
};

// Shows which model answers.
class ModelPill : public QAbstractButton
{
    Q_OBJECT
public:
    explicit ModelPill(QWidget *parent = nullptr);
    void setModel(const ai::Configuration &configuration, const QString &name, bool configured);
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return {64, 26}; }

protected:
    void paintEvent(QPaintEvent *) override;

private:
    QString m_provider;
    bool m_configured = true;
};

class ContextButton : public QAbstractButton
{
    Q_OBJECT
public:
    explicit ContextButton(QWidget *parent = nullptr);
    void setReading(const ContextReading &reading);
    const std::optional<ContextReading> &reading() const { return m_reading; }
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent *) override;

private:
    std::optional<ContextReading> m_reading;
};

// Where a request is written: text, attached files, the model that answers and
// how full its context is. Unsent text is kept for each document.
class ChatComposer : public QWidget
{
    Q_OBJECT
public:
    explicit ChatComposer(QWidget *parent = nullptr);

    void setWorkspace(ai::Workspace *workspace);
    void refresh(); // after the workspace or its settings changed

    void focusField();
    MessageField *field() const { return m_field; }
    bool isEmpty() const; // no text, no files, nothing on its way
    bool isNearContextLimit() const;

    void addFiles(const QStringList &paths);
    void appendText(const QString &text); // after what is there already
    void sendText(const QString &text);   // leaves the draft alone
    void showError(const QString &error);
    void clearText();
    void closePopovers();

signals:
    void edited(); // text or files
    void modelRequested();
    void settingsRequested();

private:
    struct Draft
    {
        QUuid chatId;
        QString text;
        QList<QUuid> reused;
        QList<ai::Attachment> added;
        int importing = 0;
        int revision = 0; // grows when files being read stop being wanted
        QString error;
        qsizetype files() const { return reused.size() + added.size(); }
    };
    Draft &draft() { return m_drafts[m_workspace]; }
    void send();
    void chooseFiles();
    void showAttachments();
    void showContext();
    void showSuggestions();
    void rebuildTray();
    void updateSend();
    void addTo(ai::Workspace *workspace, const QStringList &paths);

    QPointer<ai::Workspace> m_workspace;
    QHash<ai::Workspace *, Draft> m_drafts;
    bool m_loading = false;

    Surface *m_surface;
    QWidget *m_tray;
    FlowLayout *m_chips;
    QWidget *m_error;
    Text *m_errorText;
    MessageField *m_field;
    IconButton *m_attach;
    IconButton *m_suggest;
    QAbstractButton *m_send;
    ModelPill *m_model;
    ContextButton *m_context;
    QPointer<Popover> m_popover;
};

} // namespace Studio
