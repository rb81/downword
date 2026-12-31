#pragma once

#include <QString>

struct DocumentStatistics
{
    int words = 0;
    int characters = 0;

    // At 200 words a minute, and at least one.
    int readingMinutes() const { return qMax(1, (words + 199) / 200); }

    // What stands for an image or another object isn't text.
    static DocumentStatistics of(const QString &text)
    {
        DocumentStatistics found;
        bool inWord = false;
        for (const QChar c : text) {
            if (c == QChar::ObjectReplacementCharacter)
                continue;
            ++found.characters;
            const bool letter = !c.isSpace();
            found.words += letter && !inWord;
            inWord = letter;
        }
        return found;
    }

    bool operator==(const DocumentStatistics &) const = default;
};
