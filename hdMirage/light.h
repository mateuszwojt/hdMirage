#pragma once

#include <pxr/imaging/hd/light.h>
#include <pxr/pxr.h>

#include <mirage/core/Scene.h>

PXR_NAMESPACE_OPEN_SCOPE

class HdMirageRenderParam;

/// Translates USD light Sprims (sphereLight, distantLight, rectLight,
/// diskLight, domeLight - Mirage v1.2.0's new light-facing features) into
/// their Mirage representations: sphere/distant -> Mirage::PunctualLight
/// (Scene::lights), rect/disk -> a synthesized emissive Mirage::Primitive
/// (Scene::primitives, or Scene::instancers when PointInstancer-
/// prototyped), dome -> Scene::sky (Preetham-baked Probe, via a
/// MirageSkyAPI attribute convention - see _SyncDome - or a flat-color
/// fallback). One class handles all five type tokens via the _lightType
/// stored at construction, mirroring hdEmbree's HdEmbree_Light (see
/// pxr/imaging/plugin/hdEmbree/light.h) - the reference USD Lux
/// implementation this is modeled on, adapted to this delegate's simpler
/// direct-Scene-mutation style (an index cached on the Sprim, matching
/// HdMirageMaterial::_sceneMaterialIndex, rather than an id-keyed map).
///
/// Also handles HdPrimTypeTokens->simpleLight (NOT a UsdLux light type -
/// HdxTaskController's legacy GlfSimpleLight-based headlight/camera-light
/// representation) as a deliberate no-op in Sync() - see
/// IsSupportedLightType's doc comment for why declaring support for it at
/// all (even doing nothing with it) matters: without it, usdview/usdrecord's
/// default camera light gets inserted as a `distantLight` instead, with a
/// hardcoded intensity (hdx/taskController.cpp's DISTANT_LIGHT_INTENSITY =
/// 15000.0) calibrated for Storm's legacy lighting convention, not a
/// physically meaningful radiometric value - taken at face value by
/// _SyncPunctual, that reads as a wildly over-bright sun.
///
/// Known limitations, matching existing patterns elsewhere in this
/// delegate (mesh.cpp's Rprim-deletion no-op, material.cpp's
/// UsdPreviewSurface-only scope):
/// - No removal on Sprim deletion - Scene::lights/primitives have no
///   id-keyed removal API (unlike hdEmbree's AddLight/RemoveLight map).
/// - cylinderLight/meshLight/pluginLight/portalLight are not registered
///   as supported Sprim types - Mirage has no matching representation.
/// - An authored DomeLight inputs:texture:file (real HDR IBL) is not
///   translatable - Mirage v1.2.0 has no LoadProbeFromFile-equivalent,
///   only the analytic BakePreethamSky. Warned once, not silently ignored.
/// - Instanced rect/disk lights (via UsdGeomPointInstancer) are exploratory
///   - even hdEmbree's reference implementation states "no support for
///   instanced lights". See _SyncInstancer's doc comment.
/// - Mirage's eRect/eDisk primitives are deliberately double-sided (see
///   Intersection.h/Renderer.cpp's furnace-test comment), unlike UsdLux's
///   single-sided (-Z) emission convention - harmless here (no visibility/
///   energy bug, just a shape that's "on" from both sides).
class HdMirageLight final : public HdLight
{
public:
    HdMirageLight(SdfPath const &id, TfToken const &lightType);

    ~HdMirageLight() override = default;

    HdMirageLight(const HdMirageLight &) = delete;
    HdMirageLight &operator=(const HdMirageLight &) = delete;

    // True for every Sprim type token this class' constructor/Sync() knows
    // how to handle - shared by renderDelegate.cpp's SUPPORTED_SPRIM_TYPES/
    // CreateSprim/CreateFallbackSprim so the two stay in sync by
    // construction. Includes HdPrimTypeTokens->simpleLight (not a UsdLux
    // type - see Sync()'s handling of it) alongside the five real light
    // types.
    static bool IsSupportedLightType(TfToken const &typeId);

    void Sync(HdSceneDelegate *sceneDelegate,
              HdRenderParam *renderParam,
              HdDirtyBits *dirtyBits) override;

    HdDirtyBits GetInitialDirtyBitsMask() const override;

    void Finalize(HdRenderParam *renderParam) override;

private:
    void _SyncPunctual(HdSceneDelegate *sceneDelegate, HdMirageRenderParam *renderParam, Mirage::Scene &scene);
    void _SyncAreaShape(HdSceneDelegate *sceneDelegate, HdMirageRenderParam *renderParam, Mirage::Scene &scene);
    void _SyncDome(HdSceneDelegate *sceneDelegate, HdMirageRenderParam *renderParam, Mirage::Scene &scene);
    void _SyncInstancer(HdSceneDelegate *sceneDelegate, HdMirageRenderParam *renderParam, Mirage::Scene &scene);

    TfToken _lightType;

    // Exactly one of these is meaningful, selected by _lightType - "-1
    // until first successful Sync()" idiom matching HdMirageMaterial::
    // _sceneMaterialIndex.
    int _sceneLightIndex = -1; // index into Scene::lights (sphere/distant)
    int _primitiveIndex = -1;  // index into Scene::primitives (rect/disk, non-instanced)
    int _materialIndex = -1;   // synthesized emissive material (rect/disk, incl. instanced)
    bool _addedToScene = false;

    // Cached shape params for the instanced (PointInstancer-prototype)
    // rect/disk path - _SyncInstancer needs these but has no
    // Scene::primitives entry of its own to read them back from (the
    // isPrototype case - see mesh.cpp's identical convention for
    // _meshIndex/_materialIndex).
    float _rectWidth = 1.0f;
    float _rectHeight = 1.0f;
    float _diskRadius = 0.5f;

    bool _warnedUnsupportedDomeTexture = false;
};

PXR_NAMESPACE_CLOSE_SCOPE
