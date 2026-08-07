#include "mesh.h"
#include "camera.h"
#include "instancer.h"
#include "light.h"
#include "material.h"
#include "renderBuffer.h"
#include "renderDelegate.h"
#include "renderParam.h"
#include "renderPass.h"
#include "renderer.h"

#include <pxr/base/gf/vec2f.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/imaging/hd/bprim.h>
#include <pxr/imaging/hd/camera.h>
#include <pxr/imaging/hd/rprim.h>
#include <pxr/imaging/hd/sprim.h>

PXR_NAMESPACE_OPEN_SCOPE

/// Supported Hydra prim types.
const TfTokenVector HdMirageRenderDelegate::SUPPORTED_RPRIM_TYPES =
    {
        HdPrimTypeTokens->mesh,
};

const TfTokenVector HdMirageRenderDelegate::SUPPORTED_SPRIM_TYPES = {
    HdPrimTypeTokens->camera,
    HdPrimTypeTokens->material,
    // Mirage v1.2.0 light-facing features (punctual/area/dome) - see
    // light.h/light.cpp. cylinderLight/meshLight/pluginLight/portalLight
    // are deliberately not listed - Mirage has no matching representation.
    HdPrimTypeTokens->sphereLight,
    HdPrimTypeTokens->distantLight,
    HdPrimTypeTokens->rectLight,
    HdPrimTypeTokens->diskLight,
    HdPrimTypeTokens->domeLight,
    // NOT a UsdLux light type - this is HdxTaskController's legacy GlfSimple-
    // Light-based headlight/camera-light representation. Declaring support
    // is what matters, not translating its params (see light.h/light.cpp's
    // no-op handling): HdxTaskController::_GetCameraLightType() only injects
    // usdview's default camera light as `simpleLight` when the render index
    // supports this type - otherwise it falls back to inserting it as a
    // `distantLight` with a hardcoded DISTANT_LIGHT_INTENSITY = 15000.0
    // (hdx/taskController.cpp), a magic number calibrated for Storm's legacy
    // lighting convention, not a physically meaningful radiometric value.
    // Without this, that fallback reads as a wildly over-bright sun in any
    // scene relying on usdview's default/camera light instead of real scene
    // lights.
    HdPrimTypeTokens->simpleLight};

const TfTokenVector HdMirageRenderDelegate::SUPPORTED_BPRIM_TYPES = {
    HdPrimTypeTokens->renderBuffer};

std::mutex HdMirageRenderDelegate::_mutexResourceRegistry;

HdMirageRenderDelegate::HdMirageRenderDelegate()
    : HdRenderDelegate()
{
    // Initialize one resource registry for all Mirage plugins
    std::lock_guard<std::mutex> guard(_mutexResourceRegistry);

    _Setup();
}

HdMirageRenderDelegate::HdMirageRenderDelegate(const HdRenderSettingsMap &settingsMap)
    : HdRenderDelegate(settingsMap)
{
    _Setup();
}

HdMirageRenderDelegate::~HdMirageRenderDelegate()
{
    // Clean the resource registry only when it is the last Mirage delegate
    std::lock_guard<std::mutex> guard(_mutexResourceRegistry);

    // Clean resources.
    _renderParam.reset();

    // Delete the renderer
    delete _renderer;
    _renderer = nullptr;
}

TfTokenVector const &
HdMirageRenderDelegate::GetSupportedRprimTypes() const
{
    return SUPPORTED_RPRIM_TYPES;
}

TfTokenVector const &
HdMirageRenderDelegate::GetSupportedSprimTypes() const
{
    return SUPPORTED_SPRIM_TYPES;
}

TfTokenVector const &
HdMirageRenderDelegate::GetSupportedBprimTypes() const
{
    return SUPPORTED_BPRIM_TYPES;
}

HdRenderParam *
HdMirageRenderDelegate::GetRenderParam() const
{
    return _renderParam.get();
}

HdRenderSettingDescriptorList
HdMirageRenderDelegate::GetRenderSettingDescriptors() const
{
    return _settingDescriptors;
}

HdResourceRegistrySharedPtr
HdMirageRenderDelegate::GetResourceRegistry() const
{
    return _resourceRegistry;
}

HdRenderPassSharedPtr
HdMirageRenderDelegate::CreateRenderPass(HdRenderIndex *index,
                                         const HdRprimCollection &collection)
{
    return HdRenderPassSharedPtr(new HdMirageRenderPass(index, collection, this, _renderParam.get(), _renderer));
}

void HdMirageRenderDelegate::CommitResources(HdChangeTracker *tracker)
{
    if (!_renderer)
    {
        return;
    }

    std::string backend = GetRenderSetting<std::string>(TfToken("mirage:renderBackend"), "gpu");
    _renderer->SetBackend(backend == "cpu" ? Mirage::eCpu : Mirage::eGpu);

    int maxSamples = GetRenderSetting<int>(TfToken("mirage:maxSamples"), 32);
    _renderer->SetMaxSamples(maxSamples);

    _renderer->SetMaxDepth(GetRenderSetting<int>(TfToken("mirage:maxDepth"), 5));
    _renderer->SetExposure(GetRenderSetting<float>(TfToken("mirage:exposure"), 1.0f));
    _renderer->SetClamp(GetRenderSetting<float>(TfToken("mirage:clamp"), 10.0f));
    _renderer->SetLimit(GetRenderSetting<float>(TfToken("mirage:limit"), 1000.0f));
    _renderer->SetEnableDOF(GetRenderSetting<bool>(TfToken("mirage:enableDOF"), false));
    _renderer->SetFilter(
        GetRenderSetting<bool>(TfToken("mirage:filterGaussian"), false) ? Mirage::eFilterGaussian : Mirage::eFilterBox,
        GetRenderSetting<float>(TfToken("mirage:filterWidth"), 1.0f),
        GetRenderSetting<float>(TfToken("mirage:filterFalloff"), 2.0f));

    // Mirage v1.3.0 additions.
    _renderer->SetAccumulateAovs(GetRenderSetting<bool>(TfToken("mirage:accumulateAovs"), false));
    _renderer->SetDenoise(
        GetRenderSetting<bool>(TfToken("mirage:enableDenoise"), false),
        GetRenderSetting<float>(TfToken("mirage:denoiseRadius"), 3.0f),
        GetRenderSetting<float>(TfToken("mirage:denoiseFalloff"), 10.0f));
}

HdRprim *
HdMirageRenderDelegate::CreateRprim(const TfToken &typeId, const SdfPath &rprimId)
{
    if (typeId == HdPrimTypeTokens->mesh)
    {
        return new HdMirageMesh(rprimId);
    }
    else
    {
        TF_CODING_ERROR("Unknown Rprim Type %s", typeId.GetText());
    }

    return nullptr;
}

void HdMirageRenderDelegate::DestroyRprim(HdRprim *rprim)
{
    delete rprim;
}

HdSprim *
HdMirageRenderDelegate::CreateSprim(const TfToken &typeId, const SdfPath &sprimId)
{
    if (typeId == HdPrimTypeTokens->camera)
    {
        return new HdMirageCamera(sprimId);
    }
    else if (typeId == HdPrimTypeTokens->material)
    {
        return new HdMirageMaterial(sprimId);
    }
    else if (HdMirageLight::IsSupportedLightType(typeId))
    {
        return new HdMirageLight(sprimId, typeId);
    }
    else
    {
        TF_CODING_ERROR(
            "Unknown Sprim type=%s id=%s", typeId.GetText(), sprimId.GetText());
    }
    return nullptr;
}

HdSprim *
HdMirageRenderDelegate::CreateFallbackSprim(const TfToken &typeId)
{
    if (typeId == HdPrimTypeTokens->camera)
    {
        return new HdMirageCamera(SdfPath::EmptyPath());
    }
    else if (typeId == HdPrimTypeTokens->material)
    {
        return new HdMirageMaterial(SdfPath::EmptyPath());
    }
    else if (HdMirageLight::IsSupportedLightType(typeId))
    {
        return new HdMirageLight(SdfPath::EmptyPath(), typeId);
    }
    else
    {
        TF_CODING_ERROR("Unknown Fallback Sprim type=%s id=%s",
                        typeId.GetText(),
                        typeId.GetText());
    }
    return nullptr;
}

void HdMirageRenderDelegate::DestroySprim(HdSprim *sprim)
{
    delete sprim;
}

HdBprim *
HdMirageRenderDelegate::CreateBprim(const TfToken &typeId, const SdfPath &bprimId)
{
    if (typeId == HdPrimTypeTokens->renderBuffer)
    {
        return new HdMirageRenderBuffer(bprimId);
    }
    else
    {
        TF_CODING_ERROR("Unknown Bprim Type %s", typeId.GetText());
    }

    return nullptr;
}

HdBprim *
HdMirageRenderDelegate::CreateFallbackBprim(const TfToken &typeId)
{
    if (typeId == HdPrimTypeTokens->renderBuffer)
    {
        return new HdMirageRenderBuffer(SdfPath::EmptyPath());
    }
    else
    {
        TF_CODING_ERROR("Unknown Bprim Type %s", typeId.GetText());
    }

    return nullptr;
}

void HdMirageRenderDelegate::DestroyBprim(HdBprim *bprim)
{
    delete bprim;
}

HdInstancer *
HdMirageRenderDelegate::CreateInstancer(HdSceneDelegate *delegate,
                                        const SdfPath &id)
{
    return new HdMirageInstancer(delegate, id);
}

void HdMirageRenderDelegate::DestroyInstancer(HdInstancer *instancer)
{
    delete instancer;
}

HdAovDescriptor
HdMirageRenderDelegate::GetDefaultAovDescriptor(const TfToken &aovName) const
{
    if (aovName == HdAovTokens->color)
    {
        return HdAovDescriptor(
            HdFormatFloat32Vec4, true, VtValue(GfVec4f(0.0f)));
    }
    else if (aovName == HdAovTokens->cameraDepth)
    {
        // Primary-ray hit distance (radial, from the camera origin) - not a
        // true planar/forward-axis Z-depth, which would need a projection-
        // matrix convention Mirage's ray-based camera sampler doesn't have.
        // HdAovTokens->depth (clip-space) is deliberately NOT advertised
        // here since faking that conversion risks being silently wrong for
        // depth-compositing consumers.
        return HdAovDescriptor(HdFormatFloat32, false, VtValue(0.0f));
    }
    else if (aovName == HdAovTokens->normal)
    {
        return HdAovDescriptor(HdFormatFloat32Vec3, false, VtValue(GfVec3f(0.0f)));
    }
    else if (aovName == HdAovTokens->primId)
    {
        return HdAovDescriptor(HdFormatInt32, false, VtValue(-1));
    }
    else if (aovName == HdMirageAovTokens::albedo || aovName == HdMirageAovTokens::position)
    {
        // Mirage v1.3.0: resolved base color (albedo) / world-space hit
        // position (position, Mirage's "P" named AOV) - both 3-channel,
        // first-hit snapshots, same descriptor shape as normal above.
        return HdAovDescriptor(HdFormatFloat32Vec3, false, VtValue(GfVec3f(0.0f)));
    }
    else if (aovName == HdMirageAovTokens::uv)
    {
        // Mirage v1.3.0 Tier B named AOV ("uv") - 2-channel surface UV.
        return HdAovDescriptor(HdFormatFloat32Vec2, false, VtValue(GfVec2f(0.0f)));
    }

    // instanceId/elementId are intentionally not advertised - Mirage::Scene
    // has no instancing or per-face-ID data model, so there is no real data
    // to back them with.
    return HdAovDescriptor();
}

void HdMirageRenderDelegate::_Setup()
{
    // Create new Mirage scene
    _scene = std::make_shared<Mirage::Scene>();

    // Last-resort default: a scene with no DomeLight prim at all (light.cpp's
    // HdMirageLight::_SyncDome now owns setting scene->sky whenever one
    // exists, replacing this unconditionally) still needs *something* other
    // than pure black to fall back to. Kept as a modest neutral-gray sky,
    // matching the pre-light-support default this delegate always had.
    _scene->sky.horizon = Mirage::Vec3(0.45f, 0.45f, 0.5f);
    _scene->sky.zenith = Mirage::Vec3(0.15f, 0.15f, 0.2f);

    _renderParam = std::make_shared<HdMirageRenderParam>(this, _scene);

    // Create new Mirage renderer instance
    _renderer = new HdMirageRenderer();
    _renderer->SetScene(_scene);

    _resourceRegistry =
        std::shared_ptr<HdResourceRegistry>(new HdResourceRegistry());

    // Initialize render settings.
    _settingDescriptors.push_back(
        {"Render Backend", TfToken("mirage:renderBackend"), VtValue(std::string("gpu"))});
    _settingDescriptors.push_back(
        {"Max Samples", TfToken("mirage:maxSamples"), VtValue(32)});
    _settingDescriptors.push_back(
        {"Max Ray Depth", TfToken("mirage:maxDepth"), VtValue(5)});
    _settingDescriptors.push_back(
        {"Exposure", TfToken("mirage:exposure"), VtValue(1.0f)});
    _settingDescriptors.push_back(
        {"Firefly Clamp", TfToken("mirage:clamp"), VtValue(10.0f)});
    _settingDescriptors.push_back(
        {"Light Sample Limit", TfToken("mirage:limit"), VtValue(1000.0f)});
    _settingDescriptors.push_back(
        {"Enable Depth of Field", TfToken("mirage:enableDOF"), VtValue(false)});
    // A bool toggle rather than a free-text "box"/"gaussian" string: usdview's
    // render-settings dialog picks its widget purely off the VtValue's C++
    // type (bool -> checkbox, string -> free-text QLineEdit, no enum/combo
    // widget exists) - a checkbox is the only unambiguous choice for a 2-way
    // setting.
    _settingDescriptors.push_back(
        {"Gaussian Filter", TfToken("mirage:filterGaussian"), VtValue(false)});
    _settingDescriptors.push_back(
        {"Filter Width", TfToken("mirage:filterWidth"), VtValue(1.0f)});
    _settingDescriptors.push_back(
        {"Filter Falloff", TfToken("mirage:filterFalloff"), VtValue(2.0f)});

    // Mirage v1.3.0: accumulate depth/normal/albedo AOVs as a running mean
    // across samples (CPU backend only - see renderer.cpp's Render() for the
    // GPU-backend one-time warning) instead of a first-hit-only snapshot.
    // primId is always excluded from this, regardless of the setting - see
    // renderer.cpp's wantAovsThisCall/primId-mask gating.
    _settingDescriptors.push_back(
        {"Accumulate AOVs", TfToken("mirage:accumulateAovs"), VtValue(false)});
    // Mirage v1.3.0 NonLocalMeansFilter post-process denoise
    // (mirage/filter/NLM.h), applied once on convergence - see renderer.cpp's
    // Render(). Radius/falloff are NLM's own parameters, deliberately
    // separate from the pixel-reconstruction Filter Width/Falloff above -
    // different concept, different defaults (matching
    // tools/scene_renderer/SceneRenderer.cpp's own --denoise defaults).
    _settingDescriptors.push_back(
        {"Enable Denoise", TfToken("mirage:enableDenoise"), VtValue(false)});
    _settingDescriptors.push_back(
        {"Denoise Radius", TfToken("mirage:denoiseRadius"), VtValue(3.0f)});
    _settingDescriptors.push_back(
        {"Denoise Falloff", TfToken("mirage:denoiseFalloff"), VtValue(10.0f)});
}

HdMirageRenderer *HdMirageRenderDelegate::GetRenderer() const
{
    return _renderer;
}

PXR_NAMESPACE_CLOSE_SCOPE