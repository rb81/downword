#pragma once

#include <QWidget>

#include "ai/Settings.h"

class QAbstractButton;
class QLineEdit;
class QListView;
class QStandardItemModel;
class QVBoxLayout;
class SearchField;

namespace Studio {

class ActionButton;
class IconButton;
class Text;

// Chooses a model. In Settings it is limited to the open profile; in a chat
// it offers every provider that is ready to use.
class ModelPicker : public QWidget
{
    Q_OBJECT
public:
    enum Place { InSettings, InChat };

    ModelPicker(ai::Settings *settings, Place place, const QString &configurationId, const QString &model,
                QWidget *parent = nullptr);

    // Favorites first, then by name. The current and default models are
    // offered even when the provider doesn't list them.
    static QList<ai::ModelDescriptor> merged(QList<ai::ModelDescriptor> loaded, const QString &current,
                                             const QString &defaultModel,
                                             const std::function<bool(const QString &)> &isFavorite);

    SearchField *searchField() const { return m_search; }
    QListView *list() const { return m_list; }
    QString configurationId() const { return m_configurationId; }

signals:
    void chosen(const QString &configurationId, const QString &model);
    // Another provider was picked, with its own model.
    void providerChosen(const QString &configurationId, const QString &model);
    void settingsRequested();
    void closeRequested();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void paintEvent(QPaintEvent *) override;

private:
    void refresh();
    void showProviders(bool show);
    void useProvider(const QString &id);
    void activate(const QModelIndex &index);
    void moveSelection(int step);
    void useExact();

    ai::Settings *m_settings;
    Place m_place;
    QString m_configurationId;
    QString m_model;
    bool m_showsProviders = false;

    QWidget *m_setup;
    QAbstractButton *m_provider;
    QWidget *m_browser;
    SearchField *m_search;
    IconButton *m_refresh;
    QListView *m_list;
    QStandardItemModel *m_items;
    QWidget *m_loading;
    QWidget *m_failure;
    QLineEdit *m_exact;
    ActionButton *m_use;
};

} // namespace Studio
