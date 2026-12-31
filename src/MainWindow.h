#pragma once

#include "Export.h"
#include "RecentsStore.h"
#include "WorkspaceIndex.h"
#include "ai/ChatClient.h"
#include "ai/SecretStore.h"
#include "ai/Settings.h"

#include <QHash>
#include <QMainWindow>
#include <QPointer>
#include <QThreadPool>

#include <functional>

class QAction;
class QTimer;
class QMenu;
class AssistantPane;
class DocumentTab;
class QLabel;
class QSplitter;
class QStackedWidget;
class QTabBar;
class QToolButton;
class StudioRail;
class StudioHeader;
class StudioRibbon;
class StudioStatusBar;
class EditorSurface;
class DocumentPane;
class DocumentsPane;
class WorkspacePane;
class ContentsPane;
class QuickOpen;
class SearchPane;
namespace Studio {
class Banner;
class PreferencesView;
enum class PreferencesCategory;
}
namespace ai {
class Workspace;
}
namespace workspace {
struct LinkTarget;
}
namespace storage {
struct MaintenanceContext;
struct RecoveryDraft;
}

class MainWindow : public QMainWindow
{
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    // Picks up where the user left off: unsaved work first, then `paths`, or
    // the last document when there are none and the user wants that. Data
    // nothing needs any more is cleaned up afterwards.
    void startSession(const QStringList &paths);
    // Files from a later launch, which also brings the window forward.
    void openFromLaunch(const QStringList &paths, const QByteArray &activationToken);
    void saveRecoveryDrafts();

    void openPath(const QString &path);
    void previewPath(const QString &path);

    // Shows the pane at `index` (rail order), or hides the pane column when
    // index is negative. Public so the screenshot tool and tests can drive it.
    void showPane(int index);
    void showPreferences(Studio::PreferencesCategory category);
    // Again closes it.
    void showQuickOpen(const QString &query = {});

protected:
    void changeEvent(QEvent *event) override;
    void closeEvent(QCloseEvent *event) override;

private:
    DocumentTab *currentTab() const;
    QList<DocumentTab *> tabs() const;
    DocumentTab *newTab();
    DocumentTab *tabFor(const QString &path) const;
    DocumentTab *emptyTab(); // the current one if nothing is in it
    bool loadInto(DocumentTab *tab, const QString &path);
    void recoverUntitledDocuments();
    void runMaintenance();
    void newDocument();
    void rememberDocument();
    void openDocument();
    bool saveTab(DocumentTab *tab);
    bool saveTabAs(DocumentTab *tab);
    void renameDocument(QWidget *anchor);
    void follow(const files::Move &move);
    bool closeTab(int index);
    void removeTab(int index); // whatever is unsaved in it
    void connectWorkspacePane();
    void updateQuickOpenAction();
    QList<DocumentTab *> openTabs(const QString &path) const;
    bool mayChange(const QString &path); // says why not
    void renameFile(const QString &path, const QString &name);
    void trashFile(const QString &path);
    void find(bool replace);
    void openSearchResult(const workspace::FileMatches &file, int index);
    void followLink(DocumentTab *from, const QString &address);
    void offerMissingDocument(const workspace::LinkTarget &target);
    // Runs `then` in the document view, once unsaved settings are dealt with.
    void hidePreferences(std::function<void()> then = {});
    storage::MaintenanceContext openDocumentData() const;
    bool clearAssistantHistory(bool includingCheckpoints);
    void assistantWorkChanged();
    void applyAssistantAvailability();
    void applyTheme();
    void refreshTitles();
    void togglePane(int index);
    void closeActivePane();
    void updateDocumentsPane();
    void buildMenus();
    void applyFormatCommand(const QString &command);
    void updateChrome();
    void updateImageNotices();
    void stepZoom(qreal delta);
    void exportDocument(Export::Format format);
    void printDocument();
    void setFocusMode(bool active);

    StudioRail *m_rail;
    QStackedWidget *m_mainStack;
    QWidget *m_workspaceArea;
    Studio::PreferencesView *m_preferencesView;
    StudioHeader *m_header;
    QWidget *m_tabStrip;
    QTabBar *m_tabBar;
    QToolButton *m_addTabButton;
    StudioRibbon *m_ribbon;
    StudioStatusBar *m_statusBar;
    QStackedWidget *m_panes;
    QStackedWidget *m_editorStack;
    QSplitter *m_splitter;
    EditorSurface *m_surface;
    Studio::Banner *m_lockBanner;
    Studio::Banner *m_imageBanner = nullptr;
    Studio::Banner *m_usageBanner;
    QTimer *m_recoveryTimer;
    bool m_focusMode = false;
    bool m_remembersDocument = false; // only the session that reopens it keeps it
    int m_paneBeforeFocus = -1;

    DocumentsPane *m_documentsPane;
    WorkspacePane *m_workspacePane;
    ContentsPane *m_contentsPane;
    SearchPane *m_searchPane;
    AssistantPane *m_assistantPane;
    DocumentPane *m_documentPane;
    // Keys are encrypted with the per-app master secret from the XDG Secret
    // portal, never stored in plaintext.
    ai::PortalSecretStore m_secretStore;
    ai::Settings m_aiSettings{&m_secretStore};
    QHash<DocumentTab *, ai::Workspace *> m_workspaces;
    RecentsStore m_recents;
    QAction *m_paneActions[6] = {};
    QAction *m_quickOpenAction = nullptr;
    QPointer<QuickOpen> m_quickOpen;
    QMenu *m_exportMenu = nullptr;
    QPointer<DocumentTab> m_previewTab;
    QThreadPool m_worker; // last, so it finishes first
};
