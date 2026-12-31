#pragma once

#include "Model.h"

namespace md {

QString serializeDocument(const Document &doc);
// Inline content as Markdown source. `inTable` escapes literal pipes and
// writes hard breaks as <br>, matching cell content serialization.
QString serializeInlines(const Inlines &inlines, bool inTable = false);

} // namespace md
