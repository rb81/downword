#pragma once

#include <QList>
#include <QString>

namespace ai {

struct DiffLine
{
    enum Kind { Context, Insertion, Deletion };
    Kind kind;
    int oldLine; // one-based; 0 when the line isn't on that side
    int newLine;
    QString text;
};

// Longest-common-subsequence line diff. Very large pairs are shown as a full
// deletion followed by a full insertion instead.
QList<DiffLine> diffLines(const QString &before, const QString &after);

} // namespace ai
