#include "ProviderSettings.h"

#include "ModelPicker.h"
#include "PreferencesControls.h"
#include "PreferencesSession.h"
#include "StudioIcons.h"
#include "StudioPaneComponents.h"

#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QSpinBox>

#include <utility>

namespace Studio {

namespace {

QHBoxLayout *row(int spacing = Spacing::control)
{
    auto *layout = new QHBoxLayout;
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(spacing);
    return layout;
}

QVBoxLayout *column(QWidget *widget, int spacing = Spacing::control)
{
    auto *layout = new QVBoxLayout(widget);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(spacing);
    return layout;
}

struct StatusText
{
    QString summary;
    QString detail;
    Tint tint;
};

StatusText statusText(const ai::Settings &settings, const QString &id)
{
    const ai::ConnectionStatus status = settings.status(id);
    switch (status.state) {
    case ai::ConnectionStatus::Succeeded:
        return {ProviderSettings::tr("Connected"), ProviderSettings::tr("Connected · %1").arg(status.detail), &Palette::accent};
    case ai::ConnectionStatus::Failed:
        return {ProviderSettings::tr("Connection failed"), status.detail, &Palette::removed};
    case ai::ConnectionStatus::Testing:
        return {ProviderSettings::tr("Testing…"), ProviderSettings::tr("Testing…"), &Palette::secondary};
    case ai::ConnectionStatus::Untested:
        break;
    }
    if (settings.isConfigured(id))
        return {ProviderSettings::tr("Ready to test"), ProviderSettings::tr("Configured, not tested yet"), &Palette::secondary};
    return {ProviderSettings::tr("Needs setup"),
            ProviderSettings::tr("Setup incomplete. Check credentials, endpoint, and model."), &Palette::warning};
}

// Where the focus is, by a name that outlives a rebuild.
QString focusName(const QWidget *root)
{
    for (const QWidget *w = root->window()->focusWidget(); w && w != root; w = w->parentWidget())
        if (!w->objectName().isEmpty() && w->objectName() != QLatin1String("bareField"))
            return root->isAncestorOf(w) ? w->objectName() : QString();
    return {};
}

} // namespace

ProviderSettings::ProviderSettings(ai::Settings *settings, PreferencesSession *session, QWidget *parent)
    : QWidget(parent), m_settings(settings), m_session(session)
{
    column(this, 0);
    // Several changes in a row end in one rebuild, which never takes a
    // button out from under the pointer that is holding it.
    m_rebuild.setSingleShot(true);
    connect(&m_rebuild, &QTimer::timeout, this, [this] {
        if (QGuiApplication::mouseButtons() == Qt::NoButton)
            rebuild();
        else
            m_rebuild.start(50);
    });
    connect(settings, &ai::Settings::changed, this, [this] { m_rebuild.start(0); });
    connect(session, &PreferencesSession::discarded, this, &ProviderSettings::endEdit);
    rebuild();
}

void ProviderSettings::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    if (!m_showsProfile && m_settings->shouldShowMetadataNotice()) {
        m_settings->markMetadataNoticeShown();
        m_showsNotice = true;
        m_rebuild.start(0);
    }
    m_settings->loadCatalog(false, true);
}

void ProviderSettings::showList()
{
    m_target.clear();
    m_showsProfile = m_showsAdvanced = false;
    endEdit();
    rebuild();
    emit profileOpened();
}

void ProviderSettings::openSetting(const QString &sectionId)
{
    static const QSet<QString> advanced{QStringLiteral("ai-workspace-id"), QStringLiteral("ai-rounds"), QStringLiteral("ai-context")};
    static const QSet<QString> onList{QStringLiteral("ai-enabled"), QStringLiteral("ai-providers"), QStringLiteral("ai-metadata")};
    if (onList.contains(sectionId)) {
        showList();
        return;
    }
    m_target = sectionId;
    m_showsProfile = true;
    m_showsAdvanced = advanced.contains(sectionId);
    endEdit();
    rebuild();
}

void ProviderSettings::setActiveProfiles(const QSet<QString> &ids)
{
    if (m_activeProfiles == ids)
        return;
    m_activeProfiles = ids;
    m_rebuild.start(0);
}

bool ProviderSettings::isActive() const
{
    return m_activeProfiles.contains(m_settings->selectedId());
}

void ProviderSettings::navigate(std::function<void()> action)
{
    m_session->requestNavigation([this, action = std::move(action)] {
        endEdit();
        action();
    });
}

void ProviderSettings::openProfile(const QString &id)
{
    m_settings->select(id);
    m_target.clear();
    m_showsProfile = true;
    m_showsAdvanced = false;
    m_settings->loadCatalog(false, true);
    rebuild();
    emit profileOpened();
}

// -------------------------------------------------------------------- editing

void ProviderSettings::beginEdit(Field field, const QString &value)
{
    navigate([this, field, value] {
        m_edit = {field, value, value};
        m_focusEditor = true;
        m_rebuild.start(0);
    });
}

void ProviderSettings::changeEdit(const QString &text)
{
    m_edit.text = text;
    m_session->setUnsavedProfile(hasDraft());
    for (const auto &update : std::as_const(m_draftUpdates))
        update();
}

void ProviderSettings::endEdit()
{
    if (m_edit.field == Field::None)
        return;
    m_edit = {};
    m_session->setUnsavedProfile(false);
    m_rebuild.start(0);
}

bool ProviderSettings::canSave() const
{
    if (m_edit.field == Field::Key)
        return !m_edit.text.trimmed().isEmpty();
    if (m_edit.field != Field::Context)
        return true;
    bool ok = false;
    const int tokens = m_edit.text.trimmed().toInt(&ok);
    return ok && tokens >= ai::Settings::kMinimumContext && tokens <= ai::Settings::kMaximumContext;
}

void ProviderSettings::saveEdit()
{
    if (!canSave())
        return;
    const QString text = m_edit.text.trimmed();
    ai::Configuration configuration = m_settings->selected();
    switch (m_edit.field) {
    case Field::None:
        return;
    case Field::Key:
        m_settings->setAPIKey(text);
        if (!m_settings->errorMessage().isEmpty())
            return; // stays open, so the key doesn't have to be pasted again
        break;
    case Field::Context:
        m_settings->setContextOverride(text.toInt());
        break;
    case Field::Name:
        configuration.name = text;
        break;
    case Field::Endpoint:
        configuration.endpoint = text;
        break;
    case Field::Model:
        configuration.model = text;
        break;
    case Field::Workspace:
        configuration.anthropicWorkspaceID = text;
        break;
    }
    if (m_edit.field != Field::Key && m_edit.field != Field::Context)
        m_settings->update(configuration.normalized());
    const bool reload = m_edit.field == Field::Key || m_edit.field == Field::Endpoint;
    endEdit();
    if (reload)
        m_settings->loadCatalog();
}

void ProviderSettings::whenDraftChanges(std::function<void()> update)
{
    update();
    m_draftUpdates << std::move(update);
}

QWidget *ProviderSettings::editor(Field field, const QString &title, const QString &placeholder, const QString &saveLabel)
{
    auto *box = new QWidget;
    auto *layout = column(box);
    auto *line = row();
    auto *input = new TextField(title, placeholder);
    input->setObjectName(QStringLiteral("profileEditor"));
    input->edit()->setText(m_edit.text);
    line->addWidget(input, 1);
    if (field == Field::Key) {
        input->edit()->setFont(Typography::mono(Typography::body));
        input->edit()->setEchoMode(m_edit.revealed ? QLineEdit::Normal : QLineEdit::Password);
        const auto iconFor = [](bool revealed) { return revealed ? QStringLiteral("eye-off") : QStringLiteral("eye"); };
        const auto helpFor = [](bool revealed) { return revealed ? tr("Hide API key") : tr("Show API key"); };
        auto *reveal = new IconButton(iconFor(m_edit.revealed), helpFor(m_edit.revealed));
        connect(reveal, &QAbstractButton::clicked, input, [this, input, reveal, iconFor, helpFor] {
            m_edit.revealed = !m_edit.revealed;
            input->edit()->setEchoMode(m_edit.revealed ? QLineEdit::Normal : QLineEdit::Password);
            reveal->setIconName(iconFor(m_edit.revealed), helpFor(m_edit.revealed));
        });
        line->addWidget(reveal);
    }
    layout->addLayout(line);
    if (field == Field::Context) {
        auto *problem = Text::warning(tr("Enter a whole number from %1 to %2.")
                                          .arg(QLocale().toString(ai::Settings::kMinimumContext),
                                               QLocale().toString(ai::Settings::kMaximumContext)));
        layout->addWidget(problem);
        whenDraftChanges([this, problem] { problem->setVisible(!canSave()); });
    }
    auto *buttons = row();
    buttons->addStretch(1);
    auto *cancel = new ActionButton(tr("Cancel"));
    auto *save = new ActionButton(saveLabel, ActionButton::Primary);
    save->setObjectName(QStringLiteral("profileSave"));
    whenDraftChanges([this, save] { save->setEnabled(canSave()); });
    connect(cancel, &QAbstractButton::clicked, this, &ProviderSettings::endEdit);
    connect(save, &QAbstractButton::clicked, this, &ProviderSettings::saveEdit);
    connect(input->edit(), &QLineEdit::returnPressed, this, &ProviderSettings::saveEdit);
    connect(input->edit(), &QLineEdit::textEdited, this, &ProviderSettings::changeEdit);
    buttons->addWidget(cancel);
    buttons->addWidget(save);
    layout->addLayout(buttons);
    return box;
}

QWidget *ProviderSettings::editable(Field field, const QString &title, const QString &value, const QString &placeholder,
                                    bool prominent)
{
    if (m_edit.field == field)
        return editor(field, title, placeholder, tr("Save"));
    auto *box = new QWidget;
    auto *line = new QHBoxLayout(box);
    line->setContentsMargins(0, 0, 0, 0);
    line->setSpacing(Spacing::control);
    auto *text = new Text(value.isEmpty() ? placeholder : value, value.isEmpty() ? &Palette::secondary : &Palette::ink,
                          prominent ? Typography::paneTitle : Typography::body, prominent ? QFont::DemiBold : QFont::Normal);
    text->setWordWrap(true);
    text->setTextInteractionFlags(Qt::TextSelectableByMouse);
    text->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    line->addWidget(text, 1);
    auto *edit = new IconButton(QStringLiteral("edit"), tr("Edit %1").arg(title));
    edit->setObjectName(QStringLiteral("edit-") + title);
    connect(edit, &QAbstractButton::clicked, this, [this, field, value] { beginEdit(field, value); });
    line->addWidget(edit);
    return box;
}

// ---------------------------------------------------------------------- pages

void ProviderSettings::rebuild()
{
    m_rebuild.stop();
    const QString focused = focusName(this);
    int cursor = -1;
    if (const auto *field = findChild<TextField *>(QStringLiteral("profileEditor")))
        cursor = field->edit()->cursorPosition();
    m_draftUpdates.clear();

    auto *content = new QWidget(this);
    auto *pageLayout = column(content, Spacing::block);
    if (m_showsProfile)
        buildProfile(pageLayout);
    else
        buildList(pageLayout);
    if (m_content) {
        m_content->hide();
        m_content->deleteLater();
        layout()->removeWidget(m_content);
        // The old page lives until the next event; searches must not find it.
        for (QWidget *old : m_content->findChildren<QWidget *>())
            old->setObjectName({});
    }
    m_content = content;
    layout()->addWidget(content);
    content->show();

    if (std::exchange(m_focusEditor, false)) {
        if (auto *field = findChild<TextField *>(QStringLiteral("profileEditor"))) {
            field->edit()->setFocus();
            field->edit()->selectAll();
        }
    } else if (!focused.isEmpty()) {
        if (auto *widget = findChild<QWidget *>(focused)) {
            widget->setFocus();
            if (auto *field = qobject_cast<TextField *>(widget); field && cursor >= 0)
                field->edit()->setCursorPosition(cursor);
        }
    }
    emit rebuilt();
}

void ProviderSettings::buildList(QVBoxLayout *layout)
{
    auto *section = new QWidget;
    section->setObjectName(QStringLiteral("ai-providers"));
    auto *body = column(section, Spacing::group);
    auto *header = row();
    header->addWidget(Text::title(tr("Provider Profiles")), 1);
    auto *add = new ActionButton(tr("Add Provider"), ActionButton::Secondary, QStringLiteral("plus"));
    add->setObjectName(QStringLiteral("addProvider"));
    add->setCompact(true);
    connect(add, &QAbstractButton::clicked, this, [this, add] {
        auto *menu = new QMenu(this);
        menu->setAttribute(Qt::WA_DeleteOnClose);
        for (const ai::ProviderInfo &info : ai::providers())
            menu->addAction(QIcon(providerPixmap(info.id, Metrics::compactIcon)), info.displayName, this, [this, kind = info.kind] {
                navigate([this, kind] { openProfile(m_settings->addProvider(kind)); });
            });
        menu->popup(add->mapToGlobal(QPoint(0, add->height() + 4)));
    });
    header->addWidget(add);
    body->addLayout(header);

    auto *grid = new AdaptiveGrid(Metrics::preferencesProviderWidth);
    for (const ai::Configuration &configuration : m_settings->configurations()) {
        const StatusText status = statusText(*m_settings, configuration.id);
        const ai::ProviderInfo &info = ai::providerInfo(configuration.provider);
        auto *card = new ProviderCard({info.id, configuration.displayName(), info.displayName, status.summary, status.tint,
                                       configuration.id == m_settings->defaultId()});
        card->setToolTip(status.detail);
        connect(card, &QAbstractButton::clicked, this, [this, id = configuration.id] {
            navigate([this, id] { openProfile(id); });
        });
        grid->addWidget(card);
    }
    body->addLayout(grid);
    layout->addWidget(section);
    layout->addWidget(new Hairline);
    layout->addWidget(buildMetadata());
}

QWidget *ProviderSettings::buildMetadata()
{
    auto *section = new SettingSection(QStringLiteral("ai-metadata"), tr("Model Metadata"));
    QVBoxLayout *body = section->body();
    body->setSpacing(Spacing::group);
    if (m_showsNotice) {
        auto *notice = row(Spacing::group);
        notice->addWidget(Text::note(tr("Public model names and limits come from OpenRouter. This check sends no documents, prompts, or API keys.")), 1);
        auto *dismiss = new ActionButton(tr("Dismiss"), ActionButton::Link);
        connect(dismiss, &QAbstractButton::clicked, this, [this] {
            m_showsNotice = false;
            m_rebuild.start(0);
        });
        notice->addWidget(dismiss, 0, Qt::AlignTop);
        body->addLayout(notice);
    }
    const bool refreshing = m_settings->metadataState() == ai::Settings::MetadataState::Refreshing;
    const QString error = m_settings->metadataError();
    auto *line = row();
    auto *text = new QVBoxLayout;
    text->setSpacing(Spacing::detail);
    const QDateTime updated = m_settings->metadataUpdatedAt();
    text->addWidget(new Text(refreshing ? tr("Updating model metadata…")
                             : updated.isValid() ? tr("Updated %1").arg(relativeTime(updated)) : tr("Using bundled model metadata")));
    text->addWidget(Text::note(tr("OpenRouter · bundled fallback")));
    line->addLayout(text, 1);
    if (refreshing)
        line->addWidget(new Spinner);
    auto *update = new ActionButton(error.isEmpty() ? tr("Update") : tr("Retry"));
    update->setObjectName(QStringLiteral("updateMetadata"));
    update->setEnabled(!refreshing);
    connect(update, &QAbstractButton::clicked, this, [this] { m_settings->loadCatalog(true); });
    line->addWidget(update);
    body->addLayout(line);
    if (!error.isEmpty()) {
        body->addWidget(Text::warning(error));
        body->addWidget(Text::note(tr("The latest metadata on this computer is still in use.")));
    }
    return section;
}

void ProviderSettings::buildProfile(QVBoxLayout *layout)
{
    const ai::Configuration configuration = m_settings->selected();
    const ai::ProviderInfo &info = ai::providerInfo(configuration.provider);

    auto *back = new ActionButton(tr("Providers"), ActionButton::Link, QStringLiteral("chevron-left"));
    back->setObjectName(QStringLiteral("backToProviders"));
    connect(back, &QAbstractButton::clicked, this, [this] { navigate([this] { showList(); }); });
    layout->addWidget(back, 0, Qt::AlignLeft);

    auto *heading = row(Spacing::group);
    heading->addWidget(IconView::provider(info.id, Metrics::preferencesHeroIcon));
    auto *names = new QVBoxLayout;
    names->setSpacing(Spacing::detail);
    names->addWidget(editable(Field::Name, tr("Profile Name"), configuration.name, info.displayName, true));
    if (configuration.displayName() != info.displayName)
        names->addWidget(Text::note(info.displayName));
    heading->addLayout(names, 1);
    auto *standing = new QWidget;
    standing->setObjectName(QStringLiteral("ai-default"));
    auto *standingRow = new QHBoxLayout(standing);
    standingRow->setContentsMargins(0, 0, 0, 0);
    standingRow->setSpacing(Spacing::detail);
    if (configuration.id == m_settings->defaultId()) {
        standingRow->addWidget(new IconView(QStringLiteral("check"), &Palette::accent));
        standingRow->addWidget(new Text(tr("Default"), &Palette::accent));
    } else {
        auto *make = new ActionButton(tr("Make Default"));
        make->setObjectName(QStringLiteral("makeDefault"));
        connect(make, &QAbstractButton::clicked, m_settings, &ai::Settings::makeSelectedDefault);
        standingRow->addWidget(make);
    }
    heading->addWidget(standing);
    layout->addLayout(heading);

    layout->addWidget(buildConnection(configuration));
    layout->addWidget(buildModel(configuration));

    auto *advanced = new Disclosure(tr("Advanced"));
    advanced->setObjectName(QStringLiteral("advanced"));
    advanced->body()->addWidget(buildAdvanced(configuration));
    advanced->setExpanded(m_showsAdvanced);
    connect(advanced, &Disclosure::toggled, this, [this](bool expanded) { m_showsAdvanced = expanded; });
    layout->addWidget(advanced);
    layout->addWidget(new Hairline);

    auto *actions = row();
    auto *reset = new ActionButton(tr("Reset Profile"));
    reset->setObjectName(QStringLiteral("resetProfile"));
    connect(reset, &QAbstractButton::clicked, this, [this, name = configuration.displayName()] {
        confirm(this, tr("Reset %1?").arg(name),
                tr("Resets the endpoint, model, Anthropic workspace, maximum tool rounds, and HTTP permission. Keeps your profile name, API key, favorites, and model context overrides."),
                tr("Reset Profile"), [this] {
                    endEdit();
                    m_settings->resetSelected();
                    m_settings->loadCatalog();
                });
    });
    auto *remove = new ActionButton(tr("Delete Profile"), ActionButton::Destructive);
    remove->setObjectName(QStringLiteral("deleteProfile"));
    connect(remove, &QAbstractButton::clicked, this, [this, id = configuration.id, name = configuration.displayName()] {
        confirm(this, tr("Delete %1?").arg(name),
                tr("Removes this profile, its saved API key, favorites, and context overrides. This can't be undone. If it is the default, another profile becomes the default. Chats using this profile will use the default provider."),
                tr("Delete Profile"), [this, id] {
                    if (m_activeProfiles.contains(id))
                        return;
                    m_settings->remove(id);
                    if (!m_settings->find(id))
                        showList();
                });
    });
    whenDraftChanges([this, reset, remove] {
        reset->setEnabled(!hasDraft());
        reset->setToolTip(hasDraft() ? tr("Save or cancel your changes before resetting this profile.")
                                     : tr("Restore connection and model defaults; keep the API key."));
        const bool last = m_settings->configurations().size() < 2;
        remove->setEnabled(!hasDraft() && !last && !isActive());
        remove->setToolTip(isActive() ? tr("Stop the active request before deleting this profile.")
                           : hasDraft() ? tr("Save or cancel your changes before deleting this profile.")
                           : last ? tr("At least one provider profile must remain.") : tr("Delete this provider profile."));
    });
    actions->addWidget(reset);
    actions->addStretch(1);
    actions->addWidget(remove);
    layout->addLayout(actions);
}

QWidget *ProviderSettings::buildConnection(const ai::Configuration &configuration)
{
    const ai::ProviderInfo &info = ai::providerInfo(configuration.provider);
    auto *card = new Card;
    auto *body = new QVBoxLayout(card);
    body->setContentsMargins(Spacing::block, Spacing::block, Spacing::block, Spacing::block);
    body->setSpacing(Spacing::block);
    body->addWidget(Text::title(tr("Connection")));
    // Reading the key can itself fail, so it comes before the message.
    if (info.requiresAPIKey)
        m_settings->apiKey(configuration.id);
    if (const QString error = m_settings->errorMessage(); !error.isEmpty()) {
        auto *text = new Text(error, &Palette::removed);
        text->setWordWrap(true);
        body->addWidget(text);
    }
    QWidget *key = info.requiresAPIKey ? buildKey() : Text::note(tr("No API key required."));
    key->setObjectName(QStringLiteral("ai-key"));
    body->addWidget(key);

    auto *endpoint = new QWidget;
    endpoint->setObjectName(QStringLiteral("ai-endpoint"));
    auto *endpointBody = column(endpoint, Spacing::detail);
    endpointBody->addWidget(Text::note(tr("Endpoint")));
    endpointBody->addWidget(editable(Field::Endpoint, tr("Endpoint"), configuration.endpoint, info.defaultEndpoint));
    endpoint->setToolTip(tr("Leave empty to use the provider's default endpoint."));
    if (configuration.provider == ai::ProviderKind::OpenAICompatible)
        endpointBody->addWidget(Text::note(tr("Use an API base URL ending in /v1, or a full Chat Completions endpoint.")));
    body->addWidget(endpoint);

    if (configuration.requiresInsecureHTTPAcknowledgement()) {
        auto *http = new QWidget;
        http->setObjectName(QStringLiteral("ai-http"));
        auto *httpBody = column(http, Spacing::detail);
        auto *allow = new CheckBox(tr("Allow unencrypted remote HTTP connections (insecure)"));
        allow->setObjectName(QStringLiteral("allowHTTP"));
        allow->setChecked(configuration.allowInsecureHTTP);
        connect(allow, &QAbstractButton::clicked, this, [this](bool on) {
            ai::Configuration changed = m_settings->selected();
            changed.allowInsecureHTTP = on;
            m_settings->update(changed);
        });
        httpBody->addWidget(allow, 0, Qt::AlignLeft);
        httpBody->addWidget(Text::note(tr("Requests and credentials can be read in transit. Changing the endpoint clears this permission.")));
        body->addWidget(http);
    } else if (m_target == QLatin1String("ai-http")) {
        auto *note = Text::note(tr("HTTP acknowledgement is needed only for unencrypted remote Ollama or OpenAI-compatible endpoints."));
        note->setObjectName(QStringLiteral("ai-http"));
        body->addWidget(note);
    }

    QString problem;
    const auto kind = configuration.validate(m_settings->apiKey(configuration.id), &problem);
    if (kind == ai::Configuration::Problem::Endpoint || kind == ai::Configuration::Problem::WorkspaceID)
        body->addWidget(Text::warning(problem));

    const bool testing = m_settings->status(configuration.id).state == ai::ConnectionStatus::Testing;
    auto *line = row();
    if (testing)
        line->addWidget(new Spinner);
    auto *text = new QVBoxLayout;
    text->setSpacing(Spacing::detail);
    const StatusText status = statusText(*m_settings, configuration.id);
    auto *detail = Text::note(status.detail);
    detail->setObjectName(QStringLiteral("connectionStatus"));
    detail->setTint(status.tint);
    detail->setTextInteractionFlags(Qt::TextSelectableByMouse);
    text->addWidget(detail);
    text->addWidget(Text::note(tr("No document sent. Provider charges may apply.")));
    line->addLayout(text, 1);
    auto *test = new ActionButton(tr("Test Connection"));
    test->setObjectName(QStringLiteral("testConnection"));
    whenDraftChanges([this, test, testing] { test->setEnabled(!testing && !hasDraft()); });
    connect(test, &QAbstractButton::clicked, m_settings, &ai::Settings::testConnection);
    line->addWidget(test);
    body->addLayout(line);
    return card;
}

QWidget *ProviderSettings::buildKey()
{
    auto *box = new QWidget;
    auto *body = column(box);
    if (m_edit.field == Field::Key) {
        body->addWidget(Text::note(tr("API Key")));
        body->addWidget(editor(Field::Key, tr("API Key"), tr("Paste your API key"), tr("Save")));
        return box;
    }
    const QString key = m_settings->apiKey(m_settings->selectedId());
    auto *line = row();
    auto *text = new QVBoxLayout;
    text->setSpacing(Spacing::detail);
    text->addWidget(new Text(tr("API Key")));
    text->addWidget(Text::note(tr("Saved in the system keyring")));
    line->addLayout(text, 1);
    auto *state = new Text(key.isEmpty() ? tr("Not set") : QStringLiteral("•••• ") + key.right(4), &Palette::secondary);
    if (!key.isEmpty())
        state->setFont(Typography::mono(Typography::body));
    line->addWidget(state);
    auto *change = new ActionButton(key.isEmpty() ? tr("Add API Key") : tr("Replace API Key"));
    change->setObjectName(QStringLiteral("changeKey"));
    connect(change, &QAbstractButton::clicked, this, [this] { beginEdit(Field::Key, {}); });
    line->addWidget(change);
    if (!key.isEmpty()) {
        auto *remove = new IconButton(QStringLiteral("trash"), isActive() ? tr("Stop the active request before removing its API key.")
                                                                        : tr("Remove API key"));
        remove->setObjectName(QStringLiteral("removeKey"));
        remove->setEnabled(!isActive());
        connect(remove, &QAbstractButton::clicked, this, [this] {
            confirm(this, tr("Remove saved API key?"),
                    tr("This removes the saved credential for this profile only. You will need to enter it again to connect."),
                    tr("Remove API Key"), [this] {
                        if (!isActive())
                            m_settings->setAPIKey({});
                    });
        });
        line->addWidget(remove);
    }
    body->addLayout(line);
    return box;
}

QWidget *ProviderSettings::buildModel(const ai::Configuration &configuration)
{
    auto *section = new SettingSection(QStringLiteral("ai-model"), tr("Model"));
    section->body()->setSpacing(Spacing::control);
    auto *line = row();
    auto *value = editable(Field::Model, tr("Model Identifier"), configuration.model,
                           ai::providerInfo(configuration.provider).defaultModel.isEmpty()
                               ? tr("No model chosen") : ai::providerInfo(configuration.provider).defaultModel);
    value->setToolTip(tr("Enter an exact model identifier, or leave empty to use the provider's default."));
    line->addWidget(value, 1);
    auto *browse = new ActionButton(tr("Browse…"));
    browse->setObjectName(QStringLiteral("browseModels"));
    browse->setToolTip(tr("Browse Models & Favorites"));
    browse->setEnabled(m_edit.field == Field::None);
    connect(browse, &QAbstractButton::clicked, this, &ProviderSettings::browseModels);
    m_browseButton = browse;
    line->addWidget(browse, 0, Qt::AlignTop);
    section->body()->addLayout(line);
    if (m_settings->catalogState() == ai::Settings::CatalogState::Loading) {
        auto *loading = row();
        loading->addWidget(new Spinner);
        loading->addWidget(Text::note(tr("Loading model catalog…")), 1);
        section->body()->addLayout(loading);
    } else if (m_settings->catalogState() == ai::Settings::CatalogState::Failed) {
        section->body()->addWidget(Text::warning(tr("The model list couldn't be loaded. You can still enter an exact model ID.")));
        auto *retry = new ActionButton(tr("Retry Model Catalog"));
        connect(retry, &QAbstractButton::clicked, this, [this] { m_settings->loadCatalog(true); });
        section->body()->addWidget(retry, 0, Qt::AlignLeft);
    }
    return section;
}

void ProviderSettings::browseModels()
{
    auto *picker = new ModelPicker(m_settings, ModelPicker::InSettings, m_settings->selectedId(),
                                   m_settings->selected().resolvedModel(), this);
    picker->setWindowFlags(Qt::Popup);
    picker->setAttribute(Qt::WA_DeleteOnClose);
    connect(picker, &ModelPicker::closeRequested, picker, &QWidget::close);
    connect(picker, &ModelPicker::chosen, this, [this, picker](const QString &id, const QString &model) {
        m_settings->select(id);
        m_settings->selectModel(model);
        picker->close();
    });
    if (m_browseButton)
        picker->move(m_browseButton->mapToGlobal(QPoint(m_browseButton->width() - picker->width(), m_browseButton->height() + 4)));
    picker->show();
    picker->setFocus();
}

QWidget *ProviderSettings::buildAdvanced(const ai::Configuration &configuration)
{
    auto *box = new QWidget;
    auto *layout = column(box, 0);
    auto *behavior = new SettingSection({}, tr("Behavior"));
    if (configuration.provider == ai::ProviderKind::Anthropic) {
        auto *workspace = new QWidget;
        workspace->setObjectName(QStringLiteral("ai-workspace-id"));
        auto *body = column(workspace, Spacing::detail);
        body->addWidget(Text::note(tr("Anthropic Workspace ID")));
        body->addWidget(editable(Field::Workspace, tr("Anthropic Workspace ID"), configuration.anthropicWorkspaceID,
                                 QStringLiteral("wrkspc_…")));
        behavior->body()->addWidget(workspace);
    } else if (m_target == QLatin1String("ai-workspace-id")) {
        auto *note = Text::note(tr("Workspace IDs are available only for Anthropic profiles."));
        note->setObjectName(QStringLiteral("ai-workspace-id"));
        behavior->body()->addWidget(note);
    }
    auto *rounds = new Stepper(tr("Maximum tool rounds"), 1, 50);
    rounds->setObjectName(QStringLiteral("toolRounds"));
    rounds->setFocusProxy(rounds->field());
    rounds->setValue(configuration.resolvedMaxToolCallRounds());
    connect(rounds, &Stepper::valueChanged, this, [this](int value) {
        ai::Configuration changed = m_settings->selected();
        changed.maxToolCallRounds = value;
        m_settings->update(changed);
    });
    auto *roundsRow = new SettingRow(tr("Maximum tool rounds"),
                                     tr("Rounds of tool use before the assistant offers to continue."), rounds);
    roundsRow->setObjectName(QStringLiteral("ai-rounds"));
    behavior->body()->addWidget(roundsRow);
    layout->addWidget(behavior);
    layout->addWidget(buildContext(configuration));
    return box;
}

QWidget *ProviderSettings::buildContext(const ai::Configuration &configuration)
{
    auto *section = new SettingSection(QStringLiteral("ai-context"), tr("Context Window"));
    section->body()->setSpacing(Spacing::control);
    const ai::ContextResolution context = m_settings->context(configuration);
    const auto source = [&] {
        switch (context.source) {
        case ai::ContextResolution::UserOverride:
            return tr("Manual override");
        case ai::ContextResolution::Catalog:
            return tr("Provider catalog");
        case ai::ContextResolution::Matched:
            return tr("Matched model metadata");
        case ai::ContextResolution::Assumed:
            break;
        }
        return tr("Estimated default");
    }();
    auto *line = row();
    line->addWidget(new Text(tr("%1 tokens").arg(QLocale().toString(context.tokens))));
    line->addWidget(new Text(source, &Palette::secondary, Typography::small), 1);
    section->body()->addLayout(line);
    if (m_edit.field == Field::Context) {
        section->body()->addWidget(editor(Field::Context, tr("Context limit"), tr("Tokens"), tr("Save Limit")));
        section->body()->addWidget(Text::note(tr("Override for this model and profile only.")));
        return section;
    }
    const int override = m_settings->contextOverride();
    auto *buttons = row();
    auto *edit = new ActionButton(override ? tr("Edit Override") : tr("Override Detected Limit"));
    edit->setObjectName(QStringLiteral("overrideContext"));
    connect(edit, &QAbstractButton::clicked, this,
            [this, tokens = context.tokens] { beginEdit(Field::Context, QString::number(tokens)); });
    buttons->addWidget(edit);
    if (override) {
        auto *detected = new ActionButton(tr("Use Detected Limit"));
        connect(detected, &QAbstractButton::clicked, this, [this] { m_settings->setContextOverride(0); });
        buttons->addWidget(detected);
    }
    buttons->addStretch(1);
    section->body()->addLayout(buttons);
    return section;
}

} // namespace Studio
