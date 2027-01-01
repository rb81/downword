#include "DocumentTab.h"
#include "DisplayPath.h"

#include "DocumentImages.h"
#include "Editing.h"
#include "MediaFiles.h"
#include "ai/Agent.h"
#include "ai/Diff.h"
#include "markdown/DocumentRenderer.h"
#include "markdown/Navigation.h"
#include "markdown/Parser.h"
#include "markdown/Properties.h"
#include "markdown/Serializer.h"
#include "markdown/DocumentLayout.h"
#include "storage/Storage.h"
#include "studio/StudioTheme.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>
#include <QClipboard>
#include <QPushButton>
#include <QToolTip>
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
#include <QAccessibilityHints>
#endif
#include <QApplication>
#include <QFontDatabase>
#include <QAbstractTextDocumentLayout>
#include <QContextMenuEvent>
#include <QKeyEvent>
#include <QKeySequence>
#include <QMenu>
#include <QStyle>
#include <QStyleHints>
#include <QPainter>
#include <QScopeGuard>
#include <QScopedValueRollback>
#include <QSaveFile>
#include <QScrollBar>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextFragment>
#include <QTextLayout>
#include <QTextLine>
#include <QTextTable>
#include <QTimer>
#include <QVariantAnimation>
#include <algorithm>
#include <cmath>
#include <optional>

// Property IDs and kind/group/marker values — derived from the shared
// definitions so the editing layer cannot drift from the renderer.
namespace {
constexpr int PropBlockKind = md::BlockKind;
constexpr int PropBlockLevel = md::BlockLevel;
constexpr int PropBlockPath = md::BlockPath;
constexpr int PropBlockGroupId = md::BlockGroupId;
constexpr int PropBlockGroupKind = md::BlockGroupKind;
constexpr int PropBlockMarkerKind = md::BlockMarkerKind;
constexpr int PropInlinePrefix = md::InlinePrefix;
constexpr int PropInlineTokens = md::InlineTokens;

constexpr int KindParagraph = int(md::Block::Paragraph);
constexpr int KindHeading = int(md::Block::Heading);
constexpr int KindCodeBlock = int(md::Block::CodeBlock);
constexpr int KindDivider = int(md::Block::Divider);

constexpr int GroupNone = md::GroupNone;
constexpr int GroupListTight = md::GroupListTight;
constexpr int GroupListLoose = md::GroupListLoose;
constexpr int GroupQuote = md::GroupQuote;

constexpr int MarkerNone = md::MarkerNone;
constexpr int MarkerBullet = md::MarkerBullet;
constexpr int MarkerNumbered = md::MarkerNumbered;
constexpr int MarkerTask = md::MarkerTask;
}

DocumentTab::DocumentTab(QWidget *parent) : QTextEdit(parent)
{
    setAcceptRichText(false);
    setFrameShape(QFrame::NoFrame);
    refreshSurfaceStyle();
    m_images = new DocumentImages(this);
    m_referencesTimer = new QTimer(this);
    m_referencesTimer->setSingleShot(true);
    m_referencesTimer->setInterval(300);
    connect(m_referencesTimer, &QTimer::timeout, this, &DocumentTab::readImageReferences);
    connect(m_images, &DocumentImages::sizesChanged, this, &DocumentTab::layOutImages);
    connect(m_images, &DocumentImages::picturesChanged, viewport(), qOverload<>(&QWidget::update));
    connect(m_images, &DocumentImages::statusChanged, this, &DocumentTab::imageStatusChanged);
    applyImageSettings();
    // Both representations are created up front, parented to a keeper
    // child rather than to the editor: QTextEdit owns its default
    // document and deletes any document parented to it when replaced
    // (probe-verified, .local/scratch/docswap_probe2.cpp), so the
    // documents must not be parented to the editor itself.
    auto *keeper = new QObject(this);
    m_renderedDoc = new QTextDocument(keeper);
    m_sourceDoc = new QTextDocument(keeper);
    m_sourceDoc->setDefaultFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    for (QTextDocument *doc : {m_renderedDoc, m_sourceDoc}) {
        // Page padding is layout, not an edit.
        doc->setUndoRedoEnabled(false);
        doc->setDocumentMargin(Studio::Metrics::pagePadding);
        doc->setUndoRedoEnabled(true);
        doc->setModified(false);
        auto *layout = md::DocumentLayout::install(doc, m_surfaceStyle);
        layout->setIncremental(true);
        layout->setPlain(doc == m_sourceDoc);
        layout->setImageSource(doc == m_renderedDoc ? m_images : nullptr);
        if (doc == m_renderedDoc)
            applySpelling();
    }
    applyCaretWidth();
    applyTopGutter();
    setDocument(m_renderedDoc);
    viewport()->setObjectName(QStringLiteral("page"));
    viewport()->setMouseTracking(true);
    m_metadataTimer = new QTimer(this);
    m_metadataTimer->setSingleShot(true);
    m_metadataTimer->setInterval(500);
    connect(m_metadataTimer, &QTimer::timeout, this, [this] {
        storage::MetadataStore().save(m_metadata.toJson(), m_path);
    });
    applyZoom(1.0);
    connect(verticalScrollBar(), &QScrollBar::rangeChanged, this,
            [this] { updatePageMargins(); });
    // Scrolling moves pixels on screen; the page's top edge is redrawn so it
    // stays on whole device pixels.
    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int value) {
        if (value <= 2 * Studio::Metrics::pageGutter + viewport()->height())
            viewport()->update();
    });
    connect(horizontalScrollBar(), &QScrollBar::valueChanged, viewport(), qOverload<>(&QWidget::update));
    watchDocument(m_renderedDoc);
    watchDocument(m_sourceDoc);
    connect(SpellChecker::instance(), &SpellChecker::changed, viewport(), qOverload<>(&QWidget::update));
    // Holds, then fades.
    m_flash = new QVariantAnimation(this);
    m_flash->setDuration(2100);
    m_flash->setStartValue(1.0);
    m_flash->setKeyValueAt(1500.0 / 2100, 1.0);
    m_flash->setEndValue(0.0);
    connect(m_flash, &QVariantAnimation::valueChanged, this,
            [this](const QVariant &value) { setHighlight(value.toReal()); });
    // Any caret movement other than our own structural moves clears the
    // horizontal goal and the cell rectangle (macOS clears
    // tableVerticalGoalX and tableCellSelection the same way).
    connect(this, &QTextEdit::cursorPositionChanged, this, [this]() {
        // The caret never rests where there is no line: it carries on in the
        // direction it was moving.
        QTextCursor caret = textCursor();
        const int from = std::exchange(m_lastCaret, caret.position());
        if (!m_sourceMode && !caret.hasSelection()
            && md::DocumentLayout::takesNoSpace(caret.block())) {
            const bool back = from > caret.position() && caret.position() > 0;
            caret.setPosition(caret.position() + (back ? -1 : 1));
            setTextCursor(caret);
            return;
        }
        if (!m_inTableVerticalMove)
            m_tableGoalXValid = false;
        const int revision = document()->revision();
        const bool typing = std::exchange(m_typedRevision, revision) != revision;
        if (std::exchange(m_typing, typing) && !typing)
            viewport()->update();
        if (!m_selectingCellRect && m_cellRect.placed()) {
            m_cellRect.clear();
            viewport()->update();
        }
    });
    connect(this, &QTextEdit::selectionChanged, this, [this]() {
        if (!m_selectingCellRect && m_cellRect.placed()) {
            m_cellRect.clear();
            viewport()->update();
        }
    });
}

DocumentTab::~DocumentTab()
{
    flushMetadata();
}

void DocumentTab::watchDocument(QTextDocument *doc)
{
    connect(doc, &QTextDocument::modificationChanged, this, [this](bool) {
        // Non-user edits (loading, programmatic reformatting) must not
        // mark the document dirty — macOS isApplyingNonUserEdit.
        if (!m_applyingNonUserEdit)
            emit titleChanged();
        emit modifiedStateChanged();
    });
    connect(doc, &QTextDocument::contentsChange, this, [this, doc](int, int removed, int added) {
        if ((removed || added) && !m_restyling) {
            if (!m_changes.isEmpty()) {
                // clear() temporarily unregisters its cursors while emitting this signal.
                QTimer::singleShot(0, this, [changes = m_changes] { Q_UNUSED(changes); });
            }
            hideChanges();
        }
        if ((removed || added) && doc == m_renderedDoc)
            m_referencesTimer->start();
        // Clicking a checkbox edits what is already in view.
        if ((removed || added) && doc == document() && !m_applyingNonUserEdit && !m_restyling
            && QApplication::mouseButtons() == Qt::NoButton)
            revealCaretLater();
    });
    connect(doc, &QTextDocument::undoAvailable, this,
            [this](bool) { emit undoRedoAvailabilityChanged(); });
    connect(doc, &QTextDocument::redoAvailable, this,
            [this](bool) { emit undoRedoAvailabilityChanged(); });
}

void DocumentTab::refreshSurfaceStyle()
{
    m_surfaceStyle = md::RenderStyle::system(m_preferences);
}

void DocumentTab::refreshTheme()
{
    const QScopedValueRollback restyling(m_restyling, true);
    refreshSurfaceStyle();
    if (m_renderedDoc) {
        m_renderedDoc->setDefaultFont(m_surfaceStyle.body);
        md::DocumentLayout::of(m_renderedDoc)->setStyle(m_surfaceStyle);
        md::restyleEmptyLines(m_renderedDoc, m_surfaceStyle);
        md::DocumentLayout::of(m_sourceDoc)->setStyle(m_surfaceStyle);
        applySpelling(); // its color
    }
    viewport()->update();
}

void DocumentTab::setPreferences(const DocumentPreferences &preferences)
{
    if (m_preferences == preferences)
        return;
    const bool resized = m_preferences.pageFormat != preferences.pageFormat;
    m_preferences = preferences;
    applyImageSettings();
    refreshTheme();
    if (resized) {
        m_refit = m_fitWidth;
        updatePageMargins();
    }
}

void DocumentTab::applyCaretWidth()
{
    const int width = AppPreferences::terminalCursor.isOn() ? 3 : 1;
    for (QTextDocument *doc : {m_renderedDoc, m_sourceDoc})
        doc->documentLayout()->setProperty("cursorWidth", width);
    viewport()->update();
}

bool DocumentTab::event(QEvent *event)
{
    const bool handled = QTextEdit::event(event);
    if (event->type() == QEvent::Resize || event->type() == QEvent::Show)
        updatePageMargins();
    return handled;
}

int DocumentTab::ZoomDevice::metric(PaintDeviceMetric metric) const
{
    switch (metric) {
    case PdmDpiX:
    case PdmPhysicalDpiX:
        return qRound(screen->logicalDpiX() * scale);
    case PdmDpiY:
    case PdmPhysicalDpiY:
        return qRound(screen->logicalDpiY() * scale);
    case PdmWidth:
        return screen->width();
    case PdmHeight:
        return screen->height();
    case PdmWidthMM:
        return screen->widthMM();
    case PdmHeightMM:
        return screen->heightMM();
    case PdmNumColors:
        return INT_MAX;
    case PdmDepth:
        return screen->depth();
    case PdmDevicePixelRatio:
        return qRound(screen->devicePixelRatioF());
    case PdmDevicePixelRatioScaled:
        return qRound(screen->devicePixelRatioF() * QPaintDevice::devicePixelRatioFScale());
    default:
        return QPaintDevice::metric(metric);
    }
}

void DocumentTab::applyZoom(qreal zoom)
{
    const QScopedValueRollback restyling(m_restyling, true);
    m_zoom = zoom;
    m_zoomDevice.screen = viewport();
    m_zoomDevice.scale = zoom;
    for (QTextDocument *doc : {m_renderedDoc, m_sourceDoc}) {
        doc->documentLayout()->setPaintDevice(&m_zoomDevice);
        doc->markContentsDirty(0, doc->characterCount());
    }
    m_images->refit();
    viewport()->update();
    emit zoomChanged();
}

void DocumentTab::setFitWidth()
{
    m_fitWidth = true;
    m_refit = true;
    updatePageMargins();
    m_metadata.zoom.reset();
    metadataChanged();
    emit zoomChanged();
}

void DocumentTab::setFixedZoom(qreal zoom)
{
    m_fitWidth = false;
    applyZoom(std::round(qBound(0.5, zoom, 3.0) * 100) / 100);
    updatePageMargins();
    m_metadata.zoom = m_zoom;
    metadataChanged();
}

void DocumentTab::setFocusMode(bool active)
{
    m_focusMode = active;
    setProperty("focusMode", active);
    m_refit = m_fitWidth;
    applyTopGutter();
    updatePageMargins();
}

void DocumentTab::applyTopGutter()
{
    const qreal gutter = m_focusMode ? 0.0 : qreal(Studio::Metrics::pageGutter);
    for (const QTextDocument *doc : {m_renderedDoc, m_sourceDoc})
        md::DocumentLayout::of(doc)->setTopGutter(gutter);
}

void DocumentTab::wheelEvent(QWheelEvent *event)
{
    if (event->modifiers() & Qt::ControlModifier) {
        if (const int delta = event->angleDelta().y())
            setFixedZoom(m_zoom + (delta > 0 ? 0.1 : -0.1));
        event->accept();
        return;
    }
    QTextEdit::wheelEvent(event);
}

void DocumentTab::updatePageMargins()
{
    const int gutter = m_focusMode ? 0 : Studio::Metrics::pageGutter;
    if (m_fitWidth) {
        // Room for the scroll bar is always reserved, so its appearance
        // cannot change the fit and start a resize loop.
        const int available = width() - verticalScrollBar()->sizeHint().width();
        if (isVisible() && available > 0) {
            const qreal fitted = std::floor(qBound(
                0.5, qreal(available) / (m_preferences.pageWidth() + 2 * gutter), 3.0) * 100) / 100;
            if (m_refit || fitted < m_zoom || fitted - m_zoom > 0.015)
                applyZoom(fitted);
            m_refit = false;
        }
    }
    const int page = qRound(m_preferences.pageWidth() * m_zoom);
    // The scroll bar lives in the right-hand canvas margin, so the page stays
    // put when it appears.
    const bool scrolls = verticalScrollBar()->maximum() > verticalScrollBar()->minimum();
    const int bar = scrolls ? verticalScrollBar()->sizeHint().width() : 0;
    const int side = m_focusMode ? 0 : qMax(gutter, (width() - page) / 2);
    // Top viewport margin is 0: the top canvas gutter lives in the document's
    // rootFrame topMargin so the page's top edge scrolls smoothly upward out
    // of view as the user scrolls down, while never showing a bottom edge.
    const QMargins margins(side, 0, qMax(0, side - bar), 0);
    if (margins != viewportMargins())
        setViewportMargins(margins);
    // A page wider than the window keeps its width and scrolls sideways.
    if (!m_focusMode && page > width() - 2 * gutter - bar) {
        setLineWrapColumnOrWidth(page);
        setLineWrapMode(QTextEdit::FixedPixelWidth);
    } else {
        setLineWrapMode(QTextEdit::WidgetWidth);
    }
}

// Keeps the caret out of a list marker: a click or Home lands after it.
void DocumentTab::snapCaretOutOfMarker()
{
    if (m_sourceMode)
        return;
    QTextCursor cursor = textCursor();
    const QTextBlock block = cursor.block();
    const auto first = block.begin();
    if (first.atEnd() || !first.fragment().charFormat().boolProperty(PropInlinePrefix))
        return;
    const int textStart = block.position() + first.fragment().length();
    if (cursor.position() >= textStart)
        return;
    cursor.setPosition(textStart, cursor.hasSelection() ? QTextCursor::KeepAnchor
                                                        : QTextCursor::MoveAnchor);
    setTextCursor(cursor);
}

void DocumentTab::mousePressEvent(QMouseEvent *event)
{
    m_pressedImage = event->button() == Qt::LeftButton && event->modifiers() == Qt::NoModifier
        ? imageAt(event->position().toPoint()) : -1;
    m_pressedLink = event->button() == Qt::LeftButton && event->modifiers() == Qt::ControlModifier
        ? linkAt(event->position().toPoint()) : QString();
    if (!m_pressedLink.isEmpty())
        return; // the caret stays
    QTextEdit::mousePressEvent(event);
}

bool DocumentTab::viewportEvent(QEvent *event)
{
    if (event->type() == QEvent::ToolTip && !m_sourceMode) {
        const auto *help = static_cast<QHelpEvent *>(event);
        const QString address = linkAt(help->pos());
        if (address.isEmpty())
            QToolTip::hideText();
        else
            QToolTip::showText(help->globalPos(),
                               QStringLiteral("<p style=\"white-space: pre-wrap\">%1\n%2</p>")
                                   .arg((address.size() > 200 ? address.first(200) + QChar(0x2026) : address).toHtmlEscaped(),
                                        tr("Ctrl+Click to open").toHtmlEscaped()),
                               viewport());
        return true;
    }
    return QTextEdit::viewportEvent(event);
}

QString DocumentTab::linkAt(const QPoint &pos) const
{
    if (m_sourceMode)
        return {};
    const QPoint scroll(horizontalScrollBar()->value(), verticalScrollBar()->value());
    const int at = md::DocumentLayout::of(m_renderedDoc)->hitTest(pos + scroll, Qt::ExactHit);
    if (at < 0)
        return {};
    // The nearest gap between two characters: the pointer is on one of them.
    for (const int end : {at + 1, at}) {
        QTextCursor cursor(m_renderedDoc);
        if (end > m_renderedDoc->characterCount() - 1)
            continue;
        cursor.setPosition(end);
        if (cursor.atBlockStart())
            continue;
        for (const QString &token : cursor.charFormat().property(PropInlineTokens).toStringList())
            if (token.startsWith(QLatin1String("link:")) || token.startsWith(QLatin1String("auto:")))
                return token.sliced(5).section(QChar(0x1f), 0, 0);
    }
    return {};
}

// Shift+Enter outside a table. False where Markdown can't hold a line break,
// which is anywhere but between text.
bool DocumentTab::breakLine()
{
    QTextCursor cursor = textCursor();
    if (cursor.hasSelection()) {
        cursor.removeSelectedText();
        setTextCursor(cursor);
    }
    QString before = cursor.block().text().left(
        cursor.selectionStart() - cursor.block().position());
    const QTextFragment marker = cursor.block().begin().atEnd()
        ? QTextFragment() : cursor.block().begin().fragment();
    if (marker.isValid() && marker.charFormat().boolProperty(md::InlinePrefix))
        before.remove(0, marker.length());
    const int kind = cursor.blockFormat().intProperty(PropBlockKind);
    if ((kind == KindParagraph || kind == KindHeading) && !before.trimmed().isEmpty()
        && !before.endsWith(QChar::LineSeparator)) {
        QTextCharFormat format = cursor.charFormat();
        Editing::clearHighlight(format, document());
        cursor.insertText(QString(QChar::LineSeparator), format);
        cursor.setCharFormat(format);
        setTextCursor(cursor);
        return true;
    }
    return false;
}

void DocumentTab::insertLineBreak()
{
    if (isReadOnly() || m_sourceMode)
        return;
    QTextCursor start = textCursor();
    start.setPosition(start.selectionStart());
    QString before = start.block().text().left(start.positionInBlock());
    const QTextFragment marker = start.block().begin().atEnd()
        ? QTextFragment() : start.block().begin().fragment();
    if (marker.isValid() && marker.charFormat().boolProperty(md::InlinePrefix))
        before.remove(0, marker.length());
    const int kind = start.blockFormat().intProperty(PropBlockKind);
    if (!start.currentTable()
        && ((kind != KindParagraph && kind != KindHeading) || before.trimmed().isEmpty()
            || before.endsWith(QChar::LineSeparator))) {
        QApplication::beep();
        return;
    }
    const Editing::ConformScope conform(this);
    QTextCursor step(document());
    step.beginEditBlock();
    if (!Editing::handleTableHardBreakKey(this) && !breakLine())
        QApplication::beep();
    step.endEditBlock();
}

bool DocumentTab::moveSection(int position, bool up)
{
    if (m_locked || m_sourceMode || isReadOnly())
        return false;
    const auto items = md::outline(document());
    const auto target = std::find_if(items.cbegin(), items.cend(), [position](const auto &item) {
        return item.headingPos == position && !item.isNested;
    });
    if (target == items.cend() || md::siblingSection(items, position, up) < 0)
        return false;
    int heading = 0, headings = 0;
    for (const md::OutlineItem &item : items) {
        heading += !item.isNested && item.headingPos < position;
        headings += !item.isNested;
    }
    md::Document model = md::documentToModel(document());
    const auto modelHeadings = std::count_if(model.blocks.cbegin(), model.blocks.cend(),
                                              [](const md::Block &block) {
                                                  return block.kind == md::Block::Heading;
                                              });
    if (modelHeadings != headings)
        return false;
    const auto moved = md::withSectionMoved(std::move(model), heading, up);
    if (!moved)
        return false;
    {
        const QScopedValueRollback restyling(m_restyling, true);
        if (m_cellRect.placed())
            m_cellRect.clear();
        md::replaceContent(document(), *moved, m_surfaceStyle);
    }
    for (const md::OutlineItem &item : md::outline(document())) {
        if (item.isNested || heading-- > 0)
            continue;
        QTextCursor cursor(document());
        cursor.setPosition(item.headingPos);
        setTextCursor(cursor);
        ensureCursorVisible();
        break;
    }
    return true;
}

bool DocumentTab::goToAnchor(const QString &anchor)
{
    if (m_sourceMode)
        return false;
    const int at = md::sectionPosition(m_renderedDoc, anchor);
    if (at < 0)
        return false;
    QTextCursor cursor(m_renderedDoc);
    cursor.setPosition(at);
    setTextCursor(cursor);
    snapCaretOutOfMarker();
    ensureCursorVisible();
    return true;
}

void DocumentTab::keyReleaseEvent(QKeyEvent *event)
{
    QTextEdit::keyReleaseEvent(event);
    if (event->key() == Qt::Key_Control)
        updatePointer(viewport()->mapFromGlobal(QCursor::pos()), Qt::NoModifier);
}

void DocumentTab::mouseMoveEvent(QMouseEvent *event)
{
    QTextEdit::mouseMoveEvent(event);
    if (event->buttons() == Qt::NoButton)
        updatePointer(event->position().toPoint(), event->modifiers());
}

void DocumentTab::updatePointer(const QPoint &pos, Qt::KeyboardModifiers modifiers)
{
    const int image = imageAt(pos);
    const bool link = modifiers == Qt::ControlModifier && viewport()->rect().contains(pos) && !linkAt(pos).isEmpty();
    const Qt::CursorShape shape = link ? Qt::PointingHandCursor : image < 0 ? Qt::IBeamCursor
        : onImageAction(image, pos) ? Qt::PointingHandCursor : Qt::ArrowCursor;
    if (viewport()->cursor().shape() != shape)
        viewport()->setCursor(shape);
}

void DocumentTab::mouseReleaseEvent(QMouseEvent *event)
{
    if (const QString link = std::exchange(m_pressedLink, {}); !link.isEmpty()) {
        if (event->button() == Qt::LeftButton && linkAt(event->position().toPoint()) == link)
            emit linkActivated(link);
        return;
    }
    QTextEdit::mouseReleaseEvent(event);
    const QPoint at = event->position().toPoint();
    if (const int image = std::exchange(m_pressedImage, -1); image >= 0 && event->button() == Qt::LeftButton
        && !textCursor().hasSelection() && imageAt(at) == image) {
        if (onImageAction(image, at))
            fixImage(image);
        else
            selectImage(image);
        return;
    }
    if (!m_sourceMode && event->button() == Qt::LeftButton && !textCursor().hasSelection()
        && toggleTaskAt(event->position().toPoint()))
        return;
    snapCaretOutOfMarker();
}

// Clicking a task item's checkbox checks or unchecks it.
bool DocumentTab::toggleTaskAt(const QPoint &pos)
{
    const QTextBlock block = cursorForPosition(pos).block();
    const auto first = block.begin();
    if (isReadOnly() || first.atEnd())
        return false;
    const QTextFragment marker = first.fragment();
    if (!marker.charFormat().boolProperty(PropInlinePrefix)
        || !(marker.text().startsWith(QChar(0x2610)) || marker.text().startsWith(QChar(0x2611))))
        return false;
    const QPoint scroll(horizontalScrollBar()->value(), verticalScrollBar()->value());
    const QRectF box = md::DocumentLayout::of(document())->checkboxRect(block);
    if (!box.adjusted(-4, -4, 4, 4).contains(pos + scroll))
        return false;
    {
        const QScopedValueRollback inView(m_restyling, true);
        Editing::toggleTask(document(), block);
    }
    snapCaretOutOfMarker();
    return true;
}

void DocumentTab::inputMethodEvent(QInputMethodEvent *event)
{
    if (m_sourceMode) {
        QTextEdit::inputMethodEvent(event);
        return;
    }
    const Editing::ConformScope conform(this);
    Editing::clearMarkerTypingFormat(this);
    QTextEdit::inputMethodEvent(event);
}

void DocumentTab::insertFromMimeData(const QMimeData *source)
{
    if (m_sourceMode) {
        QTextEdit::insertFromMimeData(source);
        return;
    }
    // Images dragged or pasted in, and the document's own text: dragged, or
    // put there by a middle click.
    if (insertImages(source) || Editing::pasteData(this, source))
        return;
    const Editing::ConformScope conform(this);
    Editing::clearMarkerTypingFormat(this);
    QTextEdit::insertFromMimeData(source);
}

bool DocumentTab::canInsertFromMimeData(const QMimeData *source) const
{
    return QTextEdit::canInsertFromMimeData(source) || holdsImages(source);
}

QMimeData *DocumentTab::createMimeDataFromSelection() const
{
    QMimeData *data = m_sourceMode ? nullptr : Editing::copyData(this, &m_cellRect);
    return data ? data : QTextEdit::createMimeDataFromSelection();
}

void DocumentTab::changeEvent(QEvent *event)
{
    if (event->type() == QEvent::PaletteChange
        || event->type() == QEvent::ApplicationPaletteChange) {
        refreshSurfaceStyle();
        viewport()->update();
    }
    QTextEdit::changeEvent(event);
}

void DocumentTab::paintPage(QPainter &painter)
{
    const Studio::Palette p = Studio::currentPalette();
    const QRectF view(viewport()->rect());
    if (m_focusMode) {
        painter.fillRect(view, p.page);
        return;
    }
    painter.fillRect(view, p.canvas);
    // The border lies inside the viewport, whose own edges can fall between
    // device pixels. Snapping gives every side the same whole thickness.
    const QTransform device = painter.deviceTransform();
    const qreal scale = device.m11();
    const auto snapX = [&](qreal x) { return (std::round(x * scale + device.dx()) - device.dx()) / scale; };
    const auto snapY = [&](qreal y) { return (std::round(y * scale + device.dy()) - device.dy()) / scale; };
    const qreal line = qMax(1.0, std::round(scale)) / scale;
    const qreal width = lineWrapMode() == QTextEdit::FixedPixelWidth ? lineWrapColumnOrWidth() : view.width();
    const qreal left = snapX(1 - horizontalScrollBar()->value());
    const qreal right = snapX(width - 1 - horizontalScrollBar()->value());
    // The top edge scrolls out of view; the sheet runs on past the bottom.
    const qreal top = snapY(Studio::Metrics::pageGutter - verticalScrollBar()->value() - 1);
    const qreal bottom = view.bottom() + 2;
    painter.fillRect(QRectF(QPointF(left, top), QPointF(right, bottom)), p.page);
    painter.fillRect(QRectF(left, top, right - left, line), p.lineStrong);
    painter.fillRect(QRectF(left, top + line, line, bottom - top - line), p.lineStrong);
    painter.fillRect(QRectF(right - line, top + line, line, bottom - top - line), p.lineStrong);
}

void DocumentTab::revealCaret()
{
    const QRect caret = cursorRect();
    const int height = viewport()->height();
    const int room = qBound(0, (height - caret.height()) / 3, 28);
    QScrollBar *bar = verticalScrollBar();
    if (caret.top() - room < 0)
        bar->setValue(bar->value() + caret.top() - room);
    else if (caret.bottom() + room > height)
        bar->setValue(bar->value() + caret.bottom() + room - height);
    ensureCursorVisible();
}

void DocumentTab::revealCaretLater()
{
    if (std::exchange(m_revealQueued, true))
        return;
    // Queued calls run before the next repaint.
    QMetaObject::invokeMethod(this, [this] {
        m_revealQueued = false;
        revealCaret();
    }, Qt::QueuedConnection);
}

void DocumentTab::paintEvent(QPaintEvent *event)
{
    {
        QPainter painter(viewport());
        painter.setClipRect(event->rect());
        paintPage(painter);
    }
    if (!m_sourceMode && m_cellRect.multiCell() && m_cellRect.table) {
        QPainter painter(viewport());
        const QPoint offset(horizontalScrollBar()->value(), verticalScrollBar()->value());
        painter.translate(-offset);
        const QRectF exposed = QRectF(event->rect()).translated(offset);
        paintCellRectHighlight(painter, exposed);
    }
    QTextEdit::paintEvent(event);
}

QString DocumentTab::title() const
{
    const QString name = m_path.isEmpty() ? tr("Untitled") : QFileInfo(m_path).fileName();
    return isDirty() ? name + QStringLiteral(" •") : name;
}

bool DocumentTab::load(const QString &path, QString *error, const storage::RecoveryDraft *draft)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        if (error) *error = file.errorString();
        return false;
    }
    const QByteArray data = file.readAll();
    if (file.error() != QFileDevice::NoError) {
        if (error) *error = file.errorString();
        return false;
    }
    // Saving would replace every byte that couldn't be read.
    if (!QUtf8StringView(data).isValidUtf8()) {
        if (error) *error = tr("The file isn’t UTF-8 text.");
        return false;
    }
    install(path, draft ? draft->markdown : QString::fromUtf8(data), draft);
    m_fileDigest = QCryptographicHash::hash(data, QCryptographicHash::Sha256);
    return true;
}

void DocumentTab::recover(const storage::RecoveryDraft &draft)
{
    install({}, draft.markdown, &draft);
}

void DocumentTab::install(const QString &path, const QString &markdown, const storage::RecoveryDraft *draft)
{
    flushMetadata();
    removeRecoveryDraft();
    // A load replaces the content either way; leave source mode without
    // re-parsing the old source text.
    const bool leftSourceMode = m_sourceMode;
    if (leftSourceMode) {
        setDocument(m_renderedDoc);
        applyZoom(m_zoom);
        m_sourceMode = false;
    }
    if (draft)
        m_documentId = draft->documentId;
    else if (path != m_path)
        m_documentId = QUuid::createUuid();
    // Permission to load images is for one document, not its successor.
    if (path != m_path || path.isEmpty()) {
        m_remoteImagesAllowed = m_remoteImagesDismissed = false;
        m_images->clear();
        m_stagingFolder.clear();
        m_movedImages.clear();
        m_images->setMoved({});
    }
    m_path = path;
    m_fileDigest.clear();
    readMetadata();
    m_images->recheck();
    hideChanges();
    m_applyingNonUserEdit = true;
    md::renderToDocument(md::parseDocument(markdown), m_renderedDoc, m_surfaceStyle);
    m_applyingNonUserEdit = false;
    m_liveEdit = m_liveStepMade = false;
    m_renderedDoc->setModified(draft != nullptr);
    m_referencesTimer->stop();
    readImageReferences();
    if (draft)
        m_draft = Draft{path, draft->documentId};
    QTextCursor cursor = textCursor();
    cursor.movePosition(QTextCursor::Start);
    setTextCursor(cursor);
    emit titleChanged();
    if (leftSourceMode)
        emit modeChanged();
}

bool DocumentTab::changedOnDisk() const
{
    if (m_path.isEmpty() || m_fileDigest.isEmpty())
        return false;
    QFile file(m_path);
    if (!file.open(QIODevice::ReadOnly))
        return true;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    return !hash.addData(&file) || hash.result() != m_fileDigest;
}

bool DocumentTab::isBlank() const
{
    return m_path.isEmpty() && markdown().trimmed().isEmpty();
}

bool DocumentTab::saveRecoveryDraft(QString *error)
{
    // Half of an edit by the assistant is nothing to come back to.
    if (m_liveEdit)
        return true;
    if (!isDirty()) {
        removeRecoveryDraft();
        return true;
    }
    if (m_draft && m_draft->document == document() && m_draft->revision == document()->revision()
        && m_draft->path == m_path)
        return true;
    const storage::RecoveryDraft draft{m_documentId, m_path,
                                       m_path.isEmpty() ? tr("Untitled") : QFileInfo(m_path).fileName(),
                                       markdown(), QDateTime::currentDateTimeUtc()};
    if (m_path.isEmpty() && draft.markdown.trimmed().isEmpty()) {
        removeRecoveryDraft();
        return true;
    }
    if (!storage::RecoveryStore().save(draft, error))
        return false;
    if (m_draft && m_draft->path != m_path)
        removeRecoveryDraft();
    m_draft = Draft{m_path, m_documentId, document(), document()->revision()};
    return true;
}

void DocumentTab::removeRecoveryDraft()
{
    if (m_draft)
        storage::RecoveryStore().remove(m_draft->path, m_draft->documentId);
    m_draft.reset();
}

void DocumentTab::readMetadata()
{
    m_metadata = {};
    if (!m_path.isEmpty()) {
        const storage::MetadataStore store;
        const QJsonObject stored = store.metadata(m_path);
        m_metadata = DocumentMetadata::fromJson(stored);
        if (!stored.isEmpty())
            store.save(stored, m_path); // it was used now
    }
    setPreferences(m_metadata.preferences(DocumentPreferences::defaults()));
    applyImageSettings();
    m_fitWidth = m_refit = !m_metadata.zoom;
    if (m_metadata.zoom)
        applyZoom(*m_metadata.zoom);
    updatePageMargins();
    emit zoomChanged();
}

void DocumentTab::applyImageSettings()
{
    m_images->setBaseDirectory(m_metadata.imageFolder ? *m_metadata.imageFolder
                               : m_path.isEmpty()     ? QString()
                                                      : QFileInfo(m_path).absolutePath());
    m_images->setRemoteAllowed(m_preferences.loadRemoteImages || m_remoteImagesAllowed);
}

void DocumentTab::readImageReferences()
{
    QSet<QString> urls;
    for (QTextBlock block = m_renderedDoc->begin(); block.isValid(); block = block.next())
        md::forEachImage(block, [&urls](int, const md::ImageReference &image) { urls.insert(image.url); });
    m_images->setReferences(urls);
}

// What is being read stays in place while images above it change size.
void DocumentTab::layOutImages()
{
    md::DocumentLayout *layout = md::DocumentLayout::of(m_renderedDoc);
    if (m_sourceMode || verticalScrollBar()->value() == 0) {
        layout->imagesChanged();
        return;
    }
    const QTextBlock top = cursorForPosition(QPoint(viewport()->width() / 2, 0)).block();
    const qreal before = layout->blockBoundingRect(top).top();
    layout->imagesChanged();
    verticalScrollBar()->setValue(verticalScrollBar()->value()
                                  + qRound(layout->blockBoundingRect(top).top() - before));
}

bool DocumentTab::offersRemoteImages() const
{
    return !m_sourceMode && !m_remoteImagesDismissed && !m_images->remoteAllowed() && m_images->blockedCount() > 0;
}

void DocumentTab::loadRemoteImages()
{
    m_remoteImagesAllowed = true;
    applyImageSettings();
}

void DocumentTab::dismissRemoteImages()
{
    m_remoteImagesDismissed = true;
    emit imageStatusChanged();
}

bool DocumentTab::useImageFolder(const QString &folder, const QString &url)
{
    // The folder may be the document's, or the image's own below it.
    QDir base(folder);
    for (qsizetype depth = url.count(QLatin1Char('/')); depth >= 0; --depth) {
        if (QFileInfo(DocumentImages::localPath(url, base.absolutePath())).isReadable()) {
            m_metadata.imageFolder = base.absolutePath();
            metadataChanged();
            applyImageSettings();
            m_images->retry(url);
            return true;
        }
        base.setPath(QDir::cleanPath(base.absoluteFilePath(QStringLiteral(".."))));
    }
    return false;
}

int DocumentTab::imageAt(const QPoint &pos) const
{
    if (m_sourceMode)
        return -1;
    const QPoint scroll(horizontalScrollBar()->value(), verticalScrollBar()->value());
    return md::DocumentLayout::of(m_renderedDoc)->imageAt(pos + scroll);
}

bool DocumentTab::onImageAction(int image, const QPoint &pos) const
{
    const QPoint scroll(horizontalScrollBar()->value(), verticalScrollBar()->value());
    return md::DocumentLayout::of(m_renderedDoc)->imageActionRect(image).adjusted(-6, -4, 6, 4)
        .contains(pos + scroll);
}

void DocumentTab::fixImage(int image)
{
    const auto reference = imageReference(image);
    if (!reference)
        return;
    switch (m_images->info(reference->url).state) {
    case md::ImageInfo::Blocked:
        m_images->loadRemote(reference->url);
        break;
    case md::ImageInfo::Failed:
        m_images->retry(reference->url);
        break;
    case md::ImageInfo::MissingFolder:
    case md::ImageInfo::NeedsAccess: {
        const QString beside = QFileInfo(DocumentImages::localPath(reference->url, imageBase(m_path))).absolutePath();
        if (!QFileInfo::exists(beside) && files::isMediaFolderOf(beside, m_path)) {
            restoreMediaFolder(beside);
            break;
        }
        const QString folder = QFileDialog::getExistingDirectory(this, tr("Choose the Image Folder"),
                                                                 QFileInfo(m_path).absolutePath());
        if (!folder.isEmpty() && !useImageFolder(folder, reference->url))
            QMessageBox::warning(this, tr("Image not found"),
                                 tr("“%1” doesn't contain this image.").arg(QDir(folder).dirName()));
        break;
    }
    case md::ImageInfo::Missing:
    case md::ImageInfo::Unreadable:
        chooseImage(image);
        break;
    default:
        break;
    }
}

void DocumentTab::restoreMediaFolder(const QString &expected)
{
    const QString chosen = QFileDialog::getExistingDirectory(this, tr("Choose the Folder with This Document’s Images"),
                                                             QFileInfo(m_path).absolutePath());
    if (chosen.isEmpty())
        return;
    if (QDir::cleanPath(chosen) == expected) { // it is back
        m_images->recheck();
        return;
    }
    // It isn't there to ask about, so it is named from the document beside it.
    const QString host = paths::shown(m_path), name = QFileInfo(expected).fileName();
    const QString shownExpected = host.isEmpty() ? name : paths::location(QFileInfo(host).dir().filePath(name));
    auto *box = new QMessageBox(QMessageBox::Question, tr("Restore Image Folder"), tr("Restore Image Folder"),
                                QMessageBox::NoButton, this);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setInformativeText(tr("Images stay available when their folder is beside the document:\n\n%1\n\nCopy keeps the "
                               "original folder. Move takes it from where it is now, which may affect other documents "
                               "that use it.").arg(shownExpected));
    QPushButton *copy = box->addButton(tr("Copy"), QMessageBox::AcceptRole);
    QPushButton *move = box->addButton(tr("Move"), QMessageBox::AcceptRole);
    box->addButton(QMessageBox::Cancel);
    box->setDefaultButton(copy);
    connect(box, &QMessageBox::finished, this, [this, box, copy, move, chosen, expected] {
        if (box->clickedButton() != copy && box->clickedButton() != move)
            return;
        QString error;
        if (!files::restoreMedia(chosen, expected, box->clickedButton() == move, &error))
            QMessageBox::warning(this, tr("Couldn’t restore the image folder"), error);
        m_images->recheck();
    });
    box->open();
}

void DocumentTab::selectImage(int image)
{
    QTextCursor cursor(m_renderedDoc);
    cursor.setPosition(image);
    cursor.setPosition(image + 1, QTextCursor::KeepAnchor);
    setTextCursor(cursor);
}

void DocumentTab::metadataChanged()
{
    if (!m_path.isEmpty())
        m_metadataTimer->start();
}

void DocumentTab::flushMetadata()
{
    if (!m_metadataTimer->isActive())
        return;
    m_metadataTimer->stop();
    storage::MetadataStore().save(m_metadata.toJson(), m_path);
}

void DocumentTab::setOwnPreferences(const DocumentPreferences &preferences)
{
    m_metadata.setPreferences(preferences, DocumentPreferences::defaults());
    setPreferences(preferences);
    metadataChanged();
    emit preferencesChanged();
}

void DocumentTab::clearOwnPreferences()
{
    setOwnPreferences(DocumentPreferences::defaults());
}

void DocumentTab::adoptDefaults()
{
    setPreferences(m_metadata.preferences(DocumentPreferences::defaults()));
    emit preferencesChanged();
}

bool DocumentTab::save(QString *error)
{
    return saveAs(m_path, error);
}

QString DocumentTab::markdown() const
{
    // Source mode is the raw text exactly as typed; rendered mode
    // serializes through the engine.
    return m_sourceMode ? toPlainText() : md::serializeDocument(md::documentToModel(document()));
}

bool DocumentTab::saveAs(const QString &path, QString *error)
{
    const bool wasModified = document()->isModified();
    QString base, problem;
    const auto moved = moveImagesTo(path, &base, &problem);
    if (!moved) {
        if (error) *error = problem;
        return false;
    }
    const QByteArray bytes = markdown().toUtf8();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) < 0 || !file.commit()) {
        if (error) *error = file.errorString();
        QHash<QString, QString> back;
        for (auto it = moved->addresses.cbegin(); it != moved->addresses.cend(); ++it)
            back.insert(it.value(), it.key());
        changeImageAddresses(back);
        moved->undo();
        document()->setModified(wasModified);
        return false;
    }
    removeRecoveryDraft();
    m_fileDigest = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
    const bool elsewhere = path != m_path;
    if (elsewhere)
        flushMetadata();
    // Images found in another folder still are, unless they came along.
    if (base != QFileInfo(path).absolutePath())
        m_metadata.imageFolder = base;
    else if (!moved->addresses.isEmpty())
        m_metadata.imageFolder.reset();
    if (elsewhere || !moved->addresses.isEmpty())
        storage::MetadataStore().save(m_metadata.toJson(), path); // the copy looks like its source
    m_path = path;
    noteMovedImages(moved->addresses);
    applyImageSettings();
    m_images->recheck();
    readImageReferences();
    document()->setModified(false);
    if (elsewhere)
        discardUnusedImageCopies();
    emit titleChanged();
    return true;
}

void DocumentTab::follow(const files::Move &move)
{
    const auto path = move.newPath(m_path);
    if (!path || *path == m_path)
        return;
    const bool itself = m_path == move.from;
    m_path = *path;
    if (m_metadata.imageFolder)
        if (const auto folder = move.newPath(*m_metadata.imageFolder)) {
            m_metadata.imageFolder = *folder;
            metadataChanged();
        }
    flushMetadata();
    if (itself) {
        changeAddresses(move);
        // What another program wrote is still to be asked about.
        if (m_fileDigest == QCryptographicHash::hash(move.before, QCryptographicHash::Sha256))
            m_fileDigest = QCryptographicHash::hash(move.after, QCryptographicHash::Sha256);
    }
    applyImageSettings();
    m_images->recheck();
    readImageReferences();
    if (m_draft)
        saveRecoveryDraft();
    emit titleChanged();
}

QString DocumentTab::canonicalMarkdown(const QString &markdown) const
{
    if (m_sourceMode)
        return markdown;
    QTextDocument rendered;
    md::renderToDocument(md::parseDocument(markdown), &rendered, m_surfaceStyle);
    return md::serializeDocument(md::documentToModel(&rendered));
}

ai::InitialContext DocumentTab::assistantContext(int maxCharacters) const
{
    const QTextCursor cursor = textCursor();
    ai::InitialContext context;
    QString text;
    if (cursor.hasSelection()) {
        context.kind = ai::InitialContext::Selection;
        text = m_sourceMode ? cursor.selectedText().replace(QChar::ParagraphSeparator, QLatin1Char('\n'))
                            : md::serializeDocument(md::modelForRange(document(), cursor.selectionStart(),
                                                                      cursor.selectionEnd()));
    } else if (!document()->isEmpty()) {
        context.kind = ai::InitialContext::CursorArea;
        // Lists and quotes, code and raw text span several blocks.
        const auto group = [](const QTextBlock &block) {
            const QTextBlockFormat format = block.blockFormat();
            if (const QStringList path = format.property(md::BlockPath).toStringList(); !path.isEmpty())
                return path.first().section(QLatin1Char(':'), 0, 1);
            const int raw = format.intProperty(md::BlockRawId);
            return raw ? QString::number(raw) : QString();
        };
        QTextBlock first = cursor.block(), last = first;
        if (m_sourceMode) {
            const auto blank = [](const QTextBlock &block) { return block.text().trimmed().isEmpty(); };
            while (!blank(first) && first.previous().isValid() && !blank(first.previous()))
                first = first.previous();
            while (!blank(last) && last.next().isValid() && !blank(last.next()))
                last = last.next();
            QStringList lines;
            for (QTextBlock block = first; block.isValid() && block.position() <= last.position(); block = block.next())
                lines.append(block.text());
            text = lines.join(QLatin1Char('\n'));
        } else if (const QTextTable *table = cursor.currentTable()) {
            text = md::serializeDocument(md::modelForRange(document(), table->firstPosition(), table->lastPosition() + 1));
        } else {
            const QString id = group(first);
            while (!id.isEmpty() && first.previous().isValid() && group(first.previous()) == id)
                first = first.previous();
            while (!id.isEmpty() && last.next().isValid() && group(last.next()) == id)
                last = last.next();
            text = md::serializeDocument(md::modelForRange(document(), first.position(),
                                                           last.position() + last.length()));
        }
    }
    context.totalCharacters = text.size();
    context.truncated = text.size() > maxCharacters;
    context.text = text.left(maxCharacters);
    if (context.truncated && context.text.back().isHighSurrogate())
        context.text.chop(1);
    return context;
}

void DocumentTab::undo()
{
    if (!m_locked)
        QTextEdit::undo();
}

void DocumentTab::redo()
{
    if (!m_locked)
        QTextEdit::redo();
}

void DocumentTab::setLocked(bool locked)
{
    if (m_locked == locked)
        return;
    m_locked = locked;
    finishLiveEdit();
    setReadOnly(locked);
    if (locked) // reading and copying still work
        setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    emit lockedChanged();
}

void DocumentTab::beginLiveEdit()
{
    m_liveEdit = true;
    m_liveStepMade = false;
}

void DocumentTab::applyLiveStep(const QString &markdown)
{
    if (m_liveEdit)
        applyMarkdown(markdown, m_liveStepMade);
}

void DocumentTab::finishLiveEdit()
{
    m_liveEdit = m_liveStepMade = false;
}

void DocumentTab::rollbackLiveEdit()
{
    if (m_liveEdit && m_liveStepMade) {
        const QScopedValueRollback restyling(m_restyling, true);
        document()->undo();
        document()->clearUndoRedoStacks(QTextDocument::RedoStack);
        hideChanges();
    }
    finishLiveEdit();
}

void DocumentTab::replaceMarkdown(const QString &markdown)
{
    applyMarkdown(markdown, false);
}

void DocumentTab::applyMarkdown(const QString &markdown, bool joinUndo)
{
    // The view stays where the reader left it.
    const QScopedValueRollback restyling(m_restyling, true);
    if (m_cellRect.placed())
        m_cellRect.clear();
    const QStringList before = blockSignatures(document());
    if (m_sourceMode) {
        const QString old = toPlainText();
        if (old == markdown)
            return;
        const auto [oldFirst, newFirst] = std::mismatch(old.begin(), old.end(), markdown.begin(), markdown.end());
        const qsizetype prefix = oldFirst - old.begin();
        const auto [oldLast, newLast] = std::mismatch(
            old.rbegin(), old.rend() - prefix, markdown.rbegin(), markdown.rend() - prefix);
        const qsizetype suffix = oldLast - old.rbegin();
        QTextCursor cursor(document());
        if (joinUndo)
            cursor.joinPreviousEditBlock();
        else
            cursor.beginEditBlock();
        cursor.setPosition(int(prefix));
        cursor.setPosition(int(old.size() - suffix), QTextCursor::KeepAnchor);
        cursor.insertText(markdown.mid(prefix, markdown.size() - suffix - prefix));
        cursor.endEditBlock();
    } else if (!md::replaceContent(document(), md::parseDocument(markdown), m_surfaceStyle, joinUndo)) {
        return;
    }
    m_liveStepMade = m_liveEdit;
    highlightChanges(before, true);
    viewport()->update();
}

// What each block says and how it is formatted, so a change of either shows.
// Only what Markdown keeps: ids and colors differ between renderings.
QStringList DocumentTab::blockSignatures(const QTextDocument *document)
{
    QStringList signatures;
    for (QTextBlock block = document->begin(); block.isValid(); block = block.next()) {
        const QTextBlockFormat format = block.blockFormat();
        int quote = 0;
        QStringList parts{QString::number(format.headingLevel()), QString::number(int(format.marker())),
                          QString::number(format.intProperty(md::BlockKind)),
                          QString::number(format.intProperty(md::BlockLevel)),
                          QString::number(format.intProperty(md::BlockMarkerKind)),
                          QString::number(format.intProperty(md::BlockAlign)),
                          QString::number(md::quoteDepthOfPath(format.stringProperty(md::BlockPath)
                                                                   .split(u'/'), &quote)),
                          format.stringProperty(md::BlockInfo)};
        QString style, run;
        const auto flush = [&] {
            if (!run.isEmpty())
                parts << style << run;
            run.clear();
        };
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextCharFormat text = it.fragment().charFormat();
            const QString next = QStringLiteral("%1%2%3%4%5 ")
                                     .arg(text.fontWeight() > QFont::Medium)
                                     .arg(text.fontItalic())
                                     .arg(text.fontUnderline())
                                     .arg(text.fontStrikeOut())
                                     .arg(text.fontFixedPitch())
                + text.anchorHref() + (text.isImageFormat() ? text.toImageFormat().name() : QString());
            if (next != style)
                flush();
            style = next;
            run += it.fragment().text();
        }
        flush();
        signatures.append(parts.join(QChar(0x1f)));
    }
    return signatures;
}

void DocumentTab::showChangesSince(const QString &before)
{
    QTextDocument old;
    if (m_sourceMode)
        old.setPlainText(before);
    else
        md::renderToDocument(md::parseDocument(before), &old, m_surfaceStyle);
    highlightChanges(blockSignatures(&old), false);
}

QList<SpellChecker::Word> DocumentTab::misspelled(const QTextBlock &block) const
{
    if (m_sourceMode || !AppPreferences::checkSpelling.isOn() || md::DocumentLayout::isCode(block))
        return {};
    QList<SpellChecker::Word> words = SpellChecker::instance()->misspelled(block);
    // A word isn't wrong before it is finished.
    if (m_typing && hasFocus() && !textCursor().hasSelection()) {
        const int caret = textCursor().position() - block.position();
        words.removeIf([caret](const SpellChecker::Word &word) { return word.start + word.length == caret; });
    }
    return words;
}

void DocumentTab::applySpelling()
{
    if (auto *layout = md::DocumentLayout::of(m_renderedDoc)) {
        layout->setProofreader([this](const QTextBlock &block) {
            QList<QPair<int, int>> places;
            for (const SpellChecker::Word &word : misspelled(block))
                places.append({word.start, word.length});
            return places;
        }, Studio::currentPalette().removed);
        viewport()->update();
    }
}

void DocumentTab::fillSpellingMenu(QMenu *menu, int position)
{
    auto *checker = SpellChecker::instance();
    const QTextBlock block = m_renderedDoc->findBlock(position);
    if (m_sourceMode || !AppPreferences::checkSpelling.isOn() || !checker->isReady())
        return;
    const int at = position - block.position();
    for (const SpellChecker::Word &word : misspelled(block)) {
        if (at < word.start || at > word.start + word.length)
            continue;
        const QString text = block.text().mid(word.start, word.length);
        const int from = block.position() + word.start;
        const QStringList suggestions = checker->suggestions(text);
        for (const QString &suggestion : suggestions) {
            QAction *action = menu->addAction(QString(suggestion).replace(QLatin1Char('&'), QLatin1String("&&")));
            QFont font = action->font();
            font.setBold(true);
            action->setFont(font);
            connect(action, &QAction::triggered, this, [this, from, text, suggestion] {
                QTextCursor cursor(m_renderedDoc);
                cursor.setPosition(from);
                cursor.setPosition(from + int(text.size()), QTextCursor::KeepAnchor);
                if (cursor.selectedText() != text)
                    return;
                cursor.setPosition(from + 1);
                const QTextCharFormat format = cursor.charFormat();
                cursor.setPosition(from);
                cursor.setPosition(from + int(text.size()), QTextCursor::KeepAnchor);
                const Editing::ConformScope conform(this);
                cursor.insertText(suggestion, format);
                setTextCursor(cursor);
            });
        }
        if (suggestions.isEmpty())
            menu->addAction(tr("No Suggestions"))->setEnabled(false);
        menu->addSeparator();
        connect(menu->addAction(tr("Ignore Spelling")), &QAction::triggered, checker,
                [checker, text] { checker->ignore(text); });
        connect(menu->addAction(tr("Add to Dictionary")), &QAction::triggered, checker,
                [checker, text] { checker->learn(text); });
        return;
    }
    QTextCursor cursor(block);
    cursor.setPosition(position);
    cursor.select(QTextCursor::WordUnderCursor);
    if (const QString text = cursor.selectedText(); checker->isLearned(text))
        connect(menu->addAction(tr("Remove from Dictionary")), &QAction::triggered, checker,
                [checker, text] { checker->unlearn(text); });
}

void DocumentTab::hideChanges()
{
    m_flash->stop();
    if (m_changes.isEmpty())
        return;
    m_changes.clear();
    setExtraSelections({});
    if (std::exchange(m_showsChanges, false))
        emit changesHighlightChanged();
}

void DocumentTab::highlightChanges(const QStringList &before, bool fades)
{
    hideChanges();
    const QList<ai::DiffLine> lines = ai::diffLines(before.join(QLatin1Char('\n')),
                                                    blockSignatures(document()).join(QLatin1Char('\n')));
    QSet<int> changed;
    const auto markable = [this](int number) { return document()->findBlockByNumber(number).length() > 1; };
    int next = 0; // the block after the last one passed
    bool removed = false, added = false;
    // Where something only went away, or left nothing to tint, the text that
    // closed up over it is marked.
    const auto endChange = [&] {
        if (removed && !added) {
            for (int distance = 0; distance < document()->blockCount(); ++distance) {
                if (const int below = next + distance; below < document()->blockCount() && markable(below)) {
                    changed.insert(below);
                    break;
                }
                if (const int above = next - 1 - distance; above >= 0 && markable(above)) {
                    changed.insert(above);
                    break;
                }
            }
        }
        removed = added = false;
    };
    for (const ai::DiffLine &line : lines) {
        if (line.kind == ai::DiffLine::Context) {
            endChange();
            next = line.newLine;
        } else if (line.kind == ai::DiffLine::Deletion) {
            removed = true;
        } else {
            next = line.newLine;
            if (markable(line.newLine - 1)) {
                changed.insert(line.newLine - 1);
                added = true;
            } else {
                removed = true;
            }
        }
    }
    endChange();
    QList<int> numbers = changed.values();
    std::sort(numbers.begin(), numbers.end());
    for (const int number : std::as_const(numbers)) {
        QTextCursor cursor(document()->findBlockByNumber(number));
        cursor.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
        m_changes.append(cursor);
    }
    if (m_changes.isEmpty())
        return;
    if (fades) {
        // Without the fade, it goes at once when its time is up.
        bool still = style()->styleHint(QStyle::SH_Widget_Animation_Duration, nullptr, this) == 0;
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
        still |= QGuiApplication::styleHints()->accessibility()->motionPreference() == Qt::MotionPreference::ReducedMotion;
#endif
        m_flash->setKeyValueAt(1500.0 / 2100, 1.0);
        m_flash->setKeyValueAt(2099.0 / 2100, still ? 1.0 : 1.0 / 600);
        m_flash->start();
    } else {
        m_showsChanges = true;
        setHighlight(1);
        revealChanges();
        emit changesHighlightChanged();
    }
}

// Scrolls to the first change when none of them is in view.
void DocumentTab::revealChanges()
{
    const auto rect = [this](const QTextCursor &change) {
        QTextCursor start(change);
        start.setPosition(change.selectionStart());
        return cursorRect(start);
    };
    const QRect view = viewport()->rect();
    if (std::any_of(m_changes.cbegin(), m_changes.cend(),
                    [&](const QTextCursor &change) { return view.intersects(rect(change)); }))
        return;
    verticalScrollBar()->setValue(verticalScrollBar()->value() + rect(m_changes.first()).top() - view.height() / 3);
}

void DocumentTab::setHighlight(qreal strength)
{
    QList<ExtraSelection> selections;
    if (strength > 0) {
        QColor color = Studio::currentPalette().highlight;
        color.setAlphaF(0.28 * strength);
        for (const QTextCursor &cursor : std::as_const(m_changes)) {
            ExtraSelection selection;
            selection.cursor = cursor;
            selection.format.setBackground(color);
            selections.append(selection);
        }
    } else {
        m_changes.clear();
    }
    setExtraSelections(selections);
}

void DocumentTab::toggleSourceMode()
{
    if (m_locked)
        return;
    hideChanges();
    const int caret = textCursor().position();
    if (m_sourceMode) {
        // Leaving source: flush the source text back through the parser
        // (macOS flushSourceEditsIfNeeded + re-parse on leave). The
        // re-render rebuilds the rendered document, so its undo stack
        // resets — deviation from macOS's continuous undo, noted in the
        // plan.
        const QString text = m_sourceDoc->toPlainText();
        const bool wasModified = m_sourceDoc->isModified();
        m_applyingNonUserEdit = true;
        md::renderToDocument(md::parseDocument(text), m_renderedDoc,
                             m_surfaceStyle);
        m_applyingNonUserEdit = false;
        m_renderedDoc->setModified(wasModified);
        setDocument(m_renderedDoc);
        applyZoom(m_zoom);
        m_sourceMode = false;
    } else {
        // Entering source: serialize the rendered document to canonical
        // Markdown (macOS markdownTextWithMapping; the port keeps no
        // caret mapping between representations — deviation noted).
        const QString markdown =
            md::serializeDocument(md::documentToModel(m_renderedDoc));
        const bool wasModified = m_renderedDoc->isModified();
        m_applyingNonUserEdit = true;
        m_sourceDoc->setPlainText(markdown);
        m_applyingNonUserEdit = false;
        m_sourceDoc->setModified(wasModified);
        setDocument(m_sourceDoc);
        applyZoom(m_zoom);
        m_sourceMode = true;
    }
    // Rendered-only state does not carry across the swap.
    m_tableGoalXValid = false;
    if (m_cellRect.placed())
        m_cellRect.clear();
    // No caret mapping between representations; keep the offset clamped
    // into the new document (deviation from macOS, noted in the plan).
    QTextCursor cursor(document());
    cursor.setPosition(qMax(0, qMin(caret, document()->characterCount() - 1)));
    setTextCursor(cursor);
    emit modeChanged();
}

bool DocumentTab::isBlockEmpty(const QTextBlock &block) const
{
    for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextFragment frag = it.fragment();
        if (!frag.isValid())
            continue;
        if (frag.charFormat().boolProperty(PropInlinePrefix))
            continue;
        if (!frag.text().trimmed().isEmpty())
            return false;
    }
    return true;
}

void DocumentTab::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Control)
        updatePointer(viewport()->mapFromGlobal(QCursor::pos()), Qt::ControlModifier);
    const int caret = textCursor().position();
    const int revision = document()->revision();
    handleKeyPress(event);
    if (!m_sourceMode && !m_locked && document()->revision() != revision
        && (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)
        && !(event->modifiers() & Qt::ControlModifier)) {
        QTextCursor cursor = textCursor();
        QTextCharFormat format = cursor.charFormat();
        Editing::clearHighlight(format, document());
        cursor.setCharFormat(format);
        setTextCursor(cursor);
    }
    if (textCursor().position() != caret) {
        revealCaretLater();
    }
}

void DocumentTab::handleKeyPress(QKeyEvent *event)
{
    if (m_sourceMode || m_locked) {
        if (m_locked && !m_sourceMode && event->matches(QKeySequence::Copy)
            && Editing::handleCopyKey(this, &m_cellRect)) {
            event->accept();
            return;
        }
        // Plain-source editing: none of the word-processor behaviors or
        // the Markdown clipboard apply (macOS SourceTextView is a plain
        // NSTextView). Formatting shortcuts are guarded in MainWindow.
        QTextEdit::keyPressEvent(event);
        return;
    }
    if (event->matches(QKeySequence::Undo) || event->matches(QKeySequence::Redo)) {
        QTextEdit::keyPressEvent(event);
        return;
    }
    // Plain typing keeps the block's formatting, and leaving it alone keeps
    // Qt's undo grouping of typed characters.
    const QTextFragment lead = textCursor().block().begin().atEnd()
        ? QTextFragment() : textCursor().block().begin().fragment();
    const int textStart = lead.isValid() && lead.charFormat().boolProperty(md::InlinePrefix)
        ? lead.length() : 0;
    const bool plainTyping = !event->text().isEmpty() && event->text().at(0).isPrint()
        && !(event->modifiers() & Qt::ControlModifier) && !textCursor().hasSelection()
        && textCursor().positionInBlock() > textStart
        && textCursor().blockFormat().intProperty(PropBlockKind) != KindDivider;
    std::optional<Editing::ConformScope> conform;
    if (!plainTyping)
        conform.emplace(this);
    // Clipboard keys first: Shift+Delete is a Cut binding and must win over
    // the forward-delete branch below. The handlers fall through (return
    // false) when the default behavior should run.
    if (event->matches(QKeySequence::Copy)) {
        if (Editing::handleCopyKey(this, &m_cellRect)) {
            event->accept();
            return;
        }
    } else if (event->matches(QKeySequence::Cut)) {
        if (Editing::handleCutKey(this, &m_cellRect)) {
            event->accept();
            return;
        }
    } else if (event->matches(QKeySequence::Paste)) {
        if (Editing::handlePasteKey(this)) {
            event->accept();
            return;
        }
    }

    // Typing over a cell rectangle clears it and types into the first cell
    // (macOS insertText over a tableCellSelection); newlines are refused.
    // The default handling then inserts the text at the caret, which
    // clearTableCellRect moved into the top-left cell.
    if (m_cellRect.multiCell() && !event->text().isEmpty()
        && (event->modifiers() == Qt::NoModifier
            || event->modifiers() == Qt::ShiftModifier)) {
        if (event->text().contains(QLatin1Char('\n'))
            || event->text().contains(QLatin1Char('\r'))) {
            QApplication::beep();
            event->accept();
            return;
        }
        Editing::clearTableCellRect(this, m_cellRect);
        m_cellRect.clear();
        viewport()->update();
    }

    const bool enter = event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter;
    const bool removes = event->key() == Qt::Key_Backspace || event->key() == Qt::Key_Delete;
    const bool types = !event->text().isEmpty() && event->text().at(0).isPrint()
        && !(event->modifiers() & Qt::ControlModifier);

    // The whole keystroke, including a multi-block replacement, is one undo
    // step; the conform pass can only join a step made as an edit block.
    QTextCursor step = textCursor();
    bool stepOpen = false;
    const auto closeStep = qScopeGuard([&] {
        if (stepOpen)
            step.endEditBlock();
    });
    if ((enter || removes || types) && !plainTyping) {
        step.beginEditBlock();
        stepOpen = true;
        if (Editing::deleteBlockSpan(this) && removes) {
            event->accept();
            return;
        }
    }

    if (types)
        Editing::clearMarkerTypingFormat(this);

    // Nothing can be typed on a divider: text and Enter go after it.
    if ((types || enter) && !textCursor().hasSelection()
        && textCursor().blockFormat().intProperty(PropBlockKind) == KindDivider) {
        QTextBlockFormat plain;
        plain.setProperty(PropBlockKind, KindParagraph);
        plain.setProperty(PropBlockPath, QStringList());
        QTextCursor cursor = textCursor();
        cursor.movePosition(QTextCursor::EndOfBlock);
        cursor.insertBlock(plain, QTextCharFormat());
        setTextCursor(cursor);
        if (enter) {
            event->accept();
            return;
        }
    }

    // Left from the start of a list item's text skips the marker; Home stops
    // after it.
    if ((event->key() == Qt::Key_Left || event->key() == Qt::Key_Home)
        && !(event->modifiers() & Qt::ControlModifier)) {
        QTextCursor cursor = textCursor();
        const auto first = cursor.block().begin();
        const bool atTextStart = !first.atEnd()
            && first.fragment().charFormat().boolProperty(PropInlinePrefix)
            && cursor.positionInBlock() == first.fragment().length();
        if (event->key() == Qt::Key_Left && atTextStart && cursor.block().previous().isValid()) {
            cursor.setPosition(cursor.block().position() - 1,
                               event->modifiers() & Qt::ShiftModifier ? QTextCursor::KeepAnchor
                                                                      : QTextCursor::MoveAnchor);
            setTextCursor(cursor);
            event->accept();
            return;
        }
        QTextEdit::keyPressEvent(event);
        snapCaretOutOfMarker();
        return;
    }

    // Ctrl+Enter leaves a table, code block, quote or list; Shift+Enter is a
    // line break within a block. Where neither applies they act as Enter.
    if (enter && (event->modifiers() & (Qt::ShiftModifier | Qt::ControlModifier))) {
        if (event->modifiers() & Qt::ControlModifier) {
            if (Editing::exitContainer(this)) {
                event->accept();
                return;
            }
        } else {
            if (Editing::handleTableHardBreakKey(this)) {
                event->accept();
                return;
            }
            if (breakLine()) {
                event->accept();
                return;
            }
        }
        QKeyEvent plain(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier, QStringLiteral("\r"));
        handleKeyPress(&plain);
        event->accept();
        return;
    }

    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        // Enter inside a table cell is refused (a split cell block would be
        // invisible to the serializer); at the first cell's start it inserts
        // a body line above the table. macOS insertNewline's table branch.
        if (Editing::handleTableEnterKey(this)) {
            event->accept();
            return;
        }
        if (textCursor().hasSelection())
            textCursor().removeSelectedText();
        if (Editing::handleEnterKey(this)) {
            Editing::clearMarkerTypingFormat(this);
            event->accept();
            return;
        }
    } else if (event->key() == Qt::Key_Tab || event->key() == Qt::Key_Backtab) {
        const bool shift = event->key() == Qt::Key_Backtab
            || (event->modifiers() & Qt::ShiftModifier);
        // Table cell navigation wins over list indent (macOS handleTableTab
        // runs before the list behaviors).
        // Markdown cannot keep a tab in running text, so only code is indented.
        if (Editing::handleTableTabKey(this, shift) || handleTabKey(shift)) {
            event->accept();
            return;
        }
        if (!shift && textCursor().blockFormat().intProperty(PropBlockKind) == KindCodeBlock)
            textCursor().insertText(QStringLiteral("    "));
        event->accept();
        return;
    } else if ((event->key() == Qt::Key_Up || event->key() == Qt::Key_Down
                || event->key() == Qt::Key_Left || event->key() == Qt::Key_Right)
               && event->modifiers() == Qt::ShiftModifier) {
        // Shift+arrows grow the cell rectangle (macOS
        // extendTableCellSelection); unconsumed keys keep the default
        // shift+arrow text selection.
        if (handleCellRectKey(event->key())) {
            event->accept();
            return;
        }
    } else if ((event->key() == Qt::Key_Up || event->key() == Qt::Key_Down)
               && event->modifiers() == Qt::NoModifier) {
        // Structural vertical movement between table cells; anywhere else
        // the handler declines and the default geometric movement runs.
        m_inTableVerticalMove = true;
        const bool handled = Editing::handleTableVerticalMove(
            this, event->key() == Qt::Key_Up, m_tableGoalX, m_tableGoalXValid);
        m_inTableVerticalMove = false;
        if (handled || Editing::openLineAtEdge(this, event->key() == Qt::Key_Up)) {
            event->accept();
            return;
        }
    } else if (event->key() == Qt::Key_Backspace) {
        // Delete over a cell rectangle empties its cells (macOS
        // deleteSelectedText's clearSelectedTableCells branch).
        if (m_cellRect.multiCell()) {
            Editing::clearTableCellRect(this, m_cellRect);
            m_cellRect.clear();
            viewport()->update();
            event->accept();
            return;
        }
        if (Editing::handleBoundaryBackspace(this)) {
            event->accept();
            return;
        }
    } else if (event->key() == Qt::Key_Delete) {
        if (m_cellRect.multiCell()) {
            Editing::clearTableCellRect(this, m_cellRect);
            m_cellRect.clear();
            viewport()->update();
            event->accept();
            return;
        }
        if (Editing::handleBoundaryForwardDelete(this)) {
            event->accept();
            return;
        }
    }

    QTextEdit::keyPressEvent(event);
    if (!types)
        snapCaretOutOfMarker();
}

bool DocumentTab::handleTabKey(bool shift)
{
    return Editing::handleListTabKey(this, shift);
}

bool DocumentTab::handleCellRectKey(int key)
{
    const int dr = key == Qt::Key_Up ? -1 : key == Qt::Key_Down ? 1 : 0;
    const int dc = key == Qt::Key_Left ? -1 : key == Qt::Key_Right ? 1 : 0;
    QTextTable *table = m_cellRect.table.data();

    if (m_cellRect.placed() && table) {
        // Extend the head; consumed even at the table edge (macOS returns
        // true when a rect exists and the next cell is nil).
        const int nr = m_cellRect.headRow + dr;
        const int nc = m_cellRect.headCol + dc;
        if (nr < 0 || nr >= table->rows() || nc < 0 || nc >= table->columns())
            return true;
        m_selectingCellRect = true;
        m_cellRect.headRow = nr;
        m_cellRect.headCol = nc;
        setTextCursor(table->cellAt(nr, nc).firstCursorPosition());
        m_selectingCellRect = false;
        viewport()->update();
        return true;
    }

    // No rect yet: Shift+Left/Right keeps normal text selection (macOS
    // extends horizontally only when a rect exists).
    if (dc != 0)
        return false;
    // Shift+Up/Down starts a rect only from a cell's edge line, so
    // shift-selecting text inside a cell still works (macOS isOnEdgeLine).
    int row = -1, col = -1;
    QTextTable *t = Editing::tableAtCursor(this, &row, &col);
    if (!t)
        return false;
    QTextCursor cursor = textCursor();
    if (cursor.hasSelection())
        return false;
    const QTextBlock block = cursor.block();
    QTextLayout *layout = block.layout();
    if (!layout || layout->lineCount() == 0)
        return false;
    const int posInBlock = cursor.position() - block.position();
    int lineIndex = -1;
    for (int i = 0; i < layout->lineCount(); ++i) {
        const QTextLine line = layout->lineAt(i);
        if (posInBlock >= line.textStart()
            && posInBlock <= line.textStart() + line.textLength()) {
            lineIndex = i;
            break;
        }
    }
    if (lineIndex < 0)
        return false;
    if (dr < 0 ? lineIndex != 0 : lineIndex != layout->lineCount() - 1)
        return false;
    const int nr = row + dr;
    if (nr < 0 || nr >= t->rows())
        return false; // edge: default shift+arrow text selection (macOS)
    m_selectingCellRect = true;
    m_cellRect.table = t;
    m_cellRect.anchorRow = row;
    m_cellRect.anchorCol = col;
    m_cellRect.headRow = nr;
    m_cellRect.headCol = col;
    setTextCursor(t->cellAt(nr, col).firstCursorPosition());
    m_selectingCellRect = false;
    viewport()->update();
    return true;
}

void DocumentTab::paintCellRectHighlight(QPainter &painter, const QRectF &exposed)
{
    QTextTable *table = m_cellRect.table.data();
    const md::DocumentLayout *layout = md::DocumentLayout::of(document());
    painter.setPen(Qt::NoPen);
    painter.setBrush(Studio::currentPalette().accentSoft);
    for (const auto &rc : Editing::tableCellRectCells(m_cellRect)) {
        const QRectF cell = layout->cellRect(table, rc.first, rc.second);
        if (cell.intersects(exposed))
            painter.drawRect(cell);
    }
}

void DocumentTab::addWritingCommands(QMenu *menu)
{
    if (!m_assistantAvailable || m_locked || !textCursor().hasSelection())
        return;
    menu->addSeparator();
    QMenu *commands = menu->addMenu(tr("AI Assistant"));
    const auto add = [&](const QString &title, const QString &instruction) {
        commands->addAction(title, this, [this, instruction] { emit assistantRequested(instruction); });
    };
    add(tr("Rewrite for clarity"), QStringLiteral("Rewrite the selected text for clarity and concision while "
                                                  "preserving the original intent."));
    add(tr("Shorten this text"), QStringLiteral("Shorten the selected text to make it more concise without losing "
                                                "the core meaning."));
    add(tr("Expand this text"), QStringLiteral("Expand the selected text with helpful detail that strengthens the "
                                               "argument or explanation."));
    add(tr("Adjust the tone"), QStringLiteral("Adjust the tone of the selected text to be more professional and "
                                              "clear while preserving meaning and structure."));
    add(tr("Check the grammar"), QStringLiteral("Correct grammar, spelling, and punctuation in the selected text "
                                                "while preserving the author’s meaning and style."));
    add(tr("Summarize this text"), QStringLiteral("Summarize the selected text into a concise, readable overview."));
}

void DocumentTab::contextMenuEvent(QContextMenuEvent *event)
{
    const QString link = linkAt(event->pos());
    const auto addLink = [this, &link](QMenu *menu) {
        if (link.isEmpty())
            return;
        connect(menu->addAction(tr("Open Link")), &QAction::triggered, this, [this, link] { emit linkActivated(link); });
        connect(menu->addAction(tr("Copy Link Address")), &QAction::triggered, this,
                [link] { QGuiApplication::clipboard()->setText(link); });
        menu->addSeparator();
    };
    if (m_locked) {
        QMenu menu;
        addLink(&menu);
        QAction *copyAction = menu.addAction(tr("Copy"));
        copyAction->setEnabled(textCursor().hasSelection());
        connect(copyAction, &QAction::triggered, this, [this] {
            if (m_sourceMode || !Editing::handleCopyKey(this, &m_cellRect))
                copy();
        });
        connect(menu.addAction(tr("Select All")), &QAction::triggered, this, &QTextEdit::selectAll);
        menu.exec(event->globalPos());
        return;
    }
    if (m_sourceMode) {
        // Plain-text defaults in source mode (macOS SourceTextView).
        const std::unique_ptr<QMenu> menu(createStandardContextMenu(event->pos()));
        addWritingCommands(menu.get());
        menu->exec(event->globalPos());
        return;
    }
    if (const int image = imageAt(event->pos()); image >= 0) {
        selectImage(image);
        QMenu menu;
        fillImageMenu(&menu, image);
        menu.exec(event->globalPos());
        return;
    }
    // The menu mirrors the Edit menu's wiring (clipboard commands route
    // through the Markdown handlers, not Qt's plain-text defaults) and adds
    // the macOS table section when the click lands inside a table.
    QMenu menu;
    addLink(&menu);
    fillSpellingMenu(&menu, cursorForPosition(event->pos()).position());
    if (!menu.isEmpty() && !menu.actions().last()->isSeparator())
        menu.addSeparator();
    QAction *undoAction = menu.addAction(tr("Undo"));
    undoAction->setEnabled(document()->isUndoAvailable());
    connect(undoAction, &QAction::triggered, this, [this]() { undo(); });
    QAction *redoAction = menu.addAction(tr("Redo"));
    redoAction->setEnabled(document()->isRedoAvailable());
    connect(redoAction, &QAction::triggered, this, [this]() { redo(); });
    menu.addSeparator();
    QAction *cutAction = menu.addAction(tr("Cut"));
    cutAction->setEnabled(textCursor().hasSelection() || m_cellRect.multiCell());
    connect(cutAction, &QAction::triggered, this, [this]() {
        Editing::handleCutKey(this, &m_cellRect);
        m_cellRect.clear();
        viewport()->update();
    });
    QAction *copyAction = menu.addAction(tr("Copy"));
    copyAction->setEnabled(textCursor().hasSelection() || m_cellRect.multiCell());
    connect(copyAction, &QAction::triggered, this, [this]() {
        Editing::handleCopyKey(this, &m_cellRect);
    });
    QAction *pasteAction = menu.addAction(tr("Paste"));
    connect(pasteAction, &QAction::triggered, this, [this]() {
        if (!Editing::handlePasteKey(this))
            paste();
    });
    menu.addSeparator();
    QAction *selectAllAction = menu.addAction(tr("Select All"));
    connect(selectAllAction, &QAction::triggered, this, [this]() { selectAll(); });
    addWritingCommands(&menu);

    const QTextCursor click = cursorForPosition(event->pos());
    int row = -1, col = -1;
    QTextTable *table = Editing::tableAtPosition(document(), click.position(), &row, &col);
    if (table) {
        // The commands act on the clicked cell (macOS acts on the caret
        // cell; targeting the click is the port's deviation, noted in the
        // plan). The caret moves there so the command's caret placement
        // lands in the expected cell.
        setTextCursor(click);
        menu.addSeparator();
        QAction *addRowAbove = menu.addAction(tr("Add Row Above"));
        QAction *addRowBelow = menu.addAction(tr("Add Row Below"));
        menu.addSeparator();
        QAction *addColumnLeft = menu.addAction(tr("Add Column Left"));
        QAction *addColumnRight = menu.addAction(tr("Add Column Right"));
        menu.addSeparator();
        QAction *moveRowUp = menu.addAction(tr("Move Row Up"));
        QAction *moveRowDown = menu.addAction(tr("Move Row Down"));
        QAction *moveColumnLeft = menu.addAction(tr("Move Column Left"));
        QAction *moveColumnRight = menu.addAction(tr("Move Column Right"));
        menu.addSeparator();
        QAction *sortAscending = menu.addAction(tr("Sort Column Ascending"));
        QAction *sortDescending = menu.addAction(tr("Sort Column Descending"));
        menu.addSeparator();
        QAction *deleteRow = menu.addAction(tr("Delete Row"));
        QAction *deleteColumn = menu.addAction(tr("Delete Column"));
        menu.addSeparator();
        QAction *deleteTableAction = menu.addAction(tr("Delete Table"));

        QAction *chosen = menu.exec(event->globalPos());
        if (!chosen)
            return;
        if (chosen == addRowAbove)
            Editing::addTableRowAbove(this);
        else if (chosen == addRowBelow)
            Editing::addTableRowBelow(this);
        else if (chosen == addColumnLeft)
            Editing::addTableColumnLeft(this);
        else if (chosen == addColumnRight)
            Editing::addTableColumnRight(this);
        else if (chosen == moveRowUp)
            Editing::moveTableRowUp(this);
        else if (chosen == moveRowDown)
            Editing::moveTableRowDown(this);
        else if (chosen == moveColumnLeft)
            Editing::moveTableColumnLeft(this);
        else if (chosen == moveColumnRight)
            Editing::moveTableColumnRight(this);
        else if (chosen == sortAscending)
            Editing::sortTableByCurrentColumn(this, true);
        else if (chosen == sortDescending)
            Editing::sortTableByCurrentColumn(this, false);
        else if (chosen == deleteRow)
            Editing::deleteTableRow(this);
        else if (chosen == deleteColumn)
            Editing::deleteTableColumn(this);
        else if (chosen == deleteTableAction)
            Editing::deleteTable(this);
        return;
    }
    menu.exec(event->globalPos());
}
