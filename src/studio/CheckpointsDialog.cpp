#include "CheckpointsDialog.h"

#include "StudioPaneComponents.h"
#include "ai/Diff.h"
#include "ai/Workspace.h"

#include <QHBoxLayout>
#include <QLocale>
#include <QPainter>
#include <QScrollArea>
#include <QAbstractTextDocumentLayout>
#include <QScrollBar>
#include <QTextBlock>

namespace Studio {

namespace {

constexpr int kKeptLines = 2; // around each change
constexpr int kDiffGutter = 28;
enum RowProperty { RowKind = QTextFormat::UserProperty + 1 };

int countOf(const QList<ai::DiffLine> &lines, ai::DiffLine::Kind kind)
{
    return int(std::ranges::count_if(lines, [kind](const ai::DiffLine &line) { return line.kind == kind; }));
}

} // namespace

// ---------------------------------------------------------------------- diff

DiffView::DiffView(QWidget *parent) : QTextBrowser(parent)
{
    setFrameShape(QFrame::NoFrame);
    setOpenLinks(false);
    setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    viewport()->setAutoFillBackground(false);
    document()->setDocumentMargin(0);
    setAccessibleName(tr("Changes"));
    connect(this, &QTextBrowser::anchorClicked, this, [this](const QUrl &url) {
        m_opened.insert(url.path().toInt());
        const int position = verticalScrollBar()->value();
        render();
        verticalScrollBar()->setValue(position);
    });
}

QList<DiffView::Row> DiffView::rows(const QString &before, const QString &after, const QSet<int> &opened)
{
    const QList<ai::DiffLine> lines = ai::diffLines(before, after);
    QList<Row> rows;
    for (int i = 0; i < lines.size();) {
        int end = i;
        if (lines[i].kind != ai::DiffLine::Context) {
            // What was there reads first, then what replaced it.
            while (end < lines.size() && lines[end].kind != ai::DiffLine::Context)
                ++end;
            for (const auto kind : {ai::DiffLine::Deletion, ai::DiffLine::Insertion})
                for (int line = i; line < end; ++line)
                    if (lines[line].kind == kind)
                        rows.append({kind, lines[line].text});
            i = end;
            continue;
        }
        while (end < lines.size() && lines[end].kind == ai::DiffLine::Context)
            ++end;
        const int head = i == 0 ? 0 : kKeptLines;
        const int tail = end == lines.size() ? 0 : kKeptLines;
        const int first = i + head;
        const int folded = end - tail - first;
        // Folding a single line would save nothing.
        const bool folds = folded > 1 && !opened.contains(first);
        for (int line = i; line < end; ++line) {
            if (folds && line == first) {
                rows.append({-1, {}, folded, first});
                line += folded - 1;
            } else {
                rows.append({ai::DiffLine::Context, lines[line].text});
            }
        }
        i = end;
    }
    return rows;
}

void DiffView::setVersions(const QString &before, const QString &after)
{
    if (m_applied.isValid() && !m_plain && before == m_before && after == m_after)
        return;
    m_plain = false;
    m_before = before;
    m_after = after;
    m_opened.clear();
    render();
    moveCursor(QTextCursor::Start);
}

void DiffView::setText(const QString &text)
{
    if (m_applied.isValid() && m_plain && text == m_before)
        return;
    m_plain = true;
    m_before = m_after = text;
    m_opened.clear();
    render();
    moveCursor(QTextCursor::Start);
}

void DiffView::render()
{
    const Palette c = currentPalette();
    m_applied = c.ink;
    clear();
    QTextCursor cursor(document());
    cursor.beginEditBlock();
    bool first = true;
    QList<Row> shown;
    if (!m_plain) {
        shown = rows(m_before, m_after, m_opened);
    } else {
        for (const QString &line : m_before.split(u'\n'))
            shown.append({ai::DiffLine::Context, line});
    }
    for (const Row &row : std::as_const(shown)) {
        QTextBlockFormat block;
        block.setLeftMargin(kDiffGutter);
        block.setRightMargin(Spacing::group);
        block.setLineHeight(130, QTextBlockFormat::ProportionalHeight);
        block.setProperty(RowKind, row.kind);
        QTextCharFormat text;
        text.setFont(Typography::mono(Typography::small));
        text.setForeground(row.kind == ai::DiffLine::Context ? c.secondary : c.ink);
        if (row.kind < 0) {
            block.setTopMargin(4);
            block.setBottomMargin(4);
            text.setFont(Typography::ui(Typography::small));
            text.setForeground(c.link);
            text.setAnchor(true);
            text.setAnchorHref(QStringLiteral("fold:%1").arg(row.first));
            text.setToolTip(tr("Show unchanged lines"));
        }
        if (first) {
            cursor.setBlockFormat(block);
            cursor.setBlockCharFormat(text);
        } else {
            cursor.insertBlock(block, text);
        }
        first = false;
        cursor.insertText(row.kind < 0 ? tr("%1 unchanged lines").arg(row.folded) : row.text, text);
    }
    cursor.endEditBlock();
}

void DiffView::paintEvent(QPaintEvent *event)
{
    {
        const Palette c = currentPalette();
        QPainter p(viewport());
        p.setFont(Typography::mono(Typography::small, QFont::DemiBold));
        const QPointF offset(-horizontalScrollBar()->value(), -verticalScrollBar()->value());
        for (QTextBlock block = document()->begin(); block.isValid(); block = block.next()) {
            const QRectF box = document()->documentLayout()->blockBoundingRect(block).translated(offset);
            if (box.bottom() < event->rect().top())
                continue;
            if (box.top() > event->rect().bottom())
                break;
            const int kind = block.blockFormat().intProperty(RowKind);
            if (kind != ai::DiffLine::Insertion && kind != ai::DiffLine::Deletion)
                continue;
            const bool added = kind == ai::DiffLine::Insertion;
            const QTextBlock next = block.next();
            const int top = qRound(box.top());
            const int bottom = qRound(next.isValid() ? document()->documentLayout()->blockBoundingRect(next).top() + offset.y()
                                                     : box.bottom());
            p.fillRect(QRect(0, top, viewport()->width(), bottom - top), added ? c.addedSoft : c.removedSoft);
            p.setPen(added ? c.added : c.removed);
            const qreal line = block.layout()->lineCount() ? block.layout()->lineAt(0).height() : box.height();
            p.drawText(QRectF(0, box.top(), kDiffGutter, line), Qt::AlignCenter,
                       added ? QStringLiteral("+") : QString(QChar(0x2212)));
        }
    }
    QTextBrowser::paintEvent(event);
}

void DiffView::changeEvent(QEvent *event)
{
    QTextBrowser::changeEvent(event);
    if (event->type() == QEvent::StyleChange && m_applied.isValid() && m_applied != currentPalette().ink)
        render();
}

// -------------------------------------------------------------------- dialog

CheckpointsDialog::CheckpointsDialog(ai::Workspace *workspace, const QUuid &checkpointId, QWidget *parent)
    : QDialog(parent), m_workspace(workspace), m_selected(checkpointId), m_browser(new QWidget),
      m_empty(new Text(tr("No checkpoints yet. Each change the assistant makes is saved here."), &Palette::secondary)),
      m_title(new Text({}, &Palette::ink, Typography::paneTitle, QFont::DemiBold)),
      m_detail(new Text({}, &Palette::secondary, Typography::small)), m_counts(new ChangeCounts), m_diff(new DiffView),
      m_footer(new QWidget), m_actions(new QWidget), m_confirmation(new QWidget),
      m_restore(new ActionButton(tr("Restore This Version"), ActionButton::Primary)),
      m_restoreOriginal(new ActionButton(tr("Restore Original"), ActionButton::Destructive))
{
    setWindowTitle(tr("Checkpoints"));
    setWindowModality(Qt::WindowModal);
    setMinimumSize(760, 520);
    resize(860, 620);
    if (m_selected.isNull() && !workspace->checkpoints().isEmpty())
        m_selected = workspace->checkpoints().last().id;

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    m_empty->setAlignment(Qt::AlignCenter);
    layout->addWidget(m_empty, 1);

    auto *columns = new QHBoxLayout(m_browser);
    columns->setContentsMargins(0, 0, 0, 0);
    columns->setSpacing(0);
    auto *scroll = new QScrollArea;
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setFixedWidth(280);
    scroll->viewport()->setAutoFillBackground(false);
    auto *list = new QWidget;
    m_rows = new QVBoxLayout(list);
    m_rows->setContentsMargins(8, 8, 8, 8);
    m_rows->setSpacing(2);
    m_rows->setAlignment(Qt::AlignTop);
    scroll->setWidget(list);
    list->setAutoFillBackground(false);
    columns->addWidget(scroll);
    auto *rule = new Surface(&Palette::line);
    rule->setFixedWidth(1);
    columns->addWidget(rule);
    auto *right = new QVBoxLayout;
    right->setSpacing(0);
    auto *head = new QHBoxLayout;
    head->setContentsMargins(20, 16, 20, 14);
    head->setSpacing(Spacing::block);
    auto *titles = new QVBoxLayout;
    titles->setSpacing(2);
    for (Text *text : {m_title, m_detail}) {
        text->setTextFormat(Qt::PlainText);
        text->setWordWrap(true);
        titles->addWidget(text);
    }
    head->addLayout(titles, 1);
    head->addWidget(m_counts, 0, Qt::AlignTop);
    right->addLayout(head);
    right->addWidget(new Hairline);
    right->addWidget(m_diff, 1);
    columns->addLayout(right, 1);
    layout->addWidget(m_browser, 1);

    layout->addWidget(new Hairline);
    auto *footer = new QVBoxLayout(m_footer);
    footer->setContentsMargins(16, 12, 16, 12);
    auto *actions = new QHBoxLayout(m_actions);
    actions->setContentsMargins(0, 0, 0, 0);
    actions->setSpacing(Spacing::control);
    auto *clear = new ActionButton(tr("Clear history…"), ActionButton::Secondary, QStringLiteral("trash"));
    actions->addWidget(clear);
    actions->addStretch(1);
    auto *done = new ActionButton(tr("Close"));
    actions->addWidget(done);
    m_restoreOriginal->setToolTip(tr("Discards every change the assistant has made to this document."));
    actions->addWidget(m_restoreOriginal);
    actions->addWidget(m_restore);
    footer->addWidget(m_actions);
    auto *question = new QHBoxLayout(m_confirmation);
    question->setContentsMargins(0, 0, 0, 0);
    question->setSpacing(Spacing::control);
    question->addWidget(new Text(tr("Delete every chat and checkpoint for this document?")), 1);
    auto *cancel = new ActionButton(tr("Cancel"));
    auto *erase = new ActionButton(tr("Clear History"), ActionButton::Destructive);
    question->addWidget(cancel);
    question->addWidget(erase);
    footer->addWidget(m_confirmation);
    m_confirmation->hide();
    layout->addWidget(m_footer);

    connect(done, &QAbstractButton::clicked, this, &QDialog::reject);
    connect(clear, &QAbstractButton::clicked, this, [this, cancel] {
        m_actions->hide();
        m_confirmation->show();
        cancel->setFocus();
    });
    connect(cancel, &QAbstractButton::clicked, this, [this, clear] {
        m_confirmation->hide();
        m_actions->show();
        clear->setFocus();
    });
    connect(erase, &QAbstractButton::clicked, this, [this] {
        if (m_workspace)
            m_workspace->clearHistory();
        accept();
    });
    const auto restore = [this] {
        const QPointer<ai::Workspace> target = m_workspace;
        const QUuid id = m_selected;
        accept();
        if (target)
            target->restore(id);
    };
    connect(m_restore, &QAbstractButton::clicked, this, restore);
    connect(m_restoreOriginal, &QAbstractButton::clicked, this, restore);
    connect(workspace, &ai::Workspace::changed, this, &CheckpointsDialog::refresh);
    connect(workspace, &ai::Workspace::workingChanged, this, &CheckpointsDialog::showDetail);
    connect(workspace, &QObject::destroyed, this, &QDialog::reject);
    refresh();
}

void CheckpointsDialog::paintEvent(QPaintEvent *)
{
    QPainter(this).fillRect(rect(), currentPalette().panel);
}

void CheckpointsDialog::select(const QUuid &id)
{
    m_selected = id;
    for (int i = 0; i < m_rows->count(); ++i)
        if (auto *row = qobject_cast<PopoverRow *>(m_rows->itemAt(i)->widget()))
            row->setChecked(m_listed.value(i) == id);
    showDetail();
}

void CheckpointsDialog::refresh()
{
    if (!m_workspace)
        return;
    const QList<ai::Checkpoint> &checkpoints = m_workspace->checkpoints();
    m_browser->setVisible(!checkpoints.isEmpty());
    m_footer->setVisible(!checkpoints.isEmpty());
    m_empty->setVisible(checkpoints.isEmpty());
    while (QLayoutItem *item = m_rows->takeAt(0)) {
        item->widget()->hide();
        item->widget()->deleteLater();
        delete item;
    }
    m_listed.clear();
    if (checkpoints.isEmpty())
        return;
    if (!m_selected.isNull() && !m_workspace->checkpoint(m_selected))
        m_selected = checkpoints.last().id;

    const auto add = [this](const QUuid &id, const QString &title, const QString &detail) {
        auto *row = new PopoverRow(title + QStringLiteral(", ") + detail);
        row->setCheckable(true);
        auto *cells = new QVBoxLayout(row);
        cells->setContentsMargins(12, 8, 12, 8);
        cells->setSpacing(2);
        auto *name = new Text({}, &Palette::ink, Typography::body, QFont::Medium);
        name->setTextFormat(Qt::PlainText);
        const QFontMetrics metrics(name->font());
        const QString flat = title.simplified();
        // Two lines at most.
        name->setWordWrap(true);
        name->setMaximumHeight(metrics.lineSpacing() * 2 + 2);
        name->setText(metrics.elidedText(flat, Qt::ElideRight, int((280 - 40) * 1.8)));
        cells->addWidget(name);
        cells->addWidget(new Text(detail, &Palette::secondary, Typography::caption));
        const int width = 280 - 16;
        row->setFixedHeight(cells->hasHeightForWidth() ? cells->totalHeightForWidth(width) : cells->totalSizeHint().height());
        connect(row, &QAbstractButton::clicked, this, [this, id] { select(id); });
        m_rows->addWidget(row);
        m_listed.append(id);
    };
    for (auto it = checkpoints.crbegin(); it != checkpoints.crend(); ++it) {
        const QString time = relativeTime(it->createdAt);
        add(it->id, it->request, !it->available ? tr("Unavailable") : it == checkpoints.crbegin() ? tr("Current · %1").arg(time) : time);
    }
    add({}, tr("Original"), tr("Before any AI changes"));
    select(m_selected);
}

void CheckpointsDialog::showDetail()
{
    if (!m_workspace || m_workspace->checkpoints().isEmpty())
        return;
    const QList<ai::Checkpoint> &all = m_workspace->checkpoints();
    const bool working = m_workspace->isWorking();
    m_restore->setVisible(!m_selected.isNull());
    m_restoreOriginal->setVisible(m_selected.isNull());
    if (m_selected.isNull()) {
        const ai::Checkpoint &first = all.first();
        m_title->setText(tr("Original"));
        m_detail->setText(tr("The document before any AI changes"));
        m_restoreOriginal->setEnabled(!working && first.available);
        m_counts->setVisible(false);
        m_diff->setText(!first.available ? tr("This version could not be read.")
                        : first.before.isEmpty() ? tr("The document was empty.")
                                                 : first.before);
        return;
    }
    const ai::Checkpoint *checkpoint = m_workspace->checkpoint(m_selected);
    if (!checkpoint)
        return;
    const QString title = checkpoint->request.simplified();
    m_title->setText(title.size() > 160 ? title.left(159) + u'…' : title);
    m_detail->setText(QStringList{ai::providerInfo(checkpoint->provider).displayName, checkpoint->model,
                                  QLocale().toString(checkpoint->createdAt.toLocalTime(), QLocale::ShortFormat)}
                          .join(QStringLiteral(" · ")));
    const bool available = checkpoint->available;
    m_restore->setEnabled(!working && available && checkpoint->id != all.last().id);
    const QList<ai::DiffLine> lines =
        available ? ai::diffLines(checkpoint->before, checkpoint->after) : QList<ai::DiffLine>();
    m_counts->setVisible(available);
    m_counts->setCounts(countOf(lines, ai::DiffLine::Insertion), countOf(lines, ai::DiffLine::Deletion));
    m_diff->setVersions(available ? checkpoint->before : QString(),
                        available ? checkpoint->after : tr("This version could not be read."));
}

} // namespace Studio
