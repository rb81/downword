#pragma once

#include <QList>
#include <QRectF>
#include <QString>

class QTextDocument;

namespace md {

// One painted decoration, in document coordinates and pixels.
struct SurfaceRun
{
    enum Kind { Quote, Code, Divider, Checkbox };

    Kind kind = Quote;
    int key = 0;          // quote: id of its q: path token; code: BlockRawId
    int depth = 0;        // quote nesting depth, 1-based; 0 otherwise
    bool checked = false; // checkbox only
    QRectF band;          // the box, rule or checkbox itself
    QRectF bar;           // quote only: accent bar
    QString label;        // code only: info string, or "Metadata" for frontmatter
    QRectF labelRect;     // code only
};

// Every quote, code, divider and checkbox decoration of a rendered document,
// outermost first: one quote run per quote, however deeply nested.
QList<SurfaceRun> computeSurfaces(const QTextDocument &doc);

} // namespace md
