#pragma once

#include "renderBuffer.h"

#include <pxr/base/gf/vec2f.h>
#include <pxr/pxr.h>

#include <cstdint>

#include <mirage/core/Scene.h>
#include <mirage/core/Renderer.h>
#include <mirage/core/VulkanRenderer.h>
#include <mirage/camera/Camera.h>

PXR_NAMESPACE_OPEN_SCOPE

// Forward declarations.
class HdMirageRenderBuffer;
class HdMirageRenderParam;

// Which render buffers a given HdMirageRenderer::Render() call should
// populate, in addition to the always-rendered color buffer. A null field
// means that AOV isn't bound this frame, so it's skipped. Declared at
// namespace scope (not nested in HdMirageRenderer) so its default member
// initializers are available where Render()'s default argument needs them -
// a default argument evaluated during a class's own definition can't use a
// nested type's default member initializers, since those aren't considered
// complete until the enclosing class finishes parsing.
struct HdMirageAovRequest
{
    HdMirageRenderBuffer *depth = nullptr;
    HdMirageRenderBuffer *normal = nullptr;
    HdMirageRenderBuffer *primId = nullptr;
};

class HdMirageRenderer final
{
public:
    /// Renderer constructor.
    HdMirageRenderer();

    /// Renderer destructor.
    ~HdMirageRenderer();

    // Set the scene for rendering
    void SetScene(std::shared_ptr<Mirage::Scene> scene);

    // Set the camera for rendering
    void SetCamera(std::shared_ptr<Mirage::Camera> camera);

    // Which Mirage::Renderer backend to use (Mirage::eGpu tries
    // CreateVulkanRenderer first, falling back to CreateCpuRenderer if
    // unavailable; any other value goes straight to CreateCpuRenderer). Takes
    // effect on the next dispatch that needs a (re)created backend - see
    // Render()'s needsRecreate logic.
    void SetBackend(Mirage::RenderType backend);

    // Target accumulated-sample count before a render buffer is reported as
    // converged. Mirage::Options::maxSamples is not consulted by either
    // renderer backend itself - HdMirageRenderer is the sole authority for
    // deciding how many times to call Render() and when to report converged.
    void SetMaxSamples(int maxSamples);

    // Remaining Mirage::Options knobs exposed as Hydra render settings - see
    // renderDelegate.cpp's CommitResources(). Trivial setters, mirroring
    // SetBackend/SetMaxSamples; consumed in Render() when building Options.
    void SetMaxDepth(int maxDepth);
    void SetExposure(float exposure);
    void SetClamp(float clamp);
    void SetLimit(float limit);
    void SetEnableDOF(bool enableDOF);
    void SetFilter(Mirage::FilterType type, float width, float falloff);

    using AovRequest = HdMirageAovRequest;

    // Render to a specific buffer. renderParam receives the per-dispatch
    // convergence result (see HdMirageRenderParam::SetConverged) and is
    // queried for the current scene version to decide whether the active
    // backend needs to be recreated (see Mirage::VulkanRenderer::UploadScene,
    // which uploads a scene exactly once per instance).
    void Render(HdMirageRenderBuffer *renderBuffer, HdMirageRenderParam *renderParam, const AovRequest &aovs = AovRequest());

private:
    Mirage::Renderer *_CreateBackend(Mirage::RenderType requested);

    // Dimensions of the render target
    unsigned int _width;
    unsigned int _height;

    // Dimensions of the pixel buffer (to detect when reallocation is needed)
    unsigned int _pixelsWidth;
    unsigned int _pixelsHeight;

    std::shared_ptr<Mirage::Scene> _scene;
    std::shared_ptr<Mirage::Camera> _camera;
    Mirage::Renderer *_renderer;
    Mirage::Color *_pixels;

    // Scratch buffer holding the resolved (averaged) color for the CPU
    // backend's additive accumulation model - see Render()'s per-backend
    // handling. Unused for the GPU backend, whose _pixels already holds a
    // resolved running average after every call.
    Mirage::Color *_resolvedPixels;

    // First-hit AOV scratch buffers, allocated/freed alongside _pixels/
    // _resolvedPixels. Single-valued snapshots (not progressively
    // accumulated) - see Render()'s _aovsWrittenThisWindow bookkeeping.
    Mirage::Color *_aovDepth = nullptr;
    Mirage::Color *_aovNormal = nullptr;
    Mirage::Color *_aovPrimId = nullptr;
    bool _aovsWrittenThisWindow = false;

    Mirage::RenderType _requestedBackend = Mirage::eGpu;
    Mirage::RenderType _activeBackend = Mirage::eCpu;
    int _maxSamples = 32;
    int _accumulatedSamples = 0;
    uint64_t _uploadedSceneVersion = UINT64_MAX;

    // Remaining Options fields exposed as render settings - see
    // renderDelegate.cpp's CommitResources(). Defaults match today's
    // hardcoded values in Render() so behavior is unchanged until a user
    // touches a setting.
    int _maxDepthSetting = 5;
    float _exposure = 1.0f;
    float _clamp = 10.0f;
    float _limit = 1000.0f;
    bool _enableDOF = false;
    Mirage::FilterType _filterType = Mirage::eFilterBox;
    float _filterWidth = 1.0f;
    float _filterFalloff = 2.0f;

    // Camera state as of the last Render() call, used to detect camera
    // motion between calls - see Render()'s cameraChanged check. Mirage::Vec3
    // / Mirage::Quat have no operator==, so fields are compared individually.
    bool _havePrevCamera = false;
    Mirage::Vec3 _prevCameraPosition;
    Mirage::Quat _prevCameraRotation;
    float _prevCameraFov = 0.0f;
    float _prevCameraAperture = 0.0f;
    float _prevCameraFocalPoint = 0.0f;
};

PXR_NAMESPACE_CLOSE_SCOPE