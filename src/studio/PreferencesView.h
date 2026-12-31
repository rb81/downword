#pragma once

#include "PreferencesSession.h"
#include "ai/Settings.h"
#include "storage/Storage.h"

#include <QHash>
#include <QPointer>
#include <QSet>
#include <QThreadPool>
#include <QWidget>

#include <functional>

class QAbstractButton;
class QScrollArea;
class QStackedWidget;
class QVBoxLayout;
class SearchField;

namespace Studio {

class FoundOutline;
class PagePreview;
class ProviderSettings;
class SelectBox;
class StorageOverview;
class Text;

// The Settings page beside the rail. Choices apply at once, except the
// document defaults and provider fields, which wait for Apply or Save.
class PreferencesView : public QWidget
{
    Q_OBJECT
public:
    struct Hooks
    {
        // Every open document, so that cleaning up leaves their data alone.
        std::function<storage::MaintenanceContext()> openDocuments;
        // False when some of it couldn't be removed.
        std::function<bool(bool includingCheckpoints)> clearHistory;
    };

    PreferencesView(ai::Settings *settings, Hooks hooks, QWidget *parent = nullptr);
    ~PreferencesView() override;

    void open(PreferencesCategory category);
    // Runs `action` once nothing unsaved is left.
    void leave(std::function<void()> action);
    void focusSearch();
    void refreshTheme();
    // The profiles a request is running on; empty when the assistant is idle.
    void setWorking(const QSet<QString> &profiles);

    PreferencesCategory category() const { return m_category; }
    PreferencesSession *session() { return &m_session; }

signals:
    void closeRequested();
    void stopRequested();
    void themeChanged();
    void documentDefaultsChanged();
    void terminalCursorChanged();
    void aiFoldersChanged();
    void spellingChanged();
    void clearRecentsRequested();
    void clearWorkspacesRequested();

protected:
    void keyPressEvent(QKeyEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void paintEvent(QPaintEvent *) override;

private:
    QVBoxLayout *addPage(const QString &title);
    void buildGeneral();
    void buildDocuments();
    void buildAssistant();
    void buildStorage();
    QWidget *buildNavigation();
    QWidget *buildCompactBar();
    QWidget *buildBanner();

    void select(PreferencesCategory category);
    void showCategory(PreferencesCategory category);
    void searchEdited(const QString &query);
    void showResults();
    void openEntry(const PreferenceEntry &entry);
    void reveal(const QString &sectionId);
    void outline(const QString &sectionId);
    void syncNavigation();
    void syncDefaults();
    void applyDefaults();
    void updateCompact();
    void measure();
    void cleanUp();
    void clearHistory(bool includingCheckpoints);

    ai::Settings *m_settings;
    Hooks m_hooks;
    PreferencesSession m_session;
    PreferencesCategory m_category = PreferencesCategory::General;
    QString m_query;

    QWidget *m_navigation;
    QWidget *m_compactBar;
    QWidget *m_banner;
    QList<QAbstractButton *> m_navButtons;
    SelectBox *m_categoryBox;
    QList<SearchField *> m_searchFields;
    QStackedWidget *m_pages;
    QVBoxLayout *m_results;
    QPointer<FoundOutline> m_outline;
    QString m_found;

    std::function<void()> m_syncGeneral;
    std::function<void()> m_syncDefaults;
    std::function<void()> m_syncAssistant;
    std::function<void()> m_syncStorage;
    ProviderSettings *m_providers;
    StorageOverview *m_usage;
    Text *m_measuring;
    QAbstractButton *m_cleanUp;
    bool m_cleaning = false;
    int m_measurement = 0;
    // Last, so that it finishes before the rest goes away.
    QThreadPool m_worker;
};

} // namespace Studio
