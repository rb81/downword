#include "AttachmentImport.h"

#include <QBuffer>
#include <QColorSpace>
#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QLocale>
#include <QProcess>
#include <QStandardPaths>
#include <QStringDecoder>
#include <QXmlStreamReader>
#include <QtEndian>

#include <zlib.h>

namespace ai {

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("AttachmentImport", text);
}

QString megabytes(const char *text, qint64 bytes)
{
    return tr(text).arg(bytes / 1024 / 1024);
}

QString counted(const char *text, qint64 count)
{
    return tr(text).arg(QLocale().toString(count));
}

const QStringList kImageSuffixes = {
    QStringLiteral("png"), QStringLiteral("jpg"), QStringLiteral("jpeg"), QStringLiteral("heic"),
    QStringLiteral("heif"), QStringLiteral("webp"), QStringLiteral("gif"), QStringLiteral("svg"),
};

std::optional<Attachment::Format> formatOf(const QString &suffix, QString *error)
{
    if (suffix == QLatin1String("txt"))
        return Attachment::PlainText;
    if (suffix == QLatin1String("md") || suffix == QLatin1String("markdown"))
        return Attachment::Markdown;
    if (suffix == QLatin1String("pdf"))
        return Attachment::PDF;
    if (suffix == QLatin1String("docx"))
        return Attachment::DOCX;
    if (kImageSuffixes.contains(suffix))
        return Attachment::Image;
    *error = suffix == QLatin1String("doc")
        ? tr("Legacy .doc files are not supported. Save the file as .docx first.")
        : tr("Choose a supported text, Markdown, PDF, DOCX, or image file.");
    return {};
}

QByteArray contents(const QString &path, QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = file.errorString();
        return {};
    }
    return file.readAll();
}

QString decodeText(const QByteArray &data, QString *error)
{
    auto encoding = QStringConverter::Utf8;
    if (const auto marked = QStringConverter::encodingForData(data)) {
        encoding = *marked;
    } else if (const qsizetype zero = data.indexOf('\0'); zero >= 0) {
        // Text has no zero bytes in UTF-8, so this is UTF-16 without a mark.
        encoding = zero % 2 ? QStringConverter::Utf16LE : QStringConverter::Utf16BE;
    }
    // Stateless, so a character cut off at the end counts as an error.
    QStringDecoder decoder(encoding, QStringConverter::Flag::Stateless);
    const QString text = decoder(data);
    if (decoder.hasError() || text.contains(QChar(0))) {
        *error = tr("The text encoding could not be read.");
        return {};
    }
    return text;
}

QString readPdf(const QString &path, QString *error)
{
    const QString program = QStandardPaths::findExecutable(QStringLiteral("pdftotext"));
    if (program.isEmpty()) {
        *error = tr("PDF files need the pdftotext program. Install the poppler-utils package and try again.");
        return {};
    }
    QProcess process;
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("LC_ALL"), QStringLiteral("C.UTF-8"));
    process.setProcessEnvironment(environment);
    process.setStandardErrorFile(QProcess::nullDevice());
    // One page past the limit shows that there are too many.
    process.start(program, {QStringLiteral("-enc"), QStringLiteral("UTF-8"), QStringLiteral("-l"),
                            QString::number(AttachmentImport::kMaxPdfPages + 1),
                            QFileInfo(path).absoluteFilePath(), QStringLiteral("-")});
    QByteArray output;
    QDeadlineTimer deadline(60'000);
    while (process.state() != QProcess::NotRunning && !deadline.hasExpired()) {
        process.waitForReadyRead(200);
        output += process.readAllStandardOutput();
        if (output.size() > AttachmentImport::kMaxBytes) {
            process.kill();
            process.waitForFinished();
            *error = megabytes("The extracted text is larger than the %1 MB attachment limit.",
                               AttachmentImport::kMaxBytes);
            return {};
        }
    }
    const bool timedOut = process.state() != QProcess::NotRunning;
    if (timedOut) {
        process.kill();
        process.waitForFinished();
    }
    output += process.readAllStandardOutput();
    if (timedOut || process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        *error = tr("The PDF could not be read or is password protected.");
        return {};
    }
    if (output.count('\f') > AttachmentImport::kMaxPdfPages) {
        *error = counted("The PDF has more than %1 pages and cannot be safely processed.",
                         AttachmentImport::kMaxPdfPages);
        return {};
    }
    QStringList pages;
    for (const QString &page : QString::fromUtf8(output).split(QLatin1Char('\f')))
        if (const QString text = page.trimmed(); !text.isEmpty())
            pages.append(text);
    return pages.join(QStringLiteral("\n\n"));
}

quint32 number(const QByteArray &data, qint64 at, int bytes)
{
    if (at < 0 || at > data.size() - bytes)
        return 0;
    return bytes == 2 ? qFromLittleEndian<quint16>(data.constData() + at)
                      : qFromLittleEndian<quint32>(data.constData() + at);
}

// One file out of a zip archive whose sizes were all checked first, so a
// crafted archive can't expand without bound.
QByteArray docxPart(const QByteArray &zip, const QByteArray &name, QString *error)
{
    const QString unreadable = tr("The Word document could not be read.");
    *error = unreadable;
    qint64 end = zip.size() - 22;
    for (const qint64 lowest = qMax<qint64>(0, zip.size() - 65'557);
         end >= lowest && number(zip, end, 4) != 0x06054B50; --end) {
    }
    if (end < 0 || number(zip, end, 4) != 0x06054B50)
        return {};
    const quint32 entries = number(zip, end + 10, 2);
    const qint64 directorySize = number(zip, end + 12, 4), directory = number(zip, end + 16, 4);
    if (end + 22 + number(zip, end + 20, 2) != zip.size() || number(zip, end + 4, 4) != 0
        || number(zip, end + 8, 2) != entries || entries == 0xFFFF || directory + directorySize > end)
        return {};
    if (entries > AttachmentImport::kMaxDocxEntries) {
        *error = counted("The Word document contains more than %1 package entries and cannot be safely processed.",
                         AttachmentImport::kMaxDocxEntries);
        return {};
    }

    qint64 cursor = directory, expandedTotal = 0, found = -1;
    for (quint32 i = 0; i < entries; ++i) {
        const qint64 nameLength = number(zip, cursor + 28, 2);
        const qint64 length = 46 + nameLength + number(zip, cursor + 30, 2) + number(zip, cursor + 32, 2);
        if (number(zip, cursor, 4) != 0x02014B50 || length > directory + directorySize - cursor)
            return {};
        expandedTotal += number(zip, cursor + 24, 4);
        if (expandedTotal > AttachmentImport::kMaxBytes) {
            *error = megabytes("The Word document expands beyond the %1 MB processing limit.",
                               AttachmentImport::kMaxBytes);
            return {};
        }
        if (zip.mid(cursor + 46, nameLength) == name)
            found = cursor;
        cursor += length;
    }
    if (cursor != directory + directorySize || found < 0)
        return {};

    const quint32 method = number(zip, found + 10, 2);
    const qint64 packed = number(zip, found + 20, 4), expanded = number(zip, found + 24, 4);
    const qint64 local = number(zip, found + 42, 4);
    const qint64 data = local + 30 + number(zip, local + 26, 2) + number(zip, local + 28, 2);
    if (number(zip, local, 4) != 0x04034B50 || data + packed > directory)
        return {};
    if (method == 0 && packed == expanded) {
        error->clear();
        return zip.mid(data, packed);
    }
    if (method != 8)
        return {};
    QByteArray result(expanded, Qt::Uninitialized);
    z_stream stream = {};
    if (inflateInit2(&stream, -MAX_WBITS) != Z_OK)
        return {};
    stream.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(zip.constData() + data));
    stream.avail_in = uInt(packed);
    stream.next_out = reinterpret_cast<Bytef *>(result.data());
    stream.avail_out = uInt(expanded);
    const int status = inflate(&stream, Z_FINISH);
    inflateEnd(&stream);
    if (status != Z_STREAM_END || qint64(stream.total_out) != expanded)
        return {};
    error->clear();
    return result;
}

QString readDocx(const QString &path, QString *error)
{
    const QByteArray data = contents(path, error);
    if (!error->isEmpty())
        return {};
    const QByteArray document = docxPart(data, QByteArrayLiteral("word/document.xml"), error);
    if (!error->isEmpty())
        return {};
    QXmlStreamReader xml(document);
    QString text;
    int cells = 0; // paragraphs in table cells are kept on their row's line
    while (!xml.atEnd()) {
        const auto token = xml.readNext();
        const QStringView name = xml.name();
        if (token == QXmlStreamReader::StartElement) {
            if (name == QLatin1String("t"))
                text += xml.readElementText(QXmlStreamReader::IncludeChildElements);
            else if (name == QLatin1String("tabs") || name == QLatin1String("Fallback"))
                xml.skipCurrentElement(); // tab stops, and a second copy of a drawing's text
            else if (name == QLatin1String("tab"))
                text += QLatin1Char('\t');
            else if (name == QLatin1String("br") || name == QLatin1String("cr"))
                text += QLatin1Char('\n');
            else if (name == QLatin1String("noBreakHyphen"))
                text += QLatin1Char('-');
            else if (name == QLatin1String("tc"))
                ++cells;
        } else if (token == QXmlStreamReader::EndElement) {
            if (name == QLatin1String("p")) {
                text += cells ? QLatin1Char(' ') : QLatin1Char('\n');
            } else if (name == QLatin1String("tc")) {
                --cells;
                text += QLatin1Char('\t');
            } else if (name == QLatin1String("tr")) {
                text += QLatin1Char('\n');
            }
        }
    }
    if (xml.hasError()) {
        *error = tr("The Word document could not be read.");
        return {};
    }
    return text;
}

bool readImage(const QString &path, const QString &suffix, Attachment *attachment, QString *error)
{
    QImageReader reader(path);
    reader.setAutoTransform(true);
    const QSize size = reader.size();
    if (size.isValid()) {
        if (qint64(size.width()) * size.height() > AttachmentImport::kMaxImagePixels) {
            *error = counted("The image has more than %1 pixels and cannot be safely processed.",
                             AttachmentImport::kMaxImagePixels);
            return false;
        }
        const QSize limit(AttachmentImport::kMaxImageDimension, AttachmentImport::kMaxImageDimension);
        if (size.width() > limit.width() || size.height() > limit.height())
            reader.setScaledSize(size.scaled(limit, Qt::KeepAspectRatio).expandedTo(QSize(1, 1)));
    }
    QImage image = reader.read();
    if (image.isNull()) {
        *error = reader.error() == QImageReader::UnsupportedFormatError
            ? tr("This system can’t open .%1 images. Convert the image to PNG or JPEG first.").arg(suffix)
            : tr("The image could not be decoded.");
        return false;
    }
    if (image.width() > AttachmentImport::kMaxImageDimension || image.height() > AttachmentImport::kMaxImageDimension)
        image = image.scaled(AttachmentImport::kMaxImageDimension, AttachmentImport::kMaxImageDimension,
                             Qt::KeepAspectRatio, Qt::SmoothTransformation);
    if (image.colorSpace().isValid() && image.colorSpace() != QColorSpace(QColorSpace::SRgb))
        image.convertToColorSpace(QColorSpace::SRgb);
    const bool png = image.hasAlphaChannel() || suffix == QLatin1String("png") || suffix == QLatin1String("svg");
    QBuffer buffer(&attachment->imageData);
    buffer.open(QIODevice::WriteOnly);
    if (!image.save(&buffer, png ? "PNG" : "JPEG", png ? -1 : 90)) {
        *error = tr("The image could not be decoded.");
        return false;
    }
    if (attachment->imageData.size() > AttachmentImport::kMaxImageBytes) {
        *error = megabytes("The normalized image is larger than the %1 MB image limit.",
                           AttachmentImport::kMaxImageBytes);
        return false;
    }
    attachment->width = image.width();
    attachment->height = image.height();
    attachment->mediaType = png ? QStringLiteral("image/png") : QStringLiteral("image/jpeg");
    attachment->assetExtension = png ? QStringLiteral("png") : QStringLiteral("jpg");
    return true;
}

} // namespace

AttachmentImport AttachmentImport::read(const QString &path)
{
    AttachmentImport result;
    const QFileInfo info(path);
    const QString suffix = info.suffix().toLower();
    if (!info.isFile()) {
        result.error = tr("The selected item is not a file.");
        return result;
    }
    if (info.size() > kMaxBytes) {
        result.error = megabytes("The file is larger than the %1 MB attachment limit.", kMaxBytes);
        return result;
    }
    const auto format = formatOf(suffix, &result.error);
    if (!format)
        return result;

    Attachment attachment;
    attachment.filename = info.fileName();
    attachment.format = *format;
    attachment.sourceByteCount = info.size();
    if (*format == Attachment::Image) {
        if (readImage(path, suffix, &attachment, &result.error))
            result.attachment = attachment;
        return result;
    }

    QString text;
    if (*format == Attachment::PDF) {
        text = readPdf(path, &result.error);
    } else if (*format == Attachment::DOCX) {
        text = readDocx(path, &result.error);
    } else {
        const QByteArray data = contents(path, &result.error);
        if (result.error.isEmpty())
            text = decodeText(data, &result.error);
    }
    if (!result.error.isEmpty())
        return result;
    text.replace(QLatin1String("\r\n"), QLatin1String("\n")).replace(QLatin1Char('\r'), QLatin1Char('\n'));
    attachment.text = text.trimmed();
    if (attachment.text.isEmpty())
        result.error = *format == Attachment::PDF
            ? tr("The PDF contains no extractable text. Scanned PDFs are not supported yet.")
            : tr("The file contains no text.");
    else if (attachment.text.toUtf8().size() > kMaxBytes)
        result.error = megabytes("The extracted text is larger than the %1 MB attachment limit.", kMaxBytes);
    else
        result.attachment = attachment;
    return result;
}

bool AttachmentImport::accepts(const QString &path)
{
    QString error;
    const QFileInfo file(path);
    return file.isFile() && formatOf(file.suffix().toLower(), &error);
}

QString AttachmentImport::fileDialogFilter()
{
    return tr("Text, documents and images")
        + QStringLiteral(" (*.txt *.md *.markdown *.pdf *.docx *.") + kImageSuffixes.join(QStringLiteral(" *."))
        + QLatin1Char(')');
}

} // namespace ai
