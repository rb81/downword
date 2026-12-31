#pragma once

#include "Model.h"

#include <QHash>
#include <QList>
#include <QString>

#include <optional>

class QTextDocument;

// Document navigation queries, ported from macOS DocumentNavigation.swift.
// The outline walks the rendered document's blocks (headings carry their
// level in the BlockKind/BlockLevel format properties); search matches are
// literal string matches over the rendered text, block by block, so table
// cell text is included the way macOS's flat text storage includes it.
namespace md {

struct OutlineItem
{
    int id = 0;         // heading block position; the row identity
    QString title;      // rendered heading text, trimmed
    int level = 1;      // 1-6
    int headingPos = 0; // document position of the heading block
    int sectionEnd = 0; // position where this section ends (next heading of
                        // equal or higher level, or the document end)
    int parentId = -1;  // id of the closest preceding shallower heading
    bool isUntitled = false;
    bool isNested = false; // inside a list, quote or table
};

struct SearchOptions
{
    bool caseSensitive = false;
    bool wholeWords = false;
};

struct SearchMatch
{
    int pos = 0;
    int length = 0;
    QString excerpt; // the containing block's text, trimmed
};

// Headings in document order, including headings inside lists, quotes and
// table cells (the frame walk visits every block in document order).
QList<OutlineItem> outline(const QTextDocument *doc);

// The section above or below that `id` could change places with, or -1.
int siblingSection(const QList<OutlineItem> &items, int id, bool above);
// `doc` with a section and the one above or below it in each other's place.
// Sections are counted by their headings, those in lists and quotes aside;
// `heading` is then where the moved one ended up.
std::optional<Document> withSectionMoved(Document doc, int &heading, bool up);

// All literal matches of `query` in the rendered text, in document order.
QList<SearchMatch> matches(const QTextDocument *doc, const QString &query,
                           const SearchOptions &options = {});

// Match ranges within a plain string (used to highlight excerpts).
// Ranges are [pos, pos+length) pairs.
QList<QPair<int, int>> matchRanges(const QString &text, const QString &query,
                                   const SearchOptions &options = {});

// The names links use for sections, as GitHub makes them: “Part Two” is
// “part-two”, and a second one “part-two-1”. `seen` counts repeats.
QString slug(const QString &title, QHash<QString, int> &seen);
// Where the section `anchor` names starts, or -1.
int sectionPosition(const QTextDocument *doc, const QString &anchor);
// Whether `tableOfContents` would find anything.
bool hasContents(const QTextDocument *doc);
// A numbered list of links to the document's first and second level headings.
std::optional<Document> tableOfContents(const QTextDocument *doc);

} // namespace md
