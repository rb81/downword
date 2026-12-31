#include "DocumentsPane.h"

#include "studio/StudioIcons.h"
#include "studio/StudioTheme.h"
#include "DisplayPath.h"

#include <QDir>
#include <QFileInfo>
#include <QScrollArea>
#include <QVBoxLayout>

using namespace Studio;

DocumentsPane::DocumentsPane(QWidget *parent)
    : StudioPane(tr("Documents"), parent)
{
    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setStyleSheet(QStringLiteral(
                              "QScrollArea { background: transparent; border: none; }"
                              "QScrollArea > QWidget > QWidget { background: transparent; }"));
    contentLayout()->addWidget(scroll, 1);

    auto *content = new QWidget;
    m_stack = new QVBoxLayout(content);
    m_stack->setContentsMargins(Metrics::paneGutter, Metrics::paneGutter, Metrics::paneGutter,
                                Metrics::paneGutter);
    m_stack->setSpacing(0);

    m_filter = new SearchField(tr("Find a document…"), content);
    m_stack->addWidget(m_filter);
    m_stack->addSpacing(Spacing::group);

    m_rowsHolder = new QWidget(content);
    m_stack->addWidget(m_rowsHolder);
    m_stack->addStretch(1);

    scroll->setWidget(content);

    connect(m_filter, &SearchField::textChanged, this, [this] { rebuild(); });
    rebuild();
}

void DocumentsPane::setOpenDocuments(const QList<OpenDocumentInfo> &documents)
{
    m_documents = documents;
    rebuild();
}

void DocumentsPane::setRecents(const QStringList &paths)
{
    m_recents = paths;
    rebuild();
}

void DocumentsPane::refreshTheme()
{
    StudioPane::refreshTheme();
    rebuild();
}

bool DocumentsPane::matchesFilter(const QString &name, const QString &filter)
{
    return filter.isEmpty() || name.contains(filter, Qt::CaseInsensitive);
}

void DocumentsPane::rebuild()
{
    // The rows region is rebuilt wholesale; the filter field persists.
    const int holderIndex = m_stack->indexOf(m_rowsHolder);
    m_stack->removeWidget(m_rowsHolder);
    m_rowsHolder->deleteLater();

    m_rowsHolder = new QWidget;
    auto *rows = new QVBoxLayout(m_rowsHolder);
    rows->setContentsMargins(0, 0, 0, 0);
    rows->setSpacing(Spacing::row);
    m_stack->insertWidget(holderIndex, m_rowsHolder);

    const QString filter = m_filter->text().trimmed();
    const Palette p = currentPalette();
    bool showedAnything = false;

    // Open documents.
    for (const OpenDocumentInfo &doc : m_documents) {
        if (!matchesFilter(doc.title, filter))
            continue;
        showedAnything = true;

        auto *row = new PaneRow(m_rowsHolder);
        row->setLeadingIcon(QStringLiteral("page"), doc.active ? p.accent : p.secondary);
        row->setTitle(doc.title);
        row->titleLabel()->setStyleSheet(
            QStringLiteral("color: %1; font-size: %2pt; font-weight: %3;")
                .arg(p.ink.name())
                .arg(Typography::rowTitle)
                .arg(doc.active ? 600 : 500));
        row->setEdited(doc.edited);
        row->setSubtitle(doc.folder.isEmpty() ? tr("Not saved yet")
                                              : QStringLiteral("/%1").arg(doc.folder));
        row->setTrailingIcon(QStringLiteral("close"), tr("Close document"));
        row->setSelected(doc.active);
        row->setMinimumHeight(52);
        connect(row, &PaneRow::clicked, this, [this, doc] { emit tabActivated(doc.tabIndex); });
        connect(row, &PaneRow::trailingClicked, this,
                [this, doc] { emit tabCloseRequested(doc.tabIndex); });
        rows->addWidget(row);
    }

    // Recents.
    QStringList visibleRecents;
    for (const QString &path : m_recents) {
        if (matchesFilter(QFileInfo(path).fileName(), filter))
            visibleRecents.append(path);
    }
    if (!visibleRecents.isEmpty()) {
        if (showedAnything)
            rows->addSpacing(Spacing::block);
        auto *title = new SectionTitle(tr("Recent"), m_rowsHolder);
        rows->addWidget(title);

        auto *recentLayout = new QVBoxLayout;
        recentLayout->setContentsMargins(0, 0, 0, 0);
        recentLayout->setSpacing(Spacing::row);
        for (const QString &path : visibleRecents) {
            const QFileInfo info(path);
            auto *row = new PaneRow(m_rowsHolder);
            row->setLeadingIcon(QStringLiteral("page"), p.secondary);
            row->setTitle(info.fileName());
            row->setSubtitle(QStringLiteral("/%1").arg(paths::folderName(path)));
            row->setTrailingIcon(QStringLiteral("close"), tr("Remove from Recents"));
            row->setToolTip(paths::location(path));
            row->setMinimumHeight(52);
            connect(row, &PaneRow::clicked, this, [this, path] { emit recentActivated(path); });
            connect(row, &PaneRow::trailingClicked, this,
                    [this, path] { emit recentRemoveRequested(path); });
            recentLayout->addWidget(row);
        }
        rows->addLayout(recentLayout);
        showedAnything = true;
    }

    if (!showedAnything)
        rows->addWidget(new EmptyNote(tr("No matching documents."), false, m_rowsHolder));
}
