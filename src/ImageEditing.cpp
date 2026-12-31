#include "DocumentTab.h"

#include "DocumentImages.h"
#include "Editing.h"
#include "MediaFiles.h"
#include "AppPreferences.h"
#include "markdown/DocumentLayout.h"
#include "markdown/Parser.h"
#include "storage/Storage.h"
#include "studio/StudioTheme.h"

#include <QApplication>
#include <QBuffer>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QImageReader>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QTextBlock>
#include <QThreadPool>
#include <QUrl>

// What the user does with images in a document. Showing them is up to
// DocumentImages and the layout.

namespace {

struct Field
{
    QString label;
    QString text;
    QString placeholder;
};

bool isWebAddress(const QString &text)
{
    const QUrl url(text.trimmed(), QUrl::StrictMode);
    return url.isValid() && DocumentImages::isRemote(text.trimmed()) && !url.host().isEmpty();
}

// Asks for one or two lines of text. Where the first is a web address, a
// complaint shows until it is one.
bool ask(QWidget *parent, const QString &title, const QString &note, const QString &accept, bool address,
         QList<Field> &fields)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(title);
    auto *form = new QFormLayout(&dialog);
    if (!note.isEmpty()) {
        auto *label = new QLabel(note, &dialog);
        label->setWordWrap(true);
        form->addRow(label);
    }
    QList<QLineEdit *> edits;
    for (const Field &field : fields) {
        auto *edit = new QLineEdit(field.text, &dialog);
        edit->setPlaceholderText(field.placeholder);
        edit->setMinimumWidth(320);
        form->addRow(field.label, edit);
        edits << edit;
    }
    auto *problem = new QLabel(QObject::tr("Enter a valid HTTP or HTTPS image URL."), &dialog);
    problem->setWordWrap(true);
    problem->hide();
    form->addRow(problem);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, &dialog);
    QPushButton *ok = buttons->addButton(accept, QDialogButtonBox::AcceptRole);
    ok->setDefault(true);
    form->addRow(buttons);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
        if (address && !isWebAddress(edits.first()->text())) {
            problem->show();
            edits.first()->setFocus();
            return;
        }
        dialog.accept();
    });
    edits.first()->selectAll();
    if (dialog.exec() != QDialog::Accepted)
        return false;
    for (qsizetype i = 0; i < fields.size(); ++i)
        fields[i].text = edits[i]->text().trimmed();
    return true;
}

QString imageFilter()
{
    QStringList patterns;
    for (const QByteArray &format : QImageReader::supportedImageFormats())
        patterns << QStringLiteral("*.") + QString::fromLatin1(format);
    return QObject::tr("Images (%1)").arg(patterns.join(QLatin1Char(' ')));
}

QStringList imageFiles(const QMimeData *data)
{
    QStringList files;
    for (const QUrl &url : data->urls())
        if (url.isLocalFile() && media::isImage(url.toLocalFile()))
            files << url.toLocalFile();
    return files;
}

// A picture itself, such as a screenshot. A table copied from a spreadsheet
// also comes as a picture, but the text is what was meant.
bool holdsPicture(const QMimeData *data)
{
    return data->hasImage() && (data->hasUrls() || !data->hasText());
}

QByteArray pictureBytes(const QMimeData *data)
{
    for (const auto *type : {"image/png", "image/jpeg", "image/webp", "image/gif"})
        if (const QByteArray bytes = data->data(QLatin1String(type)); !bytes.isEmpty())
            return bytes;
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    qvariant_cast<QImage>(data->imageData()).save(&buffer, "PNG");
    return bytes;
}

bool canHold(const QString &folder)
{
    if (QFileInfo::exists(folder))
        return QFileInfo(folder).isDir() && QFileInfo(folder).isWritable();
    return QDir().mkpath(folder) && QDir().rmdir(folder);
}

} // namespace

// ------------------------------------------------------------------ files

QString DocumentTab::imageBase(const QString &path) const
{
    return path == m_path && m_metadata.imageFolder ? *m_metadata.imageFolder : QFileInfo(path).absolutePath();
}

// A sandboxed app may write a document but nothing next to it, until its
// folder is chosen.
std::optional<QString> DocumentTab::writableImageBase(const QString &path)
{
    QStringList candidates{imageBase(path)};
    if (m_metadata.imageFolder)
        candidates << *m_metadata.imageFolder;
    for (const QString &base : std::as_const(candidates))
        if (canHold(media::mediaPlace(path, base).folder))
            return base;
    const QString name = QFileInfo(path).fileName();
    const QString folder = QFileDialog::getExistingDirectory(
        this, tr("Choose the Folder of “%1” to Keep Its Images There").arg(name), QFileInfo(path).absolutePath());
    if (folder.isEmpty())
        return std::nullopt;
    if (canHold(media::mediaPlace(path, folder).folder))
        return folder;
    QMessageBox::warning(this, tr("Images can't be saved"), tr("Downword can't write to “%1”.").arg(QDir(folder).dirName()));
    return std::nullopt;
}

std::optional<media::Place> DocumentTab::imagePlace(const QString &replacing)
{
    if (m_path.isEmpty()) {
        if (m_stagingFolder.isEmpty())
            m_stagingFolder = QDir(storage::mediaStaging()).filePath(QUuid::createUuid().toString(QUuid::WithoutBraces));
        return media::Place{m_stagingFolder, false};
    }
    const auto base = writableImageBase(m_path);
    if (!base)
        return std::nullopt;
    if (*base != imageBase(m_path)) {
        m_metadata.imageFolder = *base;
        metadataChanged();
        applyImageSettings();
    }
    media::Place place = media::mediaPlace(m_path, *base);
    // The replacement stays in the folder of what it replaces.
    const QString old = replacing.isEmpty() ? QString() : media::managedFile(replacing, m_path, *base);
    const QString other = QDir(*base).filePath(QFileInfo(m_path).completeBaseName() + QStringLiteral("_files"));
    if (old.startsWith(other + QLatin1Char('/')))
        place.folder = other;
    return place;
}

std::optional<media::ImportedImage> DocumentTab::importImage(const QString &file, const QString &replacing)
{
    const auto place = imagePlace(replacing);
    if (!place)
        return std::nullopt;
    QString error;
    const auto image = media::importFile(file, *place, &error);
    if (!image)
        QMessageBox::warning(this, tr("The image couldn't be added"), error);
    return image;
}

QSet<QString> DocumentTab::imageAddresses() const
{
    QTextDocument parsed;
    const QTextDocument *source = m_renderedDoc;
    if (m_sourceMode) {
        md::renderToDocument(md::parseDocument(m_sourceDoc->toPlainText()), &parsed, m_surfaceStyle);
        source = &parsed;
    }
    QSet<QString> addresses;
    for (QTextBlock block = source->begin(); block.isValid(); block = block.next())
        md::forEachImage(block, [&](int, const md::ImageReference &image) { addresses << image.url; });
    return addresses;
}

QSet<QString> DocumentTab::stagingFolders() const
{
    QSet<QString> folders;
    if (!m_stagingFolder.isEmpty())
        folders << m_stagingFolder;
    for (const QString &address : imageAddresses())
        if (!DocumentImages::isRemote(address))
            if (const QString folder = media::stagingFolderOf(m_images->file(address)); !folder.isEmpty())
                folders << folder;
    return folders;
}

void DocumentTab::changeImageAddresses(const QHash<QString, QString> &addresses)
{
    if (addresses.isEmpty())
        return;
    // Not a step of its own: undoing it alone would mean nothing to the user.
    QTextCursor cursor(document());
    cursor.joinPreviousEditBlock();
    if (m_sourceMode) {
        const QString text = m_sourceDoc->toPlainText();
        QMap<qsizetype, QPair<qsizetype, QString>> places;
        for (auto it = addresses.cbegin(); it != addresses.cend(); ++it) {
            const QRegularExpression pattern(QStringLiteral("(?<=[(<\\s])%1(?=[)>\\s]|$)")
                                                 .arg(QRegularExpression::escape(it.key())));
            for (auto match = pattern.globalMatch(text); match.hasNext();) {
                const auto found = match.next();
                places.insert(found.capturedStart(), {found.capturedLength(), it.value()});
            }
        }
        for (auto it = places.constEnd(); it != places.constBegin();) {
            --it;
            cursor.setPosition(int(it.key()));
            cursor.setPosition(int(it.key() + it->first), QTextCursor::KeepAnchor);
            cursor.insertText(it->second);
        }
    } else {
        for (QTextBlock block = m_renderedDoc->begin(); block.isValid(); block = block.next()) {
            QList<QPair<int, md::ImageReference>> images;
            md::forEachImage(block, [&](int at, const md::ImageReference &image) {
                if (addresses.contains(image.url))
                    images.append({at, {addresses.value(image.url), image.title, image.alt}});
            });
            for (const auto &[at, image] : std::as_const(images))
                Editing::changeImage(this, at, image);
        }
    }
    cursor.endEditBlock();
}

void DocumentTab::changeAddresses(const files::Move &move)
{
    if (move.mediaFolders.isEmpty())
        return;
    const files::Relocation relocation{move.from, move.to, move.mediaFolders};
    QHash<QString, QString> images;
    for (const QString &address : imageAddresses())
        if (const auto changed = files::relocatedAddress(address, relocation))
            images.insert(address, *changed);

    const bool modified = document()->isModified();
    const bool applying = std::exchange(m_applyingNonUserEdit, true);
    // Without earlier edits to join, it would be an undo step.
    const bool first = !document()->isUndoAvailable() && !document()->isRedoAvailable();
    if (first)
        document()->setUndoRedoEnabled(false);
    if (m_sourceMode) {
        const QList<files::LinkEdit> edits = files::linkEdits(m_sourceDoc->toPlainText(), relocation);
        QTextCursor cursor(m_sourceDoc);
        cursor.joinPreviousEditBlock();
        for (auto edit = edits.crbegin(); edit != edits.crend(); ++edit) {
            cursor.setPosition(int(edit->at));
            cursor.setPosition(int(edit->at + edit->length), QTextCursor::KeepAnchor);
            cursor.insertText(edit->text);
        }
        cursor.endEditBlock();
    } else {
        changeImageAddresses(images);
        Editing::changeLinks(m_renderedDoc, [&relocation](const QString &address) {
            return files::relocatedAddress(address, relocation);
        });
    }
    if (first)
        document()->setUndoRedoEnabled(true);
    document()->setModified(modified);
    m_applyingNonUserEdit = applying;
    noteMovedImages(images);
}

void DocumentTab::noteMovedImages(const QHash<QString, QString> &addresses)
{
    for (auto it = addresses.cbegin(); it != addresses.cend(); ++it) {
        for (QString &target : m_movedImages)
            if (target == it.key())
                target = it.value();
        m_movedImages.insert(it.key(), it.value());
        m_movedImages.remove(it.value());
    }
    m_images->setMoved(m_movedImages);
}

std::optional<media::Migration> DocumentTab::moveImagesTo(const QString &path, QString *base, QString *error)
{
    *base = path == m_path || !m_metadata.imageFolder || QFileInfo(path).absolutePath() != QFileInfo(m_path).absolutePath()
        ? imageBase(path) : *m_metadata.imageFolder;
    const QString oldBase = m_path.isEmpty() ? QString() : imageBase(m_path);
    const QString target = media::mediaPlace(path, *base).folder;
    const QSet<QString> addresses = imageAddresses();
    QHash<QString, QString> brought; // back by undo, from before an earlier move
    bool needed = false;
    for (const QString &address : addresses) {
        const QString file = media::managedFile(address, m_path, oldBase);
        needed |= !file.isEmpty() && QFileInfo(file).isFile() && !file.startsWith(target + QLatin1Char('/'));
        const QString moved = m_movedImages.value(address);
        if (!moved.isEmpty() && !QFileInfo::exists(DocumentImages::localPath(address, oldBase))) {
            brought.insert(address, moved);
            needed = needed || path != m_path;
        }
    }
    media::Migration migration;
    if (needed) {
        const auto writable = writableImageBase(path);
        if (!writable) {
            *error = tr("The document's images couldn't be saved with it.");
            return std::nullopt;
        }
        *base = *writable;
        QSet<QString> current;
        for (const QString &address : addresses)
            current << brought.value(address, address);
        const auto made = media::migrate(current, m_path, oldBase, media::mediaPlace(path, *base), error);
        if (!made)
            return std::nullopt;
        migration = *made;
    }
    for (auto it = brought.cbegin(); it != brought.cend(); ++it)
        migration.addresses.insert(it.key(), migration.addresses.value(it.value(), it.value()));
    changeImageAddresses(migration.addresses);
    return migration;
}

QStringList DocumentTab::discardUnusedImageCopies(const std::function<bool(const QString &)> &discard) const
{
    QFile file(m_path);
    if (m_path.isEmpty() || !file.open(QIODevice::ReadOnly))
        return {};
    return media::discardUnusedCopies(m_path, imageBase(m_path), QString::fromUtf8(file.readAll()),
                                      discard ? discard : [](const QString &path) { return QFile::moveToTrash(path); });
}

// --------------------------------------------------------------- inserting

bool DocumentTab::readyForImages()
{
    if (!m_sourceMode && Editing::acceptsBlocks(this))
        return true;
    QApplication::beep();
    return false;
}

void DocumentTab::insertImageFromFile()
{
    if (!readyForImages())
        return;
    const QString file = chooseImageFile();
    if (!file.isEmpty())
        insertImageFiles({file});
}

void DocumentTab::insertImageFromUrl()
{
    if (!readyForImages())
        return;
    QList<Field> fields{{tr("URL"), {}, QStringLiteral("https://example.com/image.png")},
                        {tr("Alt text"), {}, tr("Alt text (optional)")}};
    if (ask(this, tr("Insert Image from URL"), {}, tr("Insert"), true, fields))
        insertImage({fields[0].text, {}, fields[1].text});
}

void DocumentTab::insertImage(const md::ImageReference &image)
{
    if (!Editing::insertImages(this, {image}))
        QApplication::beep();
    revealCaretLater();
}

bool DocumentTab::insertImageFiles(const QStringList &files)
{
    if (!readyForImages())
        return false;
    QList<md::ImageReference> images;
    for (const QString &file : files) {
        const auto image = importImage(file);
        if (!image)
            break;
        images.append({image->address, {}, QFileInfo(file).completeBaseName()});
    }
    const bool inserted = Editing::insertImages(this, images);
    revealCaretLater();
    return inserted;
}

bool DocumentTab::holdsImages(const QMimeData *data) const
{
    return !m_sourceMode && (holdsPicture(data) || !imageFiles(data).isEmpty());
}

bool DocumentTab::insertImages(const QMimeData *data)
{
    if (m_sourceMode)
        return false;
    if (const QStringList files = imageFiles(data); !files.isEmpty()) {
        insertImageFiles(files);
        return true;
    }
    if (!holdsPicture(data))
        return false;
    if (!readyForImages())
        return true;
    const auto place = imagePlace();
    if (!place)
        return true;
    QString error;
    const QString name = data->hasUrls() ? data->urls().constFirst().fileName() : QString();
    if (const auto image = media::importData(pictureBytes(data), name, *place, &error))
        insertImage({image->address, {}, QFileInfo(name).completeBaseName()});
    else
        QMessageBox::warning(this, tr("The image couldn't be added"), error);
    return true;
}

QString DocumentTab::chooseImageFile()
{
    QFileDialog dialog(this, tr("Choose Image"), m_path.isEmpty() ? QString() : imageBase(m_path), imageFilter());
    dialog.setFileMode(QFileDialog::ExistingFile);
    if (AppPreferences::hiddenFilesInDialogs.isOn())
        dialog.setFilter(dialog.filter() | QDir::Hidden);
    if (dialog.exec() != QDialog::Accepted || dialog.selectedFiles().isEmpty())
        return {};
    const QString file = dialog.selectedFiles().constFirst();
    if (media::isImage(file))
        return file;
    QMessageBox::warning(this, tr("Image unavailable"), tr("This file couldn't be opened as an image."));
    return {};
}

// ---------------------------------------------------------------- changing

std::optional<md::ImageReference> DocumentTab::imageReference(int position) const
{
    std::optional<md::ImageReference> reference;
    md::forEachImage(m_renderedDoc->findBlock(position), [&](int at, const md::ImageReference &found) {
        if (at == position)
            reference = found;
    });
    return reference;
}

// A dialog or a copy in the making leaves time for the document to change;
// `revision` is from before that.
bool DocumentTab::changeImage(int position, const md::ImageReference &image, int revision)
{
    const auto old = imageReference(position);
    if (m_sourceMode || isReadOnly() || !old || *old == image || m_renderedDoc->revision() != revision)
        return false;
    Editing::changeImage(this, position, image);
    return true;
}

void DocumentTab::editImageDescription(int position)
{
    const auto image = imageReference(position);
    const int revision = m_renderedDoc->revision();
    if (!image)
        return;
    QList<Field> fields{{tr("Description"), image->alt, {}}};
    if (ask(this, tr("Image Description"),
            tr("Describe this image for screen readers and when it can't be displayed."), tr("Save"), false, fields))
        changeImage(position, {image->url, image->title, fields[0].text}, revision);
}

void DocumentTab::editImageUrl(int position)
{
    const auto image = imageReference(position);
    const int revision = m_renderedDoc->revision();
    if (!image)
        return;
    QList<Field> fields{{tr("URL"), image->url, QStringLiteral("https://example.com/image.png")}};
    if (ask(this, tr("Change Image URL"), {}, tr("Save"), true, fields))
        changeImage(position, {fields[0].text, image->title, image->alt}, revision);
}

void DocumentTab::chooseImage(int position)
{
    const int revision = m_renderedDoc->revision();
    if (isReadOnly() || !imageReference(position))
        return;
    if (const QString file = chooseImageFile(); !file.isEmpty() && m_renderedDoc->revision() == revision)
        replaceImage(position, file);
}

bool DocumentTab::replaceImage(int position, const QString &file)
{
    const auto old = imageReference(position);
    const int revision = m_renderedDoc->revision();
    if (!old || isReadOnly())
        return false;
    const auto image = importImage(file, old->url);
    return image && changeImage(position, {image->address, old->title, old->alt}, revision);
}

// In points. The page is measured in pixels, 96 to the inch.
qreal DocumentTab::imageSizeWidth(int percent) const
{
    return (m_preferences.pageWidth() - 2 * Studio::Metrics::pagePadding) * 0.75 * percent / 100;
}

QString DocumentTab::resizableImage(int position) const
{
    const auto image = imageReference(position);
    if (!image || DocumentImages::isRemote(image->url))
        return {};
    const QString file = m_images->file(image->url);
    return QFileInfo(file).isFile() && media::canResize(file) ? file : QString();
}

void DocumentTab::resizeImage(int position, int percent)
{
    const auto old = imageReference(position);
    const int revision = m_renderedDoc->revision();
    if (!old || isReadOnly())
        return;
    const bool remote = DocumentImages::isRemote(old->url);
    const QString file = resizableImage(position);
    const QByteArray data = remote ? m_images->downloaded(old->url) : QByteArray();
    if (remote ? !percent || !media::canResize(data) : file.isEmpty() || media::sizeOf(file) == percent)
        return;
    // The copies are made next to the original, among the document's images.
    // Markdown has no width, so a web image is kept there first.
    std::optional<media::ImportedImage> original;
    if (!remote) {
        original = importImage(media::originalOf(file), old->url);
    } else if (const auto place = imagePlace()) {
        QString error;
        original = media::importData(data, QUrl(old->url).fileName(), *place, &error);
        if (!original)
            QMessageBox::warning(this, tr("The image couldn't be resized"), error);
    }
    if (!original)
        return;
    const QString copy = media::sizedCopy(original->path, percent);
    const auto show = [this, position, revision, old = *old, copy] {
        if (const auto image = importImage(copy, old.url))
            changeImage(position, {image->address, old.title, old.alt}, revision);
    };
    if (QFileInfo::exists(copy)) {
        show();
        return;
    }
    QThreadPool::globalInstance()->start([tab = QPointer(this), source = original->path, copy,
                                          width = imageSizeWidth(percent), show] {
        QString error;
        const bool written = media::writeSizedCopy(source, copy, width, &error);
        QMetaObject::invokeMethod(qApp, [tab, written, error, show] {
            if (!tab)
                return;
            if (written)
                show();
            else
                QMessageBox::warning(tab, tr("The image couldn't be resized"), error);
        }, Qt::QueuedConnection);
    });
}

void DocumentTab::removeImage(int position)
{
    if (!isReadOnly() && imageReference(position))
        Editing::removeImage(this, position);
}

void DocumentTab::fillImageMenu(QMenu *menu, int position)
{
    const auto image = imageReference(position);
    if (!image)
        return;
    const bool remote = DocumentImages::isRemote(image->url);
    connect(menu->addAction(tr("Edit Image Description…")), &QAction::triggered, this,
            [this, position] { editImageDescription(position); });
    connect(menu->addAction(tr("Choose Image…")), &QAction::triggered, this,
            [this, position] { chooseImage(position); });
    if (remote)
        connect(menu->addAction(tr("Change Image URL…")), &QAction::triggered, this,
                [this, position] { editImageUrl(position); });
    const QString file = resizableImage(position);
    const QByteArray data = remote ? m_images->downloaded(image->url) : QByteArray();
    if (remote ? media::canResize(data) : !file.isEmpty()) {
        QMenu *sizes = menu->addMenu(tr("Image Size"));
        const int current = remote ? 0 : media::sizeOf(file);
        qreal natural = 0;
        if (remote) {
            QBuffer buffer;
            buffer.setData(data);
            buffer.open(QIODevice::ReadOnly);
            natural = QImageReader(&buffer).size().width();
        } else {
            natural = DocumentImages::naturalSize(media::originalOf(file)).width();
        }
        for (const int percent : media::kSizes) {
            QAction *action = sizes->addAction(percent ? tr("%1% of Page Width").arg(percent) : tr("Original Size"));
            action->setCheckable(true);
            action->setChecked(percent == current);
            // A copy is never larger than its original.
            action->setEnabled(!percent || percent == current || imageSizeWidth(percent) < natural - 0.5);
            connect(action, &QAction::triggered, this, [this, position, percent] { resizeImage(position, percent); });
        }
        if (remote) {
            sizes->addSeparator();
            sizes->addAction(tr("Resizing saves a copy with the document"))->setEnabled(false);
        }
    }
    if (remote)
        connect(menu->addAction(tr("Reload Image")), &QAction::triggered, this, [this, url = image->url] {
            if (m_images->info(url).state == md::ImageInfo::Blocked)
                m_images->loadRemote(url);
            else
                m_images->retry(url);
        });
    menu->addSeparator();
    connect(menu->addAction(tr("Cut")), &QAction::triggered, this, [this] { Editing::handleCutKey(this); });
    connect(menu->addAction(tr("Copy")), &QAction::triggered, this, [this] { Editing::handleCopyKey(this); });
    menu->addSeparator();
    connect(menu->addAction(tr("Remove Image")), &QAction::triggered, this, [this, position] { removeImage(position); });
}
