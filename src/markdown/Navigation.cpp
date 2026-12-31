#include "Navigation.h"

#include "DocumentRenderer.h"
#include "Model.h"
#include "Properties.h"

#include <QTextBlock>
#include <QTextDocument>
#include <QTextFrame>

#include <algorithm>

namespace md {

namespace {

// Visits every block in the document in document order, recursing into
// frames so table cell blocks are included (macOS reads a flat text
// storage, where cell text lives in the same string).
template <typename F>
void walkBlocks(QTextFrame *frame, F &&fn)
{
    for (auto it = frame->begin(); !it.atEnd(); ++it) {
        if (QTextFrame *child = it.currentFrame())
            walkBlocks(child, fn);
        else if (QTextBlock block = it.currentBlock(); block.isValid())
            fn(block);
    }
}

bool isWordChar(const QChar &c)
{
    return c.isLetterOrNumber() || c == QLatin1Char('_');
}

bool isWholeWord(const QString &text, int pos, int end)
{
    const bool startsAtBoundary = pos == 0 || !isWordChar(text.at(pos - 1));
    const bool endsAtBoundary = end >= text.size() || !isWordChar(text.at(end));
    return startsAtBoundary && endsAtBoundary;
}

// Heading text without the list marker prefix. List prefixes are literal
// text at the block start carrying the InlinePrefix property (the reverse
// mapping skips them the same way). macOS's outline reads the raw paragraph
// range, which would include the prefix; no macOS test covers a heading
// inside a list item, and showing "• Title" in the Contents pane is clearly
// unintended, so the prefix is stripped for display. The heading position
// itself stays at the block start, matching the macOS navigate target.
QString headingTitle(const QTextBlock &block)
{
    int prefixLen = 0;
    for (auto it = block.begin(); !it.atEnd(); ++it) {
        const QTextFragment fragment = it.fragment();
        if (!fragment.isValid() || fragment.position() != block.position() + prefixLen
            || !fragment.charFormat().hasProperty(InlinePrefix))
            break;
        prefixLen += fragment.length();
    }
    return md::readableText(block).mid(prefixLen).trimmed();
}

} // namespace

QList<OutlineItem> outline(const QTextDocument *doc)
{
    QList<OutlineItem> items;
    if (!doc)
        return items;

    walkBlocks(const_cast<QTextDocument *>(doc)->rootFrame(), [&](const QTextBlock &block) {
        const QTextBlockFormat fmt = block.blockFormat();
        if (fmt.intProperty(BlockKind) != int(Block::Heading))
            return;
        OutlineItem item;
        item.headingPos = block.position();
        item.id = item.headingPos;
        item.level = fmt.intProperty(BlockLevel);
        if (item.level < 1 || item.level > 6)
            item.level = 1;
        item.title = headingTitle(block);
        item.isUntitled = item.title.isEmpty();
        item.isNested = !fmt.property(BlockPath).toStringList().isEmpty()
            || QTextCursor(block).currentTable();
        item.parentId = -1;
        for (int i = items.size() - 1; i >= 0; --i) {
            if (items[i].level < item.level) {
                item.parentId = items[i].id;
                break;
            }
        }
        items.append(item);
    });

    // Section ends: the next heading of equal or higher level, else the
    // document end (characterCount()-1 is the last valid cursor position).
    const int docEnd = doc->characterCount() - 1;
    for (int i = 0; i < items.size(); ++i) {
        int end = docEnd;
        for (int j = i + 1; j < items.size(); ++j) {
            if (items[j].level <= items[i].level) {
                end = items[j].headingPos;
                break;
            }
        }
        items[i].sectionEnd = end;
    }
    return items;
}

int siblingSection(const QList<OutlineItem> &items, int id, bool above)
{
    const auto item = std::find_if(items.begin(), items.end(), [id](const OutlineItem &i) { return i.id == id; });
    if (item == items.end() || item->isNested)
        return -1;
    const qsizetype step = above ? -1 : 1;
    for (qsizetype i = item - items.begin() + step; i >= 0 && i < items.size(); i += step) {
        if (items[i].isNested || items[i].level > item->level)
            continue;
        return items[i].level == item->level ? items[i].id : -1;
    }
    return -1;
}

std::optional<Document> withSectionMoved(Document doc, int &heading, bool up)
{
    QList<int> starts;
    for (int i = 0; i < int(doc.blocks.size()); ++i)
        if (doc.blocks[i].kind == Block::Heading)
            starts << i;
    if (heading < 0 || heading >= starts.size())
        return std::nullopt;
    const int level = doc.blocks[starts[heading]].level;
    // The next heading at this level or above it.
    const auto after = [&](int from) {
        int next = from + 1;
        while (next < starts.size() && doc.blocks[starts[next]].level > level)
            ++next;
        return next;
    };
    int first = heading;
    if (up) {
        do {
            --first;
        } while (first >= 0 && doc.blocks[starts[first]].level > level);
        if (first < 0)
            return std::nullopt;
    }
    const int second = after(first);
    if (second >= starts.size() || doc.blocks[starts[first]].level != level
        || doc.blocks[starts[second]].level != level)
        return std::nullopt;
    const int end = after(second);
    const auto begin = doc.blocks.begin();
    std::rotate(begin + starts[first], begin + starts[second],
                end < starts.size() ? begin + starts[end] : doc.blocks.end());
    heading = up ? first : first + end - second;
    return doc;
}

QList<QPair<int, int>> matchRanges(const QString &text, const QString &query,
                                   const SearchOptions &options)
{
    QList<QPair<int, int>> result;
    if (query.isEmpty())
        return result;

    const Qt::CaseSensitivity cs =
        options.caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
    int from = 0;
    while (true) {
        const int pos = text.indexOf(query, from, cs);
        if (pos < 0)
            break;
        const int end = pos + query.size();
        if (!options.wholeWords || isWholeWord(text, pos, end))
            result.append({pos, query.size()});
        from = end; // non-overlapping, like the macOS scan
    }
    return result;
}

QList<SearchMatch> matches(const QTextDocument *doc, const QString &query,
                           const SearchOptions &options)
{
    QList<SearchMatch> result;
    if (!doc || query.isEmpty())
        return result;

    walkBlocks(const_cast<QTextDocument *>(doc)->rootFrame(), [&](const QTextBlock &block) {
        const QString text = block.text();
        const QString excerpt = text.trimmed();
        for (const auto &range : matchRanges(text, query, options))
            result.append({block.position() + range.first, range.second, excerpt});
    });
    return result;
}

QString slug(const QString &title, QHash<QString, int> &seen)
{
    QString name;
    for (const char32_t c : title.toLower().toUcs4()) {
        if (QChar::isLetterOrNumber(c))
            name += QChar::fromUcs4(c);
        else if ((c == U'-' || c == U'_' || QChar::isSpace(c)) && !name.isEmpty() && !name.endsWith(QLatin1Char('-')))
            name += QLatin1Char('-');
    }
    while (name.endsWith(QLatin1Char('-')))
        name.chop(1);
    if (name.isEmpty())
        name = QStringLiteral("section");
    const int repeats = seen[name]++;
    return repeats ? name + QLatin1Char('-') + QString::number(repeats) : name;
}

int sectionPosition(const QTextDocument *doc, const QString &anchor)
{
    QHash<QString, int> seen;
    const QList<OutlineItem> items = outline(doc);
    for (const OutlineItem &item : items)
        if (slug(item.title, seen).compare(anchor, Qt::CaseInsensitive) == 0)
            return item.headingPos;
    return -1;
}

bool hasContents(const QTextDocument *doc)
{
    for (QTextBlock block = doc->begin(); block.isValid(); block = block.next()) {
        const QTextBlockFormat format = block.blockFormat();
        if (format.intProperty(BlockKind) == int(Block::Heading) && format.intProperty(BlockLevel) <= 2
            && !headingTitle(block).isEmpty())
            return true;
    }
    return false;
}

std::optional<Document> tableOfContents(const QTextDocument *doc)
{
    Block list;
    list.kind = Block::List;
    list.ordered = true;
    list.marker = QLatin1Char('.');
    QHash<QString, int> seen;
    for (const OutlineItem &item : outline(doc)) {
        const QString anchor = slug(item.title, seen);
        if (item.level > 2 || item.isUntitled)
            continue;
        Inline link;
        link.kind = Inline::Link;
        link.url = QLatin1Char('#') + anchor;
        link.children = {Inline::plain(item.title)};
        Block line;
        line.inlines = {link};
        list.items.push_back({false, false, {line}});
    }
    if (list.items.empty())
        return std::nullopt;
    return Document{{list}};
}

} // namespace md
