#pragma once

#include <QPointer>
#include <QSet>
#include <QTimer>
#include <QWidget>

#include <functional>

#include "ai/Settings.h"

class QVBoxLayout;

namespace Studio {

class PreferencesSession;

// The provider profiles: all of them as cards, or one opened for editing.
// One field is edited at a time, and nothing is stored before Save.
class ProviderSettings : public QWidget
{
    Q_OBJECT
public:
    ProviderSettings(ai::Settings *settings, PreferencesSession *session, QWidget *parent = nullptr);

    bool showsProfile() const { return m_showsProfile; }
    void showList();
    // Opens the page holding a setting that search found.
    void openSetting(const QString &sectionId);
    // Profiles a request is running on keep their key until it ends.
    void setActiveProfiles(const QSet<QString> &ids);

signals:
    void profileOpened();
    // Every widget on the page was replaced.
    void rebuilt(); // or closed: another page is showing

protected:
    void showEvent(QShowEvent *event) override;

private:
    enum class Field { None, Name, Endpoint, Model, Workspace, Context, Key };
    struct Edit
    {
        Field field = Field::None;
        QString text;
        QString original;
        bool revealed = false;
    };

    void rebuild();
    void buildList(QVBoxLayout *layout);
    void buildProfile(QVBoxLayout *layout);
    QWidget *buildConnection(const ai::Configuration &configuration);
    QWidget *buildKey();
    QWidget *buildModel(const ai::Configuration &configuration);
    QWidget *buildAdvanced(const ai::Configuration &configuration);
    QWidget *buildContext(const ai::Configuration &configuration);
    QWidget *buildMetadata();
    QWidget *editable(Field field, const QString &title, const QString &value, const QString &placeholder,
                      bool prominent = false);
    QWidget *editor(Field field, const QString &title, const QString &placeholder, const QString &saveLabel);

    bool hasDraft() const { return m_edit.field != Field::None && m_edit.text != m_edit.original; }
    bool canSave() const;
    void beginEdit(Field field, const QString &value);
    void changeEdit(const QString &text);
    void endEdit();
    void saveEdit();
    void navigate(std::function<void()> action);
    void openProfile(const QString &id);
    void browseModels();
    bool isActive() const;
    void whenDraftChanges(std::function<void()> update);

    ai::Settings *m_settings;
    PreferencesSession *m_session;
    QWidget *m_content = nullptr;
    QPointer<QWidget> m_browseButton;
    QTimer m_rebuild;
    QList<std::function<void()>> m_draftUpdates;
    QSet<QString> m_activeProfiles;
    Edit m_edit;
    QString m_target; // the setting search asked for
    bool m_showsProfile = false;
    bool m_showsAdvanced = false;
    bool m_showsNotice = false;
    bool m_focusEditor = false;
};

} // namespace Studio
