#pragma once

#include "Session.h"

namespace ai {

// Reads a file into text or a normalized image a model can take.
struct AttachmentImport
{
    static constexpr int kMaxPerMessage = 10;
    static constexpr qint64 kMaxBytes = 25 * 1024 * 1024;
    static constexpr qint64 kMaxImageBytes = 5 * 1024 * 1024;
    static constexpr int kMaxImageDimension = 2'048;
    static constexpr qint64 kMaxImagePixels = 64'000'000;
    static constexpr int kMaxPdfPages = 2'000;
    static constexpr int kMaxDocxEntries = 10'000;

    std::optional<Attachment> attachment;
    QString error;

    // Blocks, for seconds with a long PDF; safe to call on any thread.
    static AttachmentImport read(const QString &path);
    static bool accepts(const QString &path);
    static QString fileDialogFilter();
};

} // namespace ai
