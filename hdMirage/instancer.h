#pragma once

#include <pxr/imaging/hd/instancer.h>
#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/tf/hashmap.h>
#include <pxr/base/tf/token.h>
#include <pxr/base/vt/array.h>
#include <pxr/base/vt/value.h>
#include <pxr/pxr.h>

PXR_NAMESPACE_OPEN_SCOPE

/// Hydra HdInstancer for UsdGeomPointInstancer. Computes one world-space
/// transform per instance assigned to a given prototype path, following the
/// same instanceTranslate/Rotate/Scale/Transform + instancerTransform
/// composition as Pixar's reference HdEmbree delegate (see
/// pxr/imaging/plugin/hdEmbree/instancer.cpp - HdEmbreeInstancer::
/// ComputeInstanceTransforms). The prototype Rprim itself (HdMirageMesh) is
/// what turns these transforms into a Mirage::PointInstancer and registers
/// it with the shared Mirage::Scene, since that's the only place a
/// prototype's Scene::meshes index/material index are available - Hydra's
/// instancer<->prototype relationship is only discoverable from the
/// prototype's own GetInstancerId(), not the other direction (see
/// HdInstancer.h's class doc comment) - so there's no way for this class to
/// enumerate "its" prototypes itself. See mesh.cpp's _SyncInstancer.
///
/// Deliberately out of scope, mirroring Mirage::PointInstancer's own v1
/// limits (see mirage/prims/PointInstancer.h):
///   - Nested instancers: a non-empty GetParentId() is not composed in -
///     ComputeInstanceTransforms() warns once and otherwise ignores it,
///     rather than the cartesian-product recursion HdEmbreeInstancer does.
///   - Non-uniform per-instance scale: Mirage::Transform has a single
///     uniform scale, not an anisotropic one - see mesh.cpp's
///     GfMatrixToMirageTransform, which averages a decomposed non-uniform
///     scale down to one.
///   - Per-instance material overrides: every instance of a given prototype
///     shares that prototype's one bound material (Mirage::PointInstancer::
///     materialIndex is a single value), same limit Mirage's own
///     PointInstancer struct documents.
class HdMirageInstancer final : public HdInstancer
{
public:
    HdMirageInstancer(HdSceneDelegate *delegate, SdfPath const &id);

    ~HdMirageInstancer() override = default;

    void Sync(HdSceneDelegate *sceneDelegate,
              HdRenderParam *renderParam,
              HdDirtyBits *dirtyBits) override;

    // One transform per instance assigned to `prototypeId` (i.e.
    // GetDelegate()->GetInstanceIndices(GetId(), prototypeId).size()
    // entries, in that order). `atShutterEnd` selects the end-of-shutter
    // primvar snapshot (see HasMotion()) for 2-sample instance motion blur;
    // ignored (falls back to the start-of-shutter snapshot) when
    // HasMotion() is false.
    VtMatrix4dArray ComputeInstanceTransforms(SdfPath const &prototypeId, bool atShutterEnd = false);

    // True only when every instance-transform primvar currently cached in
    // _primvarMap also has a matching end-of-shutter snapshot in
    // _primvarMapEnd - mirrors Mirage::Mesh::HasMotion()'s "malformed/
    // partial data degrades to no motion" convention. Prototype meshes
    // (mesh.cpp's _SyncInstancer) check this before populating
    // Mirage::PointInstancer::instanceEnd.
    bool HasMotion() const { return _haveMotion; }

private:
    void _SyncPrimvars(HdSceneDelegate *delegate, HdDirtyBits dirtyBits);

    // Latest cached value per bound instance-primvar (HdInstancerTokens'
    // instanceTranslations/instanceRotations/instanceScales/
    // instanceTransforms), keyed by primvar name - start-of-shutter sample
    // always present when the primvar is bound; _primvarMapEnd holds the
    // end-of-shutter sample only for primvars where the scene delegate
    // actually reported >= 2 time samples this Sync() (see _SyncPrimvars).
    TfHashMap<TfToken, VtValue, TfToken::HashFunctor> _primvarMap;
    TfHashMap<TfToken, VtValue, TfToken::HashFunctor> _primvarMapEnd;

    bool _haveMotion = false;
    bool _visible = true;

    // Set once ComputeInstanceTransforms() has warned about a non-empty
    // GetParentId() - avoids re-warning on every Sync()/render dispatch for
    // an interactively-rendered nested instancer.
    bool _warnedNestedInstancer = false;

    HdMirageInstancer(const HdMirageInstancer &) = delete;
    HdMirageInstancer &operator=(const HdMirageInstancer &) = delete;
};

PXR_NAMESPACE_CLOSE_SCOPE
