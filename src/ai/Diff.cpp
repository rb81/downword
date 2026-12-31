#include "Diff.h"

#include <QStringList>

#include <vector>

namespace ai {

QList<DiffLine> diffLines(const QString &before, const QString &after)
{
    // Nothing has no lines, not one blank line.
    const QStringList a = before.isEmpty() ? QStringList() : before.split(QLatin1Char('\n'));
    const QStringList b = after.isEmpty() ? QStringList() : after.split(QLatin1Char('\n'));
    QList<DiffLine> result;

    // Shared ends need no table, which keeps small edits to long documents cheap.
    qsizetype head = 0;
    while (head < a.size() && head < b.size() && a[head] == b[head])
        ++head;
    qsizetype tail = 0;
    while (tail < a.size() - head && tail < b.size() - head
           && a[a.size() - 1 - tail] == b[b.size() - 1 - tail])
        ++tail;
    const qsizetype rows = a.size() - head - tail;
    const qsizetype columns = b.size() - head - tail;

    const auto context = [&](qsizetype i, qsizetype j) {
        result.append({DiffLine::Context, int(i + 1), int(j + 1), a[i]});
    };
    const auto remove = [&](qsizetype i) {
        result.append({DiffLine::Deletion, int(i + 1), 0, a[i]});
    };
    const auto insert = [&](qsizetype j) {
        result.append({DiffLine::Insertion, 0, int(j + 1), b[j]});
    };

    for (qsizetype i = 0; i < head; ++i)
        context(i, i);
    if (rows * columns > 1'000'000) {
        for (qsizetype i = 0; i < rows; ++i)
            remove(head + i);
        for (qsizetype j = 0; j < columns; ++j)
            insert(head + j);
    } else {
        const qsizetype stride = columns + 1;
        std::vector<int> table((rows + 1) * stride, 0);
        for (qsizetype i = rows - 1; i >= 0; --i)
            for (qsizetype j = columns - 1; j >= 0; --j)
                table[i * stride + j] = a[head + i] == b[head + j]
                    ? table[(i + 1) * stride + j + 1] + 1
                    : qMax(table[(i + 1) * stride + j], table[i * stride + j + 1]);
        qsizetype i = 0, j = 0;
        while (i < rows || j < columns) {
            if (i < rows && j < columns && a[head + i] == b[head + j]) {
                context(head + i, head + j);
                ++i;
                ++j;
            } else if (j < columns
                       && (i == rows || table[i * stride + j + 1] >= table[(i + 1) * stride + j])) {
                insert(head + j++);
            } else {
                remove(head + i++);
            }
        }
    }
    for (qsizetype k = tail; k > 0; --k)
        context(a.size() - k, b.size() - k);
    return result;
}

} // namespace ai
