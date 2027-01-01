#include "Parser.h"

#include <QRegularExpression>
#include <QStringList>

namespace md {
namespace {

// ---------------------------------------------------------------- inlines

bool isAsciiPunct(QChar c)
{
    const ushort u = c.unicode();
    return (u >= 33 && u <= 47) || (u >= 58 && u <= 64) || (u >= 91 && u <= 96)
        || (u >= 123 && u <= 126);
}

bool isWord(QChar c) { return c.isLetterOrNumber(); }

struct Run
{
    int len = 0;
    bool canOpen = false;
    bool canClose = false;
};

Run analyseRun(const QString &s, int i, QChar ch)
{
    int j = i;
    while (j < s.size() && s[j] == ch)
        ++j;
    const QChar before = i > 0 ? s[i - 1] : QLatin1Char(' ');
    const QChar after = j < s.size() ? s[j] : QLatin1Char(' ');
    Run r;
    r.len = j - i;
    r.canOpen = !after.isSpace();
    r.canClose = !before.isSpace();
    if (ch == QLatin1Char('_')) {
        r.canOpen = r.canOpen && !isWord(before);
        r.canClose = r.canClose && !isWord(after);
    }
    return r;
}

// Index just past the closing backtick run that matches the run at `i`, or -1.
int codeSpanEnd(const QString &s, int i)
{
    int n = 0;
    while (i + n < s.size() && s[i + n] == QLatin1Char('`'))
        ++n;
    int j = i + n;
    while (j < s.size()) {
        if (s[j] == QLatin1Char('`')) {
            int m = 0;
            while (j + m < s.size() && s[j + m] == QLatin1Char('`'))
                ++m;
            if (m == n)
                return j + m;
            j += m;
        } else {
            ++j;
        }
    }
    return -1;
}

int runLength(const QString &s, int i, QChar ch)
{
    int n = 0;
    while (i + n < s.size() && s[i + n] == ch)
        ++n;
    return n;
}

// Start of the run that closes an emphasis opened with `k` delimiters, or -1.
// Nested openers are skipped together with their own closers.
int findCloser(const QString &s, int from, QChar ch, int k)
{
    int j = from;
    while (j < s.size()) {
        const QChar c = s[j];
        if (c == QLatin1Char('\\')) {
            j += 2;
        } else if (c == QLatin1Char('`')) {
            const int end = codeSpanEnd(s, j);
            j = end > 0 ? end : j + runLength(s, j, c);
        } else if (c == ch) {
            const Run r = analyseRun(s, j, ch);
            if (ch == QLatin1Char('~') && r.len != 2) {
                j += r.len;
                continue;
            }
            if (r.canClose && r.len >= k)
                return j;
            if (r.canOpen) {
                const int kk = ch == QLatin1Char('~') ? 2 : qMin(r.len, 3);
                const int inner = findCloser(s, j + r.len, ch, kk);
                if (inner >= 0) {
                    j = inner + kk;
                    continue;
                }
            }
            j += r.len;
        } else {
            ++j;
        }
    }
    return -1;
}

// Index of the ']' matching the '[' at `open`, or -1.
int findClosingBracket(const QString &s, int open)
{
    int depth = 0;
    for (int j = open; j < s.size(); ++j) {
        const QChar c = s[j];
        if (c == QLatin1Char('\\')) {
            ++j;
        } else if (c == QLatin1Char('`')) {
            const int end = codeSpanEnd(s, j);
            if (end > 0)
                j = end - 1;
        } else if (c == QLatin1Char('[')) {
            ++depth;
        } else if (c == QLatin1Char(']')) {
            if (--depth == 0)
                return j;
        }
    }
    return -1;
}

QString unescape(const QString &s)
{
    QString out;
    for (int i = 0; i < s.size(); ++i) {
        if (s[i] == QLatin1Char('\\') && i + 1 < s.size() && isAsciiPunct(s[i + 1]))
            ++i;
        out += s[i];
    }
    return out;
}

// Parses "(dest "title")" starting at s[i] == '('. Returns the index after ')' or -1.
int parseLinkTail(const QString &s, int i, QString *url, QString *title)
{
    int j = i + 1;
    auto skipWs = [&] {
        while (j < s.size() && s[j].isSpace())
            ++j;
    };
    skipWs();
    QString dest;
    if (j < s.size() && s[j] == QLatin1Char('<')) {
        const int end = s.indexOf(QLatin1Char('>'), j + 1);
        if (end < 0)
            return -1;
        dest = s.mid(j + 1, end - j - 1);
        j = end + 1;
    } else {
        int depth = 0;
        const int begin = j;
        while (j < s.size() && !s[j].isSpace()) {
            if (s[j] == QLatin1Char('\\')) {
                ++j;
            } else if (s[j] == QLatin1Char('(')) {
                ++depth;
            } else if (s[j] == QLatin1Char(')')) {
                if (depth == 0)
                    break;
                --depth;
            }
            ++j;
        }
        dest = s.mid(begin, j - begin);
    }
    skipWs();
    QString t;
    if (j < s.size() && (s[j] == QLatin1Char('"') || s[j] == QLatin1Char('\'')
                         || s[j] == QLatin1Char('('))) {
        const QChar close = s[j] == QLatin1Char('(') ? QLatin1Char(')') : s[j];
        int k = j + 1;
        while (k < s.size() && s[k] != close) {
            if (s[k] == QLatin1Char('\\'))
                ++k;
            ++k;
        }
        if (k >= s.size())
            return -1;
        t = s.mid(j + 1, k - j - 1);
        j = k + 1;
        skipWs();
    }
    if (j >= s.size() || s[j] != QLatin1Char(')'))
        return -1;
    *url = unescape(dest);
    *title = unescape(t);
    return j + 1;
}

// Start of the "</u>" matching the "<u>" at `open`, or -1.
int findUnderlineCloser(const QString &s, int open)
{
    int depth = 0;
    for (int j = open; j < s.size(); ++j) {
        const QChar c = s[j];
        if (c == QLatin1Char('\\')) {
            ++j;
        } else if (c == QLatin1Char('`')) {
            const int end = codeSpanEnd(s, j);
            j = (end > 0 ? end : j + runLength(s, j, c)) - 1;
        } else if (QStringView(s).mid(j).startsWith(QLatin1String("<u>"))) {
            ++depth;
        } else if (QStringView(s).mid(j).startsWith(QLatin1String("</u>"))) {
            if (--depth == 0)
                return j;
        }
    }
    return -1;
}

bool looksLikeAutolink(const QString &c)
{
    static const QRegularExpression uri(QStringLiteral("^[A-Za-z][A-Za-z0-9+.-]{1,31}:[^\\s<>]*$"));
    static const QRegularExpression mail(QStringLiteral("^[^\\s@<>]+@[^\\s@<>]+\\.[^\\s@<>]+$"));
    return uri.match(c).hasMatch() || mail.match(c).hasMatch();
}

} // namespace

Inlines parseInlines(const QString &s)
{
    Inlines out;
    QString buf;
    auto flush = [&] {
        if (!buf.isEmpty()) {
            out.push_back(Inline::plain(buf));
            buf.clear();
        }
    };
    auto push = [&](Inline in) {
        flush();
        out.push_back(std::move(in));
    };

    int i = 0;
    while (i < s.size()) {
        const QChar c = s[i];

        if (c == QLatin1Char('\\')) {
            if (i + 1 < s.size() && s[i + 1] == QLatin1Char('\n')) {
                Inline br;
                br.kind = Inline::HardBreak;
                br.text = QStringLiteral("\\");
                push(br);
                i += 2;
                while (i < s.size() && (s[i] == QLatin1Char(' ') || s[i] == QLatin1Char('\t')))
                    ++i;
            } else if (i + 1 < s.size() && isAsciiPunct(s[i + 1])) {
                buf += s[i + 1];
                i += 2;
            } else {
                buf += c;
                ++i;
            }
        } else if (c == QLatin1Char('\n')) {
            int trailing = 0;
            while (trailing < buf.size() && buf[buf.size() - 1 - trailing] == QLatin1Char(' '))
                ++trailing;
            buf.chop(trailing);
            Inline br;
            br.kind = trailing >= 2 ? Inline::HardBreak : Inline::SoftBreak;
            push(br);
            ++i;
            while (i < s.size() && (s[i] == QLatin1Char(' ') || s[i] == QLatin1Char('\t')))
                ++i;
        } else if (c == QLatin1Char('`')) {
            const int end = codeSpanEnd(s, i);
            const int n = runLength(s, i, c);
            if (end < 0) {
                buf += QString(n, c);
                i += n;
            } else {
                QString code = s.mid(i + n, end - i - 2 * n);
                code.replace(QLatin1Char('\n'), QLatin1Char(' '));
                if (code.size() >= 2 && code.startsWith(QLatin1Char(' '))
                    && code.endsWith(QLatin1Char(' ')) && !code.trimmed().isEmpty())
                    code = code.mid(1, code.size() - 2);
                Inline in;
                in.kind = Inline::Code;
                in.text = code;
                push(in);
                i = end;
            }
        } else if (c == QLatin1Char('[') || (c == QLatin1Char('!') && i + 1 < s.size()
                                             && s[i + 1] == QLatin1Char('['))) {
            const bool image = c == QLatin1Char('!');
            const int open = image ? i + 1 : i;
            const int close = findClosingBracket(s, open);
            QString url, title;
            int end = -1;
            if (close > 0 && close + 1 < s.size() && s[close + 1] == QLatin1Char('('))
                end = parseLinkTail(s, close + 1, &url, &title);
            if (end < 0) {
                buf += c;
                ++i;
            } else {
                const QString label = s.mid(open + 1, close - open - 1);
                Inline in;
                in.kind = image ? Inline::Image : Inline::Link;
                in.url = url;
                in.title = title;
                if (image)
                    in.text = unescape(label);
                else
                    in.children = parseInlines(label);
                push(in);
                i = end;
            }
        } else if (c == QLatin1Char('<')) {
            // <br> hard break, any case and either closer (macOS
            // InlineMarkdown; canonical form <br>). Code spans are consumed
            // whole above, so a <br> inside backticks stays literal.
            static const QRegularExpression brRe(QStringLiteral("<br\\s*/?>"),
                                                 QRegularExpression::CaseInsensitiveOption);
            const QRegularExpressionMatch brMatch = brRe.match(s, i);
            const int underlineEnd = QStringView(s).mid(i).startsWith(QLatin1String("<u>"))
                ? findUnderlineCloser(s, i) : -1;
            if (underlineEnd >= 0) {
                Inline in;
                in.kind = Inline::Underline;
                in.children = parseInlines(s.mid(i + 3, underlineEnd - i - 3));
                push(in);
                i = underlineEnd + 4;
            } else if (brMatch.hasMatch() && brMatch.capturedStart() == i) {
                Inline br;
                br.kind = Inline::HardBreak;
                push(br);
                i = brMatch.capturedEnd();
            } else {
                const int end = s.indexOf(QLatin1Char('>'), i + 1);
                const QString inner = end > 0 ? s.mid(i + 1, end - i - 1) : QString();
                if (end > 0 && looksLikeAutolink(inner)) {
                    Inline in;
                    in.kind = Inline::Link;
                    in.autolink = true;
                    in.url = inner.contains(QLatin1Char('@')) && !inner.contains(QLatin1Char(':'))
                        ? QStringLiteral("mailto:") + inner : inner;
                    in.children.push_back(Inline::plain(inner));
                    push(in);
                    i = end + 1;
                } else {
                    buf += c;
                    ++i;
                }
            }
        } else if (c == QLatin1Char('=') && i + 1 < s.size() && s[i + 1] == QLatin1Char('=')) {
            int close = i + 2;
            while (close + 1 < s.size()) {
                if (s[close] == QLatin1Char('\\')) {
                    close += 2;
                } else if (s[close] == QLatin1Char('`')) {
                    const int end = codeSpanEnd(s, close);
                    close = end > 0 ? end : close + runLength(s, close, s[close]);
                } else if (s[close] == QLatin1Char('=') && s[close + 1] == QLatin1Char('=')) {
                    break;
                } else {
                    ++close;
                }
            }
            if (close > i + 2 && close + 1 < s.size()) {
                Inline in;
                in.kind = Inline::Highlight;
                in.children = parseInlines(s.mid(i + 2, close - i - 2));
                push(in);
                i = close + 2;
            } else {
                buf += QStringLiteral("==");
                i += 2;
            }
        } else if (c == QLatin1Char('*') || c == QLatin1Char('_') || c == QLatin1Char('~')) {
            const Run r = analyseRun(s, i, c);
            bool done = false;
            if (r.canOpen && (c != QLatin1Char('~') || r.len == 2)) {
                const int maxK = c == QLatin1Char('~') ? 2 : qMin(r.len, 3);
                const int minK = c == QLatin1Char('~') ? 2 : 1;
                for (int k = maxK; k >= minK && !done; --k) {
                    const int close = findCloser(s, i + r.len, c, k);
                    if (close < 0)
                        continue;
                    buf += QString(r.len - k, c);
                    Inline in;
                    in.text = QString(c);
                    in.children = parseInlines(s.mid(i + r.len, close - i - r.len));
                    if (c == QLatin1Char('~')) {
                        in.kind = Inline::Strike;
                    } else if (k == 1) {
                        in.kind = Inline::Emphasis;
                    } else if (k == 2) {
                        in.kind = Inline::Strong;
                    } else {
                        Inline strong;
                        strong.kind = Inline::Strong;
                        strong.text = in.text;
                        strong.children = std::move(in.children);
                        in = Inline();
                        in.text = QString(c);
                        in.kind = Inline::Emphasis;
                        in.children.push_back(std::move(strong));
                    }
                    push(in);
                    i = close + k;
                    done = true;
                }
            }
            if (!done) {
                buf += QString(r.len, c);
                i += r.len;
            }
        } else {
            buf += c;
            ++i;
        }
    }
    flush();
    return out;
}

// ----------------------------------------------------------------- blocks

namespace {

int indentWidth(const QString &l)
{
    int n = 0;
    while (n < l.size() && l[n] == QLatin1Char(' '))
        ++n;
    return n;
}

bool isBlank(const QString &l)
{
    for (const QChar c : l)
        if (!c.isSpace())
            return false;
    return true;
}

QString expandLeadingTabs(const QString &l)
{
    int n = 0;
    while (n < l.size() && (l[n] == QLatin1Char(' ') || l[n] == QLatin1Char('\t')))
        ++n;
    if (!l.left(n).contains(QLatin1Char('\t')))
        return l;
    QString lead;
    for (int i = 0; i < n; ++i)
        lead += l[i] == QLatin1Char('\t') ? QStringLiteral("    ") : QStringLiteral(" ");
    return lead + l.mid(n);
}

const QRegularExpression &fenceRe()
{
    static const QRegularExpression re(QStringLiteral("^( {0,3})(`{3,}|~{3,})[ \\t]*(.*?)[ \\t]*$"));
    return re;
}
const QRegularExpression &atxRe()
{
    static const QRegularExpression re(
        QStringLiteral("^ {0,3}(#{1,6})(?:[ \\t]+(.*?))?(?:[ \\t]+#+)?[ \\t]*$"));
    return re;
}
const QRegularExpression &dividerRe()
{
    static const QRegularExpression re(QStringLiteral("^ {0,3}([-*_])(?:[ \\t]*\\1){2,}[ \\t]*$"));
    return re;
}
const QRegularExpression &setextRe()
{
    static const QRegularExpression re(QStringLiteral("^ {0,3}(=+|-+)[ \\t]*$"));
    return re;
}
const QRegularExpression &markerRe()
{
    static const QRegularExpression re(QStringLiteral("^( {0,3})([-+*]|(\\d{1,9})([.)]))([ \\t]+|$)(.*)$"));
    return re;
}
const QRegularExpression &htmlRe()
{
    static const QRegularExpression re(
        QStringLiteral("^ {0,3}(<!--|</?(?:div|p|table|thead|tbody|tr|td|th|details|summary|pre|ul|ol|li|"
                       "h[1-6]|hr|section|article|aside|blockquote|figure|figcaption|center|iframe|"
                       "video|audio|img)(?:[\\s/>]|$))"),
        QRegularExpression::CaseInsensitiveOption);
    return re;
}
const QRegularExpression &tableSepRe()
{
    static const QRegularExpression re(
        QStringLiteral("^\\s*\\|?\\s*:?-+:?\\s*(\\|\\s*:?-+:?\\s*)*\\|?\\s*$"));
    return re;
}

struct Marker
{
    int width = 0;       // columns before the item's content
    bool ordered = false;
    QChar mark;          // '-', '+', '*', '.', ')'
    int number = 1;
    QString rest;        // content on the marker line
    bool empty = false;
};

bool parseMarker(const QString &l, Marker *m)
{
    const auto match = markerRe().match(l);
    if (!match.hasMatch())
        return false;
    const int indent = match.captured(1).size();
    const QString tok = match.captured(2);
    const int spaces = match.captured(5).size();
    QString rest = match.captured(6);
    m->ordered = !match.captured(3).isEmpty();
    m->mark = m->ordered ? match.captured(4)[0] : tok[0];
    m->number = m->ordered ? match.captured(3).toInt() : 1;
    m->empty = rest.isEmpty();
    int used = spaces;
    if (m->empty || spaces > 4) {
        if (spaces > 4)
            rest = QString(spaces - 1, QLatin1Char(' ')) + rest;
        used = 1;
    }
    m->rest = rest;
    m->width = indent + tok.size() + used;
    return true;
}

bool isDivider(const QString &l) { return dividerRe().match(l).hasMatch(); }

bool isMarkerLine(const QString &l)
{
    Marker m;
    return parseMarker(l, &m);
}

bool startsBlock(const QString &l, bool interruptingParagraph)
{
    if (indentWidth(l) >= 4)
        return false;
    if (fenceRe().match(l).hasMatch() || atxRe().match(l).hasMatch() || isDivider(l)
        || htmlRe().match(l).hasMatch())
        return true;
    if (l.trimmed().startsWith(QLatin1Char('>')))
        return true;
    Marker m;
    if (parseMarker(l, &m)) {
        if (!interruptingParagraph)
            return true;
        return !m.empty && (!m.ordered || m.number == 1);
    }
    return false;
}

QStringList splitRow(const QString &line)
{
    QString l = line.trimmed();
    if (l.startsWith(QLatin1Char('|')))
        l.remove(0, 1);
    if (l.endsWith(QLatin1Char('|')) && !l.endsWith(QLatin1String("\\|")))
        l.chop(1);
    QStringList cells;
    QString cur;
    for (int i = 0; i < l.size(); ++i) {
        if (l[i] == QLatin1Char('\\') && i + 1 < l.size()) {
            cur += l[i];
            cur += l[++i];
        } else if (l[i] == QLatin1Char('|')) {
            cells << cur.trimmed();
            cur.clear();
        } else {
            cur += l[i];
        }
    }
    cells << cur.trimmed();
    return cells;
}

bool isTableStart(const QStringList &lines, int i)
{
    if (i + 1 >= lines.size() || !lines[i].contains(QLatin1Char('|')))
        return false;
    if (!tableSepRe().match(lines[i + 1]).hasMatch() || !lines[i + 1].contains(QLatin1Char('-')))
        return false;
    if (!lines[i + 1].contains(QLatin1Char('|')) && !lines[i].contains(QLatin1Char('|')))
        return false;
    return splitRow(lines[i]).size() == splitRow(lines[i + 1]).size();
}

// Reports what each line of a (possibly nested) block sequence turned into.
struct LineTrace
{
    QList<int> origins; // the document line behind each line being parsed
    QList<LineRole> *roles;

    void mark(int from, int to, const LineRole &role) const
    {
        for (int i = from; i < to; ++i)
            (*roles)[origins[i]] = role;
    }
};

// `separated` reports a blank line between two of the blocks themselves.
Blocks parseBlocks(const QStringList &input, bool allowFrontmatter, bool *separated = nullptr,
                   const LineTrace *trace = nullptr);

Block parseList(const QStringList &lines, int &i, const LineTrace *trace)
{
    const int n = lines.size();
    Marker first;
    parseMarker(lines[i], &first);

    Block list;
    list.kind = Block::List;
    list.ordered = first.ordered;
    list.start = first.number;
    list.marker = first.mark;

    while (i < n) {
        Marker m;
        if (!parseMarker(lines[i], &m) || isDivider(lines[i]) || m.ordered != first.ordered
            || m.mark != first.mark)
            break;

        QStringList body;
        body << m.rest;
        LineTrace inner{{}, trace ? trace->roles : nullptr};
        const auto keep = [&](int line) {
            if (trace)
                inner.origins << trace->origins[line];
        };
        keep(i);
        ++i;
        int pendingBlanks = 0;
        while (i < n) {
            const QString &x = lines[i];
            if (isBlank(x)) {
                ++pendingBlanks;
                ++i;
                continue;
            }
            if (indentWidth(x) >= m.width) {
                for (int k = pendingBlanks; k > 0; --k) {
                    body << QString();
                    keep(i - k);
                }
                pendingBlanks = 0;
                body << x.mid(m.width);
                keep(i);
                ++i;
                continue;
            }
            if (pendingBlanks == 0 && !isBlank(body.last()) && !startsBlock(x, true)
                && !isMarkerLine(x)) {
                body << x.trimmed();
                keep(i);
                ++i;
                continue;
            }
            break;
        }

        ListItem item;
        static const QRegularExpression taskRe(QStringLiteral("^\\[([ xX])\\](?:[ \\t]+|$)(.*)$"));
        const auto task = taskRe.match(body[0]);
        if (task.hasMatch()) {
            item.isTask = true;
            item.checked = task.captured(1) != QLatin1String(" ");
            body[0] = task.captured(2);
        }
        bool separated = false;
        item.blocks = parseBlocks(body, false, &separated, trace ? &inner : nullptr);
        list.loose |= separated;
        list.items.push_back(std::move(item));

        Marker next;
        if (pendingBlanks > 0 && i < n && parseMarker(lines[i], &next) && !isDivider(lines[i])
            && next.ordered == first.ordered && next.mark == first.mark)
            list.loose = true;
    }
    return list;
}

Blocks parseBlocks(const QStringList &rawLines, bool allowFrontmatter, bool *separated,
                   const LineTrace *trace)
{
    const auto inlinesOf = [trace](const QString &text) {
        return trace ? Inlines() : parseInlines(text);
    };
    QStringList lines;
    for (const QString &l : rawLines)
        lines << expandLeadingTabs(l);

    Blocks out;
    const int n = lines.size();
    int i = 0;

    // A blank line after the opening "---" makes it a divider.
    if (allowFrontmatter && n > 1 && lines[0].trimmed() == QLatin1String("---") && !isBlank(lines[1])) {
        for (int j = 1; j < n; ++j) {
            const QString t = lines[j].trimmed();
            if (t == QLatin1String("---") || t == QLatin1String("...")) {
                Block b;
                b.kind = Block::Frontmatter;
                b.text = lines.mid(1, j - 1).join(QLatin1Char('\n'));
                out.push_back(std::move(b));
                i = j + 1;
                if (trace)
                    trace->mark(0, i, {LineRole::Code});
                break;
            }
        }
    }

    while (i < n) {
        const QString &l = lines[i];
        if (isBlank(l)) {
            ++i;
            continue;
        }
        if (separated && !out.empty() && isBlank(lines[i - 1]))
            *separated = true;

        if (indentWidth(l) >= 4) {
            const int start = i;
            QStringList code;
            while (i < n && (isBlank(lines[i]) || indentWidth(lines[i]) >= 4)) {
                code << (isBlank(lines[i]) ? QString() : lines[i].mid(4));
                ++i;
            }
            while (!code.isEmpty() && code.last().isEmpty())
                code.removeLast();
            if (trace)
                trace->mark(start, start + code.size(), {LineRole::Code});
            Block b;
            b.kind = Block::CodeBlock;
            b.text = code.join(QLatin1Char('\n'));
            out.push_back(std::move(b));
            continue;
        }

        if (const auto f = fenceRe().match(l); f.hasMatch()
            && !(f.captured(2)[0] == QLatin1Char('`') && f.captured(3).contains(QLatin1Char('`')))) {
            const int indent = f.captured(1).size();
            const QString fence = f.captured(2);
            Block b;
            b.kind = Block::CodeBlock;
            b.fence = fence;
            b.info = f.captured(3);
            QStringList code;
            const int start = i;
            bool closed = false;
            ++i;
            while (i < n) {
                const auto c = fenceRe().match(lines[i]);
                if (c.hasMatch() && c.captured(2)[0] == fence[0] && c.captured(2).size() >= fence.size()
                    && c.captured(3).isEmpty()) {
                    closed = true;
                    ++i;
                    break;
                }
                const int strip = qMin(indent, indentWidth(lines[i]));
                code << lines[i].mid(strip);
                ++i;
            }
            if (trace)
                trace->mark(start, i, {LineRole::Code, !closed});
            b.text = code.join(QLatin1Char('\n'));
            out.push_back(std::move(b));
            continue;
        }

        if (const auto h = atxRe().match(l); h.hasMatch()) {
            Block b;
            b.kind = Block::Heading;
            b.level = h.captured(1).size();
            b.inlines = inlinesOf(h.captured(2));
            out.push_back(std::move(b));
            ++i;
            continue;
        }

        if (isDivider(l)) {
            Block b;
            b.kind = Block::Divider;
            b.text = l.trimmed();
            out.push_back(std::move(b));
            ++i;
            continue;
        }

        if (l.trimmed().startsWith(QLatin1Char('>'))) {
            static const QRegularExpression strip(QStringLiteral("^ {0,3}> ?"));
            QStringList inner;
            const int start = i;
            while (i < n && !isBlank(lines[i])) {
                if (lines[i].trimmed().startsWith(QLatin1Char('>'))) {
                    inner << lines[i].remove(strip);
                } else if (!inner.isEmpty() && !isBlank(inner.last()) && !startsBlock(lines[i], true)
                           && !isMarkerLine(lines[i])) {
                    inner << lines[i].trimmed();
                } else {
                    break;
                }
                ++i;
            }
            Block b;
            b.kind = Block::Quote;
            if (trace) {
                const LineTrace nested{trace->origins.mid(start, i - start), trace->roles};
                b.children = parseBlocks(inner, false, nullptr, &nested);
            } else {
                b.children = parseBlocks(inner, false);
            }
            out.push_back(std::move(b));
            continue;
        }

        Marker m;
        if (parseMarker(l, &m)) {
            out.push_back(parseList(lines, i, trace));
            continue;
        }

        if (htmlRe().match(l).hasMatch()) {
            QStringList html;
            const bool comment = l.trimmed().startsWith(QLatin1String("<!--"));
            while (i < n) {
                html << lines[i];
                const bool last = comment ? lines[i].contains(QLatin1String("-->")) : false;
                ++i;
                if (last || (!comment && (i >= n || isBlank(lines[i]))))
                    break;
            }
            Block b;
            b.kind = Block::Html;
            b.text = html.join(QLatin1Char('\n'));
            out.push_back(std::move(b));
            continue;
        }

        const auto markRow = [&](int start, int line, int cells) {
            if (trace)
                trace->mark(line, line + 1,
                            {LineRole::TableRow, false, trace->origins[start], line < start + 2, cells});
        };
        if (isTableStart(lines, i)) {
            const int start = i;
            Block b;
            b.kind = Block::Table;
            const QStringList head = splitRow(lines[i]);
            for (const QString &spec : splitRow(lines[i + 1])) {
                const bool left = spec.startsWith(QLatin1Char(':'));
                const bool right = spec.endsWith(QLatin1Char(':'));
                b.aligns.push_back(left && right ? Block::Align::Center
                                   : left        ? Block::Align::Left
                                   : right       ? Block::Align::Right
                                                 : Block::Align::None);
            }
            auto addRow = [&](const QStringList &cells) {
                std::vector<TableCell> row;
                for (int c = 0; c < head.size(); ++c)
                    row.push_back({inlinesOf(c < cells.size() ? cells[c] : QString())});
                b.rows.push_back(std::move(row));
            };
            addRow(head);
            markRow(start, i, head.size());
            markRow(start, i + 1, head.size());
            i += 2;
            while (i < n && !isBlank(lines[i]) && !startsBlock(lines[i], true)) {
                const QStringList cells = splitRow(lines[i]);
                addRow(cells);
                markRow(start, i, cells.size());
                ++i;
            }
            out.push_back(std::move(b));
            continue;
        }

        if (trace && l.trimmed().startsWith(QLatin1Char('|')) && i + 1 < n
            && lines[i + 1].contains(QLatin1Char('|')) && lines[i + 1].contains(QLatin1Char('-'))
            && tableSepRe().match(lines[i + 1]).hasMatch()) {
            markRow(i, i, splitRow(l).size());
            markRow(i, i + 1, splitRow(lines[i + 1]).size());
        }

        // Paragraph, possibly a setext heading.
        QStringList para;
        para << l.mid(indentWidth(l));
        ++i;
        Block b;
        b.kind = Block::Paragraph;
        while (i < n && !isBlank(lines[i])) {
            if (const auto s = setextRe().match(lines[i]); s.hasMatch()) {
                b.kind = Block::Heading;
                b.setext = true;
                b.level = s.captured(1)[0] == QLatin1Char('=') ? 1 : 2;
                ++i;
                break;
            }
            if (startsBlock(lines[i], true)
                || (lines[i].trimmed().startsWith(QLatin1Char('|')) && isTableStart(lines, i)))
                break;
            para << lines[i].mid(indentWidth(lines[i]));
            ++i;
        }
        // Trailing spaces on the last line carry no meaning.
        QString last = para.last();
        while (last.endsWith(QLatin1Char(' ')))
            last.chop(1);
        para.last() = last;
        b.inlines = inlinesOf(para.join(QLatin1Char('\n')));
        out.push_back(std::move(b));
    }
    return out;
}

} // namespace

QList<LineRole> lineRoles(const QStringList &lines)
{
    QList<LineRole> roles(lines.size());
    LineTrace trace{{}, &roles};
    for (int i = 0; i < lines.size(); ++i)
        trace.origins << i;
    parseBlocks(lines, true, nullptr, &trace);
    return roles;
}

bool startsHtmlBlock(const QString &line)
{
    return htmlRe().match(line).hasMatch();
}

bool looksLikeMarkdown(const QString &text)
{
    // Port of the macOS markdownSyntaxPattern: block openers at line start,
    // or inline constructs anywhere. QRegularExpression syntax is close
    // enough to the ICU original to port verbatim.
    static const QRegularExpression re(QStringLiteral(
        "(?m)^\\s{0,3}(?:#{1,6}\\s|>\\s?|[-+*]\\s+|\\d+[.)]\\s+|```|~~~|(?:---|\\*\\*\\*|___)\\s*$"
        "|\\|.*\\||\\[\\^[^\\]]+\\]:|<pre)"
        "|!\\[[^\\]]*\\]\\([^)]+\\)|\\[[^\\]]+\\]\\([^)]+\\)|\\[\\^[^\\]]+\\]"
        "|<(?:https?://|[^@\\s]+@)[^>\\s]+>"
        "|<(?:b|i|u|em|strong|sub|sup|mark|code|del|s|br)\\s*/?>"
        "|\\*\\*[^*\\n]+\\*\\*|~~[^~\\n]+~~|==[^=\\n]+==|`[^`\\n]+`|<u>[^<\\n]+</u>|\\*[^*\\n]+\\*"));
    return re.match(text).hasMatch();
}

Document parseDocument(const QString &source, bool allowFrontmatter)
{
    QString text = source;
    text.replace(QStringLiteral("\r\n"), QStringLiteral("\n")).replace(QLatin1Char('\r'), QLatin1Char('\n'));
    QStringList lines = text.split(QLatin1Char('\n'));
    if (!lines.isEmpty() && lines.last().isEmpty())
        lines.removeLast();
    Document doc;
    doc.blocks = parseBlocks(lines, allowFrontmatter);
    return doc;
}

} // namespace md
