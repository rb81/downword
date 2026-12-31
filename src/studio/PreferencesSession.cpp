#include "PreferencesSession.h"

#include <QCoreApplication>
#include <QRegularExpression>

#include <algorithm>
#include <utility>

namespace Studio {

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("Preferences", text);
}

} // namespace

QString categoryTitle(PreferencesCategory category)
{
    switch (category) {
    case PreferencesCategory::General:
        return tr("General");
    case PreferencesCategory::Documents:
        return tr("Documents");
    case PreferencesCategory::Assistant:
        return tr("AI Assistant");
    case PreferencesCategory::Storage:
        break;
    }
    return tr("Storage & Privacy");
}

bool PreferenceEntry::matches(const QString &query) const
{
    static const QRegularExpression space(QStringLiteral("\\s+"));
    const QString text = title + QLatin1Char(' ') + keywords + QLatin1Char(' ') + categoryTitle(category);
    const QStringList words = query.split(space, Qt::SkipEmptyParts);
    return std::all_of(words.begin(), words.end(),
                       [&text](const QString &word) { return text.contains(word, Qt::CaseInsensitive); });
}

const QList<PreferenceEntry> &PreferenceEntry::all()
{
    using enum PreferencesCategory;
    const auto id = [](const char *text) { return QString::fromLatin1(text); };
    static const QList<PreferenceEntry> entries = {
        {id("appearance"), General, id("general-appearance"), tr("Appearance"), tr("System light dark theme interface")},
        {id("theme"), General, id("general-theme"), tr("Color Theme"), tr("Burnt Orange Ocean Garnet Marigold Iris Lagoon Graphite blue red yellow purple aqua dark gray grey colour accent")},
        {id("cursor"), General, id("general-cursor"), tr("Terminal Cursor"), tr("Thick blinking caret insertion point")},
        {id("resume"), General, id("general-opening"), tr("Resume last workspace and document"), tr("Startup launch restore folder")},
        {id("hidden-files"), General, id("general-opening"), tr("Show hidden files in file dialogs"), tr("Open invisible files")},
        {id("ai-folders"), General, id("general-opening"), tr("Show AI folders in workspace"), tr("Hidden agents claude cursor copilot codex")},
        {id("spelling"), General, id("writing-tools"), tr("Check spelling"), tr("Writing proofreading dictionary")},
        {id("body-font"), Documents, id("defaults-typeface"), tr("Body typeface"), tr("Font family")},
        {id("heading-font"), Documents, id("defaults-typeface"), tr("Heading typeface"), tr("Font family same as body")},
        {id("text-size"), Documents, id("defaults-page"), tr("Text size"), tr("Font points")},
        {id("page-format"), Documents, id("defaults-page"), tr("Page format"), tr("A4 Letter paper")},
        {id("direction"), Documents, id("defaults-page"), tr("Text direction"), tr("Left to right RTL LTR Arabic Hebrew")},
        {id("remote-images"), Documents, id("defaults-images"), tr("Load remote images"), tr("Network permission privacy pictures")},
        {id("ai-enabled"), Assistant, id("ai-enabled"), tr("Enable AI assistant"), tr("Privacy consent document context")},
        {id("ai-providers"), Assistant, id("ai-providers"), tr("Provider profiles and models"), tr("OpenAI Anthropic Gemini OpenRouter Ollama compatible default connection API key endpoint workspace favorites context limit tool rounds HTTP")},
        {id("ai-key"), Assistant, id("ai-key"), tr("Provider API key"), tr("Credentials keyring password add replace remove")},
        {id("ai-model"), Assistant, id("ai-model"), tr("Provider model"), tr("Favorites catalog exact model ID")},
        {id("ai-default"), Assistant, id("ai-default"), tr("Default provider profile"), tr("Make default connection")},
        {id("ai-endpoint"), Assistant, id("ai-endpoint"), tr("Provider endpoint"), tr("Custom URL server advanced connection")},
        {id("ai-workspace-id"), Assistant, id("ai-workspace-id"), tr("Anthropic workspace ID"), tr("Advanced provider")},
        {id("ai-rounds"), Assistant, id("ai-rounds"), tr("Maximum tool-use rounds"), tr("Max agent steps continue advanced")},
        {id("ai-context"), Assistant, id("ai-context"), tr("Context window override"), tr("Tokens detected custom limit advanced")},
        {id("ai-http"), Assistant, id("ai-http"), tr("Unencrypted HTTP connections"), tr("Insecure Ollama OpenAI compatible local network advanced")},
        {id("ai-metadata"), Assistant, id("ai-metadata"), tr("Model metadata"), tr("OpenRouter catalog update refresh context limits")},
        {id("storage-usage"), Storage, id("storage-usage"), tr("Storage usage"), tr("Disk space local data attachments recovery")},
        {id("retention"), Storage, id("storage-retention"), tr("Delete data after"), tr("Retention days never cleanup")},
        {id("missing-files"), Storage, id("storage-retention"), tr("Delete data for missing files"), tr("External drives cloud cleanup")},
        {id("cleanup"), Storage, id("storage-retention"), tr("Clean up now"), tr("Temporary images abandoned recovery drafts")},
        {id("history"), Storage, id("storage-history"), tr("Clear chats and AI version history"), tr("Delete conversations restore points checkpoints privacy")},
        {id("recents"), Storage, id("storage-lists"), tr("Clear recent documents and saved workspaces"), tr("History list folders privacy")},
    };
    return entries;
}

void PreferencesSession::begin(const DocumentPreferences &defaults)
{
    m_baseline = m_draft = defaults;
    m_unsavedProfile = false;
    m_confirming = false;
    m_pending = nullptr;
    emit changed();
}

void PreferencesSession::setDraft(const DocumentPreferences &draft)
{
    if (m_draft == draft)
        return;
    m_draft = draft;
    emit changed();
}

void PreferencesSession::setUnsavedProfile(bool unsaved)
{
    if (m_unsavedProfile == unsaved)
        return;
    m_unsavedProfile = unsaved;
    emit changed();
}

void PreferencesSession::requestNavigation(std::function<void()> action)
{
    if (!hasPendingChanges()) {
        action();
        return;
    }
    m_pending = std::move(action);
    m_confirming = true;
    emit confirmationRequested();
}

void PreferencesSession::cancelNavigation()
{
    m_pending = nullptr;
    m_confirming = false;
}

void PreferencesSession::discardAndContinue()
{
    const auto action = std::exchange(m_pending, nullptr);
    m_confirming = false;
    m_draft = m_baseline;
    m_unsavedProfile = false;
    emit discarded();
    emit changed();
    if (action)
        action();
}

DocumentPreferences PreferencesSession::mergedOver(DocumentPreferences current) const
{
    const auto merge = [&](auto field) {
        if (m_draft.*field != m_baseline.*field)
            current.*field = m_draft.*field;
    };
    merge(&DocumentPreferences::bodyFont);
    merge(&DocumentPreferences::headingFont);
    merge(&DocumentPreferences::fontSize);
    merge(&DocumentPreferences::pageFormat);
    merge(&DocumentPreferences::rightToLeft);
    merge(&DocumentPreferences::loadRemoteImages);
    return current;
}

void PreferencesSession::adoptDefaults(const DocumentPreferences &defaults)
{
    const DocumentPreferences merged = mergedOver(defaults);
    m_baseline = defaults;
    m_draft = merged;
    emit changed();
}

void PreferencesSession::didApply(const DocumentPreferences &defaults)
{
    m_baseline = m_draft = defaults;
    emit changed();
}

} // namespace Studio
