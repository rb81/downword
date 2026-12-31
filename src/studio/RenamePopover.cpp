#include "RenamePopover.h"

#include "FileOperations.h"
#include "studio/PreferencesControls.h"

#include <QFileInfo>
#include <QLineEdit>

namespace Studio {

RenamePopover::RenamePopover(QWidget *anchor, const QString &path) : Popover(anchor, 300), m_path(path)
{
    setObjectName(QStringLiteral("renamePopover"));
    const QFileInfo info(path);
    if (!info.suffix().isEmpty())
        m_suffix = QLatin1Char('.') + info.suffix();

    body()->setContentsMargins(Spacing::block, Spacing::block, Spacing::block, Spacing::block);
    body()->setSpacing(Spacing::group);
    body()->addWidget(Text::title(tr("Rename document"), this));

    auto *entry = new QVBoxLayout;
    entry->setSpacing(Spacing::control);
    auto *name = new QHBoxLayout;
    name->setSpacing(Spacing::detail);
    m_field = new TextField(tr("File name"), tr("File name"), this);
    m_field->edit()->setText(info.completeBaseName());
    name->addWidget(m_field, 1);
    if (!m_suffix.isEmpty())
        name->addWidget(new Text(m_suffix, &Palette::tertiary, Typography::body, QFont::Normal, this));
    entry->addLayout(name);
    m_note = Text::note({}, this);
    entry->addWidget(m_note);
    body()->addLayout(entry);

    auto *buttons = new QHBoxLayout;
    buttons->setSpacing(Spacing::control);
    buttons->addStretch(1);
    auto *cancel = new ActionButton(tr("Cancel"), ActionButton::Secondary, {}, this);
    connect(cancel, &QAbstractButton::clicked, this, &QWidget::close);
    buttons->addWidget(cancel);
    m_rename = new ActionButton(tr("Rename"), ActionButton::Primary, {}, this);
    m_rename->setObjectName(QStringLiteral("renameButton"));
    connect(m_rename, &QAbstractButton::clicked, this, &RenamePopover::submit);
    buttons->addWidget(m_rename);
    body()->addLayout(buttons);

    connect(m_field->edit(), &QLineEdit::textChanged, this, &RenamePopover::check);
    connect(m_field->edit(), &QLineEdit::returnPressed, this, &RenamePopover::submit);
    check();
    m_field->edit()->selectAll();
    m_field->edit()->setFocus();
}

QString RenamePopover::fileName() const
{
    return m_field->edit()->text().trimmed() + m_suffix;
}

void RenamePopover::check()
{
    const bool empty = m_field->edit()->text().trimmed().isEmpty();
    const QString problem = empty ? QString() : files::nameProblem(m_path, fileName());
    m_rename->setEnabled(!empty && problem.isEmpty() && fileName() != QFileInfo(m_path).fileName());
    m_note->setTint(problem.isEmpty() ? &Palette::secondary : &Palette::removed);
    m_note->setText(problem.isEmpty() ? tr("Its media folder moves with it, and its own links are updated.") : problem);
    if (isVisible())
        fit();
}

void RenamePopover::submit()
{
    if (!m_rename->isEnabled())
        return;
    const QString name = fileName();
    close();
    emit renameRequested(name);
}

} // namespace Studio
