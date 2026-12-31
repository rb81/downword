#pragma once

#include <QWidget>

class QHBoxLayout;
class QLabel;
class QToolButton;
class CrumbButton;

// The single-line header: document identity on the left, window-level
// actions (save, focus, export) on the right. Ported from StudioHeader.swift.
class StudioHeader : public QWidget
{
    Q_OBJECT
public:
    explicit StudioHeader(QWidget *parent = nullptr);

    void setDocumentIdentity(const QString &folderName, const QString &title,
                             const QString &fileExtension, bool isEdited);
    void setFocusMode(bool active);
    void setSaveEnabled(bool enabled);
    void setRenamable(bool renamable);
    void refreshTheme();

    QWidget *titleWidget() const;

signals:
    void saveRequested();
    void focusModeRequested();
    void exportRequested();
    void folderClicked();
    void renameRequested();

private:
    QHBoxLayout *m_layout;
    CrumbButton *m_folderButton;
    QLabel *m_separator;
    CrumbButton *m_titleButton;
    QLabel *m_editedDot;
    QToolButton *m_saveButton;
    QToolButton *m_focusButton;
    QToolButton *m_exportButton;
    bool m_focusMode = false;
};
