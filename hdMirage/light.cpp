#include "light.h"

#include "gfConversions.h"
#include "instancer.h"
#include "renderParam.h"

#include <pxr/imaging/hd/instancer.h>
#include <pxr/imaging/hd/renderIndex.h>
#include <pxr/imaging/hd/sceneDelegate.h>
#include <pxr/imaging/hd/timeSampleArray.h>
#include <pxr/imaging/hd/tokens.h>

#include <pxr/base/gf/math.h>
#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/usd/sdf/assetPath.h>

#include <mirage/lights/Skylight.h>

#include <cmath>

PXR_NAMESPACE_OPEN_SCOPE

HdMirageLight::HdMirageLight(SdfPath const &id, TfToken const &lightType)
    : HdLight(id), _lightType(lightType)
{
}

bool HdMirageLight::IsSupportedLightType(TfToken const &typeId)
{
    return typeId == HdPrimTypeTokens->sphereLight || typeId == HdPrimTypeTokens->distantLight ||
           typeId == HdPrimTypeTokens->rectLight || typeId == HdPrimTypeTokens->diskLight ||
           typeId == HdPrimTypeTokens->domeLight || typeId == HdPrimTypeTokens->simpleLight;
}

HdDirtyBits HdMirageLight::GetInitialDirtyBitsMask() const
{
    return HdLight::AllDirty;
}

void HdMirageLight::Finalize(HdRenderParam *renderParam)
{
    // No removal from Scene::lights/primitives on Sprim deletion - see
    // light.h's class doc comment. Matches mesh.cpp's existing, already-
    // accepted Rprim-deletion no-op.
}

void HdMirageLight::Sync(
    HdSceneDelegate *sceneDelegate,
    HdRenderParam *renderParam,
    HdDirtyBits *dirtyBits)
{
    // Not a UsdLux light - HdxTaskController's legacy GlfSimpleLight-based
    // headlight/camera-light representation (see light.h's
    // IsSupportedLightType doc comment for why declaring support for this
    // type at all matters). Its params are carried via a Storm-specific
    // materialNetworkMap, not GetLightParamValue tokens the way every real
    // UsdLux light works, so there is nothing meaningful to translate here -
    // deliberately a no-op, not a bug. No scene mutation, so no
    // MarkSceneStructurallyDirty() call either.
    if (_lightType == HdPrimTypeTokens->simpleLight)
    {
        *dirtyBits = Clean;
        return;
    }

    auto mirageRenderParam = static_cast<HdMirageRenderParam *>(renderParam);
    Mirage::Scene &scene = mirageRenderParam->AcquireSceneForEdit();

    // Same requirement as mesh.cpp's HdMirageMesh::Sync() (see commit
    // 53fffa3): GetInstancerId() only ever reflects what this call last
    // cached - skipping it would leave rect/disk instancing permanently
    // undetected, the same class of bug that fix addressed for meshes.
    _UpdateInstancer(sceneDelegate, dirtyBits);

    if (_lightType == HdPrimTypeTokens->sphereLight || _lightType == HdPrimTypeTokens->distantLight)
    {
        _SyncPunctual(sceneDelegate, mirageRenderParam, scene);
    }
    else if (_lightType == HdPrimTypeTokens->rectLight || _lightType == HdPrimTypeTokens->diskLight)
    {
        _SyncAreaShape(sceneDelegate, mirageRenderParam, scene);

        // Only meaningful once _SyncAreaShape has registered a material to
        // hand to the instanced primitives below.
        if (!GetInstancerId().IsEmpty() && _materialIndex >= 0)
        {
            _SyncInstancer(sceneDelegate, mirageRenderParam, scene);
        }
    }
    else if (_lightType == HdPrimTypeTokens->domeLight)
    {
        _SyncDome(sceneDelegate, mirageRenderParam, scene);
    }

    *dirtyBits = Clean;
}

void HdMirageLight::_SyncPunctual(
    HdSceneDelegate *sceneDelegate,
    HdMirageRenderParam *renderParam,
    Mirage::Scene &scene)
{
    SdfPath const &id = GetId();

    // No motion-blur sampling for lights (single time sample) - out of
    // scope for this pass, same as hdEmbree's reference implementation.
    HdTimeSampleArray<GfMatrix4d, 1> xformSamples;
    sceneDelegate->SampleTransform(id, &xformSamples);
    const GfMatrix4d &worldMatrix = xformSamples.values[0];

    GfVec3f color = sceneDelegate->GetLightParamValue(id, HdLightTokens->color).GetWithDefault(GfVec3f(1.0f));
    float intensity = sceneDelegate->GetLightParamValue(id, HdLightTokens->intensity).GetWithDefault(1.0f);
    float exposure = sceneDelegate->GetLightParamValue(id, HdLightTokens->exposure).GetWithDefault(0.0f);
    bool normalize = sceneDelegate->GetLightParamValue(id, HdLightTokens->normalize).GetWithDefault(false);

    // USD's standard linear-stops exposure convention.
    float scale = intensity * std::exp2(exposure);

    Mirage::PunctualLight light;

    if (_lightType == HdPrimTypeTokens->sphereLight)
    {
        light.type = Mirage::PunctualLightType::ePoint;

        GfVec3d position = worldMatrix.ExtractTranslation();
        light.position = Mirage::Vec3(
            static_cast<float>(position[0]), static_cast<float>(position[1]), static_cast<float>(position[2]));

        float radius = sceneDelegate->GetLightParamValue(id, HdLightTokens->radius).GetWithDefault(0.0f);
        // Maps directly onto PunctualLight::radius's documented "soft-
        // shadow sample radius" - Mirage's point light has no true area/
        // BSDF-sampled surface (unlike hdEmbree, which treats SphereLight
        // as an area-sampled sphere primitive), so this is an
        // approximation of UsdLux's sphere-area radiometric model, not an
        // exact match.
        light.radius = radius;

        if (normalize && radius > 0.0f)
        {
            float area = 4.0f * float(M_PI) * radius * radius;
            scale /= area;
        }
    }
    else // distantLight
    {
        light.type = Mirage::PunctualLightType::eDirectional;

        // UsdLux emits toward local -Z; PunctualLight::direction is
        // documented as "the direction the light travels" - the same
        // convention, no sign flip needed.
        GfVec3d dir = worldMatrix.TransformDir(GfVec3d(0.0, 0.0, -1.0));
        dir.Normalize();
        light.direction = Mirage::Vec3(
            static_cast<float>(dir[0]), static_cast<float>(dir[1]), static_cast<float>(dir[2]));

        // UsdLux's `angle` is the sun's angular diameter in degrees;
        // PunctualLight::angle is documented in radians.
        float angleDeg = sceneDelegate->GetLightParamValue(id, HdLightTokens->angle).GetWithDefault(0.0f);
        light.angle = GfDegreesToRadians(angleDeg);

        // `normalize` has no defined effect for DistantLight per the UsdLux
        // spec (no area to normalize against) - deliberately not applied.
    }

    light.color = Mirage::Vec3(color[0], color[1], color[2]);
    light.intensity = scale;

    if (_sceneLightIndex >= 0)
    {
        scene.lights[_sceneLightIndex] = light;
    }
    else
    {
        scene.lights.push_back(light);
        _sceneLightIndex = static_cast<int>(scene.lights.size()) - 1;
    }

    renderParam->MarkSceneStructurallyDirty();
}

void HdMirageLight::_SyncAreaShape(
    HdSceneDelegate *sceneDelegate,
    HdMirageRenderParam *renderParam,
    Mirage::Scene &scene)
{
    SdfPath const &id = GetId();

    HdTimeSampleArray<GfMatrix4d, 1> xformSamples;
    sceneDelegate->SampleTransform(id, &xformSamples);
    const GfMatrix4d &worldMatrix = xformSamples.values[0];

    GfVec3f color = sceneDelegate->GetLightParamValue(id, HdLightTokens->color).GetWithDefault(GfVec3f(1.0f));
    float intensity = sceneDelegate->GetLightParamValue(id, HdLightTokens->intensity).GetWithDefault(1.0f);
    float exposure = sceneDelegate->GetLightParamValue(id, HdLightTokens->exposure).GetWithDefault(0.0f);
    bool normalize = sceneDelegate->GetLightParamValue(id, HdLightTokens->normalize).GetWithDefault(false);

    float width = 1.0f, height = 1.0f, radius = 0.5f, area;
    if (_lightType == HdPrimTypeTokens->rectLight)
    {
        width = sceneDelegate->GetLightParamValue(id, HdLightTokens->width).GetWithDefault(1.0f);
        height = sceneDelegate->GetLightParamValue(id, HdLightTokens->height).GetWithDefault(1.0f);
        area = width * height;
    }
    else // diskLight
    {
        radius = sceneDelegate->GetLightParamValue(id, HdLightTokens->radius).GetWithDefault(0.5f);
        area = float(M_PI) * radius * radius;
    }
    // Cached for _SyncInstancer, which has no Scene::primitives entry to
    // read these back from when this shape is a PointInstancer prototype.
    _rectWidth = width;
    _rectHeight = height;
    _diskRadius = radius;

    float scale = intensity * std::exp2(exposure);
    if (normalize && area > 0.0f)
        scale /= area;
    GfVec3f radiance = color * scale;

    // Build/update the synthesized emissive material - a pure emitter (no
    // diffuse/specular reflectance of its own), the common area-light
    // convention. Mirage::Material()'s default ctor otherwise leaves a
    // hardcoded gold-ish `color`/specular response (see material.cpp's
    // comment on the same default) that would make the light shape itself
    // subtly reflective, not just emissive.
    auto mat = std::make_unique<Mirage::Material>();
    mat->color = Mirage::Vec3(0.0f);
    mat->specular = 0.0f;
    mat->roughness = 1.0f;
    mat->emission = Mirage::Vec3(radiance[0], radiance[1], radiance[2]);

    // Same "mutate in place after the first sync" convention as
    // HdMirageMaterial::_TranslateMaterial - FindOrAddMaterial dedups by
    // name but does not update an already-registered entry's content.
    if (_materialIndex >= 0)
    {
        if (Mirage::Material *existing = scene.GetMaterial(_materialIndex))
            *existing = *mat;
    }
    else
    {
        _materialIndex = scene.FindOrAddMaterial(id.GetString(), std::move(mat));
    }

    // A PointInstancer prototype has no Scene::primitives entry of its own
    // to draw - only the material above (and _rectWidth/_rectHeight/
    // _diskRadius) which _SyncInstancer needs. Mirrors mesh.cpp's
    // isPrototype guard (_PopulateRtMesh) exactly, including why: drawing a
    // standalone copy at the prototype's own local transform in addition to
    // the per-instance copies would double-render it.
    bool isPrototype = !GetInstancerId().IsEmpty();
    if (!isPrototype)
    {
        Mirage::Primitive primitive;
        primitive.type = (_lightType == HdPrimTypeTokens->rectLight) ? Mirage::eRect : Mirage::eDisk;
        primitive.startTransform = primitive.endTransform = GfMatrixToMirageTransform(worldMatrix);
        if (_lightType == HdPrimTypeTokens->rectLight)
        {
            primitive.rect.width = width;
            primitive.rect.height = height;
        }
        else
        {
            primitive.disk.radius = radius;
        }
        primitive.materialIndex = _materialIndex;
        // Explicitly sampled as an area light (see Primitive::lightSamples'
        // doc comment) rather than only relying on being coincidentally hit
        // by BSDF sampling.
        primitive.lightSamples = 1;

        if (_addedToScene)
        {
            scene.primitives[_primitiveIndex] = primitive;
        }
        else
        {
            scene.AddPrimitive(primitive);
            _primitiveIndex = static_cast<int>(scene.primitives.size()) - 1;
            _addedToScene = true;
        }
    }

    renderParam->MarkSceneStructurallyDirty();
}

void HdMirageLight::_SyncDome(
    HdSceneDelegate *sceneDelegate,
    HdMirageRenderParam *renderParam,
    Mirage::Scene &scene)
{
    SdfPath const &id = GetId();

    // MirageSkyAPI convention (no schema codegen needed - see light.h's
    // class doc comment): custom float3 mirage:sunDirection / custom float
    // mirage:turbidity, authored directly on a DomeLight prim and read via
    // GetLightParamValue like any other light param. USD's
    // LookupLightParamAttribute falls through to a verbatim attribute
    // lookup for any token outside its fixed HdLightTokens remap table, so
    // this needs no schema registration - same spirit as material.cpp
    // already treating UsdPreviewSurface inputs as hardcoded string tokens.
    static const TfToken sunDirectionToken("mirage:sunDirection");
    static const TfToken turbidityToken("mirage:turbidity");

    VtValue sunV = sceneDelegate->GetLightParamValue(id, sunDirectionToken);
    VtValue turbV = sceneDelegate->GetLightParamValue(id, turbidityToken);

    VtValue textureV = sceneDelegate->GetLightParamValue(id, HdLightTokens->textureFile);
    bool hasUnsupportedTexture = textureV.IsHolding<SdfAssetPath>() &&
        !textureV.UncheckedGet<SdfAssetPath>().GetAssetPath().empty();

    if (sunV.IsHolding<GfVec3f>() && turbV.IsHolding<float>())
    {
        GfVec3f sun = sunV.UncheckedGet<GfVec3f>();
        float turbidity = turbV.UncheckedGet<float>();
        scene.sky.probe = Mirage::BakePreethamSky(Mirage::Vec3(sun[0], sun[1], sun[2]), turbidity);
    }
    else if (hasUnsupportedTexture)
    {
        // inputs:intensity on a textured DomeLight is calibrated against
        // that texture's actual (mostly-modest, highly non-uniform)
        // radiance distribution, not a flat full-hemisphere fill - reusing
        // it as a uniform horizon/zenith color, as the no-texture branch
        // below legitimately does, over-represents the environment's true
        // average brightness by a wide margin (a flat sky at "the
        // intensity meant for an HDR map" reads as a blown-out white/
        // washed-out render, not a plausible ambient fill). Since the
        // texture itself can't be honored at all (see the warning below),
        // fall back to the same modest neutral-gray default
        // renderDelegate.cpp used before any light-prim support existed,
        // rather than a guess that's actively likely to be wrong.
        scene.sky.horizon = Mirage::Vec3(0.45f, 0.45f, 0.5f);
        scene.sky.zenith = Mirage::Vec3(0.15f, 0.15f, 0.2f);
        scene.sky.probe = Mirage::Probe();
    }
    else
    {
        // No MirageSkyAPI attrs and no texture authored - this DomeLight's
        // color/intensity is a legitimate flat-fill value (not calibrated
        // against a texture this delegate can't read), so use it directly.
        // Replaces renderDelegate.cpp's old hardcoded neutral-gray default
        // (removed there now that a real light-driven default exists).
        GfVec3f color = sceneDelegate->GetLightParamValue(id, HdLightTokens->color).GetWithDefault(GfVec3f(1.0f));
        float intensity = sceneDelegate->GetLightParamValue(id, HdLightTokens->intensity).GetWithDefault(1.0f);
        float exposure = sceneDelegate->GetLightParamValue(id, HdLightTokens->exposure).GetWithDefault(0.0f);
        float scale = intensity * std::exp2(exposure);
        Mirage::Vec3 c(color[0] * scale, color[1] * scale, color[2] * scale);
        scene.sky.horizon = c;
        scene.sky.zenith = c;
        // Explicit "invalid" reset (Probe's default ctor leaves valid =
        // false) - clears any previously-baked probe from an earlier sync
        // that had MirageSkyAPI attrs authored and has since had them
        // removed, so Sky::Eval() falls back to horizon/zenith again
        // instead of keeping a stale probe.
        scene.sky.probe = Mirage::Probe();
    }

    if (!_warnedUnsupportedDomeTexture && hasUnsupportedTexture)
    {
        TF_WARN("HdMirageLight %s: DomeLight inputs:texture:file is authored but not supported - "
                 "Mirage v1.2.0 has no HDR environment map loading, only the analytic Preetham sky "
                 "(mirage:sunDirection/mirage:turbidity MirageSkyAPI attrs). Falling back to a "
                 "modest neutral-gray sky rather than the texture-calibrated intensity, which would "
                 "otherwise read as badly over-bright.",
                 id.GetText());
        _warnedUnsupportedDomeTexture = true;
    }

    renderParam->MarkSceneStructurallyDirty();
}

void HdMirageLight::_SyncInstancer(
    HdSceneDelegate *sceneDelegate,
    HdMirageRenderParam *renderParam,
    Mirage::Scene &scene)
{
    // Instanced area lights via UsdGeomPointInstancer prototyping a rect/
    // disk light prim - genuinely exploratory (see light.h's class doc
    // comment): even hdEmbree's reference implementation states "no
    // support for instanced lights", and whether this round-trips through
    // UsdImagingDelegate for a light prototype the way it does for a mesh
    // prototype (GetInstancerId() populated, HdRenderIndex::GetInstancer()
    // resolving) has not been verified against real USD authoring. If this
    // doesn't work end-to-end, treat instanced rect/disk lights as
    // unsupported rather than debugging this path further.
    SdfPath const &instancerId = GetInstancerId();

    HdRenderIndex &renderIndex = sceneDelegate->GetRenderIndex();

    // Same ordering requirement as mesh.cpp's _SyncInstancer - Hydra does
    // not guarantee an instancer's own Sync() has already run this pass.
    HdInstancer::_SyncInstancerAndParents(renderIndex, instancerId);

    auto *instancer = static_cast<HdMirageInstancer *>(renderIndex.GetInstancer(instancerId));
    if (!instancer)
        return;

    VtMatrix4dArray transforms = instancer->ComputeInstanceTransforms(GetId());
    if (transforms.empty())
        return;

    Mirage::PointInstancer pointInstancer;
    pointInstancer.type = (_lightType == HdPrimTypeTokens->rectLight) ? Mirage::eRect : Mirage::eDisk;
    pointInstancer.rectWidth = _rectWidth;
    pointInstancer.rectHeight = _rectHeight;
    pointInstancer.diskRadius = _diskRadius;
    pointInstancer.materialIndex = _materialIndex;
    pointInstancer.lightSamples = 1;

    pointInstancer.instanceStart.reserve(transforms.size());
    for (const GfMatrix4d &m : transforms)
        pointInstancer.instanceStart.push_back(GfMatrixToMirageTransform(m));

    // Deforming (2-keyframe) motion blur for instanced lights is out of
    // scope for this pass - instanceEnd stays empty (static instances),
    // same as mesh.cpp's instancer path would fall back to if it couldn't
    // resolve an end-of-shutter sample.

    scene.AddInstancer(pointInstancer);
    renderParam->MarkSceneStructurallyDirty();
}

PXR_NAMESPACE_CLOSE_SCOPE
