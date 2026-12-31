#include "studio/QuickOpen.h"

#include "WorkspaceIndex.h"
#include "storage/Storage.h"
#include "studio/StudioPaneComponents.h"
#include "studio/StudioIcons.h"
#include "studio/StudioTheme.h"
#include "DisplayPath.h"

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QStyledItemDelegate>
#include <QVBoxLayout>

using namespace Studio;

namespace {
constexpr int kWidth = 560;
constexpr int kTop = 80;
constexpr int kListHeight = 340;
constexpr int kRowHeight = 44;
constexpr int kLocation = Qt::UserRole + 1;
constexpr int kSuffix = Qt::UserRole + 2;

class RowPainter : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override { return {0, kRowHeight}; }

    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        const Palette p = currentPalette();
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        const bool selected = option.state & QStyle::State_Selected;
        if (selected || option.state & QStyle::State_MouseOver) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(selected ? p.selected : p.hover);
            painter->drawRoundedRect(option.rect, Metrics::rowRadius, Metrics::rowRadius);
        }
        const QRect inner = option.rect.adjusted(Spacing::group, 0, -Spacing::group, 0);
        QRect icon(0, 0, Metrics::compactIcon, Metrics::compactIcon);
        icon.moveCenter(inner.center());
        icon.moveLeft(inner.left());
        secondaryIcon(QStringLiteral("page"), Metrics::compactIcon).paint(painter, icon);

        QRect text = inner.adjusted(Metrics::compactIcon + Spacing::group, 0, 0, 0);
        const QString place = index.data(kLocation).toString();
        QFont font = option.font;
        font.setPointSizeF(Typography::rowTitle);
        const QFontMetrics names(font);
        QFont small = option.font;
        small.setPointSizeF(Typography::caption);
        const QFontMetrics places(small);
        const int height = names.height() + (place.isEmpty() ? 0 : places.height());
        text.setTop(option.rect.top() + (option.rect.height() - height) / 2);
        text.setHeight(names.height());
        const QString suffix = QLatin1Char('.') + index.data(kSuffix).toString();
        const QString name = names.elidedText(index.data(Qt::DisplayRole).toString(), Qt::ElideMiddle,
                                              text.width() - names.horizontalAdvance(suffix));
        painter->setFont(font);
        painter->setPen(p.ink);
        const Qt::Alignment start = Qt::AlignVCenter | QStyle::visualAlignment(option.direction, Qt::AlignLeft);
        const int width = names.horizontalAdvance(name);
        painter->drawText(QStyle::visualRect(option.direction, text, QRect(text.topLeft(), QSize(width + 1, text.height()))),
                          int(start), name);
        painter->setPen(p.tertiary);
        painter->drawText(QStyle::visualRect(option.direction, text, text.adjusted(width, 0, 0, 0)), int(start), suffix);
        if (!place.isEmpty()) {
            painter->setFont(small);
            painter->setPen(p.secondary);
            const QRect line(text.left(), text.bottom() + 1, text.width(), places.height());
            painter->drawText(line, int(start), places.elidedText(place, Qt::ElideMiddle, line.width()));
        }
        painter->restore();
    }
};

QLabel *note(const QString &name)
{
    auto *label = new QLabel;
    label->setObjectName(name);
    label->setWordWrap(true);
    label->setContentsMargins(Spacing::group, Spacing::control, Spacing::group, Spacing::control);
    label->setStyleSheet(QStringLiteral("color: %1; font-size: %2pt;").arg(currentPalette().secondary.name()).arg(Typography::small));
    label->hide();
    return label;
}
} // namespace

QuickOpen::QuickOpen(WorkspaceIndex *index, const QStringList &recents, QWidget *parent)
    : QFrame(parent), m_index(index), m_recents(recents)
{
    setObjectName(QStringLiteral("quickOpen"));
    setAccessibleName(tr("Open Quickly"));
    setAttribute(Qt::WA_DeleteOnClose);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(Spacing::control, Spacing::control, Spacing::control, Spacing::control);
    layout->setSpacing(Spacing::detail);
    m_field = new SearchField(tr("Open Quickly"));
    m_field->lineEdit()->installEventFilter(this);
    layout->addWidget(m_field);

    m_list = new QListWidget;
    m_list->setAccessibleName(tr("Documents"));
    m_list->setFrameShape(QFrame::NoFrame);
    m_list->setStyleSheet(QStringLiteral("QListWidget { background: transparent; border: none; }"));
    m_list->setItemDelegate(new RowPainter(m_list));
    m_list->setFocusPolicy(Qt::NoFocus);
    m_list->setMouseTracking(true);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    layout->addWidget(m_list);
    m_message = note(QStringLiteral("quickOpenMessage"));
    layout->addWidget(m_message);
    m_note = note(QStringLiteral("quickOpenNote"));
    m_note->setText(tr("This folder is too large to search completely. Some documents may be missing."));
    layout->addWidget(m_note);

    connect(m_field, &SearchField::textChanged, this, &QuickOpen::search);
    connect(m_field, &SearchField::returnPressed, this, [this] { choose(m_list->currentRow()); });
    connect(m_list, &QListWidget::itemClicked, this, [this](QListWidgetItem *item) { choose(m_list->row(item)); });
    connect(m_index, &WorkspaceIndex::changed, this, &QuickOpen::search);
    connect(qApp, &QApplication::focusChanged, this, [this](QWidget *, QWidget *now) {
        if (now && now != this && !isAncestorOf(now) && now->window() == window())
            close(); // the focus is where the user put it
    });
    parent->installEventFilter(this);
}

void QuickOpen::open(const QString &query)
{
    m_index->refreshIfStale();
    m_field->setText(query);
    search();
    show();
    raise();
    m_field->focusField();
}

void QuickOpen::dismiss()
{
    emit dismissed();
    close();
}

void QuickOpen::search()
{
    QHash<QString, int> ranks;
    for (int i = 0; i < m_recents.size(); ++i)
        ranks.insert(storage::identity::canonicalPath(m_recents[i]), i);
    QList<workspace::Candidate> candidates = m_index->listing().documents;
    const QString root = storage::identity::canonicalPath(m_index->root());
    for (workspace::Candidate &candidate : candidates) {
        // Resolving every path would be slow. Listed ones only differ from
        // the canonical ones above the root, or behind a link.
        const auto rank = ranks.constFind(root + candidate.path.mid(m_index->root().size()));
        if (rank != ranks.constEnd()) {
            candidate.recentRank = *rank;
            ranks.erase(rank);
        }
    }
    for (auto rank = ranks.cbegin(); rank != ranks.cend(); ++rank) {
        const QString &path = m_recents[*rank];
        if (!QFileInfo(path).isFile())
            continue;
        const QString place = paths::folderLocation(path);
        candidates << workspace::Candidate(path, place, *rank);
    }

    m_list->clear();
    for (const workspace::Candidate &match : workspace::ranked(m_field->text(), candidates)) {
        auto *item = new QListWidgetItem(match.name(), m_list);
        const QString suffix = QFileInfo(match.path).suffix();
        item->setData(Qt::UserRole, match.path);
        item->setData(kLocation, match.location);
        item->setData(kSuffix, suffix);
        item->setData(Qt::AccessibleTextRole, QFileInfo(match.path).fileName());
        item->setData(Qt::AccessibleDescriptionRole, match.location);
        item->setToolTip(paths::location(match.path));
    }
    m_list->setCurrentRow(0);
    m_list->setVisible(m_list->count() > 0);
    m_list->setFixedHeight(qMin(kListHeight, m_list->count() * kRowHeight));
    m_message->setVisible(m_list->count() == 0);
    m_message->setText(!m_index->isReady()                 ? tr("Finding documents…")
                       : candidates.isEmpty()              ? tr("No documents in this folder")
                                                           : tr("No matching documents"));
    m_note->setVisible(m_index->listing().isTruncated);
    place();
}

void QuickOpen::place()
{
    const int width = qMin(kWidth, parentWidget()->width() - 2 * Spacing::block);
    setFixedWidth(width);
    layout()->activate();
    const int height = layout()->hasHeightForWidth() ? layout()->heightForWidth(width) : sizeHint().height();
    setGeometry((parentWidget()->width() - width) / 2, qMin(kTop, parentWidget()->height() / 8), width, height);
}

void QuickOpen::choose(int row)
{
    if (row < 0 || row >= m_list->count())
        return;
    const QString path = m_list->item(row)->data(Qt::UserRole).toString();
    dismiss();
    emit chosen(path);
}

bool QuickOpen::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == parentWidget() && event->type() == QEvent::Resize)
        place();
    if (watched != m_field->lineEdit() || (event->type() != QEvent::KeyPress && event->type() != QEvent::ShortcutOverride))
        return QFrame::eventFilter(watched, event);
    const int key = static_cast<QKeyEvent *>(event)->key();
    const int page = kListHeight / kRowHeight;
    int step = 0;
    if (key == Qt::Key_Escape) {
        event->accept();
        if (event->type() == QEvent::KeyPress)
            dismiss();
        return true;
    }
    if (key == Qt::Key_Down)
        step = 1;
    else if (key == Qt::Key_Up)
        step = -1;
    else if (key == Qt::Key_PageDown)
        step = page;
    else if (key == Qt::Key_PageUp)
        step = -page;
    if (!step)
        return QFrame::eventFilter(watched, event);
    event->accept();
    if (event->type() == QEvent::KeyPress && m_list->count() > 0)
        m_list->setCurrentRow(qBound(0, m_list->currentRow() + step, m_list->count() - 1));
    return true;
}

void QuickOpen::paintEvent(QPaintEvent *)
{
    const Palette p = currentPalette();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(p.lineStrong);
    painter.setBrush(p.page);
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), Metrics::cardRadius, Metrics::cardRadius);
}
