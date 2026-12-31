#include "Surfaces.h"

#include "DocumentLayout.h"

namespace md {

QList<SurfaceRun> computeSurfaces(const QTextDocument &doc)
{
    const DocumentLayout *layout = DocumentLayout::of(&doc);
    return layout ? layout->surfaces() : QList<SurfaceRun>();
}

} // namespace md
