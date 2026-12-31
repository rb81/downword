#pragma once

#include "PreferencesControls.h"

namespace Studio {

// A notice across the top of the editor, with one thing to do about it.
class Banner : public QWidget
{
    Q_OBJECT
public:
    // No icon shows a spinner, for work under way.
    Banner(const QString &iconName, const QString &action, ActionButton::Kind kind,
           const QString &actionIcon = {}, QWidget *parent = nullptr);
    void setText(const QString &text);
    void setDismissible(const QString &help);

signals:
    void actionRequested();
    void dismissed();

protected:
    void paintEvent(QPaintEvent *) override;

private:
    class QLabel *m_text;
};

} // namespace Studio
