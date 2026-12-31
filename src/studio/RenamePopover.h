#pragma once

#include "studio/AssistantControls.h"

namespace Studio {

class ActionButton;
class Text;
class TextField;

// Asks for a document's new name. The extension is shown, and stays.
class RenamePopover : public Popover
{
    Q_OBJECT
public:
    RenamePopover(QWidget *anchor, const QString &path);

signals:
    void renameRequested(const QString &fileName);

private:
    void check();
    void submit();
    QString fileName() const;

    QString m_path;
    QString m_suffix; // with its period
    TextField *m_field;
    Text *m_note;
    ActionButton *m_rename;
};

} // namespace Studio
