#pragma once

#include "renderBuffer.h"

#include <pxr/base/gf/vec2f.h>
#include <pxr/base/tf/token.h>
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

// Mirage v1.3.0 AOV names with no HdAovTokens equivalent - core Hydra has no
// "albedo"/world-space-"P"/"uv" entries in HD_AOV_TOKENS (pxr/imaging/hd/
// tokens.h), and its own convention for renderer-specific AOVs is a
// colon-namespaced prefix (lpe:, primvars:, shader:) rather than a bare
// name, to avoid colliding with another delegate's differently-defined AOV
// of the same short name. `position` in particular is deliberately not
// bound to HdAovTokens->Peye - Mirage's "P" named AOV
// (mirage/core/Renderer.h's NamedAov) is a world-space hit position, not
// Hydra's eye-space convention. Shared (rather than a TF_DEFINE_PRIVATE_
// TOKENS block per translation unit) since both renderPass.cpp (AOV binding
// lookup) and renderDelegate.cpp (GetDefaultAovDescriptor) need the exact
// same string values - defined once in renderer.cpp.
namespace HdMirageAovTokens
{
    extern const TfToken albedo;
    extern const TfToken position;
    extern const TfToken uv;
}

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
    // Mirage v1.3.0 additions - see HdMirageRenderer::Render()'s aovMask/
    // named-AOV wiring.
    HdMirageRenderBuffer *albedo = nullptr;
    // Tier B / named AOVs (Mirage::NamedAov "P"/"uv" - CPU backend only).
    HdMirageRenderBuffer *position = nullptr;
    HdMirageRenderBuffer *uv = nullptr;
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

    // Mirage v1.3.0 Options::accumulateAovs - see Render()'s wantAovsThisCall/
    // primId-exclusion gating for how this interacts with the existing
    // "first-hit snapshot, only recomputed once per accumulation window"
    // AOV convention.
    void SetAccumulateAovs(bool accumulateAovs);

    // Mirage v1.3.0 NonLocalMeansFilter post-process denoise
    // (mirage/filter/NLM.h) - not applied by Mirage::Renderer::Render()
    // itself, so HdMirageRenderer::Render() calls it directly once
    // _accumulatedSamples reaches _maxSamples. radius/falloff mirror
    // NonLocalMeansFilter's own parameter names, not Options::nlmWidth/
    // nlmFalloff's - deliberately separate from SetFilter's width/falloff,
    // which configure the unrelated pixel-reconstruction filter.
    void SetDenoise(bool enableDenoise, float radius, float falloff);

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
    // accumulated) by default - see Render()'s _aovsWrittenThisWindow
    // bookkeeping and _accumulateAovs below (Mirage v1.3.0).
    Mirage::Color *_aovDepth = nullptr;
    Mirage::Color *_aovNormal = nullptr;
    Mirage::Color *_aovPrimId = nullptr;
    Mirage::Color *_aovAlbedo = nullptr;
    // Tier B / named AOVs (Mirage v1.3.0, mirage/core/Renderer.h's
    // Mirage::NamedAov) - CPU backend only, always first-hit-only (Mirage's
    // accumulateAovs flag covers only the fixed AovType bitmask fields, not
    // the `named` vector).
    Mirage::Color *_aovPosition = nullptr;
    Mirage::Color *_aovUv = nullptr;
    bool _aovsWrittenThisWindow = false;

    // Mirage v1.3.0 Options::accumulateAovs - see SetAccumulateAovs's doc
    // comment.
    bool _accumulateAovs = false;
    // One-time warning guard - Mirage's GPU/Vulkan backend silently ignores
    // accumulateAovs (its AOV buffers are overwritten-not-accumulated by
    // construction), so a user enabling this setting while on the GPU
    // backend gets no error, just no effect. Mirrors _CreateBackend()'s own
    // one-time Vulkan-unavailable-fallback warning.
    bool _warnedAccumulateAovsGpu = false;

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

    // Mirage v1.3.0 denoise (mirage/filter/NLM.h) - see SetDenoise's doc
    // comment. Defaults match tools/scene_renderer/SceneRenderer.cpp's own
    // --denoise defaults.
    bool _enableDenoise = false;
    float _denoiseRadius = 3.0f;
    float _denoiseFalloff = 10.0f;
    // Denoised output scratch buffer, allocated/freed alongside _pixels/
    // _resolvedPixels. Only written once per render (on convergence, not
    // every progressive-refine call - see Render()'s denoise call site).
    Mirage::Color *_denoisedPixels = nullptr;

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