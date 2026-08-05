#include "instancer.h"

#include <pxr/imaging/hd/sceneDelegate.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/base/gf/quatd.h>
#include <pxr/base/gf/vec3d.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/base/gf/vec4f.h>
#include <pxr/base/vt/types.h>

PXR_NAMESPACE_OPEN_SCOPE

HdMirageInstancer::HdMirageInstancer(HdSceneDelegate *delegate, SdfPath const &id)
    : HdInstancer(delegate, id)
{
}

void HdMirageInstancer::Sync(HdSceneDelegate *sceneDelegate, HdRenderParam *renderParam, HdDirtyBits *dirtyBits)
{
    if (*dirtyBits & HdChangeTracker::DirtyVisibility)
    {
        _visible = sceneDelegate->GetVisible(GetId());
    }

    // Make sure the instancer's own instance-index/primvar state is up to
    // date before its prototypes (mesh.cpp's _SyncInstancer) read it - same
    // base-class helper HdEmbreeInstancer relies on for this.
    _UpdateInstancer(sceneDelegate, dirtyBits);

    if (HdChangeTracker::IsAnyPrimvarDirty(*dirtyBits, GetId()))
    {
        _SyncPrimvars(sceneDelegate, *dirtyBits);
    }
}

void HdMirageInstancer::_SyncPrimvars(HdSceneDelegate *delegate, HdDirtyBits dirtyBits)
{
    HD_TRACE_FUNCTION();

    SdfPath const &id = GetId();
    HdPrimvarDescriptorVector primvars = delegate->GetPrimvarDescriptors(id, HdInterpolationInstance);

    for (HdPrimvarDescriptor const &pv : primvars)
    {
        if (!HdChangeTracker::IsPrimvarDirty(dirtyBits, id, pv.name))
            continue;

        // 2-sample time query, mirroring mesh.cpp's deforming-motion-blur
        // SamplePrimvar block: sample 0 is start-of-shutter (always cached,
        // even for a single-time-sample/static instancer), the last sample
        // (if a distinct 2nd one exists) is end-of-shutter.
        constexpr size_t maxSamples = 2;
        float sampleTimes[maxSamples];
        VtValue sampleValues[maxSamples];
        size_t numSamples = delegate->SamplePrimvar(id, pv.name, maxSamples, sampleTimes, sampleValues);

        if (numSamples == 0)
            continue;

        _primvarMap[pv.name] = sampleValues[0];

        if (numSamples >= 2)
            _primvarMapEnd[pv.name] = sampleValues[numSamples - 1];
        else
            _primvarMapEnd.erase(pv.name);
    }

    // Recomputed from current map state (not just what was dirty this pass)
    // - a primvar cached from an earlier Sync() that never had motion data
    // must not be silently forgotten about just because a different primvar
    // was the one that changed this time.
    _haveMotion = !_primvarMap.empty();
    for (auto const &kv : _primvarMap)
    {
        if (_primvarMapEnd.find(kv.first) == _primvarMapEnd.end())
        {
            _haveMotion = false;
            break;
        }
    }
}

VtMatrix4dArray HdMirageInstancer::ComputeInstanceTransforms(SdfPath const &prototypeId, bool atShutterEnd)
{
    HD_TRACE_FUNCTION();

    if (!_visible)
        return {};

    auto const &primvarMap = (atShutterEnd && _haveMotion) ? _primvarMapEnd : _primvarMap;

    GfMatrix4d instancerTransform = GetDelegate()->GetInstancerTransform(GetId());
    VtIntArray instanceIndices = GetDelegate()->GetInstanceIndices(GetId(), prototypeId);

    VtMatrix4dArray transforms(instanceIndices.size());
    for (size_t i = 0; i < instanceIndices.size(); ++i)
    {
        transforms[i] = instancerTransform;
    }

    // "instanceTranslations" - a translation vector per index.
    auto translateIt = primvarMap.find(HdInstancerTokens->instanceTranslations);
    if (translateIt != primvarMap.end() && translateIt->second.IsHolding<VtVec3fArray>())
    {
        VtVec3fArray const &data = translateIt->second.UncheckedGet<VtVec3fArray>();
        for (size_t i = 0; i < instanceIndices.size(); ++i)
        {
            int idx = instanceIndices[i];
            if (idx < 0 || static_cast<size_t>(idx) >= data.size())
                continue;
            GfMatrix4d m(1);
            m.SetTranslate(GfVec3d(data[idx]));
            transforms[i] = m * transforms[i];
        }
    }

    // "instanceRotations" - a quaternion (real, i, j, k) per index.
    auto rotateIt = primvarMap.find(HdInstancerTokens->instanceRotations);
    if (rotateIt != primvarMap.end() && rotateIt->second.IsHolding<VtVec4fArray>())
    {
        VtVec4fArray const &data = rotateIt->second.UncheckedGet<VtVec4fArray>();
        for (size_t i = 0; i < instanceIndices.size(); ++i)
        {
            int idx = instanceIndices[i];
            if (idx < 0 || static_cast<size_t>(idx) >= data.size())
                continue;
            GfVec4f const &q = data[idx];
            GfMatrix4d m(1);
            m.SetRotate(GfQuatd(q[0], GfVec3d(q[1], q[2], q[3])));
            transforms[i] = m * transforms[i];
        }
    }

    // "instanceScales" - an axis-aligned scale vector per index.
    auto scaleIt = primvarMap.find(HdInstancerTokens->instanceScales);
    if (scaleIt != primvarMap.end() && scaleIt->second.IsHolding<VtVec3fArray>())
    {
        VtVec3fArray const &data = scaleIt->second.UncheckedGet<VtVec3fArray>();
        for (size_t i = 0; i < instanceIndices.size(); ++i)
        {
            int idx = instanceIndices[i];
            if (idx < 0 || static_cast<size_t>(idx) >= data.size())
                continue;
            GfMatrix4d m(1);
            m.SetScale(GfVec3d(data[idx]));
            transforms[i] = m * transforms[i];
        }
    }

    // "instanceTransforms" - a full 4x4 matrix per index.
    auto xformIt = primvarMap.find(HdInstancerTokens->instanceTransforms);
    if (xformIt != primvarMap.end() && xformIt->second.IsHolding<VtMatrix4dArray>())
    {
        VtMatrix4dArray const &data = xformIt->second.UncheckedGet<VtMatrix4dArray>();
        for (size_t i = 0; i < instanceIndices.size(); ++i)
        {
            int idx = instanceIndices[i];
            if (idx < 0 || static_cast<size_t>(idx) >= data.size())
                continue;
            transforms[i] = data[idx] * transforms[i];
        }
    }

    if (!GetParentId().IsEmpty() && !_warnedNestedInstancer)
    {
        TF_WARN("HdMirageInstancer %s: nested instancers are not supported - "
                 "parent instancer '%s' transform is not applied, instances "
                 "may be positioned incorrectly",
                 GetId().GetText(), GetParentId().GetText());
        _warnedNestedInstancer = true;
    }

    return transforms;
}

PXR_NAMESPACE_CLOSE_SCOPE
