#pragma once

#include "AppPreferences.h"
#include "markdown/Model.h"

#include <QByteArray>
#include <QPageSize>
#include <QString>

class DocumentImages;
class QPagedPaintDevice;

// Export and printing, the port of macOS ExportManager. Every format is
// produced from the document model, so it carries what Save would write.
// Without `images`, or where one isn't available, its description stands in.
namespace Export {

enum class Format { Word, PlainText, Pdf };

QString suffix(Format format);

// Readable text without Markdown syntax (macOS PlainTextExporter rules).
QString plainText(const md::Document &doc);

// A .docx package.
QByteArray word(const md::Document &doc,
                const DocumentPreferences &preferences = DocumentPreferences::defaults(),
                DocumentImages *images = nullptr);

QPageSize pageSize(const DocumentPreferences &preferences);

// Lays the document out on pages of the device's paper size and paints them.
// The device's origin must be the paper corner (no device margins).
// Returns false when painting fails.
bool paintPages(const md::Document &doc, QPagedPaintDevice &device,
                const DocumentPreferences &preferences = DocumentPreferences::defaults(),
                DocumentImages *images = nullptr);

bool write(const md::Document &doc, Format format, const QString &path, QString *error,
           const DocumentPreferences &preferences = DocumentPreferences::defaults(),
           DocumentImages *images = nullptr);

} // namespace Export
