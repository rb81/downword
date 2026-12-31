#include "WorkspaceIndex.h"

#include "AppPreferences.h"
#include "FileOperations.h"
#include "markdown/Parser.h"

#include <QCollator>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QRegularExpression>
#include <QSet>
#include <QUrl>

#include <algorithm>

namespace workspace {

namespace {

constexpr qint64 kMaximumFileSize = 2'000'000; // larger ones are almost never prose
constexpr qint64 kCacheBytes = 64'000'000;

QCollator naturalOrder()
{
    // The “C” locale can't order numbers by value.
    const QLocale locale;
    QCollator order(locale.language() == QLocale::C ? QLocale(QLocale::English) : locale);
    order.setNumericMode(true);
    order.setCaseSensitivity(Qt::CaseInsensitive);
    return order;
}

void addText(const md::Inlines &inlines, QString &text)
{
    for (const md::Inline &item : inlines) {
        switch (item.kind) {
        case md::Inline::Text:
        case md::Inline::Code:
            text += item.text;
            break;
        case md::Inline::Image:
            break;
        case md::Inline::SoftBreak:
        case md::Inline::HardBreak:
            text += QLatin1Char(' ');
            break;
        default:
            addText(item.children, text);
        }
    }
}

// The text of each paragraph, heading, cell and line of code, as it is read.
void addTexts(const md::Blocks &blocks, QStringList &texts)
{
    for (const md::Block &block : blocks) {
        switch (block.kind) {
        case md::Block::Paragraph:
        case md::Block::Heading: {
            QString text;
            addText(block.inlines, text);
            texts << text;
            break;
        }
        case md::Block::CodeBlock:
        case md::Block::Frontmatter:
        case md::Block::Html:
            texts += block.text.split(QLatin1Char('\n'));
            break;
        case md::Block::Quote:
            addTexts(block.children, texts);
            break;
        case md::Block::List:
            for (const md::ListItem &item : block.items)
                addTexts(item.blocks, texts);
            break;
        case md::Block::Table:
            for (const auto &row : block.rows) {
                for (const md::TableCell &cell : row) {
                    QString text;
                    addText(cell.content, text);
                    texts << text;
                }
            }
            break;
        case md::Block::Divider:
            break;
        }
    }
}

// Whether the text is worth reading closely. Formatting may stand between the
// words of a match and, less often, inside one.
bool mayContain(const QString &text, const QString &word, Qt::CaseSensitivity casing)
{
    if (word.isEmpty() || text.contains(word, casing))
        return true;
    QString plain = text;
    plain.removeIf([](QChar c) { return QStringView(u"*_~`\\").contains(c); });
    return plain.contains(word, casing);
}

QString longestWord(const QString &query)
{
    static const QRegularExpression edges(QStringLiteral("[^\\p{L}\\p{N}]+"),
                                          QRegularExpression::UseUnicodePropertiesOption);
    const QStringList words = query.split(edges, Qt::SkipEmptyParts);
    const auto longest = std::max_element(words.begin(), words.end(),
                                          [](const QString &a, const QString &b) { return a.size() < b.size(); });
    return longest == words.end() ? QString() : *longest;
}

} // namespace

bool isAIFolder(const QString &name)
{
    static const QStringList names = {QStringLiteral(".agents"), QStringLiteral(".claude"), QStringLiteral(".cursor"),
                                      QStringLiteral(".copilot"), QStringLiteral(".codex")};
    return names.contains(name, Qt::CaseInsensitive);
}

bool isListed(const QFileInfo &entry, bool aiFolders)
{
    static const QStringList ignored = {QStringLiteral("node_modules"), QStringLiteral("DerivedData"),
                                        QStringLiteral("Pods"), QStringLiteral("build")};
    const QString name = entry.fileName();
    if (name.startsWith(QLatin1Char('.')))
        return aiFolders && isAIFolder(name) && entry.isDir();
    if (!entry.isDir())
        return files::isDocument(entry.filePath());
    if (ignored.contains(name))
        return false;
    for (const QString &ending : {QStringLiteral("_media"), QStringLiteral("_files")}) {
        if (!name.endsWith(ending) || name == ending)
            continue;
        const QString stem = entry.absolutePath() + QLatin1Char('/') + name.chopped(ending.size());
        for (const char *extension : {".md", ".markdown", ".txt"})
            if (QFileInfo(stem + QLatin1String(extension)).isFile())
                return false;
    }
    return true;
}

Candidate::Candidate(const QString &path, const QString &location, int recentRank)
    : path(path), location(location), recentRank(recentRank)
{
    const QString file = path.mid(path.lastIndexOf(QLatin1Char('/')) + 1);
    searchText = location.isEmpty() ? file : location + QLatin1Char('/') + file;
    lowered = searchText.toLower();
}

QString Candidate::name() const { return QFileInfo(path).completeBaseName(); }

Listing list(const QString &root, bool aiFolders, int limit, const Cancelled &cancelled)
{
    Listing listing;
    if (!QFileInfo(root).isDir() || !QFileInfo(root).isReadable()) {
        listing.error = QCoreApplication::translate("workspace", "The folder can't be read.");
        return listing;
    }
    QSet<QString> seen{QFileInfo(root).canonicalFilePath()};
    QStringList folders{QDir::cleanPath(root)};
    const qsizetype prefix = folders.first().size() + (folders.first().endsWith(QLatin1Char('/')) ? 0 : 1);
    int visited = 0;
    while (!folders.isEmpty()) {
        const QString folder = folders.takeLast();
        QDirIterator it(folder, QDir::Dirs | QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot);
        while (it.hasNext()) {
            const QFileInfo entry = it.nextFileInfo();
            if (++visited > limit) {
                listing.isTruncated = true;
                return listing;
            }
            if (visited % 64 == 0 && cancelled && cancelled())
                return listing;
            if (!isListed(entry, aiFolders))
                continue;
            if (!entry.isDir()) {
                listing.documents.append(Candidate(entry.filePath(), folder.mid(prefix)));
            } else if (const QString real = entry.canonicalFilePath(); !seen.contains(real)) {
                seen << real;
                folders << entry.filePath();
            }
        }
    }
    return listing;
}

std::optional<int> score(const QString &needle, const QString &haystack)
{
    const qsizetype nameStart = haystack.lastIndexOf(QLatin1Char('/')) + 1;
    qsizetype index = 0, previous = -2;
    int total = 0;
    for (qsizetype at = 0; at < haystack.size() && index < needle.size(); ++at) {
        if (haystack[at] != needle[index])
            continue;
        total += 1;
        if (previous == at - 1)
            total += 5;
        if (at == 0 || QStringLiteral(" /-_.").contains(haystack[at - 1]))
            total += 8;
        if (at >= nameStart)
            total += 3;
        previous = at;
        ++index;
    }
    if (index < needle.size())
        return std::nullopt;
    return total - int(haystack.size() / 10);
}

QList<Candidate> ranked(const QString &query, const QList<Candidate> &candidates, int limit)
{
    QString needle = query.toLower();
    needle.removeIf([](QChar c) { return c.isSpace(); });
    struct Fit
    {
        const Candidate *candidate;
        int score;
    };
    QList<Fit> fits;
    for (const Candidate &candidate : candidates) {
        const int recent = candidate.recentRank < 0 ? 0 : qMax(0, 12 - candidate.recentRank);
        if (needle.isEmpty())
            fits.append({&candidate, candidate.recentRank < 0 ? -1'000 : -candidate.recentRank});
        else if (const auto value = score(needle, candidate.lowered))
            fits.append({&candidate, *value + recent});
    }
    const QCollator order = naturalOrder();
    const auto count = qMin(qsizetype(limit), fits.size());
    std::partial_sort(fits.begin(), fits.begin() + count, fits.end(), [&order](const Fit &a, const Fit &b) {
        return a.score != b.score ? a.score > b.score
                                  : order.compare(a.candidate->searchText, b.candidate->searchText) < 0;
    });
    QList<Candidate> best;
    for (qsizetype i = 0; i < count; ++i)
        best << *fits[i].candidate;
    return best;
}

int Matches::count() const
{
    int total = 0;
    for (const FileMatches &file : files)
        total += int(file.matches.size());
    return total;
}

std::optional<QString> TextCache::text(const QString &path)
{
    const QFileInfo info(path);
    if (!info.isFile() || info.size() > kMaximumFileSize)
        return std::nullopt;
    const qint64 modified = info.lastModified().toMSecsSinceEpoch();
    {
        const QMutexLocker lock(&m_mutex);
        const auto known = m_entries.constFind(path);
        if (known != m_entries.cend() && known->modified == modified && known->size == info.size())
            return known->text;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return std::nullopt;
    const QString text = QString::fromUtf8(file.readAll());
    const QMutexLocker lock(&m_mutex);
    if (m_bytes + info.size() > kCacheBytes) {
        m_entries.clear();
        m_bytes = 0;
    }
    m_bytes += info.size() - m_entries.value(path).size;
    m_entries.insert(path, {modified, info.size(), text});
    return text;
}

void TextCache::clear()
{
    const QMutexLocker lock(&m_mutex);
    m_entries.clear();
    m_bytes = 0;
}

std::optional<Matches> search(const QString &query, const md::SearchOptions &options, const QList<Candidate> &documents,
                              const QHash<QString, QString> &openText, TextCache &cache, const Cancelled &cancelled)
{
    Matches result{query, options, {}, false};
    if (query.isEmpty())
        return result;
    const QString word = longestWord(query);
    const Qt::CaseSensitivity casing = options.caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
    QList<Candidate> ordered = documents;
    const QCollator order = naturalOrder();
    std::sort(ordered.begin(), ordered.end(),
              [&order](const Candidate &a, const Candidate &b) { return order.compare(a.searchText, b.searchText) < 0; });
    int remaining = kMatchLimit;
    for (const Candidate &document : std::as_const(ordered)) {
        if (cancelled && cancelled())
            return std::nullopt;
        const auto open = openText.constFind(document.path);
        const std::optional<QString> text = open == openText.cend() ? cache.text(document.path) : *open;
        if (!text || !mayContain(*text, word, casing))
            continue;
        QStringList texts;
        addTexts(md::parseDocument(*text).blocks, texts);
        FileMatches file{document.path, document.location, {}};
        for (const QString &line : std::as_const(texts)) {
            const auto ranges = md::matchRanges(line, query, options);
            for (const auto &range : ranges)
                file.matches.append({range.first, range.second, line.trimmed()});
        }
        if (file.matches.isEmpty())
            continue;
        if (remaining <= 0 || file.matches.size() > remaining) {
            result.isLimited = true;
            file.matches.resize(qMin(qsizetype(remaining), file.matches.size()));
        }
        remaining -= int(file.matches.size());
        if (!file.matches.isEmpty())
            result.files << file;
        if (result.isLimited)
            break;
    }
    return result;
}

std::optional<LinkTarget> linkTarget(const QString &address, const QString &documentPath)
{
    static const QRegularExpression scheme(QStringLiteral("^[A-Za-z][A-Za-z0-9+.-]*:"));
    const qsizetype hash = address.indexOf(QLatin1Char('#'));
    LinkTarget target;
    if (hash >= 0)
        target.anchor = QUrl::fromPercentEncoding(address.sliced(hash + 1).toUtf8());
    QString path = hash < 0 ? address : address.first(hash);
    if (path.startsWith(QLatin1String("file:"), Qt::CaseInsensitive)) {
        target.path = QDir::cleanPath(QUrl(path).toLocalFile());
        return target.path.isEmpty() ? std::nullopt : std::optional(target);
    }
    if (scheme.match(path).hasMatch() || path.startsWith(QLatin1String("//")))
        return std::nullopt;
    if (path.isEmpty()) {
        if (target.anchor.isEmpty())
            return std::nullopt;
        target.path = documentPath;
        return target;
    }
    path = QUrl::fromPercentEncoding(path.toUtf8());
    if (QDir::isRelativePath(path)) {
        if (documentPath.isEmpty())
            return std::nullopt;
        path = QFileInfo(documentPath).absolutePath() + QLatin1Char('/') + path;
        // A question mark can be part of a name, or start a query.
        if (const qsizetype query = path.lastIndexOf(QLatin1Char('?')); query > 0 && !QFileInfo::exists(path))
            path.truncate(query);
    }
    target.path = QDir::cleanPath(path);
    return target;
}

QString markdownLink(const QString &title, const QString &address)
{
    QString text;
    for (const QChar c : title) {
        if (QStringLiteral("\\[]").contains(c))
            text += QLatin1Char('\\');
        text += c;
    }
    QString encoded = address;
    encoded.replace(QLatin1Char('('), QLatin1String("%28")).replace(QLatin1Char(')'), QLatin1String("%29"));
    return QStringLiteral("[%1](%2)").arg(text, encoded);
}

QString documentTitle(const QString &path)
{
    const QString fallback = QFileInfo(path).completeBaseName();
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return fallback;
    const QStringList lines = QString::fromUtf8(file.read(4096)).split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        const QString trimmed = line.trimmed();
        if (!trimmed.startsWith(QLatin1String("# ")))
            continue;
        QString title = trimmed.sliced(2).trimmed();
        while (title.endsWith(QLatin1Char('#')))
            title.chop(1);
        title = title.trimmed();
        return title.isEmpty() ? fallback : title;
    }
    return fallback;
}

} // namespace workspace

WorkspaceIndex::WorkspaceIndex(QObject *parent) : QObject(parent)
{
    m_worker.setMaxThreadCount(2); // a search needn't wait for a listing
}

WorkspaceIndex::~WorkspaceIndex()
{
    ++*m_listings;
    ++*m_searches;
}

void WorkspaceIndex::setRoot(const QString &root)
{
    if (m_root == root)
        return;
    m_root = root;
    m_ready = false;
    m_listing = {};
    m_cache.clear();
    ++*m_listings;
    ++*m_searches;
    if (!root.isEmpty())
        refresh();
    emit changed();
}

void WorkspaceIndex::refresh()
{
    if (m_root.isEmpty())
        return;
    m_age.start();
    const int number = ++*m_listings;
    m_worker.start([this, number, latest = m_listings, root = m_root,
                    aiFolders = AppPreferences::aiFoldersInWorkspace.isOn()] {
        workspace::Listing listing = workspace::list(root, aiFolders, 100'000, [&] { return *latest != number; });
        if (*latest != number)
            return;
        QMetaObject::invokeMethod(this, [this, number, latest, listing = std::move(listing)] {
            if (*latest != number)
                return;
            const bool same = m_ready && m_listing.documents == listing.documents
                && m_listing.isTruncated == listing.isTruncated && m_listing.error == listing.error;
            m_ready = true;
            if (same)
                return;
            m_listing = listing;
            emit changed();
        }, Qt::QueuedConnection);
    });
}

void WorkspaceIndex::refreshIfStale()
{
    if (!m_age.isValid() || m_age.hasExpired(2'000))
        refresh();
}

void WorkspaceIndex::search(const QString &query, const md::SearchOptions &options,
                            const QHash<QString, QString> &openText)
{
    const int number = ++*m_searches;
    if (!m_ready)
        return;
    m_worker.start([this, number, latest = m_searches, query, options, openText, documents = m_listing.documents] {
        const auto matches = workspace::search(query, options, documents, openText, m_cache,
                                               [&] { return *latest != number; });
        if (!matches || *latest != number)
            return;
        QMetaObject::invokeMethod(this, [this, number, latest, matches] {
            if (*latest == number)
                emit found(*matches);
        }, Qt::QueuedConnection);
    });
}
