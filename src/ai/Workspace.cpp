#include "Workspace.h"

#include "AttachmentImport.h"
#include "ContextBudget.h"
#include "Diff.h"
#include "DocumentTab.h"

#include <QSet>

#include <algorithm>

namespace ai {

namespace {

ChangeSummary changeBetween(const QString &before, const QString &after, const QUuid &checkpointId)
{
    ChangeSummary change;
    change.checkpointId = checkpointId;
    for (const DiffLine &line : diffLines(before, after)) {
        change.insertions += line.kind == DiffLine::Insertion;
        change.deletions += line.kind == DiffLine::Deletion;
    }
    return change;
}

QString titleFrom(const QString &request)
{
    const QString line = request.trimmed().section(QLatin1Char('\n'), 0, 0).trimmed();
    return line.size() > 48 ? line.left(48) + QChar(0x2026) : line;
}

// The request a compacted chat started with stays in what the model is sent.
const Message *openingRequest(const QList<Message> &messages, int summarizedCount)
{
    for (int i = 0; i < qMin(summarizedCount, int(messages.size())); ++i)
        if (messages[i].role == Message::User && !messages[i].text().isEmpty())
            return &messages[i];
    return nullptr;
}

void addIds(QSet<QUuid> *ids, const QList<QUuid> &more)
{
    for (const QUuid &id : more)
        ids->insert(id);
}

QSet<QUuid> historyAttachments(const QList<Message> &messages, const QString &summary, int summarizedCount)
{
    QSet<QUuid> ids;
    const int start = summary.isEmpty() ? 0 : summarizedCount;
    if (start)
        if (const Message *first = openingRequest(messages, start))
            addIds(&ids, first->attachmentIds);
    for (int i = start; i < messages.size(); ++i)
        if (messages[i].role == Message::User && !messages[i].text().isEmpty())
            addIds(&ids, messages[i].attachmentIds);
    return ids;
}

// Replay items only mean something to the provider that made them; Gemini's
// are valid across its own models.
bool replayItemsStillValid(const Configuration &before, const Configuration &now)
{
    if (before.provider != now.provider || before.resolvedEndpoint() != now.resolvedEndpoint())
        return false;
    return now.provider == ProviderKind::Gemini
        || (before.id == now.id && before.resolvedModel() == now.resolvedModel());
}

bool hasImage(const QList<Attachment> &attachments)
{
    return std::any_of(attachments.begin(), attachments.end(), [](const Attachment &a) { return a.isImage(); });
}

} // namespace

Workspace::Workspace(Settings *settings, DocumentTab *document, ChatClient *client,
                     const SessionStore &store, QObject *parent)
    : QObject(parent), m_settings(settings), m_document(document),
      m_client(client ? client : new ChatClient(this)), m_agent(new Agent(m_client, this)), m_store(store)
{
    m_writer.setMaxThreadCount(1);
    m_textTimer.setSingleShot(true);
    m_textTimer.setInterval(60);
    connect(&m_textTimer, &QTimer::timeout, this, &Workspace::flushText);
    connect(m_agent, &Agent::activity, this, [this](const QString &description) {
        flushText();
        if (Message *message = activeMessage()) {
            message->appendActivity(description);
            emit messageChanged(message->id);
        }
    });
    connect(m_agent, &Agent::contentReceived, this, &Workspace::appendText);
    connect(m_agent, &Agent::edited, this, [this](const QString &, const QString &after) { turnEdited(after); });
    connect(m_agent, &Agent::progressed, this, &Workspace::turnProgressed);
    connect(m_agent, &Agent::finished, this, &Workspace::turnFinished);
    connect(m_agent, &Agent::failed, this, &Workspace::turnFailed);
    connect(document, &DocumentTab::titleChanged, this, &Workspace::bind);
    bind();
}

Workspace::~Workspace()
{
    m_agent->cancel();
    flush();
}

// MARK: - Session

void Workspace::bind()
{
    if (!m_document)
        return;
    const QUuid documentId = m_document->documentId();
    const QString path = m_document->filePath();
    const QString identity = storage::identity::key(path, documentId);
    if (identity == m_identity && documentId == m_documentId)
        return;
    const bool moved = !m_identity.isEmpty() && documentId == m_documentId && !path.isEmpty();
    // A save keeps the turn going: only the place its history is kept changes.
    if (!moved)
        stop();
    flush();

    SessionState state;
    QString error;
    const bool loaded = moved ? m_store.migrate(m_identity, identity, &state, &error)
        : path.isEmpty()      ? m_store.load(identity, &state, &error)
                              : m_store.loadAdoptingOrphans(identity, path, &state, &error);
    m_identity = identity;
    m_documentId = documentId;
    m_filePath = path;
    setSystemError(loaded ? QString() : tr("AI history could not be loaded: %1").arg(error));
    m_store.touch(identity, path);
    if (moved && !loaded) {
        // What is open stays, and is written to the new place.
        persist();
    } else if (moved) {
        // The merged history gains this document's chats; the one being
        // written is newer here than on disk.
        for (Chat &chat : state.chats)
            if (const Chat *current = this->chat(chat.id))
                chat = *current;
        // An empty new chat isn't on disk.
        if (const Chat *current = currentChat();
            current && std::none_of(state.chats.begin(), state.chats.end(),
                                    [&](const Chat &chat) { return chat.id == current->id; }))
            state.chats.append(*current);
        m_state = state;
        if (!currentChat())
            openLatestChat();
        persist();
    } else {
        m_state = loaded ? state : SessionState();
        m_state.pruneAttachments();
        openLatestChat();
    }
    emit changed();
}

void Workspace::openLatestChat()
{
    const QList<const Chat *> sorted = chatsByDate();
    m_chatId = sorted.isEmpty() ? QUuid() : sorted.first()->id;
}

void Workspace::discardUntitledSession()
{
    if (m_identity.isEmpty() || !storage::identity::isUntitled(m_identity))
        return;
    stop();
    waitForWrites();
    m_store.clear(m_identity);
    m_identity.clear();
    m_documentId = QUuid();
    resetHistory(true);
}

void Workspace::persist()
{
    if (m_identity.isEmpty())
        return;
    m_unwritten = true;
    SessionState state = m_state;
    state.pruneAttachments();
    m_writer.start([this, state, generation = ++*m_generation, counter = m_generation, store = m_store,
                    identity = m_identity, path = m_filePath] {
        // A newer state is queued behind this one.
        if (*counter != generation)
            return;
        QString error;
        const bool saved = store.save(state, identity, &error);
        if (saved)
            store.touch(identity, path);
        // The destructor waits for this thread, so `this` is still there.
        QMetaObject::invokeMethod(this, [this, saved, error, generation] {
            if (!saved)
                setSystemError(tr("AI history could not be saved: %1").arg(error));
            else if (*m_generation == generation)
                m_unwritten = false;
        });
    });
}

void Workspace::waitForWrites()
{
    ++*m_generation;
    m_writer.waitForDone();
    m_unwritten = false;
}

void Workspace::flush()
{
    if (!m_unwritten)
        return;
    waitForWrites();
    SessionState state = m_state;
    state.pruneAttachments();
    QString error;
    if (m_store.save(state, m_identity, &error))
        m_store.touch(m_identity, m_filePath);
    else
        setSystemError(tr("AI history could not be saved: %1").arg(error));
}

void Workspace::setSystemError(const QString &error)
{
    if (m_systemError == error)
        return;
    m_systemError = error;
    emit changed();
}

void Workspace::dismissSystemError() { setSystemError({}); }

// MARK: - State

QList<const Chat *> Workspace::chatsByDate() const
{
    QList<const Chat *> sorted;
    for (const Chat &chat : m_state.chats)
        sorted.append(&chat);
    std::stable_sort(sorted.begin(), sorted.end(),
                     [](const Chat *a, const Chat *b) { return a->updatedAt > b->updatedAt; });
    return sorted;
}

Chat *Workspace::chat(const QUuid &id)
{
    for (Chat &chat : m_state.chats)
        if (chat.id == id)
            return &chat;
    return nullptr;
}

const Chat *Workspace::currentChat() const
{
    for (const Chat &chat : m_state.chats)
        if (chat.id == m_chatId)
            return &chat;
    return nullptr;
}

DocumentTab *Workspace::document() const { return m_document; }

QString Workspace::currentTitle() const
{
    const Chat *chat = currentChat();
    return chat ? chat->title : tr("New Chat");
}

QList<Message> Workspace::messages() const
{
    const Chat *chat = currentChat();
    return chat ? chat->transcript : QList<Message>();
}

std::optional<TokenUsage> Workspace::usage() const
{
    const Chat *chat = currentChat();
    return chat ? chat->usage : std::nullopt;
}

const Checkpoint *Workspace::checkpoint(const QUuid &id) const
{
    for (const Checkpoint &checkpoint : m_state.checkpoints)
        if (checkpoint.id == id)
            return &checkpoint;
    return nullptr;
}

QList<Attachment> Workspace::attachments(const QList<QUuid> &ids) const
{
    QList<Attachment> found;
    for (const QUuid &id : ids)
        for (const Attachment &attachment : m_state.attachments)
            if (attachment.id == id)
                found.append(attachment);
    return found;
}

QList<Attachment> Workspace::reusableAttachments() const
{
    QSet<QUuid> elsewhere;
    for (const Chat &chat : m_state.chats)
        if (chat.id != m_chatId)
            for (const Message &message : chat.transcript)
                addIds(&elsewhere, message.attachmentIds);
    QList<Attachment> found = referenced(elsewhere);
    std::sort(found.begin(), found.end(),
              [](const Attachment &a, const Attachment &b) { return a.createdAt > b.createdAt; });
    return found;
}

QList<Attachment> Workspace::referenced(const QSet<QUuid> &ids) const
{
    QList<Attachment> found;
    for (const Attachment &attachment : m_state.attachments)
        if (ids.contains(attachment.id))
            found.append(attachment);
    return found;
}

QByteArray Workspace::imageData(const Attachment &attachment) const
{
    return attachment.imageData.isEmpty() ? m_store.imageData(attachment, m_identity) : attachment.imageData;
}

bool Workspace::hydrate(QList<Attachment> *attachments, QString *error) const
{
    for (Attachment &attachment : *attachments) {
        if (!attachment.isImage())
            continue;
        attachment.imageData = imageData(attachment);
        if (attachment.imageData.isEmpty()) {
            *error = tr("An image attachment could not be loaded: %1").arg(attachment.filename);
            return false;
        }
    }
    return true;
}

int Workspace::contextCharacters(const Configuration &configuration) const
{
    return qBound(4'000, m_settings->context(configuration).tokens * 2, 20'000);
}

Configuration Workspace::effectiveConfiguration() const
{
    const Chat *chat = currentChat();
    const Configuration *own = chat ? m_settings->find(chat->configurationId) : nullptr;
    if (!own)
        return m_settings->defaultConfiguration();
    Configuration configuration = *own;
    if (!chat->model.isEmpty())
        configuration.model = chat->model;
    return configuration;
}

void Workspace::selectConfiguration(const QString &configurationId, const QString &model)
{
    Chat &chat = ensureChat();
    chat.configurationId = configurationId;
    chat.model = model;
    persist();
    emit changed();
}

QList<ChatMessage> Workspace::buildHistory(const QList<Message> &messages, const QString &summary,
                                           int summarizedCount, const QList<Attachment> &attachments)
{
    const auto userMessage = [&attachments](const Message &message) {
        QList<Attachment> own;
        for (const QUuid &id : message.attachmentIds)
            for (const Attachment &attachment : attachments)
                if (attachment.id == id)
                    own.append(attachment);
        return userChatMessage(message.text(), own);
    };
    QList<ChatMessage> history;
    int start = 0;
    if (!summary.isEmpty()) {
        start = summarizedCount;
        if (const Message *first = openingRequest(messages, summarizedCount))
            history.append(userMessage(*first));
        history.append(ChatMessage{QStringLiteral("assistant"),
                                   QStringLiteral("Summary of earlier turns in this chat, compacted to save context:\n")
                                       + summary});
    }
    for (int i = start; i < messages.size(); ++i) {
        const QString text = messages[i].text();
        if (text.isEmpty())
            continue;
        history.append(messages[i].role == Message::User ? userMessage(messages[i])
                                                         : ChatMessage{QStringLiteral("assistant"), text});
    }
    return history;
}

// MARK: - Turns

void Workspace::setWorking(bool working)
{
    const bool was = isWorking();
    m_working = working;
    if (!working)
        m_preparing = false;
    if (was != isWorking())
        emit workingChanged();
}

void Workspace::send(const QString &request, const QList<QUuid> &existingAttachments,
                     const QList<Attachment> &newAttachments, Sent done)
{
    const QString trimmed = request.trimmed();
    if (trimmed.isEmpty())
        return done(false, tr("Write a request before sending attachments."));
    if (isWorking())
        return done(false, tr("Wait for the current response to finish."));
    m_preparing = true;
    emit workingChanged();
    const int revision = m_revision;
    // The model's limits decide what fits, so they are looked up first.
    m_settings->ensureModelMetadata(
        effectiveConfiguration(),
        [self = QPointer(this), revision, trimmed, existingAttachments, newAttachments, done] {
            if (!self)
                return;
            if (self->m_revision != revision || !self->m_document)
                return done(false, {});
            self->sendPrepared(trimmed, existingAttachments, newAttachments, done);
        });
}

void Workspace::sendPrepared(const QString &request, const QList<QUuid> &existing,
                             const QList<Attachment> &added, const Sent &done)
{
    const auto refuse = [this, &done](const QString &reason) {
        setWorking(false);
        done(false, reason);
    };
    QList<QUuid> ids = existing;
    for (const Attachment &attachment : added)
        ids.append(attachment.id);
    if (ids.size() > AttachmentImport::kMaxPerMessage)
        return refuse(tr("Add no more than %1 files to one message.").arg(AttachmentImport::kMaxPerMessage));
    if (QSet<QUuid>(ids.begin(), ids.end()).size() != ids.size())
        return refuse(tr("Each file can be attached only once per message."));
    QList<Attachment> sent = attachments(existing);
    if (sent.size() != existing.size())
        return refuse(tr("One or more attachments are no longer available."));
    for (const Attachment &attachment : added)
        if (attachment.isImage() && attachment.imageData.isEmpty())
            return refuse(tr("The image data for %1 is no longer available.").arg(attachment.filename));
    sent += added;

    const Configuration configuration = effectiveConfiguration();
    const QString key = m_settings->apiKey(configuration.id);
    QString error;
    if (configuration.validate(key, &error) != Configuration::Problem::None)
        return refuse(error);

    const Chat before = currentChat() ? *currentChat() : Chat();
    QList<Attachment> earlier =
        referenced(historyAttachments(before.transcript, before.contextSummary, before.summarizedCount));
    if (!hydrate(&sent, &error) || !hydrate(&earlier, &error))
        return refuse(error);
    if (m_settings->supportsImageInput(configuration) == false && (hasImage(sent) || hasImage(earlier)))
        return refuse(tr("%1 is listed as a text-only model, but this request includes image attachments from the "
                         "current or earlier messages. Choose an image-capable model or remove those attachments.")
                          .arg(configuration.resolvedModel()));

    AgentRequest turn;
    turn.request = request;
    turn.context = m_document->assistantContext(contextCharacters(configuration));
    turn.markdown = m_document->markdown();
    turn.configuration = configuration;
    turn.apiKey = key;
    turn.contextWindow = m_settings->context(configuration).tokens;
    turn.maxCompletionTokens = m_settings->maxCompletionTokens(configuration);
    turn.attachments = sent;
    turn.attachmentPool = earlier;
    for (const Attachment &attachment : std::as_const(sent))
        if (std::none_of(earlier.begin(), earlier.end(),
                         [&](const Attachment &other) { return other.id == attachment.id; }))
            turn.attachmentPool.append(attachment);
    turn.history = buildHistory(before.transcript, before.contextSummary, before.summarizedCount, earlier);
    if (ContextBudget{turn.contextWindow, turn.maxCompletionTokens}
            .validate(Agent::initialMessages(turn), DocumentToolExecutor::definitions(), &error) < 0)
        return refuse(error);

    if (hasImage(added)) {
        waitForWrites();
        m_unwritten = true;
        if (!m_store.saveImages(added, m_identity, &error))
            return refuse(tr("The attachment could not be saved: %1").arg(error));
    }

    Chat &chat = ensureChat();
    for (Attachment attachment : added) {
        attachment.imageData.clear();
        m_state.attachments.append(attachment);
    }
    chat.transcript.append(Message::user(request, ids));
    if (!chat.isTitleCustom && chat.transcript.size() == 1)
        chat.title = titleFrom(request);
    chat.resume.reset();
    Message reply;
    reply.role = Message::Assistant;
    reply.status = Message::Streaming;
    reply.parts.append({MessagePart::Context, turn.context.summary()});
    chat.transcript.append(reply);

    m_turn = {chat.id, reply.id, QUuid::createUuid(), request, turn.markdown, configuration};
    done(true, {});
    start(turn);
}

void Workspace::start(const AgentRequest &request)
{
    if (Chat *current = chat(m_turn.chatId))
        current->updatedAt = QDateTime::currentDateTimeUtc();
    m_preparing = false;
    m_working = true;
    m_document->setLocked(true);
    persist();
    emit workingChanged();
    emit changed();
    m_agent->start(request);
}

bool Workspace::canRetry() const
{
    const Chat *chat = currentChat();
    return !isWorking() && chat && chat->resume && !chat->transcript.isEmpty()
        && chat->transcript.last().role == Message::Assistant && chat->transcript.last().status == Message::Failed;
}

bool Workspace::canContinueAfterRoundLimit() const
{
    return canRetry() && currentChat()->transcript.last().roundLimit;
}

void Workspace::failResume(const QString &reason)
{
    Message &message = chat(m_chatId)->transcript.last();
    message.failure = reason;
    message.roundLimit.reset();
    persist();
    emit changed();
}

void Workspace::retry(int additionalRounds)
{
    if (!canRetry() || !m_document)
        return;
    const Configuration configuration = effectiveConfiguration();
    m_preparing = true;
    emit workingChanged();
    m_settings->ensureModelMetadata(configuration, [self = QPointer(this), revision = m_revision, additionalRounds,
                                                    configuration] {
        if (!self || self->m_revision != revision || !self->m_document)
            return;
        Workspace &w = *self;
        w.setWorking(false);
        Chat *chat = w.chat(w.m_chatId);
        if (!w.canRetry())
            return;
        ResumeState resume = *chat->resume;
        if (additionalRounds > 0) {
            const int limit = resume.agent.maximumRounds > 0 ? resume.agent.maximumRounds
                                                             : configuration.resolvedMaxToolCallRounds();
            resume.agent.maximumRounds = qMax(limit, resume.agent.completedRounds) + additionalRounds;
            chat->resume = resume;
        }
        if (w.m_document->markdown() != w.m_document->canonicalMarkdown(resume.agent.draft)
            && w.m_document->markdown() != resume.agent.draft) {
            chat->resume.reset();
            return w.failResume(tr("The document changed after this request failed, so it can no longer continue safely."));
        }

        const QList<Message> &transcript = chat->transcript;
        const Message user = transcript.size() > 1 ? transcript[transcript.size() - 2] : Message();
        QSet<QUuid> ids(user.attachmentIds.begin(), user.attachmentIds.end());
        for (const ChatMessage &message : std::as_const(resume.agent.messages))
            for (const ContentPart &part : message.parts)
                if (part.kind == ContentPart::Image)
                    ids.insert(QUuid::fromString(part.attachmentId));
        QList<Attachment> needed = w.referenced(ids);
        if (w.m_settings->supportsImageInput(configuration) == false && hasImage(needed))
            return w.failResume(tr("%1 is listed as a text-only model, but this request includes image attachments. "
                                   "Choose an image-capable model, then retry.").arg(configuration.resolvedModel()));
        addIds(&ids, historyAttachments(transcript, chat->contextSummary, chat->summarizedCount).values());
        QList<Attachment> pool = w.referenced(ids);
        const QString key = w.m_settings->apiKey(configuration.id);
        QString error;
        if (!w.hydrate(&pool, &error) || configuration.validate(key, &error) != Configuration::Problem::None)
            return w.failResume(error);

        const bool keepItems = replayItemsStillValid(resume.configuration, configuration);
        for (ChatMessage &message : resume.agent.messages) {
            if (!keepItems)
                message.providerItems = {};
            for (ContentPart &part : message.parts)
                for (const Attachment &attachment : std::as_const(pool))
                    if (part.kind == ContentPart::Image && QUuid::fromString(part.attachmentId) == attachment.id)
                        part.imageData = attachment.imageData;
        }

        AgentRequest turn;
        turn.request = resume.request;
        turn.context = w.m_document->assistantContext(w.contextCharacters(configuration));
        turn.markdown = resume.baseline;
        turn.configuration = configuration;
        turn.apiKey = key;
        turn.contextWindow = w.m_settings->context(configuration).tokens;
        turn.maxCompletionTokens = w.m_settings->maxCompletionTokens(configuration);
        turn.attachmentPool = pool;
        for (const Attachment &attachment : std::as_const(pool))
            if (user.attachmentIds.contains(attachment.id))
                turn.attachments.append(attachment);
        turn.resume = resume.agent;

        Message &reply = chat->transcript.last();
        reply.parts = resume.assistantParts;
        reply.status = Message::Streaming;
        reply.failure.clear();
        reply.change.reset();
        reply.roundLimit.reset();
        w.m_turn = {chat->id, reply.id, resume.checkpointId.isNull() ? QUuid::createUuid() : resume.checkpointId,
                    resume.request, resume.baseline, configuration};
        w.start(turn);
    });
}

void Workspace::stop()
{
    ++m_revision;
    if (!m_working) {
        setWorking(false);
        return;
    }
    m_agent->cancel();
    flushText();
    const Message *message = activeMessage();
    if (message && message->hasVisibleText())
        finishMessage(Message::Stopped);
    else
        finishMessage(Message::Failed, tr("Stopped before the assistant replied."));
    if (m_document)
        m_document->rollbackLiveEdit();
    if (Chat *current = chat(m_turn.chatId))
        current->resume.reset();
    finishTurn();
}

void Workspace::finishTurn()
{
    if (Chat *current = chat(m_turn.chatId))
        current->updatedAt = QDateTime::currentDateTimeUtc();
    m_turn = {};
    if (m_document)
        m_document->setLocked(false);
    persist();
    setWorking(false);
    emit changed();
}

Message *Workspace::activeMessage()
{
    Chat *current = chat(m_turn.chatId);
    if (!current)
        return nullptr;
    for (Message &message : current->transcript)
        if (message.id == m_turn.messageId)
            return &message;
    return nullptr;
}

// Text arrives far faster than it can usefully be drawn.
void Workspace::appendText(const QString &text)
{
    m_pendingText += text;
    if (!m_textTimer.isActive())
        m_textTimer.start();
}

void Workspace::flushText()
{
    m_textTimer.stop();
    const QString text = std::exchange(m_pendingText, {});
    Message *message = activeMessage();
    if (text.isEmpty() || !message)
        return;
    message->appendProse(text);
    emit messageChanged(message->id);
}

void Workspace::finishMessage(Message::Status status, const QString &failure)
{
    if (Message *message = activeMessage()) {
        message->status = status;
        message->failure = failure;
        message->trimProse();
    }
}

void Workspace::turnEdited(const QString &markdown)
{
    if (!m_document)
        return;
    if (!m_document->hasLiveEdit())
        m_document->beginLiveEdit();
    m_document->applyLiveStep(markdown);
}

void Workspace::turnProgressed(const AgentState &state)
{
    flushText();
    Chat *current = chat(m_turn.chatId);
    const Message *message = activeMessage();
    if (!current || !message)
        return;
    current->resume = ResumeState{m_turn.request, state, m_turn.baseline, m_turn.configuration, message->parts,
                                  checkpoint(m_turn.checkpointId) ? m_turn.checkpointId : QUuid()};
    persist();
}

void Workspace::correctDrift(const QString &draft)
{
    if (!m_document->hasLiveEdit())
        return;
    if (m_document->markdown() != m_document->canonicalMarkdown(draft))
        m_document->applyLiveStep(draft);
    m_document->finishLiveEdit();
}

void Workspace::recordCheckpoint(const QString &summary, const QString &after)
{
    Checkpoint entry;
    entry.id = m_turn.checkpointId;
    entry.request = m_turn.request;
    entry.summary = summary;
    entry.before = m_turn.baseline;
    entry.after = after;
    entry.provider = m_turn.configuration.provider;
    entry.model = m_turn.configuration.resolvedModel();
    const auto existing = std::find_if(m_state.checkpoints.begin(), m_state.checkpoints.end(),
                                       [&](const Checkpoint &other) { return other.id == entry.id; });
    if (existing == m_state.checkpoints.end()) {
        m_state.checkpoints.append(entry);
    } else {
        entry.createdAt = existing->createdAt;
        *existing = entry;
    }
    reconcileCheckpoints(after);
    if (Message *message = activeMessage())
        message->change = changeBetween(entry.before, entry.after, entry.id);
}

// A version is out of reach once the document went another way after it.
void Workspace::reconcileCheckpoints(const QString &markdown)
{
    qsizetype current = m_state.checkpoints.size() - 1;
    while (current >= 0 && m_state.checkpoints[current].after != markdown)
        --current;
    for (qsizetype i = current + 1; i < m_state.checkpoints.size(); ++i)
        m_state.checkpoints[i].available = false;
}

void Workspace::turnFinished(const AgentResult &result)
{
    if (!m_document)
        return;
    flushText();
    Chat *current = chat(m_turn.chatId);
    Message *message = activeMessage();
    correctDrift(result.markdown);
    const QString after = m_document->markdown();
    if (after != m_turn.baseline)
        recordCheckpoint(result.summary, after);
    if (message)
        message->setFallbackProse(result.summary);
    finishMessage(Message::Complete);
    if (current) {
        current->usage = result.usage;
        if (!result.contextSummary.isEmpty()) {
            current->contextSummary = result.contextSummary;
            current->summarizedCount = int(current->transcript.size());
        }
        current->resume.reset();
    }
    finishTurn();
}

void Workspace::turnFailed(const AgentError &error)
{
    if (!m_document)
        return;
    flushText();
    Chat *current = chat(m_turn.chatId);
    Message *message = activeMessage();
    QString failure = error.message;
    std::optional<RoundLimit> limit;
    if (current && message && current->resume) {
        // Complete rounds are kept; what the broken one wrote is not.
        ResumeState resume = *current->resume;
        message->parts = resume.assistantParts;
        correctDrift(resume.agent.draft);
        const QString after = m_document->markdown();
        if (after != m_turn.baseline) {
            recordCheckpoint(tr("Partial changes saved before the assistant was interrupted."), after);
            resume.checkpointId = m_turn.checkpointId;
        }
        if (after == resume.agent.draft || after == m_document->canonicalMarkdown(resume.agent.draft)) {
            current->resume = resume;
            if (error.kind == AgentError::RoundLimit)
                limit = RoundLimit{error.completedRounds, error.maximumRounds};
        } else {
            current->resume.reset();
            failure = tr("The document changed after this request failed, so it can no longer continue safely.");
        }
    } else {
        m_document->rollbackLiveEdit();
        if (error.kind == AgentError::RoundLimit)
            failure = tr("The assistant reached its current round limit.");
    }
    if (message)
        message->roundLimit = limit;
    finishMessage(Message::Failed, failure);
    finishTurn();
}

// MARK: - Chats

Chat &Workspace::ensureChat()
{
    if (Chat *current = chat(m_chatId))
        return *current;
    Chat created;
    created.title = tr("New Chat");
    m_state.chats.append(created);
    m_chatId = created.id;
    return m_state.chats.last();
}

void Workspace::newChat()
{
    if (messages().isEmpty())
        return;
    stop();
    m_chatId = QUuid();
    ensureChat();
    persist();
    emit changed();
}

void Workspace::switchChat(const QUuid &id)
{
    if (id == m_chatId || !chat(id))
        return;
    stop();
    m_chatId = id;
    emit changed();
}

void Workspace::renameChat(const QUuid &id, const QString &title)
{
    Chat *target = chat(id);
    if (!target || title.trimmed().isEmpty())
        return;
    target->title = title.trimmed();
    target->isTitleCustom = true;
    persist();
    emit changed();
}

void Workspace::deleteChat(const QUuid &id)
{
    if (id == m_chatId)
        stop();
    m_state.chats.removeIf([&id](const Chat &chat) { return chat.id == id; });
    if (id == m_chatId)
        openLatestChat();
    m_state.pruneAttachments();
    persist();
    emit changed();
}

bool Workspace::removeAttachment(const QUuid &messageId, const QUuid &attachmentId)
{
    Chat *current = chat(m_chatId);
    if (isWorking() || !current)
        return false;
    for (int i = 0; i < current->transcript.size(); ++i) {
        Message &message = current->transcript[i];
        if (message.id != messageId || message.role != Message::User || !message.attachmentIds.removeAll(attachmentId))
            continue;
        current->resume.reset();
        // The summary may repeat what the attachment said.
        if (i < current->summarizedCount) {
            current->contextSummary.clear();
            current->summarizedCount = 0;
        }
        m_state.pruneAttachments();
        persist();
        emit changed();
        return true;
    }
    return false;
}

// MARK: - Versions

void Workspace::restore(const QUuid &checkpointId)
{
    if (isWorking() || !m_document || m_state.checkpoints.isEmpty())
        return;
    qsizetype index = -1;
    if (!checkpointId.isNull()) {
        index = std::find_if(m_state.checkpoints.begin(), m_state.checkpoints.end(),
                             [&](const Checkpoint &entry) { return entry.id == checkpointId; })
            - m_state.checkpoints.begin();
        if (index == m_state.checkpoints.size() || !m_state.checkpoints[index].available)
            return;
    }
    const QString before = m_document->markdown();
    m_document->replaceMarkdown(index < 0 ? m_state.checkpoints.first().before : m_state.checkpoints[index].after);
    const QString after = m_document->markdown();
    if (after == before)
        return;
    m_state.checkpoints.resize(index + 1);
    Chat &chat = ensureChat();
    chat.resume.reset();
    chat.updatedAt = QDateTime::currentDateTimeUtc();
    Message message;
    message.role = Message::Assistant;
    message.appendProse(tr("Restored the document to a previous version."));
    message.change = changeBetween(before, after, {});
    chat.transcript.append(message);
    persist();
    emit changed();
}

// MARK: - Clearing

void Workspace::resetHistory(bool includingCheckpoints)
{
    m_state.chats.clear();
    m_state.attachments.clear();
    if (includingCheckpoints)
        m_state.checkpoints.clear();
    m_chatId = QUuid();
    emit changed();
}

bool Workspace::clearAllHistory(bool includingCheckpoints)
{
    stop();
    waitForWrites();
    QString error;
    const bool succeeded = includingCheckpoints ? m_store.clearAll(&error) : m_store.clearAllChats(&error);
    return cleared(succeeded, includingCheckpoints, error);
}

bool Workspace::clearHistory()
{
    stop();
    waitForWrites();
    QString error;
    const bool succeeded = m_store.clear(m_identity, &error);
    return cleared(succeeded, true, error);
}

bool Workspace::cleared(bool succeeded, bool includingCheckpoints, const QString &error)
{
    if (succeeded)
        resetHistory(includingCheckpoints);
    else
        setSystemError(tr("AI history could not be cleared: %1").arg(error));
    return succeeded;
}

void Workspace::forgetClearedHistory(bool includingCheckpoints)
{
    stop();
    // A write that was under way may have landed after the clearing.
    const bool rewrite = m_unwritten;
    waitForWrites();
    resetHistory(includingCheckpoints);
    if (rewrite)
        persist();
}

} // namespace ai
