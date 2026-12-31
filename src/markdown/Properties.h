#pragma once

#include <QTextFormat>
#include <QStringList>

// Property IDs for document structure the text itself cannot carry (list and
// quote nesting, delimiter choices, fences, group identity). Single source of
// truth: the renderer writes them, and the reverse mapping, the editing
// behaviors and the surface painter all read them. BlockPath is authoritative
// for tree structure (documentToModel rebuilds the tree from path tokens
// alone); BlockGroupId/BlockGroupKind serve editing.
namespace md {

enum Prop {
    BlockKind = QTextFormat::UserProperty + 1,
    BlockLevel,
    BlockSetext,
    BlockFence,
    BlockInfo,
    BlockPath,
    BlockRawId,
    BlockRawText,
    BlockAlign,
    BlockGroupId,   // blocks sharing a list/quote group
    BlockGroupKind, // 0 none, 1 tight list, 2 loose list, 3 quote
    BlockMarkerKind,// 0 none, 1 bullet, 2 numbered, 3 task
    BlockOpened,    // an empty block above a table that shows as a line
    InlineTokens = QTextFormat::UserProperty + 100,
    InlinePrefix,
    StyleOverlay, // on layout formats only, never in the document
};

enum GroupKind { GroupNone = 0, GroupListTight = 1, GroupListLoose = 2, GroupQuote = 3 };
enum MarkerKind { MarkerNone = 0, MarkerBullet = 1, MarkerNumbered = 2, MarkerTask = 3 };

// Quote nesting depth of a block path (count of q: tokens); `key` receives
// the innermost quote id, 0 when the path has no quote tokens. Path tokens
// are the authoritative structure — documentToModel rebuilds the tree from
// them alone — so quote run membership derives from here.
inline int quoteDepthOfPath(const QStringList &path, int *key)
{
    int depth = 0;
    *key = 0;
    for (const QString &tok : path) {
        if (tok.startsWith(QLatin1String("q:"))) {
            ++depth;
            *key = tok.mid(2).toInt();
        }
    }
    return depth;
}

} // namespace md
