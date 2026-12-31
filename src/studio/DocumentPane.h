#pragma once

#include "DocumentStatistics.h"
#include "studio/StudioPaneComponents.h"

#include <QPointer>

#include <functional>

class DocumentTab;
class IdentityHeader;
struct DocumentPreferences;

namespace Studio {
class ActionButton;
class Text;
}

// Which file this is, its statistics, and how it is set. A choice applies at
// once, to this document only.
class DocumentPane : public StudioPane
{
    Q_OBJECT
public:
    explicit DocumentPane(QWidget *parent = nullptr);

    void setDocument(DocumentTab *tab);
    void setStatistics(const DocumentStatistics &statistics);
    void refreshTheme() override;

signals:
    void saveRequested();
    void renameRequested(QWidget *anchor);

private:
    void showFileMenu();
    void updateIdentity();
    void updateChoices();
    void change(const std::function<void(DocumentPreferences &)> &edit);

    QPointer<DocumentTab> m_tab;
    IdentityHeader *m_identity;
    Studio::Text *m_words;
    Studio::Text *m_characters;
    Studio::Text *m_readingTime;
    std::function<void(const DocumentPreferences &)> m_show;
    QWidget *m_choices;
    Studio::ActionButton *m_reset;
};
