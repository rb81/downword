#pragma once

#include "markdown/DocumentRenderer.h"

#include <QPointer>
#include <QString>
#include <QList>
#include <QPair>
#include <QTextTable>

#include <functional>
#include <optional>

class QMimeData;
class QTextEdit;
class QTextCursor;
class QTextDocument;

// A rectangular cell selection (macOS tableCellSelection): the anchor and
// head cells of a rectangle in one table. Owned by the editor widget
// (DocumentTab), which grows it with Shift+arrows and paints the highlight;
// the commands that operate on selections take it optionally so plain
// QTextEdit callers (tests) are unaffected.
namespace Editing {
struct TableCellRect {
    QPointer<QTextTable> table;
    int anchorRow = -1, anchorCol = -1;
    int headRow = -1, headCol = -1;

    bool placed() const { return !table.isNull() && anchorRow >= 0; }
    // macOS selectedTableCellRanges: nil unless the rect spans >1 cell.
    bool multiCell() const
    {
        return placed() && (anchorRow != headRow || anchorCol != headCol);
    }
    void clear()
    {
        table = nullptr;
        anchorRow = anchorCol = headRow = headCol = -1;
    }
};
} // namespace Editing

// Applies editing commands to the rendered QTextDocument, setting the
// format properties that documentToModel reads back into Markdown.
//
// The renderer stores Markdown syntax as format properties (InlineTokens
// for inline wrappers, BlockKind/BlockLevel for block types). Editing
// commands mutate these properties alongside the visual format so the
// reverse mapping reconstructs correct Markdown on save.
namespace Editing {

// Inline formatting tokens (must match DocumentRenderer.cpp token strings).
namespace Token {
extern const QString strong;   // "strong:*"
extern const QString emphasis; // "em:*"
extern const QString strike;   // "strike"
extern const QString code;     // "code"
extern const QString underline; // "underline"
extern const QString highlight; // "highlight"
} // namespace Token

// Apply a formatting command from the ribbon or keyboard shortcut.
// Commands: bold, italic, underline, strike, highlight, code, link,
//           heading:0..6, list-bullet, list-numbered, list-task,
//           quote, codeblock, divider, table, undo, redo.
// When `rect` spans multiple cells, inline commands apply to every cell of
// the rect and block commands are refused (macOS over a cell rectangle).
void applyCommand(QTextEdit *editor, const QString &command,
                  const TableCellRect *rect = nullptr);

void clearHighlight(QTextCharFormat &format, const QTextDocument *document);

// Wraps one user action: when it ends, the blocks it touched are restored to
// their rendered form (see md::conformRange), within the same undo step. Don't wrap undo or redo.
class ConformScope
{
public:
    explicit ConformScope(QTextEdit *editor);
    ~ConformScope();

private:
    Q_DISABLE_COPY(ConformScope)
    QPointer<QTextEdit> m_editor;
    QPointer<QTextDocument> m_document;
    QMetaObject::Connection m_connection;
    int m_revision = 0;
    int m_from = -1;
    int m_to = -1;
};

// Removes a selection that spans several blocks. The merged block takes the
// format of the block the selection started in, or of the block it ended in
// when it started at the very beginning. Returns false for selections inside
// one block or touching a table.
bool deleteBlockSpan(QTextEdit *editor);

// Enter without a selection, outside tables. In text it splits the block: a
// list continues with a new item, a heading with body text. At the start of an
// item, quote or heading it opens a line above. On an empty line it steps out
// of one thing at a time: heading style, nested item, list, quote; for code,
// on the second blank line at its end. Returns false for a plain split.
bool handleEnterKey(QTextEdit *editor);

// Up at the top or Down at the bottom of a document that starts or ends with
// a table, code block or divider: opens a body line there.
bool openLineAtEdge(QTextEdit *editor, bool above);

// Markers and line breaks are fragments the serializer does not read as text.
// Text typed next to one must not inherit its format, or it would be lost on
// save.
void clearMarkerTypingFormat(QTextEdit *editor);

// Ctrl+Enter: starts a body paragraph after the code block, quote or list
// holding the caret, or after the table when the caret is in its last cell.
// Returns false when the caret is in none of these.
bool exitContainer(QTextEdit *editor);

// Toggle an inline wrapper token on the current selection.
// If the selection already has the token throughout, it is removed;
// otherwise it is added. Visual format is updated to match.
// With a multi-cell `rect`, the toggle applies to every cell of the rect;
// bold is refused (beep) when the rect reaches into the header row.
void toggleInline(QTextEdit *editor, const QString &token,
                  const TableCellRect *rect = nullptr);

// Set the paragraph style (heading level 0-6, 0 = body text).
void setHeadingLevel(QTextEdit *editor, int level);

// Toggle a code block on the selected blocks.
void toggleCodeBlock(QTextEdit *editor);

// Toggle a blockquote on the selected blocks.
void toggleQuote(QTextEdit *editor);

// Toggle a list (bullet, numbered, or task) on the selected blocks.
void toggleList(QTextEdit *editor, const QString &type);

// Handle Tab/Shift-Tab as list indent/outdent. Returns true when the key
// was consumed (the cursor is in a list context), false to let the default
// behavior run. Indent nests the item under its previous sibling; outdent
// moves it into the outer list after its parent item. Numbered lists are
// renumbered and everything round-trips byte-exact.
bool handleListTabKey(QTextEdit *editor, bool shift);

// Re-pads and renumbers the markers of the lists a block path belongs to.
void renumberList(QTextDocument *doc, const QStringList &path);

// Checks or unchecks the task item that holds the block.
void toggleTask(QTextDocument *doc, const QTextBlock &block);

// Handle Backspace at a block boundary: block joins with the survivor's
// style winning, list item outdent/exit from the marker zone, code and
// quote run exits, divider deletion, and caret stepping over tables.
// Returns true when the key was consumed, false for default behavior.
bool handleBoundaryBackspace(QTextEdit *editor);

// Handle forward Delete at a block boundary (block joins, divider
// deletion, empty-block removal, table caret stepping). Returns true when
// the key was consumed, false for default behavior.
bool handleBoundaryForwardDelete(QTextEdit *editor);

// Show a URL dialog and apply a link token to the selection.
void insertLink(QTextEdit *editor);

// Insert a divider (---) at the cursor, porting macOS insertDivider:
// consumes a blank line, steps past paragraph breaks, splits paragraphs,
// and leaves the cursor after the divider with clean body typing format.
// Refused inside tables. One undo step; round-trips byte-exact.
void insertDivider(QTextEdit *editor);

// False inside a table, with a table in the selection, and when nothing may be
// edited.
bool acceptsBlocks(const QTextEdit *editor);

// Inserts a numbered list of links to the first and second level headings.
// Nothing keeps it up to date afterwards. False when there are none.
bool insertTableOfContents(QTextEdit *editor);

// Images at the caret, each in a paragraph of its own, as one step. False when
// the caret doesn't accept blocks.
bool insertImages(QTextEdit *editor, const QList<md::ImageReference> &images);
// `changed` gives an address its new form, or nothing to keep it.
void changeLinks(QTextDocument *document,
                 const std::function<std::optional<QString>(const QString &)> &changed);

void changeImage(QTextEdit *editor, int position, const md::ImageReference &image);
// Takes the paragraph along when nothing else is in it.
void removeImage(QTextEdit *editor, int position);

// Insert a rows x cols table at the cursor (macOS insertTable). Cell
// blocks carry the current block's path so tables inserted inside
// quotes/lists round-trip into them; the header row is bold like the
// renderer's. The cursor lands in the first cell. Refused inside tables.
void insertTable(QTextEdit *editor, int rows, int cols);

// Show the Insert Table dialog (macOS StudioRibbon table form: rows
// 2-20, columns 2-10, defaults 3x3) and insert on accept.
void insertTableWithDialog(QTextEdit *editor);

// --- Table editing (macOS MARK: Table Manipulation, TableStructure) ---

// The table containing `pos`, with the containing cell in `row`/`col`
// (either may be null). Null when the position is not inside a table cell.
QTextTable *tableAtPosition(const QTextDocument *doc, int pos, int *row = nullptr,
                            int *col = nullptr);

// Same for the editor's current caret position.
QTextTable *tableAtCursor(const QTextEdit *editor, int *row = nullptr, int *col = nullptr);

// Tab/Shift-Tab cell navigation (macOS handleTableTab/handleTableShiftTab):
// Tab moves the caret to the next cell in row-major order and appends a row
// when the caret is in the last cell; Shift-Tab moves to the previous cell
// and is a consumed no-op on the first cell. Returns false outside a table.
bool handleTableTabKey(QTextEdit *editor, bool shift);

// Structural vertical caret movement (macOS moveVerticallyAcrossTableRow):
// on a cell's first (Up) or last (Down) wrapped line the caret jumps to the
// same column of the previous/next row, keeping the horizontal goal across
// repeated presses; intra-cell lines, the table's top/bottom edge, and
// positions outside tables return false so the default geometric movement
// runs. `goalX`/`hasGoalX` carry the horizontal anchor (document-layout x)
// between calls; the caller clears hasGoalX on any other caret movement.
bool handleTableVerticalMove(QTextEdit *editor, bool up, qreal &goalX, bool &hasGoalX);

// Enter inside a table cell (macOS insertNewline's table branch): refused
// with a beep everywhere except at the very start of the first cell, where
// it inserts a body line above the table. Returns false outside a table.
bool handleTableEnterKey(QTextEdit *editor);

// Shift+Enter inside a table cell inserts a Markdown hard break (macOS
// insertLineBreak's table branch): a line separator character that round-
// trips as <br> in tables. One undo step; the caret lands after the break
// and subsequent typing keeps the ambient format. Returns false outside a
// table.
bool handleTableHardBreakKey(QTextEdit *editor);

// Table structure commands. Each is one undo step, returns false outside a
// table, and round-trips byte-exact. Adds insert empty cells (a new column
// takes no alignment, matching macOS); deletes refuse to remove the last
// row/column; moves beep at the table edges; sort orders the body rows by
// the caret's column (header fixed, empty keys last, stable) and records
// nothing when the rows are already sorted.
bool addTableRowAbove(QTextEdit *editor);
bool addTableRowBelow(QTextEdit *editor);
bool addTableColumnLeft(QTextEdit *editor);
bool addTableColumnRight(QTextEdit *editor);
bool deleteTableRow(QTextEdit *editor);
bool deleteTableColumn(QTextEdit *editor);
bool moveTableRowUp(QTextEdit *editor);
bool moveTableRowDown(QTextEdit *editor);
bool moveTableColumnLeft(QTextEdit *editor);
bool moveTableColumnRight(QTextEdit *editor);
bool sortTableByCurrentColumn(QTextEdit *editor, bool ascending);
bool deleteTable(QTextEdit *editor);

// --- Rectangular cell selection (macOS tableCellSelection) ---

// Cells of the rect as (row, col) pairs, row-major, normalized to
// top-left..bottom-right and clamped to the table. Empty when not placed.
QList<QPair<int, int>> tableCellRectCells(const TableCellRect &rect);

// Empties every cell of the rect (cell terminators are kept, so cells never
// merge) and collapses the caret into the top-left cell — macOS
// clearSelectedTableCells. One undo step. Returns false when the rect spans
// no cells.
bool clearTableCellRect(QTextEdit *editor, const TableCellRect &rect);

// Check whether the current selection uniformly has an inline token.
bool hasInlineToken(const QTextCursor &cursor, const QString &token);

// Clipboard behaviors, porting macOS writeSelection / cut / pasteContents:
// the clipboard carries Markdown source, so structure survives copy and
// paste the way the file on disk does.
//
// Copy writes the selection's Markdown to the clipboard (text/plain plus
// text/markdown). Whole paragraphs keep their block structure; a partially
// selected paragraph contributes inline content only (Word's rule), with
// list markers stripped. A selection inside one table cell copies the
// cell's inline content with leading block markers escaped. With a
// multi-cell `rect`, copies the rect as a GFM table plus TSV (macOS
// tableCellSelectionPayload). Returns false when there is nothing to copy.
bool handleCopyKey(QTextEdit *editor, const TableCellRect *rect = nullptr);
// What copying the selection gives; the caller owns it. Null without one.
QMimeData *copyData(const QTextEdit *editor, const TableCellRect *rect = nullptr);

// Cut = copy + the normalized selection delete (macOS cut calls copy then
// deleteSelectedText), one undo step. With a multi-cell `rect`, copies the
// rect payload and empties its cells. Returns false without a selection.
bool handleCutKey(QTextEdit *editor, const TableCellRect *rect = nullptr);

// Paste: clipboard Markdown (text/markdown, or plain text that looks like
// Markdown per md::looksLikeMarkdown) is parsed and inserted with its
// structure — block formats and inline tokens travel. A single inline block
// merges into the current paragraph; into an empty paragraph it adopts the
// block's format (heading/list metadata travels). Multi-block fragments
// insert as whole blocks. Anything else falls through to the default paste.
// One undo step. Returns false to run the default behavior.
bool handlePasteKey(QTextEdit *editor);
bool pasteData(QTextEdit *editor, const QMimeData *mime);

} // namespace Editing
