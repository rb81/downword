#pragma once

#include <QAbstractButton>

class ElidedLabel;
class QLabel;

// What a pane is about, a folder or a document: icon, name and place. The
// whole surface opens its menu.
class IdentityHeader : public QAbstractButton
{
    Q_OBJECT
public:
    explicit IdentityHeader(const QString &iconName, QWidget *parent = nullptr);

    // The suffix is quieter than the name, and never cut short.
    void setIdentity(const QString &name, const QString &suffix, const QString &place, const QString &help);
    QString name() const;
    QString place() const;
    void refreshTheme();
    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;

private:
    QString m_iconName;
    QLabel *m_icon;
    QLabel *m_chevron;
    ElidedLabel *m_name;
    QLabel *m_suffix;
    ElidedLabel *m_place;
};
