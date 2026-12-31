#pragma once

#include "markdown/Navigation.h"

#include <QElapsedTimer>
#include <QHash>
#include <QMutex>
#include <QObject>
#include <QStringList>
#include <QThreadPool>

#include <atomic>
#include <functional>
#include <memory>
#include <optional>

class QFileInfo;

// What is in the workspace folder, and finding things in it.
namespace workspace {

bool isAIFolder(const QString &name);
// Hidden entries, build output and the media folders of documents stay out of
// listings. The folders AI tools keep instructions in are up to a setting.
bool isListed(const QFileInfo &entry, bool aiFolders);

struct Candidate
{
    QString path;
    QString location; // its folder inside the workspace; empty at the top
    QString searchText;
    QString lowered;
    int recentRank = -1; // place among the recent documents

    Candidate() = default;
    Candidate(const QString &path, const QString &location, int recentRank = -1);
    QString name() const; // without the extension
    bool operator==(const Candidate &) const = default;
};

struct Listing
{
    QList<Candidate> documents;
    bool isTruncated = false;
    QString error;
};

using Cancelled = std::function<bool()>;

// Every document under `root`. Linked folders count, once each.
Listing list(const QString &root, bool aiFolders, int limit = 100'000, const Cancelled &cancelled = {});

// How well the letters of `needle`, in order, fit `haystack`: runs, the starts
// of words and the file name count for more. Both are in lower case.
std::optional<int> score(const QString &needle, const QString &haystack);
// Best first. Without a query, the recent ones and then by name.
QList<Candidate> ranked(const QString &query, const QList<Candidate> &candidates, int limit = 50);

struct FileMatches
{
    QString path;
    QString location;
    QList<md::SearchMatch> matches;
};

struct Matches
{
    QString query;
    md::SearchOptions options;
    QList<FileMatches> files;
    bool isLimited = false; // there are more
    int count() const;
};

// Text by path, read again when the file changes.
class TextCache
{
public:
    std::optional<QString> text(const QString &path);
    void clear();

private:
    struct Entry
    {
        qint64 modified = 0;
        qint64 size = 0;
        QString text;
    };
    QMutex m_mutex;
    QHash<QString, Entry> m_entries;
    qint64 m_bytes = 0;
};

inline constexpr int kMatchLimit = 1'000;

// Finds text as it reads on the page. `openText` stands in for the files of
// documents with unsaved edits. Nothing when it was cancelled.
std::optional<Matches> search(const QString &query, const md::SearchOptions &options, const QList<Candidate> &documents,
                              const QHash<QString, QString> &openText, TextCache &cache,
                              const Cancelled &cancelled = {});

// What a link in a document points to on this computer; nothing for the web.
struct LinkTarget
{
    QString path; // the document itself when it only names a section
    QString anchor;
};
std::optional<LinkTarget> linkTarget(const QString &address, const QString &documentPath);
QString markdownLink(const QString &title, const QString &address);
// Its first top-level heading, or its name.
QString documentTitle(const QString &path);

} // namespace workspace

// Keeps the workspace's documents listed, off the main thread.
class WorkspaceIndex : public QObject
{
    Q_OBJECT
public:
    explicit WorkspaceIndex(QObject *parent = nullptr);
    ~WorkspaceIndex() override;

    void setRoot(const QString &root);
    QString root() const { return m_root; }
    // Lists the folder again. Until that is done, the last listing stands.
    void refresh();
    void refreshIfStale(); // when the last look was some seconds ago
    bool isReady() const { return m_ready; }
    const workspace::Listing &listing() const { return m_listing; }

    // The newest search wins; `found` follows.
    void search(const QString &query, const md::SearchOptions &options, const QHash<QString, QString> &openText);

signals:
    void changed();
    void found(const workspace::Matches &matches);

private:
    QString m_root;
    bool m_ready = false;
    QElapsedTimer m_age;
    workspace::Listing m_listing;
    workspace::TextCache m_cache;
    std::shared_ptr<std::atomic_int> m_listings = std::make_shared<std::atomic_int>(0);
    std::shared_ptr<std::atomic_int> m_searches = std::make_shared<std::atomic_int>(0);
    QThreadPool m_worker; // last, so it finishes first
};
