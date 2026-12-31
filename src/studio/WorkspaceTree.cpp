#include "WorkspaceTree.h"

#include "AppPreferences.h"
#include "FileOperations.h"
#include "WorkspaceIndex.h"
#include "storage/Storage.h"

#include "studio/StudioIcons.h"
#include "studio/StudioTheme.h"

#include <QContextMenuEvent>
#include <QCursor>
#include <QDateTime>
#include <QDir>
#include <QDrag>
#include <QFileSystemModel>
#include <QLineEdit>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QToolTip>

using namespace Studio;

namespace {

constexpr int glyph = Metrics::compactIcon;
constexpr int dotSize = 6;
constexpr int previewDelayMs = 250; // so holding an arrow key opens only the last
constexpr int dragScrollMargin = 28;

class RowHeight : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override
    {
        return {0, Metrics::fieldHeight};
    }
};

} // namespace

WorkspaceTree::WorkspaceTree(QFileSystemModel *model, QWidget *parent)
    : QTreeView(parent), m_files(model)
{
    setModel(model);
    for (int column = 1; column < model->columnCount(); ++column)
        hideColumn(column);
    setHeaderHidden(true);
    setEditTriggers(NoEditTriggers);
    setExpandsOnDoubleClick(false);
    setUniformRowHeights(true);
    setIndentation(Metrics::treeIndent);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollMode(ScrollPerPixel);
    setItemDelegate(new RowHeight(this));
    setMouseTracking(true);
    setStyleSheet(QStringLiteral("QTreeView { background: transparent; border: none; outline: none; }"));
    setAccessibleName(tr("Workspace"));
    setDragEnabled(true);
    setAcceptDrops(true);

    m_preview = new QTimer(this);
    m_preview->setSingleShot(true);
    m_preview->setInterval(previewDelayMs);
    connect(m_preview, &QTimer::timeout, this, [this] {
        if (currentIndex().isValid() && !m_files->isDir(currentIndex()))
            emit previewRequested(m_files->filePath(currentIndex()));
    });
    m_hiding = new QTimer(this);
    m_hiding->setSingleShot(true);
    m_hiding->setInterval(0);
    connect(m_hiding, &QTimer::timeout, this, &WorkspaceTree::applyHiddenFiles);
    // A media folder is hidden for as long as its document is beside it.
    connect(model, &QAbstractItemModel::rowsRemoved, this, &WorkspaceTree::refreshHiddenSoon);
    connect(model, &QFileSystemModel::fileRenamed, this, &WorkspaceTree::refreshHiddenSoon);
    connect(model, &QFileSystemModel::directoryLoaded, this, &WorkspaceTree::contentChanged);
}

void WorkspaceTree::applyHiddenFiles()
{
    QList<QModelIndex> folders{QModelIndex()};
    while (!folders.isEmpty()) {
        const QModelIndex folder = folders.takeLast();
        const int rows = m_files->rowCount(folder);
        if (rows == 0)
            continue;
        hideRows(folder, 0, rows - 1);
        for (int row = 0; row < rows; ++row)
            folders << m_files->index(row, 0, folder);
    }
    emit contentChanged();
}

void WorkspaceTree::refreshHiddenSoon() { m_hiding->start(); }

bool WorkspaceTree::showsAnything() const
{
    for (int row = 0; row < m_files->rowCount(rootIndex()); ++row)
        if (!isRowHidden(row, rootIndex()))
            return true;
    return false;
}

void WorkspaceTree::rowsInserted(const QModelIndex &parent, int start, int end)
{
    QTreeView::rowsInserted(parent, start, end);
    hideRows(parent, start, end);
    refreshHiddenSoon();
}

void WorkspaceTree::hideRows(const QModelIndex &parent, int start, int end)
{
    // The workspace itself, and what leads to it, may be hidden.
    const QString root = m_files->rootPath();
    for (int row = start; row <= end; ++row) {
        const QModelIndex index = m_files->index(row, 0, parent);
        const QString path = m_files->filePath(index);
        const bool leadsToRoot = root == path || root.startsWith(path + QLatin1Char('/'));
        setRowHidden(row, parent, !leadsToRoot && !workspace::isListed(QFileInfo(path), AppPreferences::aiFoldersInWorkspace.isOn()));
    }
}

void WorkspaceTree::setOpenDocument(const QString &path)
{
    if (m_openPath == path)
        return;
    m_openPath = path;
    if (!m_editor)
        reveal(path);
    viewport()->update();
}

void WorkspaceTree::reveal(const QString &path)
{
    const QString root = m_files->filePath(rootIndex());
    if (!rootIndex().isValid() || !path.startsWith(root + QLatin1Char('/')))
        return;
    const QModelIndex index = m_files->index(path);
    if (!index.isValid())
        return;
    setCurrentIndex(index); // opens the folders above it
    scrollTo(index);
}

void WorkspaceTree::setEditedDocuments(const QSet<QString> &paths)
{
    m_drafts.clear(); // saving and recovering use them up
    m_edited = paths;
    viewport()->update();
}

// Work that was never saved is waiting for the document to be opened.
bool WorkspaceTree::hasDraft(const QString &path) const
{
    const auto known = m_drafts.constFind(path);
    if (known != m_drafts.cend())
        return *known;
    const QFileInfo draft(storage::RecoveryStore().draftPath(path, {}));
    return *m_drafts.insert(path, draft.isFile() && draft.lastModified() > QFileInfo(path).lastModified());
}

WorkspaceTree::RowParts WorkspaceTree::partsOf(const QModelIndex &index) const
{
    return partsOf(index, visualRect(index));
}

WorkspaceTree::RowParts WorkspaceTree::partsOf(const QModelIndex &index, const QRect &row) const
{
    int depth = 0;
    for (QModelIndex up = index.parent(); up.isValid() && up != rootIndex(); up = up.parent())
        ++depth;
    const auto square = [&row](int x) {
        return QRect(x, row.top() + (row.height() - glyph) / 2, glyph, glyph);
    };
    RowParts parts;
    parts.wash = QRect(Metrics::paneGutter, row.top() + 1,
                       viewport()->width() - 2 * Metrics::paneGutter, row.height() - 2);
    // The arrow's strokes, not its box, stand on the pane's text edge.
    parts.arrow = square(parts.wash.left() + Spacing::detail + depth * indentation());
    parts.icon = square(parts.arrow.right() + 1 + Spacing::detail);
    const int text = parts.icon.right() + 1 + Spacing::control;
    parts.dot = QRect(parts.wash.right() + 1 - Spacing::control - dotSize, row.center().y() - dotSize / 2 + 1, dotSize, dotSize);
    parts.text = QRect(text, row.top(), parts.wash.right() + 1 - Spacing::control - text, row.height());
    return parts;
}

void WorkspaceTree::drawRow(QPainter *painter, const QStyleOptionViewItem &option,
                            const QModelIndex &index) const
{
    const Palette p = currentPalette();
    const RowParts parts = partsOf(index, option.rect);
    const bool folder = m_files->isDir(index);
    const QString path = m_files->filePath(index);
    const bool open = !folder && path == m_openPath;
    const bool current = (hasFocus() && index == currentIndex()) || index == m_menuRow;
    const bool edited = m_edited.contains(path);
    const bool marked = !folder && (edited || (!open && hasDraft(path)));

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    if (open || current || index == m_hovered) {
        painter->setPen(Qt::NoPen);
        painter->setBrush(open ? p.selected : p.hover);
        painter->drawRoundedRect(parts.wash, Metrics::rowRadius, Metrics::rowRadius);
    }
    if (folder && path == m_dropFolder) {
        painter->setPen(p.accent);
        painter->setBrush(p.accentSoft);
        painter->drawRoundedRect(QRectF(parts.wash).adjusted(0.5, 0.5, -0.5, -0.5), Metrics::rowRadius, Metrics::rowRadius);
    }
    // A line down from the arrow of each folder this is in.
    painter->setPen(p.line);
    int step = 1;
    for (QModelIndex up = index.parent(); up.isValid() && up != rootIndex(); up = up.parent(), ++step) {
        const qreal x = parts.arrow.center().x() - step * indentation() + 0.5;
        painter->drawLine(QPointF(x, option.rect.top()), QPointF(x, option.rect.bottom() + 1));
    }
    if (marked) {
        painter->setPen(Qt::NoPen);
        painter->setBrush(edited ? p.accent : p.warning);
        painter->drawEllipse(parts.dot);
    }
    if (folder) {
        painter->save();
        painter->translate(QRectF(parts.arrow).center());
        if (!isExpanded(index))
            painter->rotate(-90);
        Studio::paintIcon(*painter, QPointF(-glyph / 2.0, -glyph / 2.0), QStringLiteral("chevron"), p.secondary, glyph);
        painter->restore();
    }
    Studio::paintIcon(*painter, parts.icon.topLeft(), folder ? QStringLiteral("folder") : QStringLiteral("page"),
                      open ? p.accent : p.secondary, glyph);
    painter->setFont(font());
    painter->setPen(p.ink);
    QRect text = parts.text;
    if (marked)
        text.setRight(parts.dot.left() - Spacing::control);
    if (path != m_renaming)
        painter->drawText(text, Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine,
                          fontMetrics().elidedText(index.data().toString(), Qt::ElideMiddle, text.width()));
    painter->restore();
}

void WorkspaceTree::setHovered(const QModelIndex &index)
{
    if (m_hovered == index)
        return;
    m_hovered = index;
    viewport()->update();
}

bool WorkspaceTree::viewportEvent(QEvent *event)
{
    if (event->type() == QEvent::MouseMove)
        setHovered(indexAt(static_cast<QMouseEvent *>(event)->position().toPoint()));
    else if (event->type() == QEvent::Leave)
        setHovered({});
    else if (event->type() == QEvent::ToolTip) {
        const auto *help = static_cast<QHelpEvent *>(event);
        const QModelIndex index = indexAt(help->pos());
        const QString path = index.isValid() ? m_files->filePath(index) : QString();
        QString text = path;
        if (m_edited.contains(path))
            text += QLatin1Char('\n') + tr("Has unsaved changes");
        else if (index.isValid() && !m_files->isDir(index) && path != m_openPath && hasDraft(path))
            text += QLatin1Char('\n') + tr("Has an unsaved recovery draft");
        QToolTip::showText(help->globalPos(), text, viewport(), index.isValid() ? visualRect(index) : QRect());
        return true;
    }
    return QTreeView::viewportEvent(event);
}

void WorkspaceTree::scrollContentsBy(int dx, int dy)
{
    QTreeView::scrollContentsBy(dx, dy);
    if (m_hovered.isValid())
        setHovered(indexAt(viewport()->mapFromGlobal(QCursor::pos())));
    placeEditor();
}

void WorkspaceTree::doItemsLayout()
{
    QTreeView::doItemsLayout();
    placeEditor();
}

void WorkspaceTree::resizeEvent(QResizeEvent *event)
{
    QTreeView::resizeEvent(event);
    placeEditor();
}

void WorkspaceTree::paintEvent(QPaintEvent *event)
{
    QTreeView::paintEvent(event);
    if (m_dropFolder.isEmpty() || m_dropFolder != m_files->filePath(rootIndex()))
        return;
    const Palette p = currentPalette();
    QPainter painter(viewport());
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(p.accent);
    painter.drawRoundedRect(QRectF(viewport()->rect()).adjusted(Metrics::paneGutter / 2 + 0.5, 0.5, -Metrics::paneGutter / 2 - 0.5, -Metrics::paneGutter / 2),
                            Metrics::cardRadius, Metrics::cardRadius);
}

// ------------------------------------------------------------------ keyboard

void WorkspaceTree::keyPressEvent(QKeyEvent *event)
{
    const QModelIndex before = currentIndex();
    const QString path = before.isValid() ? m_files->filePath(before) : QString();
    switch (event->key()) {
    case Qt::Key_F2:
        if (!path.isEmpty())
            beginRename(path);
        return;
    case Qt::Key_Delete:
        if (!path.isEmpty())
            emit trashRequested(path);
        return;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        m_preview->stop();
        if (path.isEmpty())
            return;
        if (m_files->isDir(before))
            setExpanded(before, !isExpanded(before));
        else
            emit openRequested(path);
        return;
    }
    QTreeView::keyPressEvent(event);
    if (currentIndex() != before)
        m_preview->start();
}

// The whole row is one target. The base class would treat its own idea of
// where the arrow is differently from the rest.
void WorkspaceTree::mousePressEvent(QMouseEvent *event)
{
    m_preview->stop();
    QAbstractItemView::mousePressEvent(event);
}

void WorkspaceTree::mouseReleaseEvent(QMouseEvent *event)
{
    QAbstractItemView::mouseReleaseEvent(event);
}

void WorkspaceTree::mouseDoubleClickEvent(QMouseEvent *event)
{
    // Two quick clicks on a folder are two clicks. On a document, they keep it.
    QAbstractItemView::mousePressEvent(event);
    const QModelIndex index = indexAt(event->position().toPoint());
    if (event->button() == Qt::LeftButton && index.isValid() && !m_files->isDir(index))
        emit openRequested(m_files->filePath(index));
}

void WorkspaceTree::contextMenuEvent(QContextMenuEvent *event)
{
    const bool byKey = event->reason() == QContextMenuEvent::Keyboard;
    const QModelIndex index = byKey ? currentIndex() : indexAt(viewport()->mapFromGlobal(event->globalPos()));
    m_menuRow = index;
    viewport()->update();
    emit menuRequested(index.isValid() ? m_files->filePath(index) : QString(),
                       byKey && index.isValid() ? viewport()->mapToGlobal(partsOf(index).text.bottomLeft()) : event->globalPos());
    m_menuRow = QPersistentModelIndex();
    viewport()->update();
}

// ------------------------------------------------------------ drag and drop

void WorkspaceTree::startDrag(Qt::DropActions)
{
    const QModelIndex index = currentIndex();
    if (!index.isValid() || m_editor)
        return;
    const QString path = m_files->filePath(index);
    auto *data = new QMimeData;
    data->setUrls({QUrl::fromLocalFile(path)});
    auto *drag = new QDrag(this);
    drag->setMimeData(data);
    const RowParts parts = partsOf(index);
    const int width = glyph + Spacing::control + fontMetrics().horizontalAdvance(m_files->fileName(index)) + 2 * Spacing::control;
    QPixmap picture(QSize(qMin(width, parts.wash.width()), parts.wash.height()) * devicePixelRatioF());
    picture.setDevicePixelRatio(devicePixelRatioF());
    picture.fill(Qt::transparent);
    {
        const Palette p = currentPalette();
        QPainter painter(&picture);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(p.lineStrong);
        painter.setBrush(p.page);
        const QRectF area(0.5, 0.5, qMin(width, parts.wash.width()) - 1, parts.wash.height() - 1);
        painter.drawRoundedRect(area, Metrics::rowRadius, Metrics::rowRadius);
        Studio::paintIcon(painter, QPointF(Spacing::control, (area.height() - glyph) / 2),
                          m_files->isDir(index) ? QStringLiteral("folder") : QStringLiteral("page"), p.secondary, glyph);
        painter.setFont(font());
        painter.setPen(p.ink);
        const QRectF text = area.adjusted(2 * Spacing::control + glyph, 0, -Spacing::control, 0);
        painter.drawText(text, Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine,
                         fontMetrics().elidedText(m_files->fileName(index), Qt::ElideMiddle, int(text.width()) + 1));
    }
    drag->setPixmap(picture);
    drag->setHotSpot({Spacing::control + glyph / 2, parts.wash.height() / 2});
    drag->exec(Qt::CopyAction | Qt::MoveAction, Qt::MoveAction);
    endDrop();
}

std::optional<WorkspaceTree::Drop> WorkspaceTree::dropFor(const QDropEvent *event) const
{
    if (!rootIndex().isValid() || !event->mimeData()->hasUrls())
        return std::nullopt;
    Drop drop;
    drop.isMove = event->source() == this;
    drop.folder = m_files->filePath(rootIndex());
    if (const QModelIndex index = indexAt(event->position().toPoint()); index.isValid())
        drop.folder = m_files->isDir(index) ? m_files->filePath(index) : m_files->fileInfo(index).absolutePath();
    for (const QUrl &url : event->mimeData()->urls()) {
        const QString path = QDir::cleanPath(url.toLocalFile());
        if (!url.isLocalFile() || (!drop.isMove && !files::isDocument(path)))
            continue;
        if (drop.isMove && (QFileInfo(path).absolutePath() == drop.folder || drop.folder == path
                            || drop.folder.startsWith(path + QLatin1Char('/'))))
            continue;
        drop.paths << path;
    }
    return drop.paths.isEmpty() ? std::nullopt : std::optional(drop);
}

void WorkspaceTree::dragEnterEvent(QDragEnterEvent *event)
{
    // Whether this place will do is up to each move.
    if (event->mimeData()->hasUrls())
        event->accept();
    else
        event->ignore();
}

void WorkspaceTree::dragMoveEvent(QDragMoveEvent *event)
{
    m_dragAt = event->position().toPoint();
    if (!m_dragScroll.isActive())
        m_dragScroll.start(30, this);
    const auto drop = dropFor(event);
    const QString folder = drop ? drop->folder : QString();
    if (folder != m_dropFolder) {
        m_dropFolder = folder;
        viewport()->update();
    }
    if (!drop) {
        event->ignore();
        return;
    }
    event->setDropAction(drop->isMove ? Qt::MoveAction : Qt::CopyAction);
    event->accept();
}

void WorkspaceTree::dragLeaveEvent(QDragLeaveEvent *) { endDrop(); }

void WorkspaceTree::dropEvent(QDropEvent *event)
{
    const auto drop = dropFor(event);
    endDrop();
    if (!drop) {
        event->ignore();
        return;
    }
    event->setDropAction(drop->isMove ? Qt::MoveAction : Qt::CopyAction);
    event->accept();
    // A question may follow, which mustn't hold up the drag.
    QMetaObject::invokeMethod(this, [this, drop] {
        if (drop->isMove)
            emit moveRequested(drop->paths, drop->folder);
        else
            emit importRequested(drop->paths, drop->folder);
    }, Qt::QueuedConnection);
}

void WorkspaceTree::endDrop()
{
    m_dragScroll.stop();
    m_dropFolder.clear();
    viewport()->update();
}

void WorkspaceTree::timerEvent(QTimerEvent *event)
{
    if (event->timerId() != m_dragScroll.timerId()) {
        QTreeView::timerEvent(event);
        return;
    }
    const int below = m_dragAt.y() - (viewport()->height() - dragScrollMargin);
    const int above = dragScrollMargin - m_dragAt.y();
    if (const int step = below > 0 ? below : above > 0 ? -above : 0)
        verticalScrollBar()->setValue(verticalScrollBar()->value() + step / 2);
}

// ------------------------------------------------------------------ renaming

void WorkspaceTree::beginRename(const QString &path)
{
    finishRename(true, false);
    m_preview->stop();
    reveal(path);
    const QModelIndex index = m_files->index(path);
    if (!index.isValid())
        return;
    m_renaming = path;
    m_editor = new QLineEdit(m_files->fileName(index), viewport());
    m_editor->setObjectName(QStringLiteral("treeRename"));
    m_editor->setAccessibleName(tr("Name"));
    m_editor->setFont(font());
    m_editor->installEventFilter(this);
    connect(m_editor, &QLineEdit::textChanged, this, &WorkspaceTree::checkName);
    checkName();
    placeEditor();
    m_editor->show();
    m_editor->setFocus();
    const QString suffix = QFileInfo(path).suffix();
    if (m_files->isDir(index) || suffix.isEmpty())
        m_editor->selectAll();
    else
        m_editor->setSelection(0, int(m_editor->text().size() - suffix.size() - 1));
    viewport()->update();
}

void WorkspaceTree::placeEditor()
{
    if (!m_editor)
        return;
    const QModelIndex index = m_files->index(m_renaming);
    const RowParts parts = partsOf(index);
    m_editor->setGeometry(QRect(parts.icon.right() + 1 + Spacing::detail, parts.wash.top() + 2,
                                parts.wash.right() - parts.icon.right() - Spacing::detail - 2, parts.wash.height() - 4));
}

void WorkspaceTree::checkName()
{
    const Palette p = currentPalette();
    const QString problem = m_editor->text() == QFileInfo(m_renaming).fileName()
        ? QString() : files::nameProblem(m_renaming, m_editor->text());
    m_editor->setToolTip(problem);
    m_editor->setAccessibleDescription(problem);
    m_editor->setStyleSheet(QStringLiteral("QLineEdit { background: %1; color: %2; border: 1px solid %3; border-radius: %4px; padding: 0 3px; }")
                                .arg(p.page.name(), p.ink.name(), (problem.isEmpty() ? p.accent : p.removed).name())
                                .arg(Metrics::controlRadius));
    if (problem.isEmpty())
        QToolTip::hideText();
    else if (m_editor->isVisible())
        QToolTip::showText(m_editor->mapToGlobal(QPoint(0, m_editor->height())), problem, m_editor);
}

// Return keeps the field open over a name that won't do; leaving it gives up.
void WorkspaceTree::finishRename(bool commit, bool mayStay)
{
    if (!m_editor)
        return;
    const QString path = m_renaming, name = m_editor->text().trimmed();
    if (commit && name != QFileInfo(path).fileName() && !files::nameProblem(path, name).isEmpty()) {
        if (mayStay)
            return;
        commit = false;
    }
    QToolTip::hideText();
    const bool hadFocus = m_editor->hasFocus();
    m_editor->removeEventFilter(this);
    m_editor->hide();
    m_editor->deleteLater();
    m_editor = nullptr;
    m_renaming.clear();
    if (hadFocus)
        setFocus();
    viewport()->update();
    if (commit && name != QFileInfo(path).fileName())
        emit renameRequested(path, name);
}

bool WorkspaceTree::eventFilter(QObject *watched, QEvent *event)
{
    if (!m_editor || watched != m_editor)
        return QTreeView::eventFilter(watched, event);
    if (event->type() == QEvent::ShortcutOverride) {
        const int key = static_cast<QKeyEvent *>(event)->key();
        if (key == Qt::Key_Escape || key == Qt::Key_Delete)
            event->accept(); // for the name
        return QTreeView::eventFilter(watched, event);
    }
    if (event->type() == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent *>(event)->key();
        if (key == Qt::Key_Escape || key == Qt::Key_Return || key == Qt::Key_Enter) {
            finishRename(key != Qt::Key_Escape, true);
            return true;
        }
    } else if (event->type() == QEvent::FocusOut
               && static_cast<QFocusEvent *>(event)->reason() != Qt::PopupFocusReason
               && static_cast<QFocusEvent *>(event)->reason() != Qt::ActiveWindowFocusReason) {
        QMetaObject::invokeMethod(this, [this, left = m_editor] {
            if (m_editor == left)
                finishRename(true, false);
        }, Qt::QueuedConnection);
    }
    return QTreeView::eventFilter(watched, event);
}
