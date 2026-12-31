#include "DocumentPane.h"

#include "AppPreferences.h"
#include "DocumentTab.h"
#include "FileManager.h"
#include "studio/IdentityHeader.h"
#include "studio/PreferencesControls.h"
#include "studio/StudioIcons.h"
#include "DisplayPath.h"

#include <QFileInfo>
#include <QLocale>
#include <QMenu>
#include <QPainter>
#include <QScrollArea>

using namespace Studio;

namespace {

constexpr int controlWidth = 136;

// As high as the status bar, with the rule inside its top edge.
class Footer : public QWidget
{
public:
    using QWidget::QWidget;

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter(this).fillRect(0, 0, width(), 1, currentPalette().line);
    }
};

} // namespace

DocumentPane::DocumentPane(QWidget *parent) : StudioPane(tr("Document"), parent)
{
    auto *top = new QVBoxLayout;
    top->setContentsMargins(Metrics::paneGutter, Spacing::control, Metrics::paneGutter, Spacing::control);
    m_identity = new IdentityHeader(QStringLiteral("page"));
    connect(m_identity, &QAbstractButton::clicked, this, &DocumentPane::showFileMenu);
    top->addWidget(m_identity);
    contentLayout()->addLayout(top);
    contentLayout()->addWidget(new Hairline);

    auto *scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setFocusPolicy(Qt::NoFocus);
    scroll->setStyleSheet(QStringLiteral("QScrollArea { background: transparent; border: none; }"));
    auto *content = new QWidget;
    m_choices = content;
    auto *column = new QVBoxLayout(content);
    column->setContentsMargins(Metrics::paneHeaderLeading, Spacing::detail, Metrics::paneHeaderLeading, Spacing::detail);
    column->setSpacing(0);

    const auto section = [column](const QString &id, const QString &title) {
        if (column->count())
            column->addWidget(new Hairline);
        auto *made = new SettingSection(id, title);
        column->addWidget(made);
        return made->body();
    };

    QVBoxLayout *statistics = section(QStringLiteral("document-statistics"), tr("Statistics"));
    const auto figure = [statistics](const QString &label, const QString &name) {
        auto *value = new Text({}, &Palette::secondary);
        value->setObjectName(name);
        statistics->addWidget(new SettingRow(label, {}, value));
        return value;
    };
    m_words = figure(tr("Words"), QStringLiteral("documentWords"));
    m_characters = figure(tr("Characters"), QStringLiteral("documentCharacters"));
    m_readingTime = figure(tr("Reading time"), QStringLiteral("documentReadingTime"));

    QVBoxLayout *typeface = section(QStringLiteral("document-typeface"), tr("Typeface"));
    auto *body = new FontBox(tr("Body typeface"), tr("System font"));
    auto *headings = new FontBox(tr("Heading typeface"), tr("Same as body"));
    for (FontBox *box : {body, headings})
        box->setFixedWidth(controlWidth);
    connect(body, &QComboBox::activated, this, [this, body] { change([body](auto &p) { p.bodyFont = body->family(); }); });
    connect(headings, &QComboBox::activated, this, [this, headings] { change([headings](auto &p) { p.headingFont = headings->family(); }); });
    typeface->addWidget(new SettingRow(tr("Body"), {}, body));
    typeface->addWidget(new SettingRow(tr("Headings"), {}, headings));

    QVBoxLayout *page = section(QStringLiteral("document-page"), tr("Page"));
    auto *format = new SegmentedControl(tr("Page format"), {tr("A4"), tr("Letter")});
    connect(format, &SegmentedControl::selected, this, [this](int index) {
        change([index](auto &p) { p.pageFormat = index ? DocumentPreferences::PageFormat::Letter : DocumentPreferences::PageFormat::A4; });
    });
    auto *size = new Stepper(tr("Text size"), int(DocumentPreferences::kMinimumFontSize), int(DocumentPreferences::kMaximumFontSize));
    connect(size, &Stepper::valueChanged, this, [this](int value) { change([value](auto &p) { p.fontSize = value; }); });
    auto *direction = new SelectBox(tr("Text direction"));
    direction->setFixedWidth(controlWidth);
    direction->addItems({tr("Left to right"), tr("Right to left")});
    connect(direction, &QComboBox::activated, this, [this](int index) { change([index](auto &p) { p.rightToLeft = index == 1; }); });
    page->addWidget(new SettingRow(tr("Format"), {}, format));
    page->addWidget(new SettingRow(tr("Text size"), {}, size));
    page->addWidget(new SettingRow(tr("Direction"), {}, direction));

    QVBoxLayout *images = section(QStringLiteral("document-images"), tr("Images"));
    auto *remote = new Toggle(tr("Remote images"));
    remote->setObjectName(QStringLiteral("documentRemoteImages"));
    remote->setToolTip(tr("Load images from the web. While this is off, nothing is fetched."));
    connect(remote, &QAbstractButton::clicked, this, [this](bool on) { change([on](auto &p) { p.loadRemoteImages = on; }); });
    images->addWidget(new SettingRow(tr("Remote images"), {}, remote));
    column->addStretch(1);
    scroll->setWidget(content);
    content->setAutoFillBackground(false);
    contentLayout()->addWidget(scroll, 1);

    auto *footer = new Footer;
    footer->setFixedHeight(Metrics::statusHeight);
    auto *bottom = new QHBoxLayout(footer);
    bottom->setContentsMargins(Metrics::paneHeaderLeading, 0, Metrics::paneGutter - 2, 0);
    auto *scope = new Text(tr("Applies to this document only"), &Palette::secondary, Typography::caption);
    scope->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    bottom->addWidget(scope, 1);
    m_reset = new ActionButton(tr("Reset"), ActionButton::Secondary, QStringLiteral("restore"));
    m_reset->setObjectName(QStringLiteral("resetDocument"));
    m_reset->setCompact(true);
    connect(m_reset, &QAbstractButton::clicked, this, [this] {
        if (m_tab)
            m_tab->clearOwnPreferences();
    });
    bottom->addWidget(m_reset);
    contentLayout()->addWidget(footer);

    m_show = [=](const DocumentPreferences &p) {
        body->setFamily(p.bodyFont);
        headings->setFamily(p.headingFont);
        format->setCurrent(p.pageFormat == DocumentPreferences::PageFormat::Letter);
        size->setValue(qRound(p.fontSize));
        direction->setCurrentIndex(p.rightToLeft);
        remote->setChecked(p.loadRemoteImages);
    };
    setStatistics({});
}

void DocumentPane::setDocument(DocumentTab *tab)
{
    if (m_tab != tab) {
        if (m_tab)
            disconnect(m_tab, &DocumentTab::preferencesChanged, this, nullptr);
        m_tab = tab;
        if (tab)
            connect(tab, &DocumentTab::preferencesChanged, this, &DocumentPane::updateChoices);
    }
    updateIdentity();
    updateChoices();
}

void DocumentPane::setStatistics(const DocumentStatistics &statistics)
{
    const QLocale locale;
    m_words->setText(locale.toString(statistics.words));
    m_characters->setText(locale.toString(statistics.characters));
    const int hours = statistics.readingMinutes() / 60, minutes = statistics.readingMinutes() % 60;
    m_readingTime->setText(!hours      ? tr("%1 min").arg(minutes)
                           : minutes   ? tr("%1 h %2 min").arg(hours).arg(minutes)
                                       : tr("%1 h").arg(hours));
}

void DocumentPane::updateIdentity()
{
    const QString path = m_tab ? m_tab->filePath() : QString();
    if (path.isEmpty()) {
        m_identity->setIdentity(tr("Untitled"), {}, tr("Not saved yet"), tr("File options"));
        return;
    }
    const QFileInfo info(path);
    m_identity->setIdentity(info.completeBaseName(), info.suffix().isEmpty() ? QString() : QLatin1Char('.') + info.suffix(),
                            paths::folderLocation(path), path);
}

void DocumentPane::updateChoices()
{
    if (!m_tab)
        return;
    m_show(m_tab->preferences());
    const bool own = m_tab->metadata().hasOwnPreferences();
    m_reset->setEnabled(own);
    m_reset->setToolTip(own ? tr("Use your new-document defaults for this document")
                            : tr("This document already uses your defaults"));
}

void DocumentPane::change(const std::function<void(DocumentPreferences &)> &edit)
{
    if (!m_tab)
        return;
    DocumentPreferences preferences = m_tab->preferences();
    edit(preferences);
    m_tab->setOwnPreferences(preferences);
}

void DocumentPane::showFileMenu()
{
    if (!m_tab)
        return;
    auto *menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    const auto icon = [](const char *name) { return Studio::secondaryIcon(QLatin1String(name), Metrics::compactIcon); };
    const QString path = m_tab->filePath();
    if (path.isEmpty()) {
        menu->addAction(icon("save"), tr("Save…"), this, &DocumentPane::saveRequested);
    } else {
        menu->addAction(icon("edit"), tr("Rename…"), this, [this] { emit renameRequested(m_identity); })
            ->setEnabled(!m_tab->isLocked());
        menu->addAction(icon("arrow-up-right"), tr("Show in File Manager"), this, [path] { showInFileManager(path); });
    }
    menu->popup(m_identity->mapToGlobal(QPoint(0, m_identity->height() + Spacing::detail)));
}

void DocumentPane::refreshTheme()
{
    StudioPane::refreshTheme();
    m_identity->refreshTheme();
    update();
}
