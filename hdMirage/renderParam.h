#pragma once

#include <pxr/imaging/hd/renderDelegate.h>
#include <pxr/pxr.h>

#include <cstdint>

#include <mirage/core/Scene.h>

PXR_NAMESPACE_OPEN_SCOPE

class HdMirageRenderDelegate;

/// \class HdMirageRenderParam
///
/// Object created by the render delegate to transport top-level scene state
/// to each prim during Sync().
class HdMirageRenderParam final : public HdRenderParam
{
public:
    HdMirageRenderParam(
        HdMirageRenderDelegate *renderDelegate,
        std::shared_ptr<Mirage::Scene> scene);

    virtual ~HdMirageRenderParam();

    /// Accessor for the top-level scene.
    Mirage::Scene &AcquireSceneForEdit();

    /// Get the render delegate
    HdMirageRenderDelegate *GetRenderDelegate() const;

    /// Set the converged state
    void SetConverged(bool converged = true);

    /// Check if rendering has converged
    bool IsConverged() const;

    /// Call whenever a prim Sync() structurally changes the scene (added or
    /// updated geometry/topology - not camera moves or render-setting
    /// changes). HdMirageRenderer uses the version counter this bumps to
    /// decide when it must recreate its active Mirage::Renderer backend,
    /// since Mirage::VulkanRenderer uploads scene geometry exactly once per
    /// instance and has no dirty-tracking/re-upload mechanism of its own.
    void MarkSceneStructurallyDirty();

    /// Current scene version, bumped by MarkSceneStructurallyDirty().
    uint64_t GetSceneVersion() const;

private:
    HdMirageRenderDelegate *_renderDelegate;

    std::shared_ptr<Mirage::Scene> _scene;

    /// True when the render buffers are fully in sync with the scene.
    std::atomic<bool> _converged{false};

    std::atomic<uint64_t> _sceneVersion{0};
};

PXR_NAMESPACE_CLOSE_SCOPE