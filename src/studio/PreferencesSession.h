#pragma once

#include "AppPreferences.h"

#include <QList>
#include <QObject>

#include <functional>

namespace Studio {

enum class PreferencesCategory { General, Documents, Assistant, Storage };
QString categoryTitle(PreferencesCategory category);

// One setting as the search field finds it.
struct PreferenceEntry
{
    QString id;
    PreferencesCategory category;
    QString section; // where choosing it scrolls to
    QString title;
    QString keywords;

    // Every word of the query has to appear somewhere.
    bool matches(const QString &query) const;
    static const QList<PreferenceEntry> &all();
};

// What the Settings page keeps back until the user applies it: the document
// defaults and an unfinished provider edit. Leaving with either one pending
// needs the user's answer first.
class PreferencesSession : public QObject
{
    Q_OBJECT
public:
    using QObject::QObject;

    void begin(const DocumentPreferences &defaults);

    const DocumentPreferences &draft() const { return m_draft; }
    const DocumentPreferences &baseline() const { return m_baseline; }
    void setDraft(const DocumentPreferences &draft);
    void revert() { setDraft(m_baseline); }

    bool hasDocumentChanges() const { return m_draft != m_baseline; }
    bool hasUnsavedProfile() const { return m_unsavedProfile; }
    void setUnsavedProfile(bool unsaved);
    bool hasPendingChanges() const { return hasDocumentChanges() || m_unsavedProfile; }

    // Runs `action` now, or once the pending changes are discarded.
    void requestNavigation(std::function<void()> action);
    bool isConfirmingNavigation() const { return m_confirming; }
    void cancelNavigation();
    void discardAndContinue();

    // Only the edited fields, so a draft can't overwrite what changed
    // elsewhere meanwhile.
    DocumentPreferences mergedOver(DocumentPreferences current) const;
    void adoptDefaults(const DocumentPreferences &defaults);
    void didApply(const DocumentPreferences &defaults);

signals:
    void changed();
    void confirmationRequested();
    void discarded(); // whoever holds an unfinished edit drops it

private:
    DocumentPreferences m_draft;
    DocumentPreferences m_baseline;
    bool m_unsavedProfile = false;
    bool m_confirming = false;
    std::function<void()> m_pending;
};

} // namespace Studio
