#pragma once

#include <QString>
#include <vector>

// Document model for the Markdown engine. Parsing produces this tree and
// serialization consumes it; the model keeps enough source detail (markers,
// fence strings, soft line breaks) that an unedited canonical document
// round-trips byte for byte.
namespace md {

struct Inline
{
    enum Kind { Text, Code, Emphasis, Strong, Strike, Underline, Link, Image, SoftBreak, HardBreak };

    Kind kind = Text;
    QString text;  // Text / Code content, Image alt text
    QString url;   // Link / Image destination
    QString title; // Link / Image title
    bool autolink = false; // Link written as <url>
    std::vector<Inline> children; // Emphasis / Strong / Strike / Underline / Link content

    static Inline plain(const QString &s)
    {
        Inline i;
        i.text = s;
        return i;
    }
};

using Inlines = std::vector<Inline>;

struct Block;
using Blocks = std::vector<Block>;

struct ListItem
{
    bool isTask = false;
    bool checked = false;
    Blocks blocks;
};

struct TableCell
{
    Inlines content;
};

struct Block
{
    enum Kind { Paragraph, Heading, CodeBlock, Quote, List, Divider, Table, Frontmatter, Html };
    enum class Align { None, Left, Center, Right };

    Kind kind = Paragraph;

    // Paragraph / Heading
    Inlines inlines;
    int level = 1;           // Heading 1-6
    bool setext = false;     // Heading written with === / --- underline

    // CodeBlock / Divider / Frontmatter / Html: raw text
    QString text;
    QString fence;           // CodeBlock: opening fence ("```", "~~~~"); empty for indented code
    QString info;            // CodeBlock info string

    // Quote
    Blocks children;

    // List
    std::vector<ListItem> items;
    bool ordered = false;
    int start = 1;
    QChar marker = QLatin1Char('-'); // '-', '*', '+' or the ordered delimiter '.' / ')'
    bool loose = false;

    // Table
    std::vector<Align> aligns;
    std::vector<std::vector<TableCell>> rows; // rows[0] is the header
};

struct Document
{
    Blocks blocks;
};

} // namespace md
