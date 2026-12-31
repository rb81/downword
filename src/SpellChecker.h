#pragma once

#include <QHash>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringConverter>
#include <QStringList>

#include <memory>
#include <vector>

class QTextBlock;

// Checks words with the system's Hunspell library and the dictionaries for
// the languages the desktop uses. Both are looked up when first needed; the
// app works without them, and problem() says what is missing.
class SpellChecker : public QObject
{
    Q_OBJECT

public:
    struct Word
    {
        int start = 0; // in the block
        int length = 0;
        bool operator==(const Word &) const = default;
    };

    static SpellChecker *instance();
    ~SpellChecker() override;

    // Looks for the library and dictionaries again.
    void reload();
    // For tests: where to look, in place of the system's places.
    void setSources(const QString &library, const QStringList &folders, const QStringList &languages);

    bool isReady();
    QString problem(); // empty when ready

    QList<Word> misspelled(const QTextBlock &block);
    bool isCorrect(const QString &word);
    QStringList suggestions(const QString &word, int most = 5);

    // Until the app quits.
    void ignore(const QString &word);
    // For good, in the user's own word list.
    void learn(const QString &word);
    void unlearn(const QString &word);
    bool isLearned(const QString &word);

signals:
    void changed(); // words may be right or wrong that weren't before

private:
    struct Library;
    struct Dictionary;

    SpellChecker();
    void load();
    void saveLearned() const;
    bool isInKnownScript(const QString &word) const;

    bool m_loaded = false;
    QString m_problem;
    QString m_libraryPath;
    QStringList m_folders, m_languages;
    std::unique_ptr<Library> m_library;
    std::vector<std::unique_ptr<Dictionary>> m_dictionaries;
    QHash<QString, bool> m_known; // checked before
    QSet<QString> m_ignored, m_learned;
};
