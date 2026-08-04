#include "debugCodes.h"

PXR_NAMESPACE_OPEN_SCOPE

TF_REGISTRY_FUNCTION(TfDebug)
{
    TF_DEBUG_ENVIRONMENT_SYMBOL(
        HD_MIRAGE_RENDER,
        "hdMirage per-frame render pass tracing (viewport/camera/dimensions)");
}

PXR_NAMESPACE_CLOSE_SCOPE
