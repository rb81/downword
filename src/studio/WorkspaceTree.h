#pragma once

#include <QBasicTimer>
#include <QHash>
#include <QPersistentModelIndex>
#include <QSet>
#include <QTreeView>

#include <optional>

class QFileSystemModel;
class QLineEdit;
class QTimer;

// The workspace's folder tree. Each row is painted here as a whole, one wash
// from edge to edge with the arrow, icon and name on it: the style would
// paint the indentation separately, in its own selection color.
class WorkspaceTree : public QTreeView
{
    Q_OBJECT
public:
    explicit WorkspaceTree(QFileSystemModel *model, QWidget *parent = nullptr);

    // The open document keeps the selected look wherever the focus is.
    void setOpenDocument(const QString &path);
    void setEditedDocuments(const QSet<QString> &paths);
    void applyHiddenFiles();
    bool showsAnything() const; // in the workspace folder itself

    // Selects it, opening the folders above it.
    void reveal(const QString &path);
    // A field over the name. The extension of a document isn't selected.
    void beginRename(const QString &path);
    bool isRenaming() const { return m_editor; }

    // The painted parts of a row, in viewport coordinates. A document has no
    // arrow, but its icon and name line up with those of its sibling folders.
    struct RowParts
    {
        QRect wash, arrow, icon, text, dot;
    };
    RowParts partsOf(const QModelIndex &index) const;

signals:
    void openRequested(const QString &path);    // to stay open
    void previewRequested(const QString &path); // while looking around
    void renameRequested(const QString &path, const QString &name);
    void trashRequested(const QString &path);
    void moveRequested(const QStringList &paths, const QString &folder);
    void importRequested(const QStringList &paths, const QString &folder);
    // `path` is empty below the rows.
    void menuRequested(const QString &path, const QPoint &at);
    void contentChanged(); // entries came, went, or are shown differently

protected:
    void rowsInserted(const QModelIndex &parent, int start, int end) override;
    void drawRow(QPainter *painter, const QStyleOptionViewItem &option,
                 const QModelIndex &index) const override;
    void drawBranches(QPainter *, const QRect &, const QModelIndex &) const override {}
    bool viewportEvent(QEvent *event) override;
    void scrollContentsBy(int dx, int dy) override;
    void doItemsLayout() override;
    void resizeEvent(QResizeEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void startDrag(Qt::DropActions actions) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;
    void timerEvent(QTimerEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    struct Drop
    {
        QStringList paths;
        QString folder;
        bool isMove = false;
    };
    RowParts partsOf(const QModelIndex &index, const QRect &row) const;
    void hideRows(const QModelIndex &parent, int start, int end);
    void refreshHiddenSoon();
    void setHovered(const QModelIndex &index);
    bool hasDraft(const QString &path) const;
    std::optional<Drop> dropFor(const QDropEvent *event) const;
    void endDrop();
    void placeEditor();
    void checkName();
    void finishRename(bool commit, bool mayStay);

    QFileSystemModel *m_files;
    QString m_openPath;
    QSet<QString> m_edited;
    mutable QHash<QString, bool> m_drafts;
    QPersistentModelIndex m_hovered;
    QPersistentModelIndex m_menuRow;
    QString m_dropFolder;
    QPoint m_dragAt;
    QBasicTimer m_dragScroll;
    QTimer *m_preview;
    QTimer *m_hiding;
    QLineEdit *m_editor = nullptr;
    QString m_renaming;
};
