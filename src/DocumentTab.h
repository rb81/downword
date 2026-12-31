#pragma once

#include "DocumentMetadata.h"
#include "Editing.h"
#include "FileOperations.h"
#include "markdown/DocumentRenderer.h"

#include <QString>
#include <QTextCursor>
#include <QTextEdit>
#include "SpellChecker.h"

#include <QUuid>

#include <functional>

class QContextMenuEvent;
class QKeyEvent;
class QPainter;
class QRectF;
class QTimer;
class QVariantAnimation;
class DocumentImages;
class QMenu;
class QTextBlock;

namespace media {
struct ImportedImage;
struct Migration;
struct Place;
}

namespace ai {
struct InitialContext;
}
namespace storage {
struct RecoveryDraft;
}

// One open document: a rich-text editing surface backed by a Markdown file.
// Loading renders the file through the Markdown engine; saving reads the edited
// document back into Markdown.
//
// keyPressEvent is overridden to implement word-processor editing behaviors:
// Enter continues lists and quotes, exits them on empty items, and resets
// headings to body text. Tab/Shift-Tab indent and outdent list items.
// Backspace/Delete at block boundaries join blocks with the survivor's style
// winning, outdent or exit list items from the marker zone, convert code and
// quote runs, delete dividers whole, and step the caret over tables.
//
// paintEvent is overridden to paint the document surfaces (quote bands with
// accent bars, code block surfaces) under the text, mirroring the macOS
// EditorLayoutManager.drawBackground decoration pass.
class DocumentTab : public QTextEdit
{
    Q_OBJECT
public:
    explicit DocumentTab(QWidget *parent = nullptr);
    ~DocumentTab() override;

    // Zoom scales the page like a viewer: fitted to the window width (the
    // default), or a fixed level between 50% and 300%.
    qreal zoom() const { return m_zoom; }
    bool fitsWidth() const { return m_fitWidth; }
    void setFitWidth();
    void setFixedZoom(qreal zoom);
    // Focus mode: the page fills the editor, without the canvas around it.
    void setFocusMode(bool active);
    void refreshTheme();
    // Fonts, page and direction. Restyles in place; never an edit.
    const DocumentPreferences &preferences() const { return m_preferences; }
    void setPreferences(const DocumentPreferences &preferences);
    // What was chosen for this document only. It is kept with its path, not in
    // the file.
    const DocumentMetadata &metadata() const { return m_metadata; }
    void setOwnPreferences(const DocumentPreferences &preferences);
    void clearOwnPreferences();
    void adoptDefaults(); // after the defaults changed
    void applyCaretWidth(); // the terminal cursor setting, in both views
    // Scrolls just enough to show the caret with a little room around it.
    void revealCaret();

    DocumentImages &images() const { return *m_images; }
    // Images on the web wait for permission, which lasts until the document is
    // closed unless a setting gives it.
    bool offersRemoteImages() const;
    void loadRemoteImages();
    void dismissRemoteImages();
    // Finds the document's images in or around `folder`. False when `url`
    // isn't there.
    bool useImageFolder(const QString &folder, const QString &url);

    // Files are copied into the document's media folder, or a staging folder
    // until an untitled document is saved. Each of these is one undo step.
    void insertImageFromFile();
    void insertImageFromUrl();
    void insertImage(const md::ImageReference &image);
    bool insertImageFiles(const QStringList &files);
    // `position` is that of the image's character.
    bool replaceImage(int position, const QString &file);
    // Shows a copy `percent` of the page wide; 0 for the original. A new copy
    // is written in the background, and dropped if the document changes.
    void resizeImage(int position, int percent);
    void removeImage(int position);
    void fillImageMenu(QMenu *menu, int position);

    // Words the page underlines; none while checking is off or in source.
    QList<SpellChecker::Word> misspelled(const QTextBlock &block) const;
    void applySpelling();
    // What can be done about the word at `position`; nothing when it is fine.
    void fillSpellingMenu(QMenu *menu, int position);
    // The staging folders this document needs while it is open.
    QSet<QString> stagingFolders() const;
    // Moves the sized copies that the saved file doesn't use to the trash.
    QStringList discardUnusedImageCopies(const std::function<bool(const QString &)> &discard = {}) const;

    QString filePath() const { return m_path; }
    QString title() const;
    bool isDirty() const { return document()->isModified(); }

    // True while the app applies edits the user didn't make (loading,
    // programmatic reformatting). Observers use this to avoid marking the
    // document dirty — the port of macOS isApplyingNonUserEdit.
    bool isApplyingNonUserEdit() const { return m_applyingNonUserEdit; }
    void setApplyingNonUserEdit(bool applying) { m_applyingNonUserEdit = applying; }

    // With a draft, its text replaces the file's, as unsaved work.
    bool load(const QString &path, QString *error, const storage::RecoveryDraft *draft = nullptr);
    // Continues an untitled document from its draft.
    void recover(const storage::RecoveryDraft &draft);
    // True when the file no longer holds what was last read or written here.
    bool changedOnDisk() const;
    // Keeps unsaved work safe until it is saved or discarded. Without unsaved
    // work, the draft goes.
    bool saveRecoveryDraft(QString *error = nullptr);
    void removeRecoveryDraft();
    // Untitled, with nothing written in it.
    bool isBlank() const;
    bool save(QString *error);
    // The Markdown that Save would write.
    QString markdown() const;
    bool saveAs(const QString &path, QString *error);
    // The file, or a folder it is in, was moved or renamed on disk. Unsaved
    // edits stay unsaved.
    void follow(const files::Move &move);

    // Source mode (macOS isSourceMode): the tab shows the raw Markdown
    // source in a plain-text document instead of the rendered document.
    // Toggling to source serializes the rendered document; toggling back
    // re-parses the source text. Save in source mode writes the text
    // exactly as typed. Session-only, per tab.
    bool isSourceMode() const { return m_sourceMode; }
    void toggleSourceMode();

    // The Markdown this document gives after `markdown` is written into it.
    QString canonicalMarkdown(const QString &markdown) const;

    // Names the document for the data kept about it. A tab that loads another
    // file holds another document.
    QUuid documentId() const { return m_documentId; }

    // What the assistant is shown first: the selection, or the object the
    // cursor is in.
    ai::InitialContext assistantContext(int maxCharacters) const;

    // The address of the link at `pos` in the viewport.
    QString linkAt(const QPoint &pos) const;
    // Swaps the section whose heading is at `position` with the one above or
    // below it.
    bool moveSection(int position, bool up);
    void insertLineBreak();
    // Goes to the section `anchor` names. False when there is none.
    bool goToAnchor(const QString &anchor);

    // While the assistant works, only it may edit.
    bool isLocked() const { return m_locked; }
    // Adds the writing commands to the context menu.
    void setAssistantAvailable(bool available) { m_assistantAvailable = available; }
    void setLocked(bool locked);
    // Every step applied until the edit is finished undoes as one. A rollback
    // leaves no trace of it.
    void beginLiveEdit();
    void applyLiveStep(const QString &markdown);
    void finishLiveEdit();
    void rollbackLiveEdit();
    bool hasLiveEdit() const { return m_liveEdit; }
    // Replaces the content as one undo step and flashes what changed.
    void replaceMarkdown(const QString &markdown);
    // Marks what differs from `before` until the next edit.
    void showChangesSince(const QString &before);
    void hideChanges();
    bool showsChanges() const { return m_showsChanges; }

    // Rebuilds the surface style from the current Studio palette. Call after
    // a theme or appearance change.
    void refreshSurfaceStyle();

    // The active rectangular cell selection, if any (grown with
    // Shift+arrows inside a table). Commands take it to operate over the
    // rect instead of the text selection.
    const Editing::TableCellRect &cellRect() const { return m_cellRect; }

    // Clears the active cell rectangle (after a cut over it) and repaints.
    void clearCellRect()
    {
        if (m_cellRect.placed()) {
            m_cellRect.clear();
            viewport()->update();
        }
    }

public slots:
    // Shadow the editor's own, which work on a locked document.
    void undo();
    void redo();

signals:
    void lockedChanged();
    // The look, or whether it is this document's own choice.
    void preferencesChanged();
    void changesHighlightChanged();
    // A writing command was picked for the selected text.
    void assistantRequested(const QString &instruction);
    void linkActivated(const QString &address);
    void titleChanged();
    // The rendered/source representation swapped (toggleSourceMode, or a
    // load that left source mode). Chrome re-points itself at the active
    // document on this signal.
    void modeChanged();
    // Forwarded from either document so observers (chrome, ribbon) never
    // bind to a specific QTextDocument across representation swaps.
    void modifiedStateChanged();
    void undoRedoAvailabilityChanged();
    void zoomChanged();
    // How many images are loading, blocked or failed.
    void imageStatusChanged();

protected:
    void wheelEvent(QWheelEvent *event) override;
    bool event(QEvent *event) override;
    bool viewportEvent(QEvent *event) override;
    void keyReleaseEvent(QKeyEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void inputMethodEvent(QInputMethodEvent *event) override;
    void insertFromMimeData(const QMimeData *source) override;
    bool canInsertFromMimeData(const QMimeData *source) const override;
    QMimeData *createMimeDataFromSelection() const override;
    void keyPressEvent(QKeyEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void changeEvent(QEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;

private:
    bool breakLine();
    bool handleTabKey(bool shift);
    void updatePageMargins();
    // The white sheet in viewport coordinates, on whole device pixels.
    void paintPage(QPainter &painter);
    // Reveals the caret once the current edit has been laid out.
    void revealCaretLater();
    void handleKeyPress(QKeyEvent *event);
    void applyTopGutter();
    void snapCaretOutOfMarker();
    bool toggleTaskAt(const QPoint &pos);
    bool isBlockEmpty(const QTextBlock &block) const;
    // Shift+arrow cell-rectangle growth (macOS extendTableCellSelection).
    // Returns true when the key was consumed.
    bool handleCellRectKey(int key);
    // Paints the active cell rectangle's highlight under the text.
    void paintCellRectHighlight(QPainter &painter, const QRectF &exposed);
    // Connects the tab-level forwarded signals to one of the tab's
    // documents (the rendered document, and the source document once
    // source mode is first entered).
    void watchDocument(QTextDocument *doc);

    void applyMarkdown(const QString &markdown, bool joinUndo);
    void install(const QString &path, const QString &markdown, const storage::RecoveryDraft *draft);
    void readMetadata();
    void metadataChanged();
    void applyImageSettings();
    void readImageReferences();
    void layOutImages();
    int imageAt(const QPoint &pos) const;
    bool onImageAction(int image, const QPoint &pos) const;
    void fixImage(int image);
    void selectImage(int image);
    void restoreMediaFolder(const QString &expected);
    void updatePointer(const QPoint &pos, Qt::KeyboardModifiers modifiers);
    std::optional<md::ImageReference> imageReference(int position) const;
    bool changeImage(int position, const md::ImageReference &image, int revision);
    void editImageDescription(int position);
    void editImageUrl(int position);
    void chooseImage(int position);
    QString chooseImageFile();
    QString resizableImage(int position) const;
    qreal imageSizeWidth(int percent) const;
    bool readyForImages();
    bool holdsImages(const QMimeData *data) const;
    bool insertImages(const QMimeData *data);
    // Where relative addresses in the document at `path` start.
    QString imageBase(const QString &path) const;
    std::optional<QString> writableImageBase(const QString &path);
    std::optional<media::Place> imagePlace(const QString &replacing = {});
    std::optional<media::ImportedImage> importImage(const QString &file, const QString &replacing = {});
    QSet<QString> imageAddresses() const;
    void changeImageAddresses(const QHash<QString, QString> &addresses);
    // Not undone on its own, and no reason to save.
    void changeAddresses(const files::Move &move);
    void noteMovedImages(const QHash<QString, QString> &addresses);
    std::optional<media::Migration> moveImagesTo(const QString &path, QString *base, QString *error);
    void flushMetadata();
    static QStringList blockSignatures(const QTextDocument *document);
    void addWritingCommands(QMenu *menu);
    void highlightChanges(const QStringList &before, bool fades);
    void revealChanges();
    void setHighlight(qreal strength);

    QString m_path;
    QUuid m_documentId = QUuid::createUuid();
    QByteArray m_fileDigest; // of the file as last read or written
    DocumentMetadata m_metadata;
    QTimer *m_metadataTimer; // zooming changes it many times a second
    struct Draft
    {
        QString path;
        QUuid documentId;
        const QTextDocument *document = nullptr;
        int revision = -1;
    };
    std::optional<Draft> m_draft; // on disk
    DocumentImages *m_images;
    QTimer *m_referencesTimer; // after typing
    bool m_remoteImagesAllowed = false; // for this document, until it is closed
    bool m_remoteImagesDismissed = false;
    int m_pressedImage = -1;
    QString m_pressedLink; // with Ctrl
    bool m_typing = false; // the caret is where text was just put in
    int m_typedRevision = 0;
    QString m_stagingFolder; // kept while open: undo can bring its files back
    QHash<QString, QString> m_movedImages; // old address to new
    bool m_locked = false;
    bool m_liveEdit = false;
    bool m_liveStepMade = false; // the open live edit has an undo step
    QList<QTextCursor> m_changes;
    bool m_showsChanges = false;
    bool m_assistantAvailable = false;
    QVariantAnimation *m_flash;
    bool m_applyingNonUserEdit = false;
    DocumentPreferences m_preferences = DocumentPreferences::defaults();
    md::RenderStyle m_surfaceStyle;
    // The two representations. The widget's document() is always the
    // active one; the inactive document keeps its own undo stack
    // (deviation from macOS's single continuous undo, noted in the plan).
    QTextDocument *m_renderedDoc = nullptr;
    QTextDocument *m_sourceDoc = nullptr;
    bool m_sourceMode = false;
    // Horizontal anchor for structural vertical caret movement inside
    // tables (macOS tableVerticalGoalX); cleared on any other caret move.
    qreal m_tableGoalX = 0;
    bool m_tableGoalXValid = false;
    int m_lastCaret = 0;
    bool m_revealQueued = false;
    bool m_restyling = false; // zoom or colors, which leave the view alone
    bool m_inTableVerticalMove = false;
    // Rectangular cell selection (macOS tableCellSelection); cleared on any
    // selection change that is not the rect's own caret placement.
    Editing::TableCellRect m_cellRect;
    bool m_selectingCellRect = false;

    // The layout measures against this device: the screen at zoom × its DPI,
    // which scales text, spacing and frames without touching the document.
    class ZoomDevice : public QPaintDevice
    {
    public:
        const QWidget *screen = nullptr;
        qreal scale = 1.0;
        QPaintEngine *paintEngine() const override { return nullptr; }

    protected:
        int metric(PaintDeviceMetric metric) const override;
    };
    void applyZoom(qreal zoom);
    ZoomDevice m_zoomDevice;
    qreal m_zoom = 1.0;
    bool m_fitWidth = true;
    bool m_refit = false; // fit even within the dead band
    bool m_focusMode = false;
};
