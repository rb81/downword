#include "ModelPicker.h"

#include "PreferencesControls.h"
#include "StudioIcons.h"
#include "StudioPaneComponents.h"

#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLineEdit>
#include <QListView>
#include <QLocale>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <QStandardItemModel>
#include <QStyledItemDelegate>

#include <algorithm>

namespace Studio {

namespace {

enum Role { IdRole = Qt::UserRole, SubtitleRole, KindRole, CurrentRole, FavoriteRole, ProviderRole };
enum Kind { Label, Note, Model, Provider };
constexpr int kStarWidth = 32;

class RowDelegate : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &index) const override
    {
        const int kind = index.data(KindRole).toInt();
        return {100, kind == Label ? 28 : kind == Note ? 36 : 44};
    }

    void paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        const Palette c = currentPalette();
        const QRect row = option.rect.adjusted(0, 0, 0, -1);
        const int kind = index.data(KindRole).toInt();
        const QString title = index.data(Qt::DisplayRole).toString();
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        if (kind == Label || kind == Note) {
            p->setFont(Typography::ui(kind == Label ? Typography::sectionLabel : Typography::body));
            p->setPen(c.secondary);
            p->drawText(row.adjusted(8, 0, 0, kind == Label ? -4 : 0),
                        (kind == Label ? Qt::AlignBottom : Qt::AlignVCenter) | Qt::AlignLeft, title);
            p->restore();
            return;
        }
        const bool current = index.data(CurrentRole).toBool();
        const bool pointed = option.state & (QStyle::State_MouseOver | QStyle::State_Selected);
        if (pointed) {
            p->setPen(Qt::NoPen);
            p->setBrush(c.hover);
            p->drawRoundedRect(row, Metrics::rowRadius, Metrics::rowRadius);
        }
        int left = row.x() + 8;
        int right = row.right() - 8;
        const auto iconAt = [&](const QString &name, const QColor &color, int center) {
            paintIcon(*p, QPointF(center - 7, row.center().y() - 6), name, color, 14);
        };
        if (kind == Model) {
            const bool favorite = index.data(FavoriteRole).toBool();
            iconAt(favorite ? QStringLiteral("star-filled") : QStringLiteral("star"),
                   favorite ? c.accent : pointed ? c.secondary : c.tertiary, row.right() - kStarWidth / 2);
            right = row.right() - kStarWidth;
        } else {
            paintProviderIcon(*p, QPointF(left, row.center().y() - 7), index.data(ProviderRole).toString(), Metrics::compactIcon);
            left += Metrics::compactIcon + 10;
        }
        if (current) {
            iconAt(QStringLiteral("check"), c.accent, right - 8);
            right -= 20;
        }
        const QString subtitle = index.data(SubtitleRole).toString();
        p->setFont(Typography::ui(Typography::body, current ? QFont::DemiBold : QFont::Medium));
        p->setPen(c.ink);
        const QRect text(left, row.y(), right - left, row.height());
        p->drawText(subtitle.isEmpty() ? text : text.adjusted(0, 4, 0, -row.height() / 2), Qt::AlignVCenter | Qt::AlignLeft,
                    p->fontMetrics().elidedText(title, Qt::ElideRight, text.width()));
        if (!subtitle.isEmpty()) {
            p->setFont(Typography::ui(Typography::caption));
            p->setPen(c.secondary);
            p->drawText(text.adjusted(0, row.height() / 2, 0, -4), Qt::AlignVCenter | Qt::AlignLeft,
                        p->fontMetrics().elidedText(subtitle, Qt::ElideRight, text.width()));
        }
        p->restore();
    }
};

class ProviderRow : public QAbstractButton
{
public:
    explicit ProviderRow(QWidget *parent) : QAbstractButton(parent)
    {
        setFixedHeight(Metrics::fieldHeight);
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_Hover);
        setAccessibleName(ModelPicker::tr("Provider"));
    }
    QSize sizeHint() const override { return {200, Metrics::fieldHeight}; }
    QString providerId;

protected:
    void paintEvent(QPaintEvent *) override
    {
        const Palette c = currentPalette();
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        if (underMouse() || isChecked() || hasFocus()) {
            p.setPen(Qt::NoPen);
            p.setBrush(isChecked() ? c.selected : c.hover);
            p.drawRoundedRect(rect(), Metrics::rowRadius, Metrics::rowRadius);
        }
        paintProviderIcon(p, QPointF(10, (height() - 16) / 2), providerId, 16);
        p.setFont(Typography::ui(Typography::body, QFont::Medium));
        p.setPen(c.ink);
        const QRect box = rect().adjusted(36, 0, -32, 0);
        p.drawText(box, Qt::AlignVCenter | Qt::AlignLeft, p.fontMetrics().elidedText(text(), Qt::ElideRight, box.width()));
        paintIcon(p, QPointF(width() - 24, (height() - 12) / 2), QStringLiteral("chevron"), c.secondary, 12);
    }
};

} // namespace

QList<ai::ModelDescriptor> ModelPicker::merged(QList<ai::ModelDescriptor> models, const QString &current,
                                               const QString &defaultModel,
                                               const std::function<bool(const QString &)> &isFavorite)
{
    models.removeIf([](const auto &model) { return model.id.trimmed().isEmpty(); });
    for (const QString &id : {current, defaultModel}) {
        if (!id.trimmed().isEmpty() && std::none_of(models.begin(), models.end(), [&](const auto &m) { return m.id == id; }))
            models << ai::ModelDescriptor{.id = id, .displayName = id};
    }
    QSet<QString> favorites;
    for (const auto &model : std::as_const(models))
        if (isFavorite(model.id))
            favorites << model.id;
    std::stable_sort(models.begin(), models.end(), [&](const auto &a, const auto &b) {
        if (favorites.contains(a.id) != favorites.contains(b.id))
            return favorites.contains(a.id);
        const int byName = QString::compare(a.displayName, b.displayName, Qt::CaseInsensitive);
        return byName ? byName < 0 : QString::compare(a.id, b.id, Qt::CaseInsensitive) < 0;
    });
    return models;
}

ModelPicker::ModelPicker(ai::Settings *settings, Place place, const QString &configurationId, const QString &model,
                         QWidget *parent)
    : QWidget(parent), m_settings(settings), m_place(place), m_configurationId(configurationId), m_model(model)
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(1, 1, 1, 1);
    layout->setSpacing(0);

    if (place == InChat) {
        auto *header = new QHBoxLayout;
        header->setContentsMargins(Metrics::paneHeaderLeading, 0, Metrics::paneButtonInset, 0);
        auto *title = new Text(tr("Choose model"), &Palette::ink, Typography::paneTitle, QFont::DemiBold, this);
        title->setMinimumHeight(Metrics::paneHeaderHeight);
        auto *close = new IconButton(QStringLiteral("close"), tr("Close model picker"), this);
        connect(close, &QAbstractButton::clicked, this, &ModelPicker::closeRequested);
        header->addWidget(title, 1);
        header->addWidget(close);
        layout->addLayout(header);
        layout->addWidget(new Hairline(this));
    }

    m_setup = new QWidget(this);
    auto *setup = new QVBoxLayout(m_setup);
    setup->setContentsMargins(Metrics::paneGutter, Metrics::paneGutter, Metrics::paneGutter, Metrics::paneGutter);
    setup->setSpacing(Spacing::group);
    auto *setupNote = new Text(tr("Set up a provider in Assistant settings to choose a model."), &Palette::secondary);
    setupNote->setWordWrap(true);
    setup->addWidget(setupNote);
    auto *openSettings = new ActionButton(tr("Assistant settings"));
    connect(openSettings, &QAbstractButton::clicked, this, &ModelPicker::settingsRequested);
    setup->addWidget(openSettings, 0, Qt::AlignLeft);
    setup->addStretch(1);
    layout->addWidget(m_setup, 1);

    m_browser = new QWidget(this);
    auto *browser = new QVBoxLayout(m_browser);
    browser->setContentsMargins(0, 0, 0, 0);
    browser->setSpacing(0);
    layout->addWidget(m_browser, 1);

    m_provider = new ProviderRow(m_browser);
    m_provider->setCheckable(true);
    connect(m_provider, &QAbstractButton::clicked, this, &ModelPicker::showProviders);
    auto *providerRow = new QHBoxLayout;
    providerRow->setContentsMargins(Metrics::paneGutter, Spacing::control, Metrics::paneGutter, 0);
    providerRow->addWidget(m_provider);
    browser->addLayout(providerRow);

    auto *searchRow = new QHBoxLayout;
    searchRow->setContentsMargins(Metrics::paneGutter, Spacing::control, Metrics::paneGutter, Spacing::control);
    searchRow->setSpacing(Spacing::control);
    m_search = new SearchField(tr("Search models"), m_browser);
    m_search->lineEdit()->installEventFilter(this);
    m_refresh = new IconButton(QStringLiteral("refresh"), tr("Refresh model list"), m_browser);
    connect(m_refresh, &QAbstractButton::clicked, this, [this] { m_settings->loadCatalog(true); });
    connect(m_search, &SearchField::textChanged, this, &ModelPicker::refresh);
    searchRow->addWidget(m_search, 1);
    searchRow->addWidget(m_refresh);
    browser->addLayout(searchRow);
    browser->addWidget(new Hairline(m_browser));

    m_loading = new QWidget(m_browser);
    auto *loading = new QVBoxLayout(m_loading);
    loading->addStretch(1);
    loading->addWidget(new Spinner(18), 0, Qt::AlignHCenter);
    loading->addWidget(Text::note(tr("Loading models…")), 0, Qt::AlignHCenter);
    loading->addStretch(1);
    browser->addWidget(m_loading, 1);

    m_items = new QStandardItemModel(this);
    m_list = new QListView(m_browser);
    m_list->setObjectName(QStringLiteral("modelList"));
    m_list->setAccessibleName(tr("Models"));
    m_list->setModel(m_items);
    m_list->setItemDelegate(new RowDelegate(m_list));
    m_list->setFrameShape(QFrame::NoFrame);
    m_list->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setMouseTracking(true);
    m_list->setFocusPolicy(Qt::NoFocus);
    m_list->viewport()->installEventFilter(this);
    m_list->viewport()->setAutoFillBackground(false);
    m_list->setStyleSheet(QStringLiteral("QListView { background: transparent; border: none; padding: 8px 12px; }"));
    browser->addWidget(m_list, 1);

    m_failure = new QWidget(m_browser);
    auto *failure = new QHBoxLayout(m_failure);
    failure->setContentsMargins(Metrics::paneGutter, Spacing::control, Metrics::paneGutter, Spacing::control);
    failure->addWidget(new IconView(QStringLiteral("alert-triangle"), &Palette::warning, 14), 0, Qt::AlignTop);
    failure->addWidget(Text::note(tr("The model list couldn't be loaded. You can still enter an exact model ID.")), 1);
    browser->addWidget(m_failure);
    browser->addWidget(new Hairline(m_browser));

    auto *exactRow = new QHBoxLayout;
    exactRow->setContentsMargins(Metrics::paneGutter, Spacing::group, Metrics::paneGutter, Spacing::group);
    exactRow->setSpacing(Spacing::control);
    auto *exact = new TextField(tr("Exact model ID"), tr("Exact model ID"), m_browser);
    m_exact = exact->edit();
    m_use = new ActionButton(tr("Use"), ActionButton::Secondary, {}, m_browser);
    m_use->setEnabled(false);
    connect(m_exact, &QLineEdit::textChanged, this, [this](const QString &text) { m_use->setEnabled(!text.trimmed().isEmpty()); });
    connect(m_exact, &QLineEdit::returnPressed, this, &ModelPicker::useExact);
    connect(m_use, &QAbstractButton::clicked, this, &ModelPicker::useExact);
    exactRow->addWidget(exact, 1);
    exactRow->addWidget(m_use);
    if (place == InChat) {
        auto *gear = new IconButton(QStringLiteral("settings"), tr("Assistant settings"), m_browser);
        connect(gear, &QAbstractButton::clicked, this, &ModelPicker::settingsRequested);
        exactRow->addWidget(gear);
    }
    browser->addLayout(exactRow);

    if (place == InSettings)
        setFixedSize(340, 440);
    setFocusProxy(m_search->lineEdit());

    if (place == InChat && !settings->isConfigured(m_configurationId)) {
        for (const auto &configuration : settings->configurations()) {
            if (settings->isConfigured(configuration.id)) {
                m_configurationId = configuration.id;
                m_model = configuration.resolvedModel();
                break;
            }
        }
    }
    settings->select(m_configurationId);
    connect(settings, &ai::Settings::changed, this, &ModelPicker::refresh);
    settings->loadCatalog(false, true);
    refresh();
}

void ModelPicker::refresh()
{
    const ai::Configuration *configuration = m_settings->find(m_configurationId);
    const bool usable = configuration && (m_place == InSettings || m_settings->isConfigured(m_configurationId));
    m_setup->setVisible(!usable);
    m_browser->setVisible(usable);
    if (!usable)
        return;

    QList<ai::Configuration> offered;
    if (m_place == InChat)
        for (const auto &candidate : m_settings->configurations())
            if (m_settings->isConfigured(candidate.id))
                offered << candidate;
    m_provider->setVisible(offered.size() > 1);
    m_provider->setText(configuration->displayName());
    static_cast<ProviderRow *>(m_provider)->providerId = ai::providerInfo(configuration->provider).id;
    m_provider->setChecked(m_showsProviders);
    m_provider->update();

    const bool loading = m_settings->catalogState() == ai::Settings::CatalogState::Loading && !m_showsProviders;
    m_loading->setVisible(loading);
    m_list->setVisible(!loading);
    m_refresh->setEnabled(!loading);
    m_failure->setVisible(m_settings->catalogState() == ai::Settings::CatalogState::Failed && !m_showsProviders);

    const QString selected = m_list->currentIndex().data(IdRole).toString();
    const int scrolled = m_list->verticalScrollBar()->value();
    m_items->clear();
    const auto add = [this](Kind kind, const QString &title, const QString &id = {}) {
        auto *item = new QStandardItem(title);
        item->setData(kind, KindRole);
        item->setData(id, IdRole);
        if (kind == Label || kind == Note)
            item->setFlags(Qt::NoItemFlags);
        m_items->appendRow(item);
        return item;
    };

    if (m_showsProviders) {
        for (const auto &candidate : std::as_const(offered)) {
            QStandardItem *item = add(Provider, candidate.displayName(), candidate.id);
            item->setData(ai::providerInfo(candidate.provider).id, ProviderRole);
            item->setData(candidate.id == m_configurationId, CurrentRole);
        }
        return;
    }

    const QString query = m_search->text().trimmed();
    const auto isFavorite = [this](const QString &model) { return m_settings->isFavorite(model, m_configurationId); };
    bool any = false, inFavorites = false;
    for (const auto &model : merged(m_settings->models(m_configurationId), m_model,
                                    ai::providerInfo(configuration->provider).defaultModel, isFavorite)) {
        if (!model.displayName.contains(query, Qt::CaseInsensitive) && !model.id.contains(query, Qt::CaseInsensitive))
            continue;
        const bool favorite = isFavorite(model.id);
        if (favorite && !inFavorites)
            add(Label, tr("Favorites"));
        else if (!favorite && inFavorites)
            add(Label, tr("All models"));
        inFavorites = favorite;
        any = true;
        int tokens = model.contextLength;
        if (model.source == ai::ModelDescriptor::Fallback) {
            ai::Configuration resolved = *configuration;
            resolved.model = model.id;
            tokens = m_settings->context(resolved).tokens;
        }
        const QString context = tr("%1 context").arg(compactCount(tokens));
        QStandardItem *item = add(Model, model.displayName.isEmpty() ? model.id : model.displayName, model.id);
        item->setData(model.displayName == model.id || model.displayName.isEmpty()
                          ? context : tr("%1 · %2").arg(model.id, context), SubtitleRole);
        item->setData(model.id == m_model, CurrentRole);
        item->setData(favorite, FavoriteRole);
        item->setToolTip(model.id);
        if (model.id == selected)
            m_list->setCurrentIndex(item->index());
    }
    if (!any)
        add(Note, tr("No matching models."));
    m_list->doItemsLayout();
    m_list->verticalScrollBar()->setValue(scrolled);
}

void ModelPicker::showProviders(bool show)
{
    m_showsProviders = show;
    refresh();
}

void ModelPicker::useProvider(const QString &id)
{
    m_showsProviders = false;
    const ai::Configuration *configuration = m_settings->find(id);
    if (configuration && id != m_configurationId) {
        m_configurationId = id;
        m_model = configuration->resolvedModel();
        m_exact->clear();
        m_search->clear();
        m_settings->select(id);
        emit providerChosen(id, m_model);
        m_settings->loadCatalog(false, true);
    }
    refresh();
}

void ModelPicker::activate(const QModelIndex &index)
{
    const int kind = index.data(KindRole).toInt();
    const QString id = index.data(IdRole).toString();
    if (kind == Provider)
        useProvider(id);
    else if (kind == Model && !id.isEmpty())
        emit chosen(m_configurationId, id);
}

void ModelPicker::useExact()
{
    if (const QString model = m_exact->text().trimmed(); !model.isEmpty())
        emit chosen(m_configurationId, model);
}

void ModelPicker::moveSelection(int step)
{
    int row = m_list->currentIndex().isValid() ? m_list->currentIndex().row() + step : step > 0 ? 0 : m_items->rowCount() - 1;
    while (row >= 0 && row < m_items->rowCount() && !(m_items->item(row)->flags() & Qt::ItemIsEnabled))
        row += step;
    if (row >= 0 && row < m_items->rowCount())
        m_list->setCurrentIndex(m_items->index(row, 0));
}

bool ModelPicker::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_list->viewport() && event->type() == QEvent::MouseButtonRelease) {
        auto *mouse = static_cast<QMouseEvent *>(event);
        const QPoint position = mouse->position().toPoint();
        const QModelIndex index = m_list->indexAt(position);
        if (mouse->button() != Qt::LeftButton || !index.isValid())
            return false;
        if (index.data(KindRole).toInt() == Model && position.x() > m_list->visualRect(index).right() - kStarWidth)
            m_settings->toggleFavorite(index.data(IdRole).toString(), m_configurationId);
        else
            activate(index);
        return true;
    }
    if (event->type() == QEvent::KeyPress && watched != m_list->viewport()) {
        const int key = static_cast<QKeyEvent *>(event)->key();
        if (key == Qt::Key_Down || key == Qt::Key_Up) {
            moveSelection(key == Qt::Key_Down ? 1 : -1);
            return true;
        }
        if ((key == Qt::Key_Return || key == Qt::Key_Enter) && m_list->currentIndex().isValid()) {
            activate(m_list->currentIndex());
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void ModelPicker::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape)
        emit closeRequested();
    else
        QWidget::keyPressEvent(event);
}

void ModelPicker::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setPen(m_place == InSettings ? QPen(currentPalette().lineStrong) : QPen(Qt::NoPen));
    p.setBrush(currentPalette().page);
    p.drawRect(rect().adjusted(0, 0, m_place == InSettings ? -1 : 0, m_place == InSettings ? -1 : 0));
}

} // namespace Studio
