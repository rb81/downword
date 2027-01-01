#pragma once

#include <QWidget>
#include <QPointer>

class QHBoxLayout;
class QToolButton;
class QLabel;
class QFrame;
class QMenu;
class QTextEdit;
class QTextDocument;

// The formatting ribbon: paragraph style menu, character formatting,
// and block/insert tools. Ported from StudioRibbon.swift.
// Operates on the active DocumentTab's QTextEdit via the Markdown engine's
// format properties.
class StudioRibbon : public QWidget
{
    Q_OBJECT
public:
    explicit StudioRibbon(QWidget *parent = nullptr);

    // Called when the active document changes; reconnects signals.
    void setEditor(QTextEdit *editor);

    // Refresh button states from the cursor's current formatting.
    void refreshState();

    // Enables/disables the formatting buttons (source mode refuses
    // formatting; undo/redo stay enabled). macOS guards its formatting
    // entry points with !isSourceMode.
    void setFormattingEnabled(bool enabled);
    void refreshTheme();

signals:
    void formatRequested(const QString &command);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    QToolButton *addButton(const QString &icon, const QString &tooltip,
                           const QString &command, bool checkable = false);
    QFrame *addSeparator();
    void buildParagraphStyleMenu();
    void updateOverflow();
    void populateOverflow();
    void onParagraphStyleChosen();

    QTextEdit *m_editor = nullptr;
    QPointer<QTextDocument> m_contentsDocument;
    int m_contentsRevision = -1;
    bool m_hasContents = false;
    QHBoxLayout *m_layout;

    // Paragraph style
    QLabel *m_styleButton;
    QMenu *m_styleMenu;

    // Character formatting
    QToolButton *m_bold;
    QToolButton *m_italic;
    QToolButton *m_underline;
    QToolButton *m_strike;
    QToolButton *m_highlight;
    QToolButton *m_code;
    QToolButton *m_link;

    // Block tools
    QToolButton *m_bulletList;
    QToolButton *m_numberedList;
    QToolButton *m_taskList;
    QToolButton *m_outdent;
    QToolButton *m_indent;
    QToolButton *m_quote;
    QToolButton *m_codeBlock;

    // Insert tools
    QToolButton *m_image;
    QToolButton *m_table;
    QToolButton *m_divider;
    QToolButton *m_contents;
    QToolButton *m_lineBreak;
    QToolButton *m_overflow;
    QMenu *m_overflowMenu;

    // History
    QToolButton *m_undo;
    QToolButton *m_redo;
    bool m_formattingEnabled = true;
};
