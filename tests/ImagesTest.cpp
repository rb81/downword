#include "AppPreferences.h"
#include "DocumentImages.h"
#include "DocumentTab.h"
#include "Export.h"
#include "MainWindow.h"
#include "markdown/DocumentLayout.h"
#include "markdown/Parser.h"
#include "studio/Banner.h"

#include <QBuffer>
#include <QClipboard>
#include <QImageReader>
#include <QLabel>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QScrollBar>
#include <QTabBar>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QTextBlock>
#include <QThreadPool>
#include <QToolButton>

namespace {

QByteArray png(const QSize &size, const QColor &color, int dotsPerMeter = 2835)
{
    QImage image(size, QImage::Format_RGB32);
    image.fill(color);
    image.setDotsPerMeterX(dotsPerMeter);
    image.setDotsPerMeterY(dotsPerMeter);
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return bytes;
}

// Answers /ok, /text and /fail; /redirect/N leads to /ok in N steps.
class Server : public QTcpServer
{
public:
    QStringList requests;
    QByteArray lastRequest;
    bool broken = false;

    Server()
    {
        listen(QHostAddress::LocalHost);
        connect(this, &QTcpServer::newConnection, this, [this] {
            QTcpSocket *socket = nextPendingConnection();
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            connect(socket, &QTcpSocket::readyRead, this, [this, socket] {
                lastRequest = socket->readAll();
                const QString path = QString::fromLatin1(lastRequest.split(' ').value(1));
                requests << path;
                QByteArray status = "200 OK", extra, body;
                if (broken || path == QLatin1String("/fail")) {
                    status = "500 Error";
                } else if (path.startsWith(QLatin1String("/ok"))) {
                    body = png({40, 30}, Qt::green);
                    extra = "Set-Cookie: seen=1; Path=/\r\n";
                } else if (path == QLatin1String("/text")) {
                    body = "not an image";
                } else {
                    const int left = path.section(QLatin1Char('/'), 2).toInt();
                    status = "302 Found";
                    extra = "Location: "
                        + (left > 1 ? "/redirect/" + QByteArray::number(left - 1) : QByteArray("/ok")) + "\r\n";
                }
                socket->write("HTTP/1.1 " + status + "\r\nConnection: close\r\n" + extra + "Content-Length: "
                              + QByteArray::number(body.size()) + "\r\n\r\n" + body);
                socket->disconnectFromHost();
            });
        });
    }

    QString url(const QString &path) const
    {
        return QStringLiteral("http://127.0.0.1:%1/%2").arg(serverPort()).arg(path);
    }
};

} // namespace

// Images in the page: what is found, what is shown in place of the rest, and
// that looking at a document never changes it.
class ImagesTest : public QObject
{
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;

    QString file(const QString &name, const QByteArray &bytes) const
    {
        const QString path = m_dir->filePath(name);
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size())
            qFatal("can't write %s", qPrintable(path));
        return path;
    }

    std::unique_ptr<DocumentTab> open(const QString &markdown) const
    {
        auto tab = std::make_unique<DocumentTab>();
        tab->resize(800, 600);
        QString error;
        if (!tab->load(file(QStringLiteral("doc.md"), markdown.toUtf8()), &error))
            qFatal("%s", qPrintable(error));
        tab->show();
        QCoreApplication::processEvents();
        return tab;
    }

    static QList<int> positions(const DocumentTab &tab)
    {
        QList<int> out;
        for (QTextBlock b = tab.document()->begin(); b.isValid(); b = b.next())
            md::forEachImage(b, [&](int at, const md::ImageReference &) { out << at; });
        return out;
    }

    static QList<md::ImageReference> references(const DocumentTab &tab)
    {
        QList<md::ImageReference> out;
        for (QTextBlock b = tab.document()->begin(); b.isValid(); b = b.next())
            md::forEachImage(b, [&](int, const md::ImageReference &image) { out << image; });
        return out;
    }

    static void select(DocumentTab &tab, int from, int to)
    {
        QTextCursor cursor(tab.document());
        cursor.setPosition(from);
        cursor.setPosition(to, QTextCursor::KeepAnchor);
        tab.setTextCursor(cursor);
    }

    static md::DocumentLayout *layout(const DocumentTab &tab) { return md::DocumentLayout::of(tab.document()); }

    static QPoint onScreen(const DocumentTab &tab, const QRectF &rect)
    {
        return rect.center().toPoint()
            - QPoint(tab.horizontalScrollBar()->value(), tab.verticalScrollBar()->value());
    }

    static QColor shown(DocumentTab &tab, int image)
    {
        const QImage page = tab.viewport()->grab().toImage();
        return page.pixelColor(onScreen(tab, layout(tab)->imageRect(image)) * page.devicePixelRatio());
    }

private slots:
    void init()
    {
        m_dir = std::make_unique<QTemporaryDir>();
        DocumentPreferences().saveAsDefaults();
    }

    void localImagesShowAtTheirNaturalSize()
    {
        file(QStringLiteral("a.png"), png({120, 60}, Qt::red));
        file(QStringLiteral("dense.png"), png({240, 120}, Qt::blue, 5669));
        const auto tab = open(QStringLiteral("![one](a.png)\n\n![two](dense.png)\n"));
        const QList<int> images = positions(*tab);
        QCOMPARE(images.size(), 2);
        const QSizeF one = layout(*tab)->imageRect(images[0]).size();
        const QSizeF two = layout(*tab)->imageRect(images[1]).size();
        QVERIFY(qAbs(one.width() / one.height() - 2) < 0.05);
        QVERIFY(qAbs(one.width() - two.width()) <= 1);
        QTRY_COMPARE(shown(*tab, images[0]), QColor(Qt::red));
        QTRY_COMPARE(shown(*tab, images[1]), QColor(Qt::blue));
    }

    void largeImagesFitTheTextAndReflow()
    {
        file(QStringLiteral("wide.png"), png({3000, 1000}, Qt::red));
        const auto tab = open(QStringLiteral("- ![x](wide.png)\n\n> ![x](wide.png)\n\n| a | b |\n| - | - |\n| ![x](wide.png) | b |\n"));
        const auto fits = [&] {
            const QList<int> images = positions(*tab);
            QCOMPARE(images.size(), 3);
            for (const int at : images) {
                const QRectF rect = layout(*tab)->imageRect(at);
                QVERIFY(rect.width() > 40);
                QVERIFY(qAbs(rect.width() / rect.height() - 3) < 0.1);
                const QTextBlock block = tab->document()->findBlock(at);
                QCOMPARE(block.layout()->lineCount(), 1);
                QVERIFY2(rect.right() <= tab->document()->documentLayout()->documentSize().width(), "off the page");
            }
        };
        fits();
        const qreal before = layout(*tab)->imageRect(positions(*tab)[0]).width();
        tab->setFixedZoom(0.6);
        QCoreApplication::processEvents();
        fits();
        QVERIFY(layout(*tab)->imageRect(positions(*tab)[0]).width() < before);
        QVERIFY(!tab->isDirty());
    }

    void addressesFindFiles_data()
    {
        QTest::addColumn<QString>("name");
        QTest::addColumn<QString>("address");
        QTest::newRow("encoded") << "my media/a b.png" << "my%20media/a%20b.png";
        QTest::newRow("plain unicode") << QStringLiteral("médias/é.png") << QStringLiteral("médias/é.png");
        QTest::newRow("looks encoded") << "100%25.png" << "100%25.png";
        QTest::newRow("hash") << "a#1.png" << "a#1.png";
        QTest::newRow("query") << "a.png" << "a.png?raw=true";
        QTest::newRow("dot segments") << "img/a.png" << "./other/../img/a.png";
    }

    void addressesFindFiles()
    {
        QFETCH(QString, name);
        QFETCH(QString, address);
        const QString path = file(name, "x");
        QCOMPARE(DocumentImages::localPath(address, m_dir->path()), path);
    }

    void aFileAddressCannotNameAnotherHost()
    {
        QCOMPARE(DocumentImages::localPath(QStringLiteral("file://server/a.png"), m_dir->path()), QString());
        QCOMPARE(DocumentImages::localPath(QStringLiteral("a.png"), QString()), QString());
    }

    void whatIsMissingSaysWhy()
    {
        file(QStringLiteral("bad.png"), "not an image");
        const auto tab = open(QStringLiteral("![x](gone.png)\n\n![x](nowhere/a.png)\n\n![x](bad.png)\n"));
        using md::ImageInfo;
        QCOMPARE(tab->images().info(QStringLiteral("gone.png")).state, ImageInfo::Missing);
        QCOMPARE(tab->images().info(QStringLiteral("nowhere/a.png")).state, ImageInfo::MissingFolder);
        QCOMPARE(tab->images().info(QStringLiteral("bad.png")).state, ImageInfo::Unreadable);
        for (const int at : positions(*tab))
            QVERIFY(layout(*tab)->imageRect(at).height() > 20);
        QCOMPARE(tab->images().failedCount(), 0);
    }

    void localChangesAreNoticedWithoutAnEdit()
    {
        const auto tab = open(QStringLiteral("![x](a.png)\n\nafter\n"));
        QCOMPARE(tab->images().info(QStringLiteral("a.png")).state, md::ImageInfo::Missing);
        file(QStringLiteral("a.png"), png({120, 200}, Qt::red));
        tab->images().recheck();
        QTRY_COMPARE(shown(*tab, positions(*tab)[0]), QColor(Qt::red));
        const qreal after = layout(*tab)->blockBoundingRect(tab->document()->lastBlock()).top();
        QVERIFY(after > layout(*tab)->imageRect(positions(*tab)[0]).bottom());
        QFile::remove(m_dir->filePath(QStringLiteral("a.png")));
        tab->images().recheck();
        QCOMPARE(tab->images().info(QStringLiteral("a.png")).state, md::ImageInfo::Missing);
        QCoreApplication::processEvents();
        QVERIFY(!tab->isDirty());
        QVERIFY(!tab->document()->isUndoAvailable());
        QCOMPARE(tab->markdown().trimmed(), QStringLiteral("![x](a.png)\n\nafter"));
    }

    void neighboursWithOneAddressStaySeparate()
    {
        file(QStringLiteral("a.png"), png({40, 40}, Qt::red));
        const QString markdown = QStringLiteral("![x](a.png)![x](a.png) and ![x](a.png)");
        const auto tab = open(markdown);
        const QList<int> images = positions(*tab);
        QCOMPARE(images.size(), 3);
        QVERIFY(layout(*tab)->imageRect(images[1]).left() >= layout(*tab)->imageRect(images[0]).right() - 0.01);
        QCOMPARE(tab->markdown().trimmed(), markdown);
    }

    void theReadersPlaceIsKept()
    {
        QString markdown = QStringLiteral("![x](a.png)\n\n");
        for (int i = 0; i < 80; ++i)
            markdown += QStringLiteral("Paragraph %1\n\n").arg(i);
        const auto tab = open(markdown);
        const QTextBlock block = tab->document()->findBlockByNumber(50);
        const auto y = [&] { return layout(*tab)->blockBoundingRect(block).top() - tab->verticalScrollBar()->value(); };
        tab->verticalScrollBar()->setValue(int(layout(*tab)->blockBoundingRect(block).top()) - 20);
        const qreal before = y();
        const qreal top = layout(*tab)->blockBoundingRect(block).top();
        file(QStringLiteral("a.png"), png({300, 300}, Qt::red));
        tab->images().recheck();
        QTRY_VERIFY(layout(*tab)->blockBoundingRect(block).top() > top + 50);
        QVERIFY(qAbs(y() - before) <= 1);
    }

    void nothingIsFetchedWithoutPermission()
    {
        Server server;
        const auto tab = open(QStringLiteral("![x](%1)\n\n![y](%2)\n").arg(server.url("ok"), server.url("ok2")));
        QTest::qWait(50);
        QVERIFY(server.requests.isEmpty());
        QCOMPARE(tab->images().blockedCount(), 2);
        QVERIFY(tab->offersRemoteImages());

        // One card loads one image.
        const QRectF action = layout(*tab)->imageActionRect(positions(*tab)[0]);
        QVERIFY(!action.isEmpty());
        QTest::mouseClick(tab->viewport(), Qt::LeftButton, {}, onScreen(*tab, action));
        QTRY_COMPARE(tab->images().info(server.url("ok")).state, md::ImageInfo::Loaded);
        QCOMPARE(server.requests, QStringList{QStringLiteral("/ok")});
        QCOMPARE(tab->images().blockedCount(), 1);

        tab->loadRemoteImages();
        QTRY_COMPARE(tab->images().info(server.url("ok2")).state, md::ImageInfo::Loaded);
        QVERIFY(!server.lastRequest.toLower().contains("cookie:"));
        QVERIFY(!server.lastRequest.toLower().contains("referer:"));
        QTRY_COMPARE(shown(*tab, positions(*tab)[1]), QColor(Qt::green));
        QVERIFY(!tab->isDirty());
        QVERIFY(!tab->document()->isUndoAvailable());

        // The next document asks again.
        QString error;
        QVERIFY(tab->load(file(QStringLiteral("other.md"), QStringLiteral("![x](%1)\n").arg(server.url("ok")).toUtf8()), &error));
        QCOMPARE(tab->images().info(server.url("ok")).state, md::ImageInfo::Blocked);
    }

    void thePreferenceLoadsWithoutAsking()
    {
        Server server;
        DocumentPreferences preferences;
        preferences.loadRemoteImages = true;
        preferences.saveAsDefaults();
        const auto tab = open(QStringLiteral("![x](%1)\n").arg(server.url("ok")));
        QVERIFY(!tab->offersRemoteImages());
        QTRY_COMPARE(tab->images().info(server.url("ok")).state, md::ImageInfo::Loaded);
    }

    void redirectsAreLimited()
    {
        Server server;
        DocumentImages images;
        images.setRemoteAllowed(true);
        const auto state = [&](const char *path) { return images.info(server.url(QLatin1String(path))).state; };
        state("redirect/3");
        state("redirect/4");
        state("text");
        QTRY_COMPARE(state("redirect/3"), md::ImageInfo::Loaded);
        QTRY_COMPARE(state("redirect/4"), md::ImageInfo::Failed);
        QTRY_COMPARE(state("text"), md::ImageInfo::Unreadable);
    }

    void failedDownloadsCanBeRetried()
    {
        Server server;
        server.broken = true;
        const auto tab = open(QStringLiteral("![x](%1)\n").arg(server.url("ok")));
        tab->loadRemoteImages();
        QTRY_COMPARE(tab->images().failedCount(), 1);
        server.broken = false;
        tab->images().retryFailed();
        QTRY_COMPARE(tab->images().info(server.url("ok")).state, md::ImageInfo::Loaded);
        QCOMPARE(tab->images().failedCount(), 0);
    }

    void theWindowOffersToLoadImages()
    {
        Server server;
        MainWindow window;
        window.show();
        window.openPath(file(QStringLiteral("web.md"), QStringLiteral("one two ![x](%1)\n").arg(server.url("ok")).toUtf8()));
        auto *banner = window.findChild<Studio::Banner *>(QStringLiteral("imageBanner"));
        QTRY_VERIFY(banner->isVisible());
        QCOMPARE(window.findChild<QLabel *>(QStringLiteral("studioStatusWords"))->text(), QStringLiteral("2 words"));
        server.broken = true;
        emit banner->actionRequested();
        QTRY_VERIFY(!banner->isVisible());
        auto *failed = window.findChild<QToolButton *>(QStringLiteral("imagesFailed"));
        QTRY_VERIFY(failed->isVisible());
        server.broken = false;
        failed->click();
        QTRY_COMPARE(server.requests.size(), 2);
        QTRY_VERIFY(!failed->isVisible());

        window.openPath(file(QStringLiteral("web2.md"), QStringLiteral("![x](%1)\n").arg(server.url("ok")).toUtf8()));
        QTRY_VERIFY(banner->isVisible());
        emit banner->dismissed();
        QTRY_VERIFY(!banner->isVisible());
        QCOMPARE(server.requests.size(), 2);
    }

    void aChosenFolderIsRemembered()
    {
        file(QStringLiteral("elsewhere/img/a.png"), png({40, 40}, Qt::red));
        {
            const auto tab = open(QStringLiteral("![x](img/a.png)\n"));
            QVERIFY(!tab->useImageFolder(m_dir->path(), QStringLiteral("img/a.png")));
            QVERIFY(tab->useImageFolder(m_dir->filePath(QStringLiteral("elsewhere/img")), QStringLiteral("img/a.png")));
            QCOMPARE(tab->images().info(QStringLiteral("img/a.png")).state, md::ImageInfo::Loaded);
            QVERIFY(!tab->isDirty());
        }
        const auto again = open(QStringLiteral("![x](img/a.png)\n"));
        QCOMPARE(again->images().info(QStringLiteral("img/a.png")).state, md::ImageInfo::Loaded);
    }

    void pagesKeepAnImageWhole()
    {
        file(QStringLiteral("a.png"), png({300, 300}, Qt::red));
        file(QStringLiteral("tall.png"), png({300, 3000}, Qt::red));
        DocumentImages images;
        images.setBaseDirectory(m_dir->path());
        PrintedImages printed(images);
        for (const QString &name : {QStringLiteral("a.png"), QStringLiteral("tall.png")}) {
            for (int above = 0; above < 24; ++above) {
                QTextDocument doc;
                const md::RenderStyle style = md::RenderStyle::forPrint(DocumentPreferences());
                md::DocumentLayout *layout = md::DocumentLayout::install(&doc, style);
                layout->setImageSource(&printed);
                constexpr qreal height = 700;
                doc.setDocumentMargin(0);
                doc.setPageSize(QSizeF(500, height));
                md::renderToDocument(md::parseDocument(QStringLiteral("Text\n\n").repeated(above) + QStringLiteral("![x](%1)\n\nafter\n").arg(name)),
                                     &doc, style);
                QRectF rect;
                for (QTextBlock b = doc.begin(); b.isValid(); b = b.next())
                    md::forEachImage(b, [&](int at, const md::ImageReference &) { rect = layout->imageRect(at); });
                QVERIFY(rect.height() > 100);
                QCOMPARE(int(rect.top() / height), int((rect.bottom() - 0.01) / height));
            }
        }
    }

    void exportsCarryTheImages()
    {
        file(QStringLiteral("a.png"), png({3000, 3000}, Qt::red));
        DocumentImages images;
        images.setBaseDirectory(m_dir->path());
        const md::Document doc = md::parseDocument(QStringLiteral("Text ![a \"b\"](a.png)\n\n![x](a.png)\n\n![lost](b.png)\n"));

        const QByteArray word = Export::word(doc, DocumentPreferences(), &images);
        QCOMPARE(word.count("word/media/image1.png"), 2); // the file and its directory entry
        QVERIFY(!word.contains("word/media/image2"));
        QCOMPARE(word.count("r:embed=\"image1\""), 2);
        QVERIFY(word.contains("descr=\"a &quot;b&quot;\""));
        QVERIFY(word.contains("Extension=\"png\" ContentType=\"image/png\""));
        QVERIFY(word.contains("[Image: lost]"));
        const qint64 wide = word.mid(word.indexOf("<wp:extent cx=\"") + 15).split('"').first().toLongLong();
        QVERIFY(wide > 0 && wide <= 8.5 * 914400);

        QString error;
        const QString with = m_dir->filePath(QStringLiteral("with.pdf")), without = m_dir->filePath(QStringLiteral("without.pdf"));
        QVERIFY(Export::write(doc, Export::Format::Pdf, with, &error, DocumentPreferences(), &images));
        QVERIFY(Export::write(doc, Export::Format::Pdf, without, &error, DocumentPreferences()));
        const auto count = [](const QString &path) {
            QFile f(path);
            return f.open(QIODevice::ReadOnly) ? f.readAll().count("/Subtype /Image") : -1;
        };
        QVERIFY(count(with) > 0);
        QCOMPARE(count(without), 0);
    }

    void insertedImagesGetTheirOwnParagraph_data()
    {
        QTest::addColumn<QString>("before");
        QTest::addColumn<int>("from");
        QTest::addColumn<int>("to");
        QTest::addColumn<QString>("after");
        const QString image = QStringLiteral("![a](doc_media/a.png)");
        QTest::newRow("end") << "Above\n" << 5 << 5 << "Above\n\n" + image + "\n";
        QTest::newRow("start") << "Above\n" << 0 << 0 << image + "\n\nAbove\n";
        QTest::newRow("middle") << "Above below\n" << 6 << 6 << "Above\n\n" + image + "\n\nbelow\n";
        QTest::newRow("selection") << "Above gone\n" << 6 << 10 << "Above\n\n" + image + "\n";
        QTest::newRow("empty") << "" << 0 << 0 << image + "\n";
    }

    void insertedImagesGetTheirOwnParagraph()
    {
        QFETCH(QString, before);
        QFETCH(int, from);
        QFETCH(int, to);
        const QString source = file(QStringLiteral("pictures/a.png"), png({40, 40}, Qt::red));
        const auto tab = open(before);
        select(*tab, from, to);
        QVERIFY(tab->insertImageFiles({source}));
        QTEST(tab->markdown().trimmed() + QLatin1Char('\n'), "after");
        QVERIFY(QFileInfo::exists(m_dir->filePath(QStringLiteral("doc_media/a.png"))));
        QCOMPARE(tab->images().info(QStringLiteral("doc_media/a.png")).state, md::ImageInfo::Loaded);
        tab->document()->undo();
        QCOMPARE(tab->markdown(), before);
        QVERIFY(!tab->document()->isUndoAvailable());
    }

    void severalFilesAreOneStep()
    {
        const QString a = file(QStringLiteral("in/a b.png"), png({40, 40}, Qt::red));
        const QString b = file(QStringLiteral("in/b.png"), png({40, 40}, Qt::blue));
        const QString other = file(QStringLiteral("in2/b.png"), png({40, 40}, Qt::green));
        const auto tab = open(QStringLiteral("Text\n"));
        select(*tab, 4, 4);
        QVERIFY(tab->insertImageFiles({a, b, other}));
        const QList<md::ImageReference> images = references(*tab);
        QCOMPARE(images.size(), 3);
        QCOMPARE(images[0].alt, QStringLiteral("a b"));
        QVERIFY(images[1].url != images[2].url);
        for (const int at : positions(*tab))
            QVERIFY(layout(*tab)->imageRect(at).width() > 10);
        for (const auto &image : images)
            QCOMPARE(tab->images().info(image.url).state, md::ImageInfo::Loaded);
        const QString markdown = tab->markdown();
        tab->document()->undo();
        QCOMPARE(tab->markdown(), QStringLiteral("Text\n"));
        tab->document()->redo();
        QCOMPARE(tab->markdown(), markdown);
    }

    void imagesArePasted()
    {
        const QString a = file(QStringLiteral("in/a.png"), png({40, 40}, Qt::red));
        const auto tab = open(QStringLiteral("Text\n"));
        const auto paste = [&](QMimeData *data) {
            select(*tab, 4, 4);
            QApplication::clipboard()->setMimeData(data);
            QTest::keyClick(tab.get(), Qt::Key_V, Qt::ControlModifier);
        };
        auto *files = new QMimeData; // as a file manager copies them
        files->setUrls({QUrl::fromLocalFile(a)});
        files->setText(a);
        paste(files);
        QCOMPARE(references(*tab).size(), 1);
        QVERIFY(!tab->markdown().contains(a));

        auto *screenshot = new QMimeData;
        QImage picture(30, 20, QImage::Format_RGB32);
        picture.fill(Qt::blue);
        screenshot->setImageData(picture);
        paste(screenshot);
        QCOMPARE(references(*tab).size(), 2);
        for (const auto &image : references(*tab))
            QCOMPARE(tab->images().info(image.url).state, md::ImageInfo::Loaded);

        auto *cells = new QMimeData;
        cells->setImageData(picture);
        cells->setText(QStringLiteral("one"));
        paste(cells);
        QCOMPARE(references(*tab).size(), 2);
        QVERIFY(tab->markdown().contains(QStringLiteral("Textone")));
    }

    void copiedImagesCanBePasted()
    {
        file(QStringLiteral("a.png"), png({40, 40}, Qt::red));
        const auto tab = open(QStringLiteral("![one *two*](a.png \"t\")\n\nText\n"));
        const int at = positions(*tab).first();
        select(*tab, at, at + 1);
        QTest::keyClick(tab.get(), Qt::Key_C, Qt::ControlModifier);
        tab->moveCursor(QTextCursor::End);
        QTest::keyClick(tab.get(), Qt::Key_V, Qt::ControlModifier);
        const auto images = references(*tab);
        QCOMPARE(images.size(), 2);
        QVERIFY(images[0] == images[1]);
    }

    void codeRefusesImages()
    {
        const QString a = file(QStringLiteral("in/a.png"), png({40, 40}, Qt::red));
        const QString markdown = QStringLiteral("```\ncode\n```\n");
        const auto tab = open(markdown);
        select(*tab, 2, 2);
        tab->insertImageFiles({a});
        if (references(*tab).isEmpty())
            QCOMPARE(tab->markdown(), markdown);
        else // moved out of the code, never into it
            QVERIFY(tab->markdown().contains(QStringLiteral("```\ncode\n```")));
    }

    void replacingKeepsTheDescription()
    {
        file(QStringLiteral("a.png"), png({40, 40}, Qt::red));
        const QString b = file(QStringLiteral("in/b.png"), png({40, 40}, Qt::blue));
        const QString markdown = QStringLiteral("One ![what it shows](a.png \"title\") two\n");
        const auto tab = open(markdown);
        QVERIFY(tab->replaceImage(positions(*tab).first(), b));
        QCOMPARE(tab->markdown(), QStringLiteral("One ![what it shows](doc_media/b.png \"title\") two\n"));
        tab->document()->undo();
        QCOMPARE(tab->markdown(), markdown);
        tab->removeImage(positions(*tab).first());
        QVERIFY(references(*tab).isEmpty());
        tab->document()->undo();
        QCOMPARE(tab->markdown(), markdown);
    }

    void sizesAreCopies()
    {
        const QString original = file(QStringLiteral("doc_media/a.png"), png({4000, 3000}, Qt::red));
        const QString markdown = QStringLiteral("![x](doc_media/a.png)\n");
        const auto tab = open(markdown);
        const int at = positions(*tab).first();
        const qreal full = layout(*tab)->imageRect(at).width();
        tab->resizeImage(at, 50);
        QTRY_VERIFY(tab->markdown() != markdown);
        const QString half = tab->markdown(), url = references(*tab).first().url;
        QCOMPARE(tab->images().info(url).state, md::ImageInfo::Loaded);
        QVERIFY(qAbs(layout(*tab)->imageRect(at).width() / full - 0.5) < 0.02);
        const QString copy = m_dir->filePath(url);
        QVERIFY(QFileInfo::exists(copy));
        QVERIFY(QImageReader(copy).size().width() < 4000);

        // Sizes come from the original, and an existing copy is used again.
        tab->resizeImage(at, 25);
        QTRY_VERIFY(tab->markdown() != half);
        const QDateTime written = QFileInfo(copy).lastModified();
        tab->resizeImage(at, 50);
        QTRY_COMPARE(tab->markdown(), half);
        QCOMPARE(QFileInfo(copy).lastModified(), written);
        tab->resizeImage(at, 0);
        QCOMPARE(tab->markdown(), markdown);
        tab->document()->undo();
        QCOMPARE(tab->markdown(), half);

        // Saved with one copy in use: the other goes, the original stays.
        QString error;
        QVERIFY(tab->saveAs(tab->filePath(), &error));
        QStringList gone;
        tab->discardUnusedImageCopies([&](const QString &path) { gone << path; return QFile::remove(path); });
        QCOMPARE(gone.size(), 1);
        QVERIFY(QFileInfo::exists(copy));
        QVERIFY(QFileInfo::exists(original));
    }

    void aWebImageIsKeptToBeResized()
    {
        Server server;
        const QString markdown = QStringLiteral("![x](%1)\n").arg(server.url("ok"));
        const auto tab = open(markdown);
        const int at = positions(*tab).first();
        tab->loadRemoteImages();
        QTRY_COMPARE(tab->images().info(server.url("ok")).state, md::ImageInfo::Loaded);
        QMenu menu;
        tab->fillImageMenu(&menu, at);
        QVERIFY(std::any_of(menu.actions().cbegin(), menu.actions().cend(),
                            [](const QAction *a) { return a->text() == QLatin1String("Image Size"); }));
        tab->resizeImage(at, 0); // already its own size
        QCOMPARE(tab->markdown(), markdown);

        tab->resizeImage(at, 50);
        QTRY_VERIFY(tab->markdown() != markdown);
        const QString copy = references(*tab).first().url;
        QVERIFY2(copy.startsWith(QLatin1String("doc_media/")), qPrintable(copy));
        QVERIFY(QFileInfo::exists(m_dir->filePath(copy)));
        tab->document()->undo();
        QCOMPARE(tab->markdown(), markdown);
    }

    void anEditCancelsAResize()
    {
        file(QStringLiteral("doc_media/a.png"), png({4000, 3000}, Qt::red));
        const auto tab = open(QStringLiteral("![x](doc_media/a.png)\n\nText\n"));
        tab->resizeImage(positions(*tab).first(), 50);
        tab->moveCursor(QTextCursor::End);
        tab->insertPlainText(QStringLiteral("!"));
        QThreadPool::globalInstance()->waitForDone();
        QCoreApplication::processEvents();
        QCOMPARE(tab->markdown(), QStringLiteral("![x](doc_media/a.png)\n\nText!\n"));
    }

    void untitledImagesMoveWhenSaved_data()
    {
        QTest::addColumn<bool>("source");
        QTest::newRow("page") << false;
        QTest::newRow("source") << true;
    }

    void untitledImagesMoveWhenSaved()
    {
        QFETCH(bool, source);
        const QString a = file(QStringLiteral("in/my a.png"), png({40, 40}, Qt::red));
        auto tab = std::make_unique<DocumentTab>();
        tab->resize(800, 600);
        tab->show();
        QVERIFY(tab->insertImageFiles({a}));
        const QString staged = references(*tab).first().url;
        QCOMPARE(tab->images().info(staged).state, md::ImageInfo::Loaded);
        QCOMPARE(tab->stagingFolders().size(), 1);
        QVERIFY(QFileInfo::exists(*tab->stagingFolders().cbegin()));
        if (source)
            tab->toggleSourceMode();

        QString error;
        QVERIFY(!tab->saveAs(m_dir->filePath(QStringLiteral("none/x.md")), &error)
                || QFileInfo::exists(m_dir->filePath(QStringLiteral("none/x.md"))));
        QVERIFY2(tab->saveAs(m_dir->filePath(QStringLiteral("new.md")), &error), qPrintable(error));
        if (source)
            tab->toggleSourceMode();
        QCOMPARE(references(*tab).first().url, QStringLiteral("new_media/my%20a.png"));
        QCOMPARE(tab->images().info(QStringLiteral("new_media/my%20a.png")).state, md::ImageInfo::Loaded);
        QVERIFY(QFileInfo::exists(m_dir->filePath(QStringLiteral("new_media/my a.png"))));
        QVERIFY(!tab->isDirty());
        // Another name, another folder.
        QVERIFY(tab->saveAs(m_dir->filePath(QStringLiteral("sub.md")), &error));
        QCOMPARE(references(*tab).first().url, QStringLiteral("sub_media/my%20a.png"));
        QVERIFY(QFileInfo::exists(m_dir->filePath(QStringLiteral("new_media/my a.png"))));
        QFile saved(m_dir->filePath(QStringLiteral("sub.md")));
        QVERIFY(saved.open(QIODevice::ReadOnly));
        QCOMPARE(QString::fromUtf8(saved.readAll()), tab->markdown());
    }

    void aFailedSaveChangesNothing()
    {
        file(QStringLiteral("doc_media/a.png"), png({40, 40}, Qt::red));
        const QString markdown = QStringLiteral("![x](doc_media/a.png)\n");
        const auto tab = open(markdown);
        QVERIFY(QDir(m_dir->path()).mkpath(QStringLiteral("other.md"))); // a folder in the way
        QString error;
        QVERIFY(!tab->saveAs(m_dir->filePath(QStringLiteral("other.md")), &error));
        QVERIFY(!error.isEmpty());
        QCOMPARE(tab->markdown(), markdown);
        QVERIFY(!tab->isDirty());
        QVERIFY(!QFileInfo::exists(m_dir->filePath(QStringLiteral("other_media"))));
        QCOMPARE(tab->images().info(QStringLiteral("doc_media/a.png")).state, md::ImageInfo::Loaded);
    }

    void theMenuOffersWhatApplies()
    {
        file(QStringLiteral("a.png"), png({200, 100}, Qt::red));
        const auto tab = open(QStringLiteral("![x](a.png)\n\n![y](https://example.invalid/y.png)\n"));
        const auto titles = [&](int at, QMenu &menu) {
            tab->fillImageMenu(&menu, at);
            QStringList out;
            for (const QAction *action : menu.actions())
                out << action->text();
            return out;
        };
        QMenu local, remote;
        const QStringList mine = titles(positions(*tab)[0], local), web = titles(positions(*tab)[1], remote);
        QVERIFY(mine.contains(QStringLiteral("Image Size")));
        QVERIFY(!mine.contains(QStringLiteral("Change Image URL…")));
        QVERIFY(web.contains(QStringLiteral("Change Image URL…")));
        QVERIFY(!web.contains(QStringLiteral("Image Size")));
        for (const QAction *action : local.actions()) {
            if (!action->menu())
                continue;
            const auto sizes = action->menu()->actions();
            QCOMPARE(sizes.size(), 4);
            QVERIFY(sizes[0]->isChecked() && sizes[0]->isEnabled());
            QVERIFY(!sizes[3]->isEnabled()); // wider than the image is
        }
    }

    void closingRemovesStagedImages()
    {
        const QString a = file(QStringLiteral("in/a.png"), png({40, 40}, Qt::red));
        MainWindow window;
        window.show();
        QTest::keyClick(&window, Qt::Key_N, Qt::ControlModifier);
        for (auto *button : window.findChildren<QToolButton *>())
            if (button->toolTip() == QLatin1String("Image"))
                button->click();
        QVERIFY(QApplication::activePopupWidget());
        QCOMPARE(qobject_cast<QMenu *>(QApplication::activePopupWidget())->actions().size(), 2);
        QApplication::activePopupWidget()->close();
        auto *tab = window.findChildren<DocumentTab *>().last();
        QVERIFY(tab->insertImageFiles({a}));
        const QString folder = *tab->stagingFolders().cbegin();
        QVERIFY(QFileInfo::exists(folder));
        QString error;
        QVERIFY(tab->saveAs(m_dir->filePath(QStringLiteral("kept.md")), &error));
        QVERIFY(QFileInfo::exists(folder)); // for undo
        emit window.findChild<QTabBar *>()->tabCloseRequested(window.findChild<QTabBar *>()->currentIndex());
        QVERIFY(!QFileInfo::exists(folder));
        QVERIFY(QFileInfo::exists(m_dir->filePath(QStringLiteral("kept_media/a.png"))));
    }
};

QTEST_MAIN(ImagesTest)
#include "ImagesTest.moc"
