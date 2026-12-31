#include "markdown/DocumentRenderer.h"
#include "markdown/Parser.h"
#include "markdown/Serializer.h"

#include <QGuiApplication>
#include <QElapsedTimer>
#include <QTextDocument>
#include <QTextStream>
#include <QAbstractTextDocumentLayout>

// Performance gate: renders a large document and asserts the budgets from
// .local/plan.md (section 2b). Run: perf_check [targetWords]
// Exit code 0 when all budgets hold, 1 otherwise.

namespace {

QString buildDocument(int targetWords)
{
    QString doc;
    int words = 0;
    int para = 0;
    while (words < targetWords) {
        ++para;
        if (para % 40 == 1)
            doc += QStringLiteral("## Section %1\n\n").arg(para / 40 + 1);
        if (para % 17 == 0) {
            doc += QStringLiteral("- list item alpha beta gamma\n- second item delta epsilon\n- third item zeta eta theta\n\n");
            words += 15;
        } else if (para % 23 == 0) {
            doc += QStringLiteral("> quoted text with **bold** and *italic* words inside\n> second quoted line here\n\n");
            words += 14;
        } else if (para % 31 == 0) {
            doc += QStringLiteral("```cpp\nauto value = computeSomething(index);\nreturn value;\n```\n\n");
            words += 8;
        } else if (para % 53 == 0) {
            doc += QStringLiteral("| col a | col b | col c |\n| --- | --- | --- |\n| 1 | 2 | 3 |\n| 4 | 5 | 6 |\n\n");
            words += 12;
        } else {
            doc += QStringLiteral(
                "Paragraph %1 of the document with several words of body text, "
                "some **bold words**, some *italic words*, and a `code span` plus "
                "a [link](https://example.com) to make the inline parser work.\n\n").arg(para);
            words += 30;
        }
    }
    return doc;
}

} // namespace

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    QTextStream out(stdout);
    const int target = argc > 1 ? QString::fromLocal8Bit(argv[1]).toInt() : 300000;

    // Budgets in milliseconds, scaled for the target size. Generous vs the
    // measured baseline so the gate catches regressions, not noise.
    const qreal scale = target / 300000.0;
    const qint64 renderBudget = qint64(1500 * scale); // parse + render + precompute
    const qint64 layoutBudget = qint64(2500 * scale); // initial full layout
    const qint64 saveBudget = qint64(500 * scale);    // reverse + serialize
    const qint64 editBudget = 50;                     // one keystroke + relayout

    QString source = buildDocument(target);
    out << QString::asprintf("target: %d words, %d KB\n", target, source.size() / 1024);

    int failures = 0;
    auto timed = [&](const QString &label, qint64 budget, const std::function<void()> &fn) {
        QElapsedTimer t;
        t.start();
        fn();
        const qint64 ms = t.elapsed();
        const bool ok = ms <= budget;
        if (!ok) ++failures;
        out << QString::asprintf("%-28s %6lld ms  (budget %lld)  %s\n",
                                 qPrintable(label), ms, budget, ok ? "OK" : "OVER BUDGET");
    };

    md::Document model;
    QTextDocument doc;
    const md::RenderStyle style = md::RenderStyle::system();
    timed("parse + render", renderBudget, [&] {
        model = md::parseDocument(source);
        md::renderToDocument(model, &doc, style);
    });
    doc.setTextWidth(800);
    timed("initial full layout", layoutBudget, [&] { doc.size(); });

    md::Document back;
    QString serialized;
    timed("save (reverse + serialize)", saveBudget, [&] {
        back = md::documentToModel(&doc);
        serialized = md::serializeDocument(back);
    });
    const QString canonical = source.endsWith(QStringLiteral("\n\n"))
                                  ? source.left(source.size() - 1)
                                  : source;
    if (serialized != canonical) {
        out << "round-trip: MISMATCH\n";
        ++failures;
    } else {
        out << "round-trip: identical\n";
    }

    timed("keystroke + relayout", editBudget, [&] {
        QTextCursor c(&doc);
        c.setPosition(doc.characterCount() / 2);
        c.insertText(QStringLiteral("x"));
        doc.documentLayout()->documentSize();
    });

    out << (failures == 0 ? "PERF OK\n" : QString::asprintf("PERF: %d OVER BUDGET\n", failures));
    return failures == 0 ? 0 : 1;
}
