#pragma once

#include "renderer.h"
#include "renderParam.h"

#include <pxr/imaging/hd/renderPass.h>

PXR_NAMESPACE_OPEN_SCOPE

class HdMirageCamera;
class HdMirageRenderDelegate;
class HdMirageRenderer;

/// \class HdMirageRenderPass
///
/// Represents a single iteration of a render.
class HdMirageRenderPass final : public HdRenderPass
{
public:
    HdMirageRenderPass(
        HdRenderIndex* index, 
        const HdRprimCollection& collection, 
        HdMirageRenderDelegate *renderDelegate,
        HdMirageRenderParam *renderParam,
        HdMirageRenderer* renderer);

    virtual ~HdMirageRenderPass();

protected:
    /// Draw the scene with the bound renderpass state.
    ///
    /// \param renderPassState Input parameters (including viewer parameters)
    /// for this renderpass. \param renderTags Which rendertags should be drawn
    /// this pass.
    virtual void _Execute(HdRenderPassStateSharedPtr const& renderPassState,
                          TfTokenVector const& renderTags) override;

    /// Determine whether the sample buffer has enough samples, to be considered
    /// final.
    virtual bool IsConverged() const override;

private:
    // The width of the viewport we're rendering into.
	unsigned int _width;
	// The height of the viewport we're rendering into.
	unsigned int _height;

    // Handle to the global renderer
    HdMirageRenderer* _renderer;

    // A handle to the render delegate.
	HdMirageRenderDelegate* _renderDelegate;

	// A handle to the render param.
	HdMirageRenderParam* _renderParam;

    // Is converged?
    bool _converged = false;

    /* The camera data we're rendering with. Exported to a separate object than
	   all the cameras in the scene. */
	// HdMirageCameraData m_render_camera;
};

PXR_NAMESPACE_CLOSE_SCOPE