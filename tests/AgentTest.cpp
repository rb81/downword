#include "ai/Agent.h"
#include "ai/Diff.h"
#include "ai/DocumentTools.h"
#include "markdown/Parser.h"

#include <QtTest>

using namespace ai;

namespace {

EditOperation replaceLines(int start, int end, const QString &expected, const QString &markdown,
                           const QString &id = "a")
{
    return {id, EditOperation::Replace, start, end, expected, markdown};
}
EditOperation insertLines(int after, const QString &markdown, const QString &id = "a")
{
    return {id, EditOperation::Insert, after, after, {}, markdown};
}
EditOperation deleteLines(int start, int end, const QString &expected, const QString &id = "a")
{
    return {id, EditOperation::Delete, start, end, expected, {}};
}

ToolCall call(const QString &id, const QString &name, const QString &arguments)
{
    return {id, name, arguments};
}

Completion calling(const QList<ToolCall> &calls, const QString &finishReason = "tool_calls")
{
    Completion completion;
    completion.toolCalls = calls;
    completion.finishReason = finishReason;
    return completion;
}

Completion answer(const QString &text)
{
    Completion completion;
    completion.text = text;
    completion.finishReason = "stop";
    return completion;
}

class ScriptedClient : public ChatClient
{
public:
    QList<Completion> script;
    QList<QList<ChatMessage>> requests;
    QList<QStringList> tools;

    void stream(const Configuration &, const QString &, const QList<ChatMessage> &messages,
                const QList<ToolDefinition> &definitions, int) override
    {
        requests.append(messages);
        QStringList names;
        for (const ToolDefinition &tool : definitions)
            names.append(tool.name);
        tools.append(names);
        if (script.isEmpty()) {
            emit failed("offline");
            return;
        }
        const Completion next = script.takeFirst();
        if (!next.text.isEmpty())
            emit contentReceived(next.text);
        emit finished(next);
    }
    void cancel() override {}
};

AgentRequest makeRequest(const QString &markdown = "base")
{
    AgentRequest request;
    request.request = "Do it.";
    request.context = {InitialContext::CursorArea, markdown, markdown.size(), false};
    request.markdown = markdown;
    request.configuration = Configuration::preset(ProviderKind::Ollama);
    request.contextWindow = 32'768;
    request.maxCompletionTokens = 2048;
    return request;
}

struct Run
{
    ScriptedClient client;
    Agent agent{&client};
    std::optional<AgentResult> result;
    std::optional<AgentError> error;
    QList<AgentState> states;
    QList<QPair<QString, QString>> edits;
    QStringList activity;

    explicit Run(const QList<Completion> &script)
    {
        client.script = script;
        QObject::connect(&agent, &Agent::finished, [this](const AgentResult &r) { result = r; });
        QObject::connect(&agent, &Agent::failed, [this](const AgentError &e) { error = e; });
        QObject::connect(&agent, &Agent::progressed, [this](const AgentState &s) { states.append(s); });
        QObject::connect(&agent, &Agent::activity, [this](const QString &a) { activity.append(a); });
        QObject::connect(&agent, &Agent::edited, [this](const QString &before, const QString &after) {
            edits.append({before, after});
        });
    }
    void start(const AgentRequest &request = makeRequest())
    {
        agent.start(request);
        QTRY_VERIFY(result || error);
    }
};

const char kTable[] = "| a | b |\n| - | - |\n| 1 | 2 |";

} // namespace

class AgentTest : public QObject
{
    Q_OBJECT

private slots:
    void draftBatches()
    {
        DocumentDraft draft("one\ntwo\nthree\nfour");
        BatchOutcome outcome = draft.apply(
            {insertLines(1, "inserted", "a"), replaceLines(3, 3, "three", "THREE", "b")});
        QCOMPARE(draft.markdown(), "one\ninserted\ntwo\nTHREE\nfour");
        QVERIFY(outcome.messages["a"].contains("Draft revision is now 1"));
        QVERIFY(outcome.messages["b"].contains("Draft revision is now 1"));

        draft = DocumentDraft("one\ntwo\nthree");
        outcome = draft.apply({insertLines(3, "four", "b"), deleteLines(1, 1, "one", "c")});
        QCOMPARE(draft.markdown(), "two\nthree\nfour");
        outcome = draft.apply({replaceLines(1, 2, "two\nthree", "ok", "a"),
                               deleteLines(2, 3, "three\nfour", "b"), insertLines(3, "x", "c")});
        QCOMPARE(draft.revision(), 1);
        QVERIFY(outcome.messages["a"].contains("overlaps"));
        QVERIFY(outcome.messages["b"].contains("overlaps"));
        QVERIFY(outcome.messages["c"].startsWith("Not applied"));
        QCOMPARE(outcome.rejection.kind, Rejection::Conflict);
    }

    void draftExplainsConflicts()
    {
        DocumentDraft draft("zero\none\ntwo\nthree\nfour");
        BatchOutcome outcome = draft.apply({replaceLines(3, 3, "stale", "new")});
        QVERIFY(outcome.messages["a"].contains("does not match the latest draft"));
        outcome = draft.apply({replaceLines(3, 3, "three", "THREE")});
        QVERIFY(outcome.messages["a"].contains("now at lines 4-4"));
        outcome = draft.apply({deleteLines(4, 9, "x")});
        QVERIFY(outcome.messages["a"].contains("line range is invalid"));
        QCOMPARE(draft.revision(), 0);
    }

    void structure_data()
    {
        QTest::addColumn<QString>("markdown");
        QTest::addColumn<QList<EditOperation>>("operations");
        QTest::addColumn<QString>("problem"); // empty: accepted
        const auto row = [](const char *name, const QString &markdown,
                            const QList<EditOperation> &operations, const QString &problem = {}) {
            QTest::newRow(name) << markdown << operations << problem;
        };
        row("unbalanced fence", "before\n```swift\nlet x = 1\n```\nafter", {deleteLines(4, 4, "```")},
            "would no longer be closed");
        row("wider row", kTable, {replaceLines(3, 3, "| 1 | 2 |", "| 1 | 2 | 3 |")},
            "has 3 cells but its table's header has 2");
        row("inline image in a cell", kTable, {replaceLines(3, 3, "| 1 | 2 |", "| ![c](c.png) | 2 |")},
            "images can't go inside table cells");
        row("reference image in a cell", kTable,
            {replaceLines(3, 3, "| 1 | 2 |", "| 1 | ![logo][ref] |")},
            "images can't go inside table cells");
        row("image lookalikes", QString(kTable) + "\n\nafter",
            {replaceLines(3, 3, "| 1 | 2 |", "| `![x](y)` | \\![x](y) [link](y) |"),
             replaceLines(5, 5, "after", "![chart](chart.png)", "b")});
        row("code with blank lines", "intro\n\n```swift\nfunc a() {\n\n    let x = 1\n}\n```\n\nafter",
            {replaceLines(6, 6, "    let x = 1", "    let x = 2")});
        row("open fence before content", "one\n\ntwo\n\nthree",
            {insertLines(1, "```python\nprint(1)"), replaceLines(5, 5, "three", "THREE", "b")},
            "line 1 of the inserted text is never closed, so existing lines 2–4 would become code");
        row("open fence at the end", "one", {insertLines(1, "```\ncode")}, "is never closed");
        row("tilde and longer fences", "",
            {insertLines(0, "~~~\n```\n~~~\n\n````md\n```js\n```\n````\n\nafter")});
        row("near an open fence", "# T\n\ntext\n\n```\nopen", {replaceLines(3, 3, "text", "better")});
        row("closing an open fence", "# T\n\n```\nopen", {insertLines(4, "```\n\nafter")});
        row("table lines in code", "```\n| a | b |\n\n| - | - |\n| 1 | 2 | 3 |\n```",
            {replaceLines(5, 5, "| 1 | 2 | 3 |", "| 1 | 2 | 3 | 4 |")});
        row("split table", QString(kTable) + "\n| 3 | 4 |", {insertLines(3, "\nNote\n")},
            "existing line 4 would no longer belong to their table");
        row("near a ragged row", "| a | b |\n| - | - |\n| 1 | 2 | 3 |\n| 4 | 5 |",
            {replaceLines(4, 4, "| 4 | 5 |", "| 6 | 7 |")});
        row("header and separator differ", "",
            {insertLines(0, "| a | b | c |\n| - | - |\n| 1 | 2 | 3 |")},
            "has 2 cells but its table's header has 3");
        row("fence in a comment", "", {insertLines(0, "<!--\n```\n-->\n\ntext")});
        row("fence in a quote", "> quote\n> more\n\nafter", {insertLines(1, "> ```")},
            "existing line 2 would become code");
        row("closed fence in a quote", "> quote\n> more\n\nafter",
            {insertLines(2, "> ```\n> code\n> ```")});
        row("fence in a list item", "- item\n\n  more\n\nafter", {insertLines(2, "  ```")},
            "existing line 3 would become code");
        row("table in a quote", "> | a | b |\n> | - | - |\n> | 1 | 2 |",
            {replaceLines(3, 3, "> | 1 | 2 |", "> | 1 | 2 | 3 |")}, "has 3 cells");
        row("pipe in a code span", kTable, {replaceLines(3, 3, "| 1 | 2 |", "| `x|y` | 2 |")},
            "has 3 cells");
        row("escaped pipes", kTable, {replaceLines(3, 3, "| 1 | 2 |", "| 1\\|2 | `x\\|y` |")});
        row("separate tables", "",
            {insertLines(0, "| a | b | c |\n| - | - | - |\n| 1 | 2 | 3 |\n\nProse.\n\n"
                            "| x | y |\n| - | - |\n| 1 | 2 |")});
    }

    void structure()
    {
        QFETCH(QString, markdown);
        QFETCH(QList<EditOperation>, operations);
        QFETCH(QString, problem);
        DocumentDraft draft(markdown);
        const BatchOutcome outcome = draft.apply(operations);
        const QString message = outcome.messages["a"];
        QVERIFY2(message.contains(problem), qPrintable(message));
        QVERIFY2(draft.revision() == (problem.isEmpty() ? 1 : 0), qPrintable(message));
        if (problem.isEmpty())
            return;
        QCOMPARE(outcome.rejection.kind, Rejection::Structure);
        QVERIFY(!outcome.rejection.detail.isEmpty());
        if (operations.size() > 1)
            QVERIFY(outcome.messages["b"].startsWith("Not applied: another operation"));
    }

    void lineRolesMatchTheParser()
    {
        const QList<QPair<QString, QChar>> lines{
            {"---", 'c'},         {"title: x", 'c'},  {"---", 'c'},      {"# Heading", '.'},
            {"", '.'},            {"A | pipe.", '.'}, {"", '.'},         {"| a | b |", 't'},
            {"| - | - |", 't'},   {"| 1 | 2 | 3 |", 't'}, {"", '.'},     {"- item", '.'},
            {"", '.'},            {"  ```", 'c'},     {"", 'c'},         {"  code", 'c'},
            {"  ```", 'c'},       {"- two", '.'},     {"", '.'},         {"text", '.'},
            {"", '.'},            {"    indented", 'c'}, {"", '.'},      {"> ~~~", 'o'},
            {"> open", 'o'}};
        QStringList source;
        QString expected;
        for (const auto &[line, role] : lines) {
            source << line;
            expected += role;
        }
        const QList<md::LineRole> roles = md::lineRoles(source);
        QString actual;
        for (const md::LineRole &role : roles)
            actual += role.kind == md::LineRole::TableRow ? 't'
                : role.kind == md::LineRole::Other        ? '.'
                : role.unterminated                       ? 'o'
                                                          : 'c';
        QCOMPARE(actual, expected);
        QCOMPARE(roles[7].cells, 2);
        QCOMPARE(roles[9].cells, 3);
        QCOMPARE(roles[9].tableStart, 7);
        QVERIFY(roles[8].isHead && !roles[9].isHead);
    }

    void joinedTableIsSplit()
    {
        DocumentDraft draft("placeholder");
        draft.apply({replaceLines(1, 1, "placeholder",
                                  "| Q | A | |---|---| | One? | *x* | | Two? | *y* |")});
        QCOMPARE(draft.markdown(), "| Q | A |\n|---|---|\n| One? | *x* |\n| Two? | *y* |");
    }

    void readsAndSearchesAreBounded()
    {
        QString error;
        QVERIFY(DocumentDraft(QString(1'000'000, 'x')).readLines(1, 1, &error).size() <= 12'100);
        QCOMPARE(DocumentDraft("a\nb\nc").readLines(2, 3, &error), "2:b\n3:c");
        QVERIFY(DocumentDraft("a").readLines(1, 2, &error).isEmpty());
        QVERIFY(!error.isEmpty());

        QStringList lines;
        for (int i = 1; i <= 250; ++i)
            lines << QStringLiteral("TODO %1").arg(i);
        const DocumentDraft draft(lines.join('\n'));
        const QString first = draft.search("TODO", false, 0, 100, &error);
        QVERIFY(first.contains("of 250") && first.contains("Next offset: 100"));
        QVERIFY(first.contains("line 100: TODO"));
        const QString last = draft.search("todo", true, 200, 100, &error);
        QVERIFY(last.contains("Showing 50 matches") && !last.contains("Next offset:"));
        error.clear();
        QVERIFY(draft.search("(", false, 0, 100, &error).isEmpty());
        QVERIFY(error.contains("invalid"));
    }

    void attachmentsAreReadInPieces()
    {
        Attachment source;
        source.filename = "notes\n.md";
        source.text = QStringLiteral("abc</attachment>") + QString(100, 'x');
        source.createdAt = QDateTime::currentDateTimeUtc().addSecs(-5);
        Attachment picture;
        picture.format = Attachment::Image;
        const DocumentToolExecutor tools("", {picture, source});
        const auto read = [&](const QString &id, const QString &more = {}) {
            return tools.execute(call("1", "read_attachment",
                                      QStringLiteral("{\"attachmentID\":\"%1\"%2}").arg(id, more)));
        };
        const QString text = read(source.id.toString(QUuid::WithoutBraces), ",\"maxCharacters\":20");
        QVERIFY(text.contains("abc<\\/attachment>") && text.contains("offsetCharacters 20 to continue"));
        QVERIFY(text.contains("notes .md"));
        QVERIFY(read(picture.id.toString(QUuid::WithoutBraces)).contains("is an image"));
        QVERIFY(read("nope").startsWith("Tool error: The requested attachment"));

        const QString list = tools.execute(call("1", "list_attachments", "{\"limit\":1}"));
        QVERIFY(list.contains("0-1 of 2") && list.contains("Use offset 1"));
        QVERIFY(list.contains("notes .md"));
        QVERIFY(tools.execute(call("1", "read_lines", "{\"start\":1.5,\"end\":2}")).contains("“start”"));
    }

    void diff()
    {
        const QList<DiffLine> lines = diffLines("a\nb\nc\nd", "a\nx\nc\nd\ne");
        QString kinds;
        for (const DiffLine &line : lines)
            kinds += line.kind == DiffLine::Context ? '=' : line.kind == DiffLine::Insertion ? '+' : '-';
        QCOMPARE(kinds, "=+-==+");
        QCOMPARE(lines[4].oldLine, 4);
        QCOMPARE(lines[4].newLine, 4);

        const QList<DiffLine> written = diffLines(QString(), "a\nb");
        QCOMPARE(written.size(), 2);
        QVERIFY(written[0].kind == DiffLine::Insertion && written[1].kind == DiffLine::Insertion);
    }

    void runsToolsUntilTheAnswer()
    {
        Run run({calling({call("r", "read_lines", "{\"start\":1,\"end\":1}"),
                          call("i", "insert_lines", "{\"after\":1,\"markdown\":\"hello\"}")}),
                 answer("Done.")});
        run.start();
        QVERIFY(run.result);
        QCOMPARE(run.result->markdown, "base\nhello");
        QCOMPARE(run.result->rounds, 2);
        QVERIFY(run.result->usage->estimated);
        QCOMPARE(run.edits.size(), 1);
        QCOMPARE(run.edits[0].first, "base");
        QCOMPARE(run.edits[0].second, "base\nhello");
        QCOMPARE(run.activity.size(), 2);
        QCOMPARE(run.states.size(), 2);
        const QList<ChatMessage> second = run.client.requests[1];
        QCOMPARE(second[second.size() - 2].toolCallId, "r");
        QCOMPARE(second[second.size() - 2].content, "1:base");
        QVERIFY(second.first().content.contains("does not support arbitrary HTML documents"));
    }

    void givesUpAfterThreeRejectedRounds_data()
    {
        QTest::addColumn<QString>("arguments");
        QTest::addColumn<QString>("finishReason");
        QTest::addColumn<QString>("message");
        QTest::newRow("structure") << "{\"after\":1,\"markdown\":\"```\\ncode\"}"
                                   << "tool_calls" << "never closed";
        QTest::newRow("conflict") << "{\"after\":9,\"markdown\":\"x\"}"
                                  << "tool_calls" << "had changed";
        QTest::newRow("malformed") << "{\"after\":\"x\"}"
                                   << "tool_calls" << "couldn't be read";
        QTest::newRow("truncated") << "{\"after\":0,\"markdown\":\"# Big"
                                   << "max_tokens" << "2048-token response limit";
    }

    void givesUpAfterThreeRejectedRounds()
    {
        QFETCH(QString, arguments);
        QFETCH(QString, finishReason);
        QFETCH(QString, message);
        const Completion bad = calling({call("a", "insert_lines", arguments)}, finishReason);
        Run run({bad, bad, bad, answer("never reached")});
        run.start();
        QVERIFY(run.error);
        QCOMPARE(run.error->kind, AgentError::EditsRejected);
        QVERIFY2(run.error->message.contains(message), qPrintable(run.error->message));
        QCOMPARE(run.client.requests.size(), 3);
    }

    void recoversFromTwoFailedRounds()
    {
        const Completion bad =
            calling({call("a", "insert_lines", "{\"after\":0,\"markdown\":\"# Big")}, "length");
        Run run({bad, bad,
                 calling({call("b", "insert_lines", "{\"after\":0,\"markdown\":\"hello\"}")}),
                 answer("Done.")});
        run.start();
        QVERIFY(run.result);
        QCOMPARE(run.result->markdown, "hello\nbase");
        QVERIFY(run.client.requests[1].last().content.contains("2048-token output limit"));
    }

    void continuesPastTheRoundLimit()
    {
        AgentRequest first = makeRequest();
        first.configuration.maxToolCallRounds = 1;
        Run run({calling({call("a", "insert_lines", "{\"after\":1,\"markdown\":\"hello\"}")})});
        run.start(first);
        QVERIFY(run.error);
        QCOMPARE(run.error->kind, AgentError::RoundLimit);
        QCOMPARE(run.error->completedRounds, 1);
        QCOMPARE(run.states.last().completedRounds, 1);

        first.resume = run.states.last();
        first.resume->maximumRounds = 6;
        Run resumed({answer("Finished.")});
        resumed.start(first);
        QVERIFY(resumed.result);
        QCOMPARE(resumed.result->rounds, 2);
        QCOMPARE(resumed.result->markdown, "base\nhello");
        QCOMPARE(resumed.client.requests[0], first.resume->messages);
    }

    void compactsANearlyFullConversation()
    {
        AgentRequest full = makeRequest();
        full.contextWindow = 16'384;
        full.history = {{"user", QString(24'000, 'x')}, {"assistant", "ok"}};
        Attachment source;
        source.filename = "long.md";
        source.text = "quoted source";
        full.attachmentPool = {source};
        Run run({calling({call("c", "compact_context", "{\"summary\":\"So far.\"}")}), answer("Done.")});
        run.start(full);
        QVERIFY2(run.result, run.error ? qPrintable(run.error->message) : "");
        QVERIFY(run.client.tools[0].contains("compact_context"));
        QVERIFY(!run.client.tools[1].contains("compact_context"));
        QCOMPARE(run.result->contextSummary, "So far.");
        QCOMPARE(run.client.requests[1].size(), 3);
        QVERIFY(run.client.requests[1].last().content.contains("list_attachments"));
        QVERIFY(!run.client.requests[1].last().content.contains("quoted source"));
    }

    void cancelIsSilent()
    {
        Run run({answer("Done.")});
        run.agent.start(makeRequest());
        run.agent.cancel();
        QTest::qWait(20);
        QVERIFY(!run.result && !run.error);
        QVERIFY(run.client.requests.isEmpty());
    }
};

QTEST_GUILESS_MAIN(AgentTest)
#include "AgentTest.moc"
