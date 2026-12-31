#include "AppPreferences.h"
#include "DocumentTab.h"
#include "MainWindow.h"
#include "ai/ModelCatalog.h"
#include "storage/Storage.h"
#include "studio/ModelPicker.h"
#include "studio/PreferencesControls.h"
#include "studio/PreferencesView.h"
#include "studio/ProviderSettings.h"
#include "studio/StudioPaneComponents.h"
#include "studio/StudioRail.h"

#include <QLineEdit>
#include <QListView>
#include <QMessageBox>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QSignalSpy>
#include <QSpinBox>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QToolButton>
#include <QVBoxLayout>

#include <memory>

using namespace Studio;

namespace {

template<typename T = QAbstractButton>
T *named(QWidget *parent, const char *name)
{
    return parent->findChild<T *>(QString::fromLatin1(name));
}

// Presses a button of the open message, by its text.
bool answer(QWidget *parent, const QString &text)
{
    for (auto *box : parent->findChildren<QMessageBox *>()) {
        if (!box->isVisible())
            continue;
        for (QAbstractButton *button : box->buttons()) {
            if (button->text().remove(QLatin1Char('&')) == text) {
                button->click();
                return true;
            }
        }
    }
    return false;
}

} // namespace

class SettingsViewTest : public QObject
{
    Q_OBJECT

    QTemporaryDir m_directory;
    std::unique_ptr<ai::EphemeralSecretStore> m_secrets;
    std::unique_ptr<ai::ModelCatalog> m_catalog;
    std::unique_ptr<ai::Settings> m_settings;
    std::unique_ptr<PreferencesView> m_view;
    QList<bool> m_cleared;

    QScrollArea *page() const
    {
        for (auto *area : m_view->findChildren<QScrollArea *>(QStringLiteral("preferencesPage")))
            if (area->isVisible())
                return area;
        return nullptr;
    }
    QWidget *content() const { return named<QWidget>(page(), "preferencesContent"); }
    void show(PreferencesCategory category, QSize size = {1200, 900})
    {
        m_view->resize(size);
        m_view->open(category);
        m_view->show();
        QVERIFY(QTest::qWaitForWindowExposed(m_view.get()));
        QCoreApplication::processEvents();
    }
    void search(const QString &query)
    {
        for (auto *field : m_view->findChildren<SearchField *>())
            if (field->isVisible())
                field->setText(query);
    }
    QStringList results() const
    {
        QStringList out;
        for (auto *row : m_view->findChildren<QAbstractButton *>(QStringLiteral("searchResult")))
            if (row->isVisible())
                out << row->text();
        return out;
    }

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName("DownwordTest");
        QCoreApplication::setApplicationName("SettingsViewTest");
        QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, m_directory.filePath("config"));
    }

    void init()
    {
        QSettings().clear();
        QDir(m_directory.filePath("data")).removeRecursively();
        storage::setRoot(m_directory.filePath("data"));
        m_cleared.clear();
        m_secrets = std::make_unique<ai::EphemeralSecretStore>();
        m_catalog = std::make_unique<ai::ModelCatalog>();
        m_catalog->setFetch([](const ai::Request &, auto done) { done(ai::ModelCatalog::Response{0, {}, "offline"}); });
        m_settings = std::make_unique<ai::Settings>(m_secrets.get(), m_catalog.get());
        m_view = std::make_unique<PreferencesView>(m_settings.get(), PreferencesView::Hooks{
            [] { return storage::MaintenanceContext(); },
            [this](bool versions) { m_cleared << versions; return true; }});
    }

    void cleanup()
    {
        m_view.reset();
        m_settings.reset();
        m_catalog.reset();
        m_secrets.reset();
        storage::setRoot({});
    }

    void contentStaysAtTheLeadingEdgeAsTheWindowGrows()
    {
        show(PreferencesCategory::General, {1000, 800});
        const int left = content()->mapTo(m_view.get(), QPoint()).x();
        m_view->resize(1800, 800);
        QCoreApplication::processEvents();
        QCOMPARE(content()->mapTo(m_view.get(), QPoint()).x(), left);
        QCOMPARE(content()->width(), Metrics::preferencesContent);
        QVERIFY(!named<QWidget>(m_view.get(), "preferencesCompactBar")->isVisible());
        m_view->resize(600, 800);
        QCoreApplication::processEvents();
        QVERIFY(named<QWidget>(m_view.get(), "preferencesCompactBar")->isVisible());
    }

    void nothingIsCutOffWhenNarrow_data()
    {
        QTest::addColumn<int>("category");
        for (int i = 0; i < 4; ++i)
            QTest::addRow("%d", i) << i;
    }
    void nothingIsCutOffWhenNarrow()
    {
        QFETCH(int, category);
        show(PreferencesCategory(category), {540, 700});
        QTRY_VERIFY(page());
        QVERIFY2(page()->widget()->width() <= page()->viewport()->width(),
                 qPrintable(QStringLiteral("%1 > %2").arg(page()->widget()->width()).arg(page()->viewport()->width())));
    }

    void everyProfileStaysVisibleAtEachWidth()
    {
        show(PreferencesCategory::Assistant);
        for (const int width : {540, 760, 1000, 1500}) {
            m_view->resize(width, 900);
            QCoreApplication::processEvents();
            const auto cards = m_view->findChildren<ProviderCard *>();
            QCOMPARE(cards.size(), m_settings->configurations().size());
            QList<QRect> taken;
            for (ProviderCard *card : cards) {
                const QRect rect(card->mapTo(page()->widget(), QPoint()), card->size());
                QVERIFY(card->isVisible() && page()->widget()->rect().contains(rect));
                for (const QRect &other : taken)
                    QVERIFY(!other.intersects(rect));
                taken << rect;
            }
        }
    }

    void themeAndAppearanceApplyAtOnce()
    {
        show(PreferencesCategory::General);
        QSignalSpy changed(m_view.get(), &PreferencesView::themeChanged);
        m_view->findChildren<ThemeCard *>()[1]->click();
        QCOMPARE(currentTheme(), Theme::Ocean);
        QCOMPARE(changed.count(), 1);
        const auto cards = m_view->findChildren<ThemeCard *>();
        QVERIFY(cards[1]->isChecked() && !cards[0]->isChecked());
    }

    void togglesAreStored()
    {
        show(PreferencesCategory::General);
        QSignalSpy caret(m_view.get(), &PreferencesView::terminalCursorChanged);
        named(m_view.get(), AppPreferences::terminalCursor.key)->click();
        named(m_view.get(), AppPreferences::resumeSession.key)->click();
        QVERIFY(AppPreferences::terminalCursor.isOn());
        QVERIFY(!AppPreferences::resumeSession.isOn());
        QCOMPARE(caret.count(), 1);
    }

    void documentDefaultsWaitForApply()
    {
        show(PreferencesCategory::Documents);
        QSignalSpy changed(m_view.get(), &PreferencesView::documentDefaultsChanged);
        auto *size = named<Stepper>(m_view.get(), "textSize");
        size->field()->setValue(18);
        QCOMPARE(DocumentPreferences::defaults().fontSize, 12.0);
        named(m_view.get(), "revertDefaults")->click();
        QCOMPARE(size->value(), 12);
        size->field()->setValue(20);
        named(m_view.get(), "applyDefaults")->click();
        QCOMPARE(DocumentPreferences::defaults().fontSize, 20.0);
        QCOMPARE(changed.count(), 1);
        QVERIFY(!named(m_view.get(), "applyDefaults")->isEnabled());
        named(m_view.get(), "restoreDefaults")->click();
        QCOMPARE(size->value(), 12);
        QVERIFY(m_view->session()->hasPendingChanges());
    }

    void unsavedDefaultsAskBeforeLeaving()
    {
        show(PreferencesCategory::Documents);
        named<Stepper>(m_view.get(), "textSize")->field()->setValue(18);
        const auto items = m_view->findChildren<QAbstractButton *>(QStringLiteral("prefsNavItem"));
        items[0]->click();
        QCOMPARE(m_view->category(), PreferencesCategory::Documents);
        QVERIFY(items[1]->isChecked() && !items[0]->isChecked());
        QVERIFY(answer(m_view.get(), QStringLiteral("Keep Editing")));
        QCOMPARE(named<Stepper>(m_view.get(), "textSize")->value(), 18);
        search(QStringLiteral("theme"));
        QVERIFY(answer(m_view.get(), QStringLiteral("Keep Editing")));
        QVERIFY(results().isEmpty());
        for (auto *field : m_view->findChildren<SearchField *>())
            QVERIFY(field->text().isEmpty());
        bool left = false;
        m_view->leave([&] { left = true; });
        QVERIFY(!left);
        QVERIFY(answer(m_view.get(), QStringLiteral("Discard Changes")));
        QVERIFY(left);
        QCOMPARE(named<Stepper>(m_view.get(), "textSize")->value(), 12);
    }

    void previewFollowsTheTextDirection()
    {
        PagePreview preview;
        preview.resize(preview.sizeHint());
        const auto inkStart = [&](bool rightToLeft) {
            DocumentPreferences preferences;
            preferences.rightToLeft = rightToLeft;
            preview.setPreferences(preferences);
            const QImage image = preview.grab().toImage();
            const QRect sheet = preview.pageRect().adjusted(4, 4, -4, -4);
            int left = 0, right = 0;
            for (int y = sheet.top(); y < sheet.bottom(); ++y)
                for (int x = sheet.left(); x < sheet.right(); ++x)
                    if (qGray(image.pixel(x, y)) < 128)
                        ++(x < sheet.center().x() ? left : right);
            return left - right;
        };
        QVERIFY(inkStart(false) > 0);
        QVERIFY(inkStart(true) < 0);
    }

    void theWholeDisclosureHeaderResponds()
    {
        Disclosure disclosure(QStringLiteral("Details"));
        disclosure.resize(400, 40);
        disclosure.show();
        QWidget *header = disclosure.header();
        QTest::mouseClick(header, Qt::LeftButton, {}, {30, header->height() / 2});
        QVERIFY(disclosure.isExpanded());
        QTest::mouseClick(header, Qt::LeftButton, {}, {header->width() - 5, header->height() / 2});
        QVERIFY(!disclosure.isExpanded());
    }

    void anOpenedDisclosureIsLaidOutBeforeItIsPainted()
    {
        QWidget page;
        auto *column = new QVBoxLayout(&page);
        auto *card = new QWidget(&page);
        column->addWidget(card);
        column->addStretch();
        auto *inner = new QVBoxLayout(card);
        auto *disclosure = new Disclosure(QStringLiteral("Details"), card);
        disclosure->body()->addWidget(new QLineEdit);
        inner->addWidget(disclosure);
        page.resize(400, 400);
        page.show();
        QVERIFY(QTest::qWaitForWindowExposed(&page));
        const int closed = card->height();
        disclosure->setExpanded(true);
        QVERIFY(disclosure->height() >= disclosure->sizeHint().height());
        QVERIFY(card->height() > closed);
        disclosure->setExpanded(false);
        QCOMPARE(card->height(), closed);
    }

    void searchLeadsToTheSetting()
    {
        show(PreferencesCategory::General, {1200, 500});
        search(QStringLiteral("clear chats"));
        QVERIFY(!results().isEmpty());
        for (auto *row : m_view->findChildren<QAbstractButton *>(QStringLiteral("searchResult"))) {
            if (row->isVisible()) {
                row->click();
                break;
            }
        }
        QCOMPARE(m_view->category(), PreferencesCategory::Storage);
        QTRY_VERIFY(named<QWidget>(m_view.get(), "foundOutline"));
        auto *section = named<QWidget>(m_view.get(), "storage-history");
        const int top = section->mapTo(page()->viewport(), QPoint()).y();
        QVERIFY2(top >= 0 && top < page()->viewport()->height(), qPrintable(QString::number(top)));
        search(QStringLiteral("zzzz"));
        QVERIFY(results().isEmpty());
        QTest::keyClick(m_view.get(), Qt::Key_Escape);
        QCOMPARE(m_view->category(), PreferencesCategory::Storage);
        QSignalSpy closed(m_view.get(), &PreferencesView::closeRequested);
        QTest::keyClick(m_view.get(), Qt::Key_Escape);
        QCOMPARE(closed.count(), 1);
    }

    void searchOpensTheProfileAndKeepsItOutlined()
    {
        show(PreferencesCategory::General);
        search(QStringLiteral("tool rounds"));
        for (auto *row : m_view->findChildren<QAbstractButton *>(QStringLiteral("searchResult")))
            if (row->text().contains(QStringLiteral("round"), Qt::CaseInsensitive))
                row->click();
        QTRY_VERIFY(named<QWidget>(m_view.get(), "foundOutline"));
        QVERIFY(named<QWidget>(m_view.get(), "ai-rounds"));
        emit m_settings->changed(); // replaces the section
        QTest::qWait(50);
        auto *outline = named<QWidget>(m_view.get(), "foundOutline");
        QVERIFY(outline);
        QCOMPARE(outline->geometry().center().y(),
                 named<QWidget>(m_view.get(), "ai-rounds")->mapTo(outline->parentWidget(), QPoint()).y()
                     + (named<QWidget>(m_view.get(), "ai-rounds")->height() - 1) / 2);
    }

    void profilesOpenAndBecomeTheDefault()
    {
        show(PreferencesCategory::Assistant);
        m_view->findChildren<ProviderCard *>()[1]->click();
        QTest::qWait(10);
        QCOMPARE(m_settings->selected().provider, ai::ProviderKind::OpenAICompatible);
        QVERIFY(named(m_view.get(), "backToProviders"));
        named(m_view.get(), "makeDefault")->click();
        QTest::qWait(10);
        QCOMPARE(m_settings->defaultId(), m_settings->selectedId());
        named(m_view.get(), "backToProviders")->click();
        QTest::qWait(10);
        QCOMPARE(m_view->findChildren<ProviderCard *>().size(), m_settings->configurations().size());
    }

    void storageIsMeasuredInProportion()
    {
        const storage::Usage usage{{{"chats", "Chats", 300}, {"media", "Media", 100}, {"models", "Models", 0}}, 1};
        const auto widths = StorageOverview::segments(usage, 400);
        QCOMPARE(widths.size(), 3);
        QVERIFY(qAbs(widths[0] / widths[1] - 3) < 0.1);
        QCOMPARE(widths[2], 0.0);
        for (const qreal width : StorageOverview::segments({}, 400))
            QCOMPARE(width, 0.0);
    }

    void cleanupReportsWhatHappened()
    {
        show(PreferencesCategory::Storage);
        named(m_view.get(), "cleanUp")->click();
        QVERIFY(answer(m_view.get(), QStringLiteral("Clean Up")));
        QTRY_VERIFY(named(m_view.get(), "cleanUp")->isEnabled());
        QVERIFY(answer(m_view.get(), QStringLiteral("OK")));
    }

    void historyIsClearedOnlyOnConfirmation()
    {
        show(PreferencesCategory::Storage);
        named(m_view.get(), "clearChats")->click();
        QVERIFY(answer(m_view.get(), QStringLiteral("Cancel")));
        QVERIFY(m_cleared.isEmpty());
        named(m_view.get(), "clearVersions")->click();
        QVERIFY(answer(m_view.get(), QStringLiteral("Clear Chats + Version History")));
        QCOMPARE(m_cleared, QList<bool>{true});
    }

    void pickerOffersFavoritesFirstAndUnlistedModels()
    {
        const auto merged = ModelPicker::merged({{.id = "b"}, {.id = "a"}, {.id = "c"}}, "mine", "a",
                                                [](const QString &id) { return id == QLatin1String("c"); });
        QStringList ids;
        for (const auto &model : merged)
            ids << model.id;
        QCOMPARE(ids.first(), QStringLiteral("c"));
        QCOMPARE(ids.count(QStringLiteral("a")), 1);
        QVERIFY(ids.contains(QStringLiteral("mine")));
    }

    void windowKeepsTheEditorAsItWas()
    {
        MainWindow window;
        window.resize(1200, 700);
        window.show();
        auto *tab = window.findChild<DocumentTab *>();
        for (int i = 0; i < 80; ++i)
            tab->insertPlainText(QStringLiteral("line %1\n").arg(i));
        const QString markdown = tab->toMarkdown();
        QTextCursor cursor = tab->textCursor();
        cursor.setPosition(20);
        cursor.setPosition(40, QTextCursor::KeepAnchor);
        tab->setTextCursor(cursor);
        tab->verticalScrollBar()->setValue(120);

        window.showPreferences(PreferencesCategory::General);
        auto *view = window.findChild<PreferencesView *>();
        QVERIFY(view->isVisible());
        named(view, "backToDocument")->click();
        QVERIFY(!view->isVisible());
        QCOMPARE(tab->textCursor().anchor(), 20);
        QCOMPARE(tab->textCursor().position(), 40);
        QCOMPARE(tab->verticalScrollBar()->value(), 120);
        QCOMPARE(tab->toMarkdown(), markdown);
        QVERIFY(tab->document()->isUndoAvailable());
        tab->document()->setModified(false);
    }

    void turningTheAssistantOffRemovesItsPane()
    {
        MainWindow window;
        window.resize(1200, 700);
        window.show();
        window.showPane(4);
        auto *rail = window.findChild<StudioRail *>();
        QCOMPARE(rail->activePane(), 4);
        window.showPreferences(PreferencesCategory::Assistant);
        auto *view = window.findChild<PreferencesView *>();
        named(view, "enableAssistant")->click();
        QCOMPARE(rail->activePane(), -1);
        QVERIFY(view->isVisible());
        window.showPane(4);
        QCOMPARE(rail->activePane(), -1);
        QVERIFY(!view->isVisible());
    }

    // A pane button leads out of the settings, whichever pane was open.
    void paneButtonsLeadBackFromTheSettings()
    {
        MainWindow window;
        window.resize(1200, 700);
        window.show();
        window.showPane(2);
        window.showPreferences(PreferencesCategory::Documents);
        auto *view = window.findChild<PreferencesView *>();
        auto *rail = window.findChild<StudioRail *>();
        const auto buttons = rail->findChildren<QToolButton *>();
        named<Stepper>(view, "textSize")->field()->setValue(30);
        buttons[2]->click();
        QVERIFY(view->isVisible());
        QVERIFY(!buttons[2]->isChecked());
        QVERIFY(answer(view, QStringLiteral("Discard Changes")));
        QVERIFY(!view->isVisible());
        QCOMPARE(rail->activePane(), 2);
        QVERIFY(buttons[2]->isChecked());
    }
};

QTEST_MAIN(SettingsViewTest)
#include "SettingsViewTest.moc"
