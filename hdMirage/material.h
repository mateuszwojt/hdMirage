#pragma once

#include <pxr/imaging/hd/material.h>
#include <pxr/pxr.h>

#include <mirage/shaders/Material.h>

PXR_NAMESPACE_OPEN_SCOPE

class HdMirageRenderParam;

/// Translates a USD material network's UsdPreviewSurface terminal into a
/// Mirage::Material, registered in the shared Mirage::Scene's material
/// registry (see Scene::FindOrAddMaterial). Any other/unrecognized surface
/// shader falls back to Mirage's hardcoded default Material (matching the
/// pre-M10 behavior every mesh got unconditionally), with a one-time warning
/// so a silently-wrong-looking render is at least diagnosable.
///
/// Translated UsdPreviewSurface inputs: diffuseColor, roughness, metallic,
/// opacity, and normal (each scalar/color-or-texture, except normal which is
/// texture-only - see ResolveNormalInput in material.cpp). `opacityThreshold`
/// is not translated - Mirage's opacity model is purely stochastic
/// accept/reject cutout, with no hard-threshold mode to map it onto.
///
/// Only UsdPreviewSurface is targeted (not MaterialX or other shading
/// networks) - see the plan's Deferrals. Only vertex-interpolated "st" UV
/// primvars are read by the mesh side (mesh.cpp) - arbitrary/multiple named
/// UV sets and face-varying primvars are not resolved from the material
/// network's UsdPrimvarReader_float2 binding.
class HdMirageMaterial final : public HdMaterial
{
public:
    HdMirageMaterial(SdfPath const &id);

    virtual ~HdMirageMaterial() override = default;

    HdMirageMaterial(const HdMirageMaterial &) = delete;
    HdMirageMaterial &operator=(const HdMirageMaterial &) = delete;

    virtual void Sync(HdSceneDelegate *sceneDelegate,
                       HdRenderParam *renderParam,
                       HdDirtyBits *dirtyBits) override;

    virtual HdDirtyBits GetInitialDirtyBitsMask() const override;

    virtual void Finalize(HdRenderParam *renderParam) override;

    // Index into the shared Mirage::Scene's materials registry
    // (Scene::FindOrAddMaterial's return value) - -1 until the first
    // successful Sync(). HdMirageMesh reads this via
    // GetRenderIndex().GetSprim(HdPrimTypeTokens->material, materialId) to
    // resolve a mesh's DirtyMaterialId binding (see mesh.cpp).
    int GetSceneMaterialIndex() const { return _sceneMaterialIndex; }

private:
    void _TranslateMaterial(HdSceneDelegate *sceneDelegate, HdMirageRenderParam *renderParam);

    int _sceneMaterialIndex = -1;
};

PXR_NAMESPACE_CLOSE_SCOPE
