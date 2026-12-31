#pragma once

#include "Model.h"

namespace md {

// Parses a whole document. Frontmatter is only recognised at the very start.
Document parseDocument(const QString &source, bool allowFrontmatter = true);

// Parses inline content (a paragraph's text, a table cell, ...).
Inlines parseInlines(const QString &text);

// What a source line is part of, as the parser itself decided.
struct LineRole
{
    enum Kind { Other, Code, TableRow };
    Kind kind = Other;
    bool unterminated = false; // Code: the fence never closes
    int tableStart = -1;       // TableRow: the header's line index
    bool isHead = false;       // TableRow: the header or its separator
    int cells = 0;

    bool operator==(const LineRole &other) const = default;
};

// One role per line. A header and separator of different widths, which don't
// form a table, are still reported as rows so the mismatch can be pointed out.
QList<LineRole> lineRoles(const QStringList &lines);

// True when a line would open a raw HTML block.
bool startsHtmlBlock(const QString &line);

// Heuristic: does this plain text look like Markdown source? Port of the
// macOS markdownSyntaxPattern, used on paste to decide whether clipboard
// plain text is parsed as Markdown or inserted literally.
bool looksLikeMarkdown(const QString &text);

} // namespace md
