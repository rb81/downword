#include "SpellChecker.h"

#include "markdown/Properties.h"
#include "storage/Storage.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLibrary>
#include <QLocale>
#include <QStandardPaths>
#include <QTextBlock>
#include <QTextBoundaryFinder>

#include <algorithm>

namespace {

constexpr int kMostKnown = 50000;

QString wordListPath()
{
    return QDir(storage::root()).filePath(QStringLiteral("words.txt"));
}

QStringList systemFolders()
{
    QStringList folders = qEnvironmentVariable("DICPATH").split(QLatin1Char(':'), Qt::SkipEmptyParts);
    folders << QStandardPaths::locateAll(QStandardPaths::GenericDataLocation, QStringLiteral("hunspell"),
                                         QStandardPaths::LocateDirectory);
    folders << QStringLiteral("/usr/share/hunspell") << QStringLiteral("/usr/share/myspell")
            << QStringLiteral("/usr/share/myspell/dicts");
    folders.removeDuplicates();
    return folders;
}

// The files without their extension. A dictionary for another country will do
// when there is none for the user's.
QString findDictionary(const QStringList &folders, const QString &language)
{
    const auto complete = [](const QString &base) {
        return QFileInfo::exists(base + QStringLiteral(".aff")) && QFileInfo::exists(base + QStringLiteral(".dic"));
    };
    for (const QString &folder : folders)
        if (const QString base = QDir(folder).filePath(language); complete(base))
            return base;
    const QString general = language.section(QLatin1Char('_'), 0, 0);
    for (const QString &folder : folders)
        for (const QString &name : QDir(folder).entryList({general + QStringLiteral(".aff"),
                                                           general + QStringLiteral("_*.aff")}, QDir::Files, QDir::Name))
            if (const QString base = QDir(folder).filePath(name.chopped(4)); complete(base))
                return base;
    return {};
}

QChar::Script scriptOf(const QString &text)
{
    for (const QChar c : text)
        if (c.isLetter() && c.script() > QChar::Script_Common)
            return c.script();
    return QChar::Script_Unknown;
}

// Names, numbers, addresses and code aren't misspelled words.
bool isWorthChecking(const QString &word)
{
    bool letters = false, lower = false, mixed = false;
    for (qsizetype i = 0; i < word.size(); ++i) {
        const QChar c = word[i];
        if (c.isDigit() || c == QLatin1Char('.') || c == QLatin1Char('_') || c == QLatin1Char(':'))
            return false;
        mixed |= c.isUpper() && lower;
        lower |= c.isLower();
        letters |= c.isLetter();
    }
    const bool shouted = word.size() > 1 && word == word.toUpper() && word != word.toLower();
    return letters && !mixed && !shouted;
}

bool isAddress(QStringView text)
{
    for (qsizetype i = 1; i + 1 < text.size(); ++i) // example.com, notes.txt
        if (text[i] == QLatin1Char('.') && text[i - 1].isLetterOrNumber() && text[i + 1].isLetterOrNumber())
            return true;
    return text.contains(QLatin1String("://")) || text.contains(QLatin1Char('@')) || text.contains(QLatin1Char('\\'))
        || text.startsWith(QLatin1String("www.")) || text.startsWith(QLatin1Char('/'))
        || text.startsWith(QLatin1String("~/")) || text.startsWith(QLatin1Char('#'));
}

} // namespace

// Hunspell's C interface.
struct SpellChecker::Library
{
    using Create = void *(*)(const char *, const char *);
    using Destroy = void (*)(void *);
    using Spell = int (*)(void *, const char *);
    using Encoding = char *(*)(void *);
    using Suggest = int (*)(void *, char ***, const char *);
    using FreeList = void (*)(void *, char ***, int);

    QLibrary file;
    Create create = nullptr;
    Destroy destroy = nullptr;
    Spell spell = nullptr;
    Encoding encoding = nullptr;
    Suggest suggest = nullptr;
    FreeList freeList = nullptr;

    bool resolve()
    {
        create = reinterpret_cast<Create>(file.resolve("Hunspell_create"));
        destroy = reinterpret_cast<Destroy>(file.resolve("Hunspell_destroy"));
        spell = reinterpret_cast<Spell>(file.resolve("Hunspell_spell"));
        encoding = reinterpret_cast<Encoding>(file.resolve("Hunspell_get_dic_encoding"));
        suggest = reinterpret_cast<Suggest>(file.resolve("Hunspell_suggest"));
        freeList = reinterpret_cast<FreeList>(file.resolve("Hunspell_free_list"));
        return create && destroy && spell && encoding && suggest && freeList;
    }
};

struct SpellChecker::Dictionary
{
    const Library &library;
    void *handle;
    QChar::Script script;
    QStringEncoder encode;
    QStringDecoder decode;

    Dictionary(const Library &from, const QString &base, const QString &language)
        : library(from),
          handle(from.create(QFile::encodeName(base + QStringLiteral(".aff")).constData(),
                             QFile::encodeName(base + QStringLiteral(".dic")).constData())),
          script(scriptOf(QLocale(language).nativeLanguageName()))
    {
        if (!handle)
            return;
        QByteArray name = library.encoding(handle);
        name.replace("microsoft-cp", "windows-");
        if (name.startsWith("ISO8859"))
            name.insert(3, '-');
        encode = QStringEncoder(name.constData(), QStringConverter::Flag::Stateless);
        decode = QStringDecoder(name.constData(), QStringConverter::Flag::Stateless);
    }
    ~Dictionary()
    {
        if (handle)
            library.destroy(handle);
    }
    Q_DISABLE_COPY(Dictionary)

    bool isUsable() const { return handle && encode.isValid() && decode.isValid(); }

    bool accepts(const QString &word)
    {
        const QByteArray bytes = encode(word);
        return !encode.hasError() && library.spell(handle, bytes.constData());
    }

    QStringList suggest(const QString &word)
    {
        const QByteArray bytes = encode(word);
        if (encode.hasError())
            return {};
        char **list = nullptr;
        const int count = library.suggest(handle, &list, bytes.constData());
        QStringList words;
        for (int i = 0; i < count; ++i)
            words << QString(decode(QByteArrayView(list[i])));
        library.freeList(handle, &list, count);
        return words;
    }
};

SpellChecker::SpellChecker() = default;
SpellChecker::~SpellChecker() = default;

SpellChecker *SpellChecker::instance()
{
    static SpellChecker checker;
    return &checker;
}

void SpellChecker::setSources(const QString &library, const QStringList &folders, const QStringList &languages)
{
    m_libraryPath = library;
    m_folders = folders;
    m_languages = languages;
    m_ignored.clear();
    reload();
}

void SpellChecker::reload()
{
    m_loaded = false;
    emit changed();
}

void SpellChecker::load()
{
    if (m_loaded)
        return;
    m_loaded = true;
    m_problem.clear();
    m_known.clear();
    m_dictionaries.clear(); // before the library they call
    m_library = std::make_unique<Library>();

    m_learned.clear();
    if (QFile words(wordListPath()); words.open(QIODevice::ReadOnly))
        for (const QString &word : QString::fromUtf8(words.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts))
            m_learned << word;

    bool found = false;
    if (!m_libraryPath.isEmpty()) {
        m_library->file.setFileName(m_libraryPath);
        found = m_library->resolve();
    } else {
        for (const auto *name : {"hunspell-1.7", "hunspell-1.8", "hunspell-1.6", "hunspell"}) {
            m_library->file.setFileNameAndVersion(QLatin1String(name), 0);
            if ((found = m_library->resolve()))
                break;
            m_library->file.setFileName(QLatin1String(name));
            if ((found = m_library->resolve()))
                break;
        }
    }
    if (!found) {
        m_problem = tr("Spelling can't be checked because Hunspell isn't installed. Install the hunspell package and "
                       "a dictionary for your language, then turn this on again.");
        return;
    }

    QStringList languages = m_languages;
    if (languages.isEmpty()) {
        languages = QLocale::system().uiLanguages();
        languages.prepend(QLocale::system().name());
    }
    const QStringList folders = m_folders.isEmpty() ? systemFolders() : m_folders;
    QSet<QString> tried, used;
    for (QString language : std::as_const(languages)) {
        language.replace(QLatin1Char('-'), QLatin1Char('_'));
        if (language == QLatin1String("C"))
            language = QStringLiteral("en_US");
        // One dictionary a language: the first name is the most exact.
        const QString general = language.section(QLatin1Char('_'), 0, 0);
        if (tried.contains(general))
            continue;
        tried << general;
        const QString base = findDictionary(folders, language);
        if (base.isEmpty() || used.contains(base))
            continue;
        used << base;
        auto dictionary = std::make_unique<Dictionary>(*m_library, base, language);
        if (dictionary->isUsable())
            m_dictionaries.push_back(std::move(dictionary));
    }
    if (m_dictionaries.empty()) {
        QString first = languages.value(0);
        first = first == QLatin1String("C") ? QStringLiteral("en_US") : first.replace(QLatin1Char('-'), QLatin1Char('_'));
        m_problem = tr("Spelling can't be checked because there is no dictionary for %1. Install the Hunspell "
                       "dictionary for your language, then turn this on again.")
                        .arg(QLocale::languageToString(QLocale(first).language()));
    }
}

bool SpellChecker::isReady()
{
    load();
    return !m_dictionaries.empty();
}

QString SpellChecker::problem()
{
    load();
    return m_problem;
}

bool SpellChecker::isInKnownScript(const QString &word) const
{
    const QChar::Script script = scriptOf(word);
    return std::any_of(m_dictionaries.cbegin(), m_dictionaries.cend(),
                       [&](const auto &dictionary) { return dictionary->script == script; });
}

bool SpellChecker::isLearned(const QString &word)
{
    load();
    return m_learned.contains(word) || m_learned.contains(word.toLower());
}

bool SpellChecker::isCorrect(const QString &word)
{
    if (!isReady())
        return true;
    if (const auto known = m_known.constFind(word); known != m_known.cend())
        return *known;
    QString plain = word;
    plain.replace(QChar(0x2019), QLatin1Char('\''));
    plain.remove(QChar(0x00ad));
    plain = plain.normalized(QString::NormalizationForm_C);
    const auto accepts = [&](const QString &text) {
        return std::any_of(m_dictionaries.begin(), m_dictionaries.end(),
                           [&](auto &dictionary) { return dictionary->accepts(text); });
    };
    bool correct = !isWorthChecking(plain) || !isInKnownScript(plain) || m_ignored.contains(word) || isLearned(word)
        || accepts(plain);
    if (!correct && plain.endsWith(QLatin1String("'s"))) // a name someone taught us
        correct = isLearned(plain.chopped(2)) || m_ignored.contains(plain.chopped(2));
    if (m_known.size() >= kMostKnown)
        m_known.clear();
    m_known.insert(word, correct);
    return correct;
}

QList<SpellChecker::Word> SpellChecker::misspelled(const QTextBlock &block)
{
    if (!isReady())
        return {};
    // Code and what stands for something else don't take part.
    QString text = block.text();
    for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextFragment fragment = it.fragment();
        if (fragment.charFormat().property(md::InlineTokens).toStringList().contains(QLatin1String("code")))
            for (int i = 0; i < fragment.length(); ++i)
                text[fragment.position() - block.position() + i] = QLatin1Char('_');
    }
    QList<Word> words;
    QTextBoundaryFinder finder(QTextBoundaryFinder::Word, text);
    qsizetype chunkEnd = 0; // text between spaces, where addresses are told apart
    bool address = false;
    for (qsizetype from = 0; from >= 0 && from < text.size();) {
        const bool starts = finder.boundaryReasons() & QTextBoundaryFinder::StartOfItem;
        const qsizetype to = finder.toNextBoundary();
        if (to < 0)
            break;
        if (from >= chunkEnd && !text[from].isSpace()) {
            chunkEnd = from;
            while (chunkEnd < text.size() && !text[chunkEnd].isSpace())
                ++chunkEnd;
            address = isAddress(QStringView(text).sliced(from, chunkEnd - from));
        }
        if (starts && !address && !isCorrect(text.sliced(from, to - from)))
            words.append({int(from), int(to - from)});
        from = to;
    }
    return words;
}

QStringList SpellChecker::suggestions(const QString &word, int most)
{
    if (!isReady())
        return {};
    QString plain = word;
    plain.replace(QChar(0x2019), QLatin1Char('\''));
    QStringList words;
    for (const auto &dictionary : m_dictionaries)
        words << dictionary->suggest(plain);
    words.removeDuplicates();
    words = words.first(qMin(most, words.size()));
    if (word.contains(QChar(0x2019)))
        words.replaceInStrings(QStringLiteral("'"), QString(QChar(0x2019)));
    return words;
}

void SpellChecker::ignore(const QString &word)
{
    m_ignored << word;
    m_known.clear();
    emit changed();
}

void SpellChecker::learn(const QString &word)
{
    load();
    m_learned << word;
    m_known.clear();
    saveLearned();
    emit changed();
}

void SpellChecker::unlearn(const QString &word)
{
    load();
    m_learned.remove(word);
    m_learned.remove(word.toLower());
    m_known.clear();
    saveLearned();
    emit changed();
}

void SpellChecker::saveLearned() const
{
    QStringList words(m_learned.cbegin(), m_learned.cend());
    words.sort();
    storage::writeFile(wordListPath(), (words.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8());
}
