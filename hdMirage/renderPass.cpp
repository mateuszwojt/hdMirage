#include "camera.h"
#include "debugCodes.h"
#include "renderPass.h"
#include "renderBuffer.h"
#include "renderDelegate.h"
#include "renderer.h"

#include <pxr/imaging/hd/aov.h>
#include <pxr/imaging/hd/renderPassState.h>

PXR_NAMESPACE_OPEN_SCOPE

HdMirageRenderPass::HdMirageRenderPass(
    HdRenderIndex *index,
    const HdRprimCollection &collection,
    HdMirageRenderDelegate *renderDelegate,
    HdMirageRenderParam *renderParam,
    HdMirageRenderer *renderer)
    : HdRenderPass(index, collection), _renderer(renderer), _width(0), _height(0), _renderDelegate(renderDelegate), _renderParam(renderParam)
{
}

HdMirageRenderPass::~HdMirageRenderPass() {}

bool HdMirageRenderPass::IsConverged() const
{
    return _renderParam->IsConverged();
}

void HdMirageRenderPass::_Execute(HdRenderPassStateSharedPtr const &renderPassState,
                                  TfTokenVector const &renderTags)
{
    HD_TRACE_FUNCTION();
    HF_MALLOC_TAG_FUNCTION();

    // Downcast render pass state
    GfMatrix4d viewMatrix = renderPassState->GetWorldToViewMatrix();
    GfMatrix4d projMatrix = renderPassState->GetProjectionMatrix();

    // Extract viewport from the render pass state
    const GfVec4d &viewport = renderPassState->GetViewport();
    TF_DEBUG(HD_MIRAGE_RENDER).Msg("Raw viewport data: [%f, %f, %f, %f]\n",
            viewport[0], viewport[1], viewport[2], viewport[3]);

    // Find the color AOV binding by name (not just bindings[0] - a host may
    // bind AOVs in any order), plus any of the depth/normal/primId AOVs this
    // renderer can actually back with real data.
    HdRenderPassAovBinding const *colorAovBinding = nullptr;
    HdMirageRenderBuffer *depthBuffer = nullptr;
    HdMirageRenderBuffer *normalBuffer = nullptr;
    HdMirageRenderBuffer *primIdBuffer = nullptr;
    // Mirage v1.3.0 AOVs - see HdMirageAovTokens's doc comment (renderer.h)
    // for why these use a mirage:-namespaced name rather than an
    // HdAovTokens entry.
    HdMirageRenderBuffer *albedoBuffer = nullptr;
    HdMirageRenderBuffer *positionBuffer = nullptr;
    HdMirageRenderBuffer *uvBuffer = nullptr;
    for (HdRenderPassAovBinding const &binding : renderPassState->GetAovBindings())
    {
        auto *buffer = static_cast<HdMirageRenderBuffer *>(binding.renderBuffer);
        if (binding.aovName == HdAovTokens->color)
        {
            colorAovBinding = &binding;
        }
        else if (binding.aovName == HdAovTokens->cameraDepth)
        {
            depthBuffer = buffer;
        }
        else if (binding.aovName == HdAovTokens->normal)
        {
            normalBuffer = buffer;
        }
        else if (binding.aovName == HdAovTokens->primId)
        {
            primIdBuffer = buffer;
        }
        else if (binding.aovName == HdMirageAovTokens::albedo)
        {
            albedoBuffer = buffer;
        }
        else if (binding.aovName == HdMirageAovTokens::position)
        {
            positionBuffer = buffer;
        }
        else if (binding.aovName == HdMirageAovTokens::uv)
        {
            uvBuffer = buffer;
        }
    }

    if (!colorAovBinding)
    {
        TF_WARN("No color AOV binding available");
        return;
    }

    HdMirageRenderBuffer *colorBuffer =
        static_cast<HdMirageRenderBuffer *>(colorAovBinding->renderBuffer);

    if (!colorBuffer)
    {
        TF_WARN("No color buffer available for rendering");
        return;
    }

    // Update dimensions based on the color buffer instead of viewport
    // This is more reliable as the viewport might not be correctly set
    unsigned int newWidth = std::max(1u, static_cast<unsigned int>(colorBuffer->GetWidth()));
    unsigned int newHeight = std::max(1u, static_cast<unsigned int>(colorBuffer->GetHeight()));

    // Check if dimensions have changed
    bool dimensionsChanged = (_width != newWidth || _height != newHeight);
    _width = newWidth;
    _height = newHeight;

    TF_DEBUG(HD_MIRAGE_RENDER).Msg("Using dimensions from color buffer: %d x %d\n", _width, _height);

    // Get camera from the render pass state
    HdCamera const *camera = renderPassState->GetCamera();
    if (camera)
    {
        // Get the camera path
        SdfPath const &cameraId = camera->GetId();
        TF_DEBUG(HD_MIRAGE_RENDER).Msg("Using camera with ID: %s\n", cameraId.GetText());

        // Use the render index directly from the constructor parameter
        auto renderIndex = GetRenderIndex();
        auto mirageCamera = static_cast<HdMirageCamera *>(renderIndex->GetSprim(HdPrimTypeTokens->camera, cameraId));

        if (mirageCamera)
        {
            // Camera is handled in the Sync method of HdMirageCamera
            TF_DEBUG(HD_MIRAGE_RENDER).Msg("Found Mirage camera for ID: %s\n", cameraId.GetText());
        }
        else
        {
            TF_DEBUG(HD_MIRAGE_RENDER).Msg("No Mirage camera found for ID: %s\n", cameraId.GetText());
        }
    }
    else
    {
        TF_DEBUG(HD_MIRAGE_RENDER).Msg("No camera available in render pass state\n");
    }

    // Render to the buffer
    if (_renderer) {
        TF_DEBUG(HD_MIRAGE_RENDER).Msg("Rendering to buffer with dimensions: %d x %d\n",
                colorBuffer->GetWidth(), colorBuffer->GetHeight());
        _renderer->Render(colorBuffer, _renderParam,
                           HdMirageRenderer::AovRequest{depthBuffer, normalBuffer, primIdBuffer,
                                                          albedoBuffer, positionBuffer, uvBuffer});
    } else {
        TF_WARN("No renderer available for rendering");
    }

    // depth/normal/primId are now written with real data by
    // HdMirageRenderer::Render() above when bound. Any other AOV token
    // hdMirage doesn't understand still has no data source, though - Hydra's
    // HdxAovInputTask ANDs the color buffer's converged state with other
    // bound AOVs' (see aovInputTask.cpp's Execute()), so if such a buffer is
    // left at its default unconverged state, the frame never reports done
    // and hosts (usdview, usdrecord's FrameRecorder) spin calling Execute()
    // forever. Propagate the same converged state to every other bound AOV
    // (color's own buffer is skipped since it already got a real, possibly
    // different, converged state from Render() above) so the frame can
    // settle once color is done.
    bool converged = _renderParam->IsConverged();
    for (HdRenderPassAovBinding const &binding : renderPassState->GetAovBindings())
    {
        if (binding.renderBuffer == colorAovBinding->renderBuffer)
        {
            continue;
        }
        if (auto *buffer = static_cast<HdMirageRenderBuffer *>(binding.renderBuffer))
        {
            buffer->SetConverged(converged);
        }
    }
}

PXR_NAMESPACE_CLOSE_SCOPE