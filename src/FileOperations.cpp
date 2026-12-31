#include "FileOperations.h"

#include "MediaFiles.h"
#include "ai/Session.h"
#include "storage/Storage.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QRegularExpression>
#include <QSaveFile>
#include <QUrl>

#include <algorithm>
#include <filesystem>
#include <vector>

namespace files {

namespace {

const QString kMediaEndings[] = {QStringLiteral("_media"), QStringLiteral("_files")};
const QByteArray kByteOrderMark = QByteArrayLiteral("\xEF\xBB\xBF");

QString tr(const char *text)
{
    return QCoreApplication::translate("files", text);
}

QString cleaned(const QString &path)
{
    return QDir::cleanPath(QFileInfo(path).absoluteFilePath());
}

QString folderOf(const QString &path) { return QFileInfo(path).absolutePath(); }
QString stemOf(const QString &path) { return QFileInfo(path).completeBaseName(); }
QString inFolder(const QString &folder, const QString &name) { return QDir(folder).filePath(name); }

bool present(const QString &path)
{
    const QFileInfo info(path);
    return info.exists() || info.isSymLink();
}

QStringList mediaFoldersOf(const QString &document)
{
    QStringList folders;
    for (const QString &ending : kMediaEndings) {
        const QString folder = inFolder(folderOf(document), stemOf(document) + ending);
        if (QFileInfo(folder).isDir())
            folders << folder;
    }
    return folders;
}

QSet<QString> namesOf(const QStringList &paths)
{
    QSet<QString> names;
    for (const QString &path : paths)
        names << QFileInfo(path).fileName();
    return names;
}

// The new name of a media folder that goes with its document.
QString followed(const QString &folder, const QString &from, const QString &to)
{
    return inFolder(folderOf(to), stemOf(to) + QFileInfo(folder).fileName().mid(stemOf(from).size()));
}

// On a disk that ignores case, a name that differs only in case is the same file.
bool isSameItem(const QString &a, const QString &b)
{
    std::error_code failed;
    return a.compare(b, Qt::CaseInsensitive) == 0
        && std::filesystem::equivalent(a.toStdString(), b.toStdString(), failed);
}

QString takenMessage(const QString &path)
{
    return tr("An item named “%1” already exists in this location.").arg(QFileInfo(path).fileName());
}

bool isFree(const QString &target, const QString &source, QString *error)
{
    if (!present(target) || isSameItem(target, source))
        return true;
    *error = takenMessage(target);
    return false;
}

// Unlike QFile::rename, never copies: a move that can't be done at once would
// be hard to take back.
bool moveItem(const QString &from, const QString &to, QString *error)
{
    std::error_code failed;
    std::filesystem::rename(from.toStdString(), to.toStdString(), failed);
    if (failed)
        *error = QString::fromStdString(failed.message());
    return !failed;
}

bool copyItem(const QString &from, const QString &to, QString *error)
{
    std::error_code failed;
    std::filesystem::copy(from.toStdString(), to.toStdString(),
                          std::filesystem::copy_options::recursive | std::filesystem::copy_options::copy_symlinks,
                          failed);
    if (failed)
        *error = QString::fromStdString(failed.message());
    return !failed;
}

bool write(const QString &path, const QByteArray &data, QString *error)
{
    QSaveFile file(path);
    if (file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.commit())
        return true;
    *error = file.errorString();
    return false;
}

QByteArray rewritten(const QByteArray &data, const Relocation &relocation)
{
    if (!QUtf8StringView(data).isValidUtf8())
        return data;
    const bool marked = data.startsWith(kByteOrderMark);
    const QString text = QString::fromUtf8(marked ? data.sliced(kByteOrderMark.size()) : data);
    const QList<LinkEdit> edits = linkEdits(text, relocation);
    return edits.isEmpty() ? data : (marked ? kByteOrderMark : QByteArray()) + applied(text, edits).toUtf8();
}

QString freePath(const QString &folder, const QString &stem, const QString &suffix)
{
    for (int i = 1;; ++i) {
        const QString name = i == 1 ? stem : QStringLiteral("%1 %2").arg(stem).arg(i);
        const QString path = inFolder(folder, suffix.isEmpty() ? name : name + QLatin1Char('.') + suffix);
        // A media folder without its document would become the new one's.
        const bool taken = present(path)
            || (!suffix.isEmpty() && std::any_of(std::begin(kMediaEndings), std::end(kMediaEndings), [&](const QString &ending) {
                   return present(inFolder(folder, name + ending));
               }));
        if (!taken)
            return path;
    }
}

std::optional<Move> moveTo(const QString &source, const QString &target, QString *error)
{
    Move move{source, target, storage::identity::canonicalPath(source), {}, {}, {}, {}};
    if (source == target)
        return move;
    if (!isFree(target, source, error))
        return std::nullopt;
    if (QFileInfo(source).isDir())
        return moveItem(source, target, error) ? std::optional(move) : std::nullopt;

    const QStringList folders = mediaFoldersOf(source);
    for (const QString &folder : folders)
        if (!isFree(followed(folder, source, target), folder, error))
            return std::nullopt;
    move.mediaFolders = namesOf(folders);
    QFile file(source);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = file.errorString();
        return std::nullopt;
    }
    move.modified = QFileInfo(source).lastModified();
    move.before = file.readAll();
    file.close();
    move.after = folders.isEmpty() ? move.before : rewritten(move.before, {source, target, move.mediaFolders});

    QList<QPair<QString, QString>> done;
    const auto relocate = [&](const QString &from, const QString &to) {
        if (!moveItem(from, to, error))
            return false;
        done.prepend({from, to});
        return true;
    };
    bool complete = relocate(source, target);
    for (const QString &folder : folders)
        complete = complete && relocate(folder, followed(folder, source, target));
    if (complete && (move.after == move.before || write(target, move.after, error)))
        return move;
    for (const auto &[from, to] : std::as_const(done)) {
        QString problem;
        if (!moveItem(to, from, &problem))
            *error += QLatin1Char('\n') + tr("“%1” couldn't be put back: %2").arg(QFileInfo(to).fileName(), problem);
    }
    return std::nullopt;
}

bool copyTo(const QString &source, const QString &target, QString *error)
{
    const QStringList folders = mediaFoldersOf(source);
    QStringList made{target};
    bool complete = QFile::copy(source, target);
    if (!complete)
        *error = tr("“%1” couldn't be copied.").arg(QFileInfo(source).fileName());
    else
        QFile::setPermissions(target, QFile::permissions(target) | QFile::WriteOwner);
    for (const QString &folder : folders) {
        if (!complete)
            break;
        made << followed(folder, source, target);
        complete = copyItem(folder, made.last(), error);
    }
    if (complete) {
        QFile file(target);
        complete = file.open(QIODevice::ReadOnly);
        const QByteArray data = file.readAll();
        file.close();
        const QByteArray changed = rewritten(data, {source, target, namesOf(folders), true});
        if (!complete)
            *error = file.errorString();
        else if (changed != data)
            complete = write(target, changed, error);
    }
    if (!complete) {
        for (const QString &path : std::as_const(made))
            storage::removePath(path);
        return false;
    }
    // The copy looks like its source.
    const storage::MetadataStore metadata;
    if (const QJsonObject kept = metadata.metadata(source); !kept.isEmpty())
        metadata.save(kept, target);
    return true;
}

} // namespace

std::optional<QString> Move::newPath(const QString &path) const
{
    for (const QString &old : {from, canonicalFrom}) {
        if (path.isEmpty() || old.isEmpty())
            continue;
        if (path == old)
            return to;
        if (path.startsWith(old + QLatin1Char('/')))
            return to + path.mid(old.size());
    }
    return std::nullopt;
}

bool isDocument(const QString &path)
{
    static const QSet<QString> suffixes{QStringLiteral("md"), QStringLiteral("markdown"), QStringLiteral("txt")};
    return suffixes.contains(QFileInfo(path).suffix().toLower());
}

static QString withSuffix(const QString &path, const QString &name)
{
    const QString suffix = QFileInfo(path).suffix();
    return QFileInfo(path).isDir() || isDocument(name) || suffix.isEmpty() ? name : name + QLatin1Char('.') + suffix;
}

QString nameProblem(const QString &path, const QString &name)
{
    const QString wanted = name.trimmed();
    if (wanted.isEmpty())
        return tr("Enter a name.");
    if (wanted.startsWith(QLatin1Char('.')))
        return tr("A name can’t start with a period.");
    if (wanted.contains(QLatin1Char('/')))
        return tr("A name can’t contain “/”.");
    const QString target = inFolder(folderOf(path), withSuffix(path, wanted));
    if (QFile::encodeName(QFileInfo(target).fileName()).size() > 255)
        return tr("This name is too long.");
    if (target == cleaned(path) || !present(target) || isSameItem(target, path))
        return {};
    return QFileInfo(path).isDir() ? tr("An item with this name already exists in this folder.")
                                   : tr("A file with this name already exists in this folder.");
}

std::optional<Move> rename(const QString &path, const QString &name, QString *error)
{
    QString problem;
    if (!error)
        error = &problem;
    if (*error = nameProblem(path, name); !error->isEmpty())
        return std::nullopt;
    const QString source = cleaned(path);
    return moveTo(source, inFolder(folderOf(source), withSuffix(source, name.trimmed())), error);
}

std::optional<Move> move(const QString &path, const QString &folder, QString *error)
{
    QString problem;
    if (!error)
        error = &problem;
    const QString source = cleaned(path), target = cleaned(folder);
    if (target == source || target.startsWith(source + QLatin1Char('/'))) {
        *error = tr("“%1” can’t be moved into itself.").arg(QFileInfo(source).fileName());
        return std::nullopt;
    }
    return moveTo(source, inFolder(target, QFileInfo(source).fileName()), error);
}

QString createDocument(const QString &folder, QString *error)
{
    for (;;) {
        QFile file(freePath(folder, tr("Untitled"), QStringLiteral("md")));
        if (file.open(QIODevice::WriteOnly | QIODevice::NewOnly))
            return file.fileName();
        // Another program may have been faster.
        if (present(file.fileName()))
            continue;
        if (error)
            *error = file.errorString();
        return {};
    }
}

QString createFolder(const QString &folder, QString *error)
{
    const QString path = freePath(folder, tr("New Folder"), {});
    if (QDir(folder).mkdir(QFileInfo(path).fileName()))
        return path;
    if (error)
        *error = tr("The folder “%1” couldn't be created.").arg(QFileInfo(path).fileName());
    return {};
}

QString duplicate(const QString &path, QString *error)
{
    QString problem;
    const QString source = cleaned(path);
    const QString target = freePath(folderOf(source), tr("%1 copy").arg(stemOf(source)), QFileInfo(source).suffix());
    return copyTo(source, target, error ? error : &problem) ? target : QString();
}

QStringList importDocuments(const QStringList &paths, const QString &folder, QString *error)
{
    QString problem;
    QStringList imported;
    for (const QString &path : paths) {
        if (!isDocument(path) || !QFileInfo(path).isFile())
            continue;
        const QString source = cleaned(path);
        const QString target = freePath(cleaned(folder), stemOf(source), QFileInfo(source).suffix());
        if (!copyTo(source, target, error ? error : &problem))
            break;
        imported << target;
    }
    return imported;
}

bool isMediaFolderOf(const QString &folder, const QString &document)
{
    return std::any_of(std::begin(kMediaEndings), std::end(kMediaEndings), [&](const QString &ending) {
        return cleaned(folder) == inFolder(folderOf(document), stemOf(document) + ending);
    });
}

bool restoreMedia(const QString &folder, const QString &expected, bool move, QString *error)
{
    const QString from = cleaned(folder), to = cleaned(expected);
    if (to.startsWith(from + QLatin1Char('/'))) {
        *error = tr("“%1” contains the document itself. Choose the folder that holds only its images.").arg(QFileInfo(from).fileName());
        return false;
    }
    if (present(to)) {
        *error = takenMessage(to);
        return false;
    }
    if (move && moveItem(from, to, error))
        return true;
    error->clear();
    // Another disk, or a copy: nothing half done is left behind.
    if (!copyItem(from, to, error)) {
        QDir(to).removeRecursively();
        return false;
    }
    return !move || QDir(from).removeRecursively();
}

bool trash(const QString &path, QString *error)
{
    const QString source = cleaned(path);
    QStringList items{source};
    if (!QFileInfo(source).isDir())
        items += mediaFoldersOf(source);
    // Qt makes the trash, but not the folder it goes in.
    QDir().mkpath(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation));
    for (const QString &item : std::as_const(items)) {
        QFile file(item);
        if (file.moveToTrash())
            continue;
        if (error)
            *error = tr("“%1” couldn't be moved to the trash.").arg(QFileInfo(item).fileName())
                + QLatin1Char('\n') + file.errorString();
        return false;
    }
    return true;
}

void followMove(const Move &move, const QSet<QString> &open)
{
    if (!move.changesPlace())
        return;
    const auto newPath = [&move](const QString &path) { return move.newPath(path); };
    storage::MetadataStore().relocate(newPath);
    storage::RecoveryStore().relocate(newPath, [&](const QString &markdown) {
        return applied(markdown, linkEdits(markdown, {move.from, move.to, move.mediaFolders}));
    }, move.modified);
    const ai::SessionStore sessions;
    for (const QString &identity : sessions.identities()) {
        const auto record = sessions.identityRecord(identity);
        if (!record || !record->saved || open.contains(record->lastKnownPath))
            continue;
        if (const auto path = newPath(record->lastKnownPath)) {
            const QString target = storage::identity::key(*path, {});
            ai::SessionState state;
            if (sessions.migrate(identity, target, &state))
                sessions.touch(target, *path);
        }
    }
}

// ------------------------------------------------------------------- links

QString relativePath(const QString &folder, const QString &target)
{
    return QDir(folder).relativeFilePath(target);
}

namespace {

// Which characters belong to code, which shows addresses rather than using
// them. Indentation counts from the text of the list item it is in.
std::vector<bool> codeIn(const QString &text)
{
    static const QRegularExpression item(QStringLiteral("^([-+*]|\\d{1,9}[.)])( +|$)"));
    std::vector<bool> code(size_t(text.size()));
    std::vector<bool> breaks(size_t(text.size())); // where a paragraph can't go on
    const auto mark = [](std::vector<bool> &flags, qsizetype from, qsizetype to) {
        std::fill(flags.begin() + from, flags.begin() + to, true);
    };
    struct Fence
    {
        QChar character;
        qsizetype count = 0;
    } fence;
    QList<qsizetype> items; // where the text of each open list item starts
    qsizetype quotes = 0;
    bool afterBlank = true;
    for (qsizetype start = 0; start < text.size();) {
        const qsizetype newline = text.indexOf(QLatin1Char('\n'), start);
        const qsizetype end = newline < 0 ? text.size() : newline + 1;
        QStringView line = QStringView(text).sliced(start, end - start);
        while (!line.isEmpty() && (line.back() == QLatin1Char('\n') || line.back() == QLatin1Char('\r')))
            line.chop(1);
        // Takes the indentation off and gives its width.
        const auto indentation = [&line] {
            qsizetype at = 0, width = 0;
            for (; at < line.size() && (line[at] == QLatin1Char(' ') || line[at] == QLatin1Char('\t')); ++at)
                width += line[at] == QLatin1Char(' ') ? 1 : 4 - width % 4;
            line = line.sliced(at);
            return width;
        };
        qsizetype spaces = indentation(), depth = 0;
        while (spaces <= 3 && line.startsWith(QLatin1Char('>'))) {
            line = line.sliced(line.startsWith(QLatin1String("> ")) ? 2 : 1);
            spaces = indentation();
            ++depth;
        }
        if (depth != quotes) {
            items.clear();
            fence = {};
            quotes = depth;
        }
        const bool blank = line.isEmpty();
        while (!blank && fence.count == 0 && !items.isEmpty() && spaces < items.last())
            items.removeLast();
        const qsizetype base = items.isEmpty() ? 0 : items.last();
        QStringView content = line;
        const auto run = [&content](QChar character) {
            qsizetype count = 0;
            while (count < content.size() && content[count] == character)
                ++count;
            return count;
        };
        if (fence.count > 0) {
            mark(code, start, end);
            if (spaces - base <= 3 && run(fence.character) >= fence.count
                && content.sliced(run(fence.character)).trimmed().isEmpty())
                fence = {};
        } else if (!blank && spaces - base >= 4 && afterBlank) {
            mark(code, start, end);
        } else {
            qsizetype column = spaces;
            for (auto match = item.matchView(content); match.hasMatch() && column - base <= 3;
                 match = item.matchView(content)) {
                const qsizetype gap = match.capturedLength(2);
                const qsizetype width = match.capturedLength(1) + (gap == 0 || gap > 4 ? 1 : gap);
                column += width;
                items << column;
                content = content.sliced(std::min(width, content.size()));
                mark(breaks, start, start + 1);
                if (gap > 4)
                    break;
            }
            for (const QChar character : {QLatin1Char('`'), QLatin1Char('~')})
                if (const qsizetype count = run(character);
                    count >= 3 && (character == QLatin1Char('~') || !content.sliced(count).contains(character))) {
                    fence = {character, count};
                    mark(code, start, end);
                }
        }
        if (blank)
            mark(breaks, start, end);
        afterBlank = blank || code[size_t(start)];
        start = end;
    }

    for (qsizetype at = 0; at < text.size();) {
        if (text[at] == QLatin1Char('\\')) {
            at += 2;
            continue;
        }
        if (text[at] != QLatin1Char('`') || code[size_t(at)]) {
            ++at;
            continue;
        }
        const qsizetype start = at;
        while (at < text.size() && text[at] == QLatin1Char('`'))
            ++at;
        for (qsizetype close = at; close < text.size() && !code[size_t(close)] && !breaks[size_t(close)];) {
            if (text[close] != QLatin1Char('`')) {
                ++close;
                continue;
            }
            const qsizetype run = close;
            while (close < text.size() && text[close] == QLatin1Char('`'))
                ++close;
            if (close - run == at - start) {
                mark(code, start, close);
                at = close;
                break;
            }
        }
    }
    return code;
}

struct Span
{
    qsizetype at = 0;
    qsizetype length = 0;
};

// The address in what an inline link's parentheses hold, or in what follows a
// definition's colon: without angle brackets and title.
std::optional<Span> addressIn(const QString &text, qsizetype at, qsizetype length)
{
    static const QRegularExpression title(
        QStringLiteral("\\s+(\"[^\"]*\"|'[^']*'|\\([^)]*\\))\\s*$"));
    while (length > 0 && text[at].isSpace()) {
        ++at;
        --length;
    }
    QStringView body = QStringView(text).sliced(at, length);
    if (body.startsWith(QLatin1Char('<'))) {
        const qsizetype close = body.indexOf(QLatin1Char('>'));
        return close < 0 ? std::nullopt : std::optional(Span{at + 1, close - 1});
    }
    if (const auto match = title.matchView(body); match.hasMatch())
        body = body.first(match.capturedStart());
    body = body.trimmed();
    return body.isEmpty() ? std::nullopt : std::optional(Span{at, body.size()});
}

QList<Span> addressesIn(const QString &text)
{
    static const QRegularExpression definition(
        QStringLiteral("^(?:[ >]*)\\[(?!\\^)[^\\]\\n]+\\]:[ \\t]*(\\S.*)$"), QRegularExpression::MultilineOption);
    QList<Span> spans;
    for (auto match = definition.globalMatch(text); match.hasNext();) {
        const auto found = match.next();
        if (const auto span = addressIn(text, found.capturedStart(1), found.capturedLength(1)))
            spans << *span;
    }
    // Brackets that are still open, on this line.
    QList<qsizetype> open;
    for (qsizetype at = 0; at < text.size(); ++at) {
        const QChar c = text[at];
        if (c == QLatin1Char('\\'))
            ++at;
        else if (c == QLatin1Char('\n'))
            open.clear();
        else if (c == QLatin1Char('['))
            open << at;
        else if (c == QLatin1Char(']') && !open.isEmpty()) {
            open.removeLast();
            if (at + 1 >= text.size() || text[at + 1] != QLatin1Char('('))
                continue;
            const qsizetype start = at + 2;
            int depth = 1;
            bool angle = false;
            qsizetype end = start;
            for (; end < text.size() && text[end] != QLatin1Char('\n'); ++end) {
                const QChar inside = text[end];
                if (inside == QLatin1Char('\\'))
                    ++end;
                else if (inside == QLatin1Char('<'))
                    angle = true;
                else if (inside == QLatin1Char('>'))
                    angle = false;
                else if (!angle && inside == QLatin1Char('('))
                    ++depth;
                else if (!angle && inside == QLatin1Char(')') && --depth == 0)
                    break;
            }
            if (depth != 0)
                continue;
            if (const auto span = addressIn(text, start, end - start))
                spans << *span;
            at = end;
        }
    }
    std::sort(spans.begin(), spans.end(), [](const Span &a, const Span &b) { return a.at < b.at; });
    return spans;
}

} // namespace

std::optional<QString> relocatedAddress(const QString &address, const Relocation &relocation)
{
    static const QRegularExpression scheme(QStringLiteral("^[\\w+.-]+:"),
                                           QRegularExpression::UseUnicodePropertiesOption);
    if (relocation.from == relocation.to || address.isEmpty() || address.startsWith(QLatin1Char('#'))
        || address.startsWith(QLatin1Char('/')) || scheme.match(address).hasMatch())
        return std::nullopt;
    const qsizetype tail = address.indexOf(QRegularExpression(QStringLiteral("[#?]")));
    const QString base = tail < 0 ? address : address.first(tail);
    const QString suffix = tail < 0 ? QString() : address.sliced(tail);
    if (base.isEmpty())
        return std::nullopt;

    const QString oldFolder = folderOf(relocation.from), newFolder = folderOf(relocation.to);
    const auto resolved = [&oldFolder](const QString &path) {
        return QDir::cleanPath(QDir(oldFolder).filePath(QUrl::fromPercentEncoding(path.toUtf8())));
    };
    const QString target = resolved(base);
    const QStringList parts = base.split(QLatin1Char('/'));
    for (qsizetype i = 0; i + 1 < parts.size(); ++i) {
        const QString name = QUrl::fromPercentEncoding(parts[i].toUtf8());
        const QString folder = QDir(oldFolder).filePath(name);
        if (!relocation.mediaFolders.contains(name) || !target.startsWith(folder + QLatin1Char('/'))
            || resolved(parts.first(i + 1).join(QLatin1Char('/'))) != folder)
            continue;
        const QString oldStem = stemOf(relocation.from), newStem = stemOf(relocation.to);
        QStringList renamed = parts;
        if (oldStem != newStem)
            renamed[i] = media::encodedAddress(newStem + name.mid(oldStem.size()));
        // From another folder, it is next to the document again.
        if (oldFolder != newFolder && i > 0)
            renamed = (parts.first() == QLatin1String(".") ? QStringList{QStringLiteral(".")} : QStringList())
                + renamed.sliced(i);
        const QString changed = renamed.join(QLatin1Char('/')) + suffix;
        return changed == address ? std::nullopt : std::optional(changed);
    }
    if (!relocation.rebase)
        return std::nullopt;

    // What isn't there may not be an address at all.
    const bool toItself = target == relocation.from;
    const bool there = relocation.exists ? relocation.exists(target) : QFileInfo::exists(target);
    if (!toItself && (oldFolder == newFolder || !there))
        return std::nullopt;
    return media::encodedAddress(relativePath(newFolder, toItself ? relocation.to : target)) + suffix;
}

QList<LinkEdit> linkEdits(const QString &markdown, const Relocation &relocation)
{
    if (relocation.from == relocation.to || (!relocation.rebase && relocation.mediaFolders.isEmpty()))
        return {};
    const std::vector<bool> code = codeIn(markdown);
    QList<LinkEdit> edits;
    qsizetype done = 0;
    for (const Span &span : addressesIn(markdown)) {
        if (span.length == 0 || span.at < done || code[size_t(span.at)])
            continue;
        if (const auto changed = relocatedAddress(markdown.sliced(span.at, span.length), relocation))
            edits << LinkEdit{span.at, span.length, *changed};
        done = span.at + span.length;
    }
    return edits;
}

QString applied(const QString &markdown, const QList<LinkEdit> &edits)
{
    QString text;
    qsizetype from = 0;
    for (const LinkEdit &edit : edits) {
        text += QStringView(markdown).sliced(from, edit.at - from);
        text += edit.text;
        from = edit.at + edit.length;
    }
    return text + QStringView(markdown).sliced(from);
}

} // namespace files
