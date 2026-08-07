#include "debugCodes.h"
#include "renderBuffer.h"
#include "renderer.h"
#include "renderParam.h"

#include <pxr/base/gf/vec2f.h>
#include "mirage/filter/NLM.h"
#include "mirage/utils/Util.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

PXR_NAMESPACE_OPEN_SCOPE

namespace HdMirageAovTokens
{
    const TfToken albedo("mirage:albedo");
    const TfToken position("mirage:P");
    const TfToken uv("mirage:uv");
}

HdMirageRenderer::HdMirageRenderer()
    : _width(512), _height(512), _pixelsWidth(0), _pixelsHeight(0),
      _scene(nullptr), _camera(nullptr), _renderer(nullptr),
      _pixels(nullptr), _resolvedPixels(nullptr)
{
}

HdMirageRenderer::~HdMirageRenderer()
{
    delete _renderer;
    delete[] _pixels;
    delete[] _resolvedPixels;
    delete[] _aovDepth;
    delete[] _aovNormal;
    delete[] _aovPrimId;
    delete[] _aovAlbedo;
    delete[] _aovPosition;
    delete[] _aovUv;
    delete[] _denoisedPixels;
}

void HdMirageRenderer::SetScene(std::shared_ptr<Mirage::Scene> scene)
{
    _scene = scene;
}

void HdMirageRenderer::SetCamera(std::shared_ptr<Mirage::Camera> camera)
{
    _camera = camera;
}

void HdMirageRenderer::SetBackend(Mirage::RenderType backend)
{
    _requestedBackend = backend;
}

void HdMirageRenderer::SetMaxSamples(int maxSamples)
{
    _maxSamples = maxSamples;
}

void HdMirageRenderer::SetMaxDepth(int maxDepth)
{
    _maxDepthSetting = maxDepth;
}

void HdMirageRenderer::SetExposure(float exposure)
{
    _exposure = exposure;
}

void HdMirageRenderer::SetClamp(float clamp)
{
    _clamp = clamp;
}

void HdMirageRenderer::SetLimit(float limit)
{
    _limit = limit;
}

void HdMirageRenderer::SetEnableDOF(bool enableDOF)
{
    _enableDOF = enableDOF;
}

void HdMirageRenderer::SetFilter(Mirage::FilterType type, float width, float falloff)
{
    _filterType = type;
    _filterWidth = width;
    _filterFalloff = falloff;
}

void HdMirageRenderer::SetAccumulateAovs(bool accumulateAovs)
{
    _accumulateAovs = accumulateAovs;
}

void HdMirageRenderer::SetDenoise(bool enableDenoise, float radius, float falloff)
{
    _enableDenoise = enableDenoise;
    _denoiseRadius = radius;
    _denoiseFalloff = falloff;
}

Mirage::Renderer *HdMirageRenderer::_CreateBackend(Mirage::RenderType requested)
{
    if (requested == Mirage::eGpu)
    {
        Mirage::Renderer *vk = Mirage::CreateVulkanRenderer(_scene.get());
        auto *vkTyped = static_cast<Mirage::VulkanRenderer *>(vk);
        if (vkTyped->IsAvailable())
        {
            return vk;
        }

        TF_WARN(
            "hdMirage: the Vulkan backend is unavailable (device creation "
            "failed, or the Slang runtime/shader modules could not be "
            "resolved). This normally means the Mirage install prefix this "
            "plugin was built against is missing or was moved - see "
            "hdMirage's README for the install-prefix requirements. Falling "
            "back to the CPU backend.");
        delete vk;
    }
    return Mirage::CreateCpuRenderer(_scene.get());
}

void HdMirageRenderer::Render(HdMirageRenderBuffer *renderBuffer, HdMirageRenderParam *renderParam, const AovRequest &aovs)
{
    if (!renderBuffer)
    {
        TF_WARN("hdMirage: no render buffer provided for rendering");
        return;
    }

    _width = renderBuffer->GetWidth();
    _height = renderBuffer->GetHeight();
    if (_width == 0 || _height == 0)
    {
        return;
    }

    if (!_scene)
    {
        TF_WARN("hdMirage: no scene set for rendering");
        return;
    }

    // Mirage::VulkanRenderer uploads scene geometry exactly once per
    // instance and never re-uploads (Mirage::Scene has no dirty-tracking
    // mechanism of its own) - the only way to get new/changed geometry onto
    // the GPU is to construct a new VulkanRenderer. Recreate the active
    // backend whenever the scene has structurally changed, the requested
    // backend differs from the active one, or the output dimensions changed.
    // This also resets progressive accumulation, which is the correct
    // behavior in all three cases.
    uint64_t currentSceneVersion = renderParam->GetSceneVersion();
    bool sceneChanged = (currentSceneVersion != _uploadedSceneVersion);
    bool backendChanged = (_activeBackend != _requestedBackend);
    bool dimensionsChanged = (_pixelsWidth != _width || _pixelsHeight != _height);
    bool needsRecreate = !_renderer || sceneChanged || backendChanged || dimensionsChanged;

    if (needsRecreate)
    {
        delete _renderer;
        _renderer = nullptr;

        // Only a structural scene change (or the very first frame) needs a
        // full Scene::Build()/mesh-BVH rebuild - not a pure backend or
        // dimension change on an otherwise-unchanged scene.
        //
        // A scene made up entirely of UsdGeomPointInstancer content (no
        // un-instanced geometry of its own) has nothing in `primitives` yet
        // at this point - every instance lives in `instancers` until
        // Scene::Build()'s ExpandInstancers() flattens it. Gating on
        // `primitives` alone skipped Build() (and therefore the expansion)
        // for exactly that scene shape, so nothing but each prototype's own
        // stray local-space copy (mesh.cpp's isPrototype guard - see its
        // Sync()) ever rendered. `instancers` must be checked too so a
        // pending PointInstancer sync isn't silently dropped forever.
        if (sceneChanged && (!_scene->primitives.empty() || !_scene->instancers.empty()))
        {
            _scene->Build();

            for (auto &mesh : _scene->meshes)
            {
                if (!mesh->vertices.empty() && !mesh->indices.empty())
                {
                    mesh->rebuildBVH();
                }
            }

            // Refresh each mesh primitive's geometry view now that BVHs have
            // been (re)built - GeometryFromMesh's raw pointers must point at
            // the current, post-rebuild mesh state.
            for (auto &primitive : _scene->primitives)
            {
                if (primitive.type != Mirage::eMesh)
                {
                    continue;
                }
                for (auto &mesh : _scene->meshes)
                {
                    if (!mesh->vertices.empty() && primitive.mesh.positions == mesh->vertices.data())
                    {
                        primitive.mesh = Mirage::GeometryFromMesh(mesh.get());
                        break;
                    }
                }
            }
        }

        _activeBackend = _requestedBackend;
        _renderer = _CreateBackend(_activeBackend);
        _renderer->Init(_width, _height);
        _uploadedSceneVersion = currentSceneVersion;
        _accumulatedSamples = 0;
        _aovsWrittenThisWindow = false;
    }

    if (dimensionsChanged)
    {
        delete[] _pixels;
        delete[] _resolvedPixels;
        delete[] _aovDepth;
        delete[] _aovNormal;
        delete[] _aovPrimId;
        delete[] _aovAlbedo;
        delete[] _aovPosition;
        delete[] _aovUv;
        delete[] _denoisedPixels;
        _pixels = new Mirage::Color[_width * _height];
        _resolvedPixels = new Mirage::Color[_width * _height];
        _aovDepth = new Mirage::Color[_width * _height];
        _aovNormal = new Mirage::Color[_width * _height];
        _aovPrimId = new Mirage::Color[_width * _height];
        _aovAlbedo = new Mirage::Color[_width * _height];
        _aovPosition = new Mirage::Color[_width * _height];
        _aovUv = new Mirage::Color[_width * _height];
        _denoisedPixels = new Mirage::Color[_width * _height];
        _pixelsWidth = _width;
        _pixelsHeight = _height;
    }

    if (!_camera)
    {
        // Fallback so Render() never dereferences a null camera before
        // Hydra has synced one.
        _camera = std::make_shared<Mirage::Camera>();
        _camera->position = Mirage::Vec3(0.0f, 0.0f, 5.0f);
        _camera->rotation = Mirage::Quat();
        _camera->fov = 60.0f * (M_PI / 180.0f);
    }
    if (!_enableDOF)
    {
        // Only force-zero DOF when it's disabled - when enabled, leave
        // whatever camera.cpp's HdMirageCameraData already computed from the
        // USD camera's fStop/focusDistance.
        _camera->aperture = 0.0f;
        _camera->focalPoint = 10.0f;
    }
    _camera->shutterStart = 0.0f;
    _camera->shutterEnd = 1.0f;

    // Progressive accumulation (both the CPU backend's additive _pixels sum
    // and the GPU backend's persistent accumulation buffer) blends samples
    // across Render() calls under the assumption that every sample was
    // traced from the same camera. If the camera moved since the last call,
    // blending in old samples mixes pixels traced from different eye
    // positions, which reads as ghosting/blur that never clears - see the
    // usdview repro of this bug. Detect that and start a fresh accumulation
    // window, mirroring what needsRecreate already does for scene/backend/
    // dimension changes.
    // EffectiveFov()/EffectiveApertureDiameter() (Mirage v1.2.0) resolve to
    // the legacy fov/aperture fields whenever the physical camera params
    // (focalLength/sensorHeight/fStop) are unset, so comparing against these
    // instead of the raw legacy fields is a strict superset of the previous
    // check - it now also catches a live edit to only the physical fields
    // (e.g. fStop alone, DOF-only tweak in a DCC) that never touches fov/
    // aperture directly, which would otherwise silently fail to reset
    // accumulation and blend stale samples traced under the old DOF/FOV.
    bool cameraChanged = !_havePrevCamera ||
        _prevCameraPosition.x != _camera->position.x ||
        _prevCameraPosition.y != _camera->position.y ||
        _prevCameraPosition.z != _camera->position.z ||
        _prevCameraRotation.x != _camera->rotation.x ||
        _prevCameraRotation.y != _camera->rotation.y ||
        _prevCameraRotation.z != _camera->rotation.z ||
        _prevCameraRotation.w != _camera->rotation.w ||
        _prevCameraFov != _camera->EffectiveFov() ||
        _prevCameraAperture != _camera->EffectiveApertureDiameter() ||
        _prevCameraFocalPoint != _camera->focalPoint;

    if (cameraChanged)
    {
        _prevCameraPosition = _camera->position;
        _prevCameraRotation = _camera->rotation;
        _prevCameraFov = _camera->EffectiveFov();
        _prevCameraAperture = _camera->EffectiveApertureDiameter();
        _prevCameraFocalPoint = _camera->focalPoint;
        _havePrevCamera = true;

        if (!needsRecreate)
        {
            // needsRecreate already built a brand-new backend (and zeroed
            // _accumulatedSamples) below - only reset here for the common
            // case of an otherwise-unchanged renderer whose camera moved.
            _accumulatedSamples = 0;
            _aovsWrittenThisWindow = false;
            _renderer->ResetAccumulation();
        }
    }

    if (_accumulatedSamples == 0 && _activeBackend != Mirage::eGpu)
    {
        // CPU backend accumulates additively (output[i] += ...) into _pixels
        // across calls - zero it at the start of a fresh accumulation
        // window. The GPU backend resolves its own persistent accumulation
        // buffer into _pixels wholesale on every call, so it needs no reset.
        for (unsigned int i = 0; i < _width * _height; ++i)
        {
            _pixels[i] = Mirage::Color(0.0f, 0.0f, 0.0f, 0.0f);
        }
    }

    Mirage::Options renderOptions{};
    renderOptions.width = _width;
    renderOptions.height = _height;
    renderOptions.maxDepth = _maxDepthSetting;
    renderOptions.filter = Mirage::Filter(_filterType, _filterWidth, _filterFalloff);
    renderOptions.mode = Mirage::ePathTrace;
    renderOptions.enableDOF = _enableDOF;
    // Compose the artist-facing mirage:exposure render setting with the
    // physical camera's shutterSpeed/iso/fStop-derived exposure (Mirage
    // v1.2.0). ComputeExposureMultiplier() is a no-op 1.0 whenever those
    // physical fields are unset (see cameraData.h's SetPhysicalCameraParams
    // doc comment on why shutterSpeed/iso are deliberately never wired up
    // from hdMirage today) - so in practice this composes with 1.0 and
    // behaves exactly as before, until/unless something else in this
    // process sets those fields directly.
    renderOptions.exposure = _exposure * _camera->ComputeExposureMultiplier();
    renderOptions.limit = _limit;
    // The one Options field the renderer actually consults today (firefly
    // clamp on each path-traced sample, see Renderer.cpp's AddSample) -
    // leaving this at its value-initialized 0 clamps every sample to zero
    // length, silently producing an all-black CPU render.
    renderOptions.clamp = _clamp;

    // Mirage v1.3.0 Options::accumulateAovs has no effect on the GPU/Vulkan
    // backend (its AOV buffers are already overwritten-not-accumulated by
    // construction) - warn once so a user enabling mirage:accumulateAovs on
    // the GPU backend isn't left silently getting first-hit snapshots
    // instead of the running mean they asked for.
    if (_accumulateAovs && _activeBackend == Mirage::eGpu && !_warnedAccumulateAovsGpu)
    {
        TF_WARN(
            "hdMirage: mirage:accumulateAovs has no effect on the GPU backend "
            "(Mirage v1.3.0 only implements AOV accumulation in the CPU "
            "backend) - AOV buffers will remain first-hit snapshots. Switch "
            "mirage:renderBackend to \"cpu\" to accumulate AOVs.");
        _warnedAccumulateAovsGpu = true;
    }

    // Whether denoise (Mirage v1.3.0) will actually run this call - only on
    // the call that reaches convergence, see the denoise call site below.
    // Computed early (rather than alongside `converged` further down) since
    // it needs to force-include the albedo/normal guide-buffer AOVs into
    // this call's aovMask even if the host hasn't bound those Hd AOV
    // buffers itself.
    bool denoiseWillRunThisCall = _enableDenoise && (_accumulatedSamples + 1 >= _maxSamples);

    // depth/normal/primId/albedo are single-valued per-pixel snapshots, not
    // noisy Monte Carlo estimates like color - by default only request (and,
    // on the GPU backend, only pay the readback cost for) them on the first
    // call of a fresh accumulation window, not on every progressive-
    // refinement call. mirage:accumulateAovs (Mirage v1.3.0) inverts that for
    // depth/normal/albedo - it wants a running mean recomputed every call,
    // same as color - but primId is deliberately excluded from that even
    // when the setting is on (Mirage's own docs note primId is categorical
    // data that shouldn't be averaged), so it keeps the original "first call
    // of the window only" gating unconditionally.
    bool aovsBound = (aovs.depth || aovs.normal || aovs.primId || aovs.albedo ||
                       aovs.position || aovs.uv);
    bool wantAovsThisCall = (aovsBound || denoiseWillRunThisCall) &&
        (_accumulateAovs || !_aovsWrittenThisWindow);
    if (wantAovsThisCall)
    {
        renderOptions.aovMask = Mirage::kAovDepth | Mirage::kAovNormal | Mirage::kAovAlbedo;
        if (!_accumulateAovs || !_aovsWrittenThisWindow)
        {
            renderOptions.aovMask |= Mirage::kAovPrimId;
        }
    }
    // Denoise's albedo/normal guide buffers must be populated on the exact
    // call that will run NonLocalMeansFilter, regardless of whether the
    // above accumulation-window gating would otherwise have skipped it.
    if (denoiseWillRunThisCall)
    {
        renderOptions.aovMask |= Mirage::kAovAlbedo | Mirage::kAovNormal;
    }

    Mirage::AovBuffers aovBuffers;
    aovBuffers.depth = _aovDepth;
    aovBuffers.normal = _aovNormal;
    aovBuffers.primId = _aovPrimId;
    aovBuffers.albedo = _aovAlbedo;

    // Tier B / named AOVs (Mirage v1.3.0, CPU backend only) - follow the
    // same "first-hit snapshot, gated by wantAovsThisCall" convention as the
    // fixed AovType set above; never affected by accumulateAovs (Mirage's
    // flag only covers the AovType bitmask fields, not `named`). Only an
    // entry actually bound by the host is requested, avoiding wasted work
    // computing an AOV nothing will read.
    std::vector<Mirage::NamedAov> namedAovs;
    if (wantAovsThisCall)
    {
        if (aovs.position)
        {
            namedAovs.push_back(Mirage::NamedAov{"P", _aovPosition});
        }
        if (aovs.uv)
        {
            namedAovs.push_back(Mirage::NamedAov{"uv", _aovUv});
        }
    }
    aovBuffers.named = namedAovs;

    renderOptions.accumulateAovs = _accumulateAovs;

    _renderer->Render(*_camera, renderOptions, _pixels, &aovBuffers);
    ++_accumulatedSamples;

    // Hoisted above the write-out loops (was previously computed just
    // before SetConverged) - the Mirage v1.3.0 denoise call site below needs
    // to know whether this is the converged call before deciding whether to
    // run NonLocalMeansFilter. Depends only on _accumulatedSamples/
    // _maxSamples, not on anything the write-out loops below produce, so
    // hoisting is safe.
    bool converged = (_accumulatedSamples >= _maxSamples);

    Mirage::Color *resolved = _pixels;
    if (_activeBackend != Mirage::eGpu)
    {
        // Resolve the CPU backend's raw running sum into a separate scratch
        // buffer for the AOV write, leaving _pixels itself as the
        // accumulator for the next call.
        for (unsigned int i = 0; i < _width * _height; ++i)
        {
            float weight = _pixels[i].w > 0.0f ? _pixels[i].w : 1.0f;
            _resolvedPixels[i].x = _pixels[i].x / weight;
            _resolvedPixels[i].y = _pixels[i].y / weight;
            _resolvedPixels[i].z = _pixels[i].z / weight;
            _resolvedPixels[i].w = _pixels[i].w;
        }
        resolved = _resolvedPixels;
    }
    // Else: the GPU backend already resolved a full running average into
    // _pixels this call - use it directly.

    // Mirage v1.3.0 NonLocalMeansFilter denoise (mirage/filter/NLM.h) - not
    // applied by Mirage::Renderer::Render() itself (a caller-side
    // post-process, see SetDenoise's doc comment), and deliberately run only
    // once, on the call that reaches convergence - denoising a still-noisy
    // intermediate frame and re-denoising a slightly-less-noisy one every
    // subsequent call would be wasted O(width*height*radius^2) work for a
    // result that's about to be replaced anyway, and matches
    // tools/scene_renderer/SceneRenderer.cpp's own batch precedent (denoise
    // runs once, after the render loop, not per-sample). guideAlbedo/
    // guideNormal are populated by the denoiseWillRunThisCall forcing above.
    Mirage::Color *colorSource = resolved;
    if (_enableDenoise && converged)
    {
        int radius = std::max(1, static_cast<int>(std::lround(_denoiseRadius)));
        Mirage::NonLocalMeansFilter(resolved, _denoisedPixels, _width, _height,
                                     _denoiseFalloff, radius, _aovAlbedo, _aovNormal);
        colorSource = _denoisedPixels;
    }

    uint8_t *bufferData = static_cast<uint8_t *>(renderBuffer->Map());
    if (!bufferData)
    {
        TF_WARN("hdMirage: failed to map render buffer for writing");
        return;
    }

    // Mirage::CameraSampler's raster space has row 0 at the top of the image
    // (screen Y = +1 there - see rasterToScreen in mirage/utils/Util.h), but
    // Hd render buffers follow the same bottom-to-top row convention as the
    // camera's NDC space (row 0 = bottom - compare hdEmbree's renderer.cpp,
    // where increasing y maps to increasing NDC Y). Copying rows straight
    // across writes Mirage's top row into the buffer's bottom row and vice
    // versa, flipping the image vertically. Flip the destination row here so
    // the buffer ends up in Hydra's expected orientation.
    for (unsigned int y = 0; y < _height; ++y)
    {
        unsigned int dstRow = _height - 1 - y;
        for (unsigned int x = 0; x < _width; ++x)
        {
            unsigned int srcIndex = y * _width + x;
            unsigned int dstIndex = dstRow * _width + x;
            Mirage::Color &pixel = colorSource[srcIndex];
            float *dst = reinterpret_cast<float *>(bufferData) + (dstIndex * 4);
            dst[0] = pixel.x;
            dst[1] = pixel.y;
            dst[2] = pixel.z;
            dst[3] = 1.0f;
        }
    }

    renderBuffer->Unmap();

    // AOV buffers were actually (re)computed this call iff we requested them
    // above (renderOptions.aovMask != 0) - write them into their respective
    // Hd render buffers now, format-aware (unlike color's fixed Float32Vec4
    // layout) and with the same row-flip as color, since Mirage's raster
    // space and Hydra's render buffers disagree on row order.
    if (renderOptions.aovMask != 0)
    {
        if (aovs.depth)
        {
            if (float *depthData = static_cast<float *>(aovs.depth->Map()))
            {
                for (unsigned int y = 0; y < _height; ++y)
                {
                    unsigned int dstRow = _height - 1 - y;
                    for (unsigned int x = 0; x < _width; ++x)
                    {
                        depthData[dstRow * _width + x] = _aovDepth[y * _width + x].x;
                    }
                }
                aovs.depth->Unmap();
            }
        }
        if (aovs.normal)
        {
            if (float *normalData = static_cast<float *>(aovs.normal->Map()))
            {
                for (unsigned int y = 0; y < _height; ++y)
                {
                    unsigned int dstRow = _height - 1 - y;
                    for (unsigned int x = 0; x < _width; ++x)
                    {
                        Mirage::Color &n = _aovNormal[y * _width + x];
                        float *dst = normalData + (dstRow * _width + x) * 3;
                        dst[0] = n.x;
                        dst[1] = n.y;
                        dst[2] = n.z;
                    }
                }
                aovs.normal->Unmap();
            }
        }
        if (aovs.primId)
        {
            if (int32_t *primIdData = static_cast<int32_t *>(aovs.primId->Map()))
            {
                for (unsigned int y = 0; y < _height; ++y)
                {
                    unsigned int dstRow = _height - 1 - y;
                    for (unsigned int x = 0; x < _width; ++x)
                    {
                        // Exact round-trip through float32 - ids are small
                        // integers, well within float32's 24-bit exact range.
                        primIdData[dstRow * _width + x] = (int32_t)_aovPrimId[y * _width + x].x;
                    }
                }
                aovs.primId->Unmap();
            }
        }
        // Mirage v1.3.0: albedo, same 3-channel shape as normal above.
        if (aovs.albedo)
        {
            if (float *albedoData = static_cast<float *>(aovs.albedo->Map()))
            {
                for (unsigned int y = 0; y < _height; ++y)
                {
                    unsigned int dstRow = _height - 1 - y;
                    for (unsigned int x = 0; x < _width; ++x)
                    {
                        Mirage::Color &a = _aovAlbedo[y * _width + x];
                        float *dst = albedoData + (dstRow * _width + x) * 3;
                        dst[0] = a.x;
                        dst[1] = a.y;
                        dst[2] = a.z;
                    }
                }
                aovs.albedo->Unmap();
            }
        }
        // Mirage v1.3.0 Tier B named AOVs - "P" (world-space hit position,
        // 3-channel, same shape as normal/albedo).
        if (aovs.position)
        {
            if (float *positionData = static_cast<float *>(aovs.position->Map()))
            {
                for (unsigned int y = 0; y < _height; ++y)
                {
                    unsigned int dstRow = _height - 1 - y;
                    for (unsigned int x = 0; x < _width; ++x)
                    {
                        Mirage::Color &p = _aovPosition[y * _width + x];
                        float *dst = positionData + (dstRow * _width + x) * 3;
                        dst[0] = p.x;
                        dst[1] = p.y;
                        dst[2] = p.z;
                    }
                }
                aovs.position->Unmap();
            }
        }
        // "uv" (surface UV, 2-channel - only .x/.y of the underlying
        // Mirage::Color are meaningful, same convention as primId using only
        // .x).
        if (aovs.uv)
        {
            if (float *uvData = static_cast<float *>(aovs.uv->Map()))
            {
                for (unsigned int y = 0; y < _height; ++y)
                {
                    unsigned int dstRow = _height - 1 - y;
                    for (unsigned int x = 0; x < _width; ++x)
                    {
                        Mirage::Color &uv = _aovUv[y * _width + x];
                        float *dst = uvData + (dstRow * _width + x) * 2;
                        dst[0] = uv.x;
                        dst[1] = uv.y;
                    }
                }
                aovs.uv->Unmap();
            }
        }
        _aovsWrittenThisWindow = true;
    }

    renderBuffer->SetConverged(converged);
    renderParam->SetConverged(converged);

    TF_DEBUG(HD_MIRAGE_RENDER).Msg("Render() dispatched: sample %d/%d, converged=%d\n",
            _accumulatedSamples, _maxSamples, converged ? 1 : 0);
}

PXR_NAMESPACE_CLOSE_SCOPE
