#include "mesh.h"

#include "material.h"
#include "renderDelegate.h"
#include "renderParam.h"
#include "renderPass.h"

#include <pxr/imaging/hd/meshUtil.h>
#include <pxr/imaging/hd/renderIndex.h>
#include <pxr/imaging/hd/smoothNormals.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/imaging/hd/types.h>
#include <pxr/imaging/pxOsd/tokens.h>

#include <sstream>
#include <iostream>

#include "mirage/utils/Util.h"

PXR_NAMESPACE_OPEN_SCOPE

HdMirageMesh::HdMirageMesh(
    SdfPath const &id)
    : HdMesh(id), _smoothNormals(false)
{
    _mesh = std::make_unique<Mirage::Mesh>();
}

void HdMirageMesh::Finalize(HdRenderParam *renderParam)
{
    // HdMirageRprimBase::Finalize(static_cast<HdMirageRenderParam*>(renderParam));
}

HdDirtyBits
HdMirageMesh::GetInitialDirtyBitsMask() const
{
    // The initial dirty bits control what data is available on the first
    // run through _PopulateRtMesh(), so it should list every data item
    // that _PopulateRtMesh requests.
    int mask = HdChangeTracker::Clean | HdChangeTracker::InitRepr | HdChangeTracker::DirtyPoints | HdChangeTracker::DirtyTopology | HdChangeTracker::DirtyCullStyle | HdChangeTracker::DirtyDoubleSided | HdChangeTracker::DirtyDisplayStyle | HdChangeTracker::DirtySubdivTags | HdChangeTracker::DirtyPrimvar | HdChangeTracker::DirtyNormals | HdChangeTracker::DirtyInstancer | HdChangeTracker::DirtyInstanceIndex | HdChangeTracker::DirtyMaterialId
        // | HdMirageRprimBase::ProcessedDirtyBits()
        ;

    return (HdDirtyBits)mask;
}

HdDirtyBits
HdMirageMesh::_PropagateDirtyBits(HdDirtyBits bits) const
{
    return bits;
}

void HdMirageMesh::_InitRepr(
    TfToken const &reprName,
    HdDirtyBits *dirtyBits)
{
    TF_UNUSED(dirtyBits);

    // Create an empty repr.
    _ReprVector::iterator it = std::find_if(
        _reprs.begin(), _reprs.end(), _ReprComparator(reprName));
    if (it == _reprs.end())
    {
        _reprs.emplace_back(reprName, HdReprSharedPtr());
    }
}

void HdMirageMesh::Sync(
    HdSceneDelegate *sceneDelegate,
    HdRenderParam *renderParam,
    HdDirtyBits *dirtyBits,
    TfToken const &reprName)
{
    HD_TRACE_FUNCTION();
    HF_MALLOC_TAG_FUNCTION();

    // XXX: Meshes can have multiple reprs; this is done, for example, when
    // the drawstyle specifies different rasterizing modes between front faces
    // and back faces. With raytracing, this concept makes less sense, but
    // combining semantics of two HdMeshReprDesc is tricky in the general case.
    // For now, HdMirageMesh only respects the first desc; this should be fixed.
    _MeshReprConfig::DescArray descs = _GetReprDesc(reprName);
    const HdMeshReprDesc &desc = descs[0];

    // Pull top-level state out of the render param.
    auto mirageRenderParam = static_cast<HdMirageRenderParam *>(renderParam);
    Mirage::Scene &scene = mirageRenderParam->AcquireSceneForEdit();

    /* The base rprim class tracks this but does not update it itself. */
    if (HdChangeTracker::IsVisibilityDirty(*dirtyBits, GetId()))
    {
        _UpdateVisibility(sceneDelegate, dirtyBits);
    }

    // Check if this is a new mesh or if we need to update an existing one
    bool isNew = (*dirtyBits & HdChangeTracker::DirtyPoints) ||
                 (*dirtyBits & HdChangeTracker::DirtyTopology);

    // If the mesh is dirty, update its geometry first. Points/topology come
    // straight from USD in local (object) space - the transform below must
    // be applied to this freshly-populated vertex data, not before it
    // exists. Mesh::Transform() mutates vertices in place, so applying it
    // to a not-yet-populated (or, after the first sync, already-moved-out)
    // _mesh is a silent no-op and every mesh would render at local-space
    // coordinates instead of its real world placement.
    if (HdChangeTracker::IsPrimvarDirty(*dirtyBits, GetId(), HdTokens->points) ||
        HdChangeTracker::IsTopologyDirty(*dirtyBits, GetId()) ||
        HdChangeTracker::IsPrimvarDirty(*dirtyBits, GetId(), HdTokens->normals))
    {
        _PopulateRtMesh(sceneDelegate, mirageRenderParam, scene, dirtyBits, desc);
    }

    // Update the mesh data
    if (isNew || (*dirtyBits & HdChangeTracker::DirtyTransform))
    {
        // Get the transform matrix
        GfMatrix4d transform = sceneDelegate->GetTransform(GetId());

        // After the first sync, _mesh has been moved into the scene - the
        // live mesh to transform is _sceneMeshPtr, mirroring
        // _PopulateRtMesh's own target-selection logic.
        Mirage::Mesh *targetMesh = _addedToScene ? _sceneMeshPtr : _mesh.get();

        // Apply transform to the mesh
        if (targetMesh)
        {
            // Convert GfMatrix4d to Mirage matrix. GfMatrix4d is row-vector
            // convention (v' = v * M, translation in row 3); Mirage::Mat44 is
            // column-vector convention (v' = M * v, translation in column 3).
            // Feeding the entries straight across (row i, col j -> row i,
            // col j) reuses the same numbers under the opposite convention,
            // i.e. builds the transpose of the intended transform - which
            // for an affine matrix strands the real translation in the
            // matrix's unused projective row instead of the translation
            // column, so every mesh loses its placement and renders at its
            // own local origin. Transpose on the way in so the result
            // matches what TransformPoint/TransformVector expect.
            Mirage::Mat44 matrix = Mirage::Mat44(
                static_cast<float>(transform[0][0]), static_cast<float>(transform[1][0]),
                static_cast<float>(transform[2][0]), static_cast<float>(transform[3][0]),
                static_cast<float>(transform[0][1]), static_cast<float>(transform[1][1]),
                static_cast<float>(transform[2][1]), static_cast<float>(transform[3][1]),
                static_cast<float>(transform[0][2]), static_cast<float>(transform[1][2]),
                static_cast<float>(transform[2][2]), static_cast<float>(transform[3][2]),
                static_cast<float>(transform[0][3]), static_cast<float>(transform[1][3]),
                static_cast<float>(transform[2][3]), static_cast<float>(transform[3][3]));

            targetMesh->Transform(matrix);

            // HdMirageRenderer::Render() (see renderer.cpp) already refreshes
            // every primitive's GeometryFromMesh view and rebuilds BVHs once
            // it observes the scene version bump below - no need to
            // duplicate that here.
            mirageRenderParam->MarkSceneStructurallyDirty();
        }
    }

    // Handle material binding
    if ((*dirtyBits) & HdChangeTracker::DirtyMaterialId)
    {
        // Get material path
        SdfPath materialId = sceneDelegate->GetMaterialId(GetId());

        // Apply material to mesh if available. _addedToScene must already be
        // true here for _primitiveIndex to be valid - true in the common
        // case, since DirtyPoints/DirtyTopology are set alongside
        // DirtyMaterialId on a prim's first sync (GetInitialDirtyBitsMask)
        // and are handled earlier in this same Sync() call, but guarded
        // explicitly rather than assumed for any Hydra ordering this
        // implementation hasn't been exercised against.
        //
        // Note: sceneDelegate->GetMaterialId() returning an empty path here
        // does not necessarily mean "no material bound" - USD requires
        // UsdShadeMaterialBindingAPI to be formally applied (via
        // UsdShadeMaterialBindingAPI::Apply()) on a prim for Hydra's
        // scene-index-based material-binding discovery to report a
        // `material:binding` relationship, even though direct
        // UsdShadeMaterialBindingAPI queries against the stage resolve it
        // regardless (confirmed empirically: USD itself warns "Found
        // material bindings on prim... but MaterialBindingAPI is not applied
        // on the prim" for such assets). This is a USD/Hydra behavior, not
        // specific to this render delegate - any Hydra render delegate sees
        // the same empty GetMaterialId() for a non-schema-compliant binding.
        if (!materialId.IsEmpty() && _addedToScene)
        {
            // Hydra does not generally guarantee a material Sprim's Sync()
            // has already run before a mesh Rprim that binds it, in the same
            // pass - if it hasn't yet, GetSceneMaterialIndex() below reads -1
            // (never synced) and this primitive keeps using the CPU
            // renderer's default-material fallback (Renderer.cpp's
            // ResolveMaterial) for one more frame, not a crash. Not
            // investigated further here - see the plan's risk register.
            HdRenderIndex &renderIndex = sceneDelegate->GetRenderIndex();
            const HdMirageMaterial *mat = static_cast<const HdMirageMaterial *>(
                renderIndex.GetSprim(HdPrimTypeTokens->material, materialId));
            if (mat)
            {
                Mirage::Primitive &prim = scene.primitives[_primitiveIndex];
                prim.materialIndex = mat->GetSceneMaterialIndex();
                mirageRenderParam->MarkSceneStructurallyDirty();
            }
        }
    }

    // Clean the dirty bits
    *dirtyBits &= ~HdChangeTracker::AllSceneDirtyBits;
}

void HdMirageMesh::_PopulateRtMesh(
    HdSceneDelegate *sceneDelegate,
    HdMirageRenderParam *renderParam,
    Mirage::Scene &scene,
    HdDirtyBits *dirtyBits,
    HdMeshReprDesc const &desc)
{
    SdfPath const &id = GetId();

    // First check for existing primvars and indices.
    bool pointsExists = false;
    HdPrimvarDescriptorVector primvars =
        GetPrimvarDescriptors(sceneDelegate, HdInterpolationVertex);
    for (HdPrimvarDescriptor const &pv : primvars)
    {
        if (pv.name == HdTokens->points)
        {
            pointsExists = true;
        }
    }

    // If points exist and topology is dirty, we need to update the mesh
    if (pointsExists && (*dirtyBits & HdChangeTracker::DirtyPoints))
    {
        VtValue value = sceneDelegate->Get(id, HdTokens->points);
        if (value.IsHolding<VtVec3fArray>())
        {
            _points = value.UncheckedGet<VtVec3fArray>();
        }
    }

    // UV primvar ("st" is UsdPreviewSurface's documented default primvar
    // name for its UsdPrimvarReader_float2-bound texture coordinate input -
    // hardcoded here rather than resolved from the actual material network's
    // primvar binding, so a differently-named UV set silently isn't picked
    // up; see the plan's Deferrals). Both HdInterpolationVertex and
    // HdInterpolationFaceVarying are checked - box-mapped/hard-seam UVs are
    // routinely authored face-varying (the same point gets a different UV
    // per adjacent face), which vertex interpolation can't represent at all.
    // See _triangulatedFaceVaryingUVs below for how the face-varying case is
    // actually consumed (it needs the mesh unwelded, unlike vertex UVs).
    if (*dirtyBits & HdChangeTracker::DirtyPrimvar)
    {
        static const TfToken stToken("st");

        bool stIsVertex = false;
        for (HdPrimvarDescriptor const &pv : primvars)
        {
            if (pv.name == stToken)
            {
                stIsVertex = true;
                break;
            }
        }

        bool stIsFaceVarying = false;
        if (!stIsVertex)
        {
            HdPrimvarDescriptorVector fvPrimvars = GetPrimvarDescriptors(sceneDelegate, HdInterpolationFaceVarying);
            for (HdPrimvarDescriptor const &pv : fvPrimvars)
            {
                if (pv.name == stToken)
                {
                    stIsFaceVarying = true;
                    break;
                }
            }
        }

        if ((stIsVertex || stIsFaceVarying) && HdChangeTracker::IsPrimvarDirty(*dirtyBits, id, stToken))
        {
            VtValue value = sceneDelegate->Get(id, stToken);
            if (value.IsHolding<VtVec2fArray>())
            {
                _uvs = value.UncheckedGet<VtVec2fArray>();
                _uvsAreFaceVarying = stIsFaceVarying;
            }
            else
            {
                TF_WARN("HdMirageMesh %s: 'st' primvar is not a VtVec2fArray, ignoring", id.GetText());
            }
        }
    }

    // Update topology
    if (*dirtyBits & HdChangeTracker::DirtyTopology)
    {
        // Get mesh topology from the scene delegate
        HdMeshTopology topology = GetMeshTopology(sceneDelegate);
        _topology = topology;
        _faceVertexIndices = topology.GetFaceVertexIndices();

        // Triangulate the mesh if needed
        if (!topology.GetFaceVertexCounts().empty())
        {
            HdMeshUtil meshUtil(&topology, id);
            meshUtil.ComputeTriangleIndices(&_triangulatedIndices,
                                            &_trianglePrimitiveParams);
        }

        // ComputeSmoothNormals below needs this table built from the
        // current topology - left unbuilt, it's empty, so
        // ComputeSmoothNormals returns fewer normals than points (often
        // zero). Mesh::Transform() assumes normals.size() == vertices.size()
        // and indexes both in lockstep, so that mismatch is a
        // null/out-of-bounds access there, not merely wrong shading.
        _adjacency.BuildAdjacencyTable(&_topology);
    }

    // Triangulate the raw face-varying "st" (if that's what was authored)
    // into one UV per *triangle corner*, matching _triangulatedIndices'
    // triangle order/count exactly (3 consecutive entries per triangle).
    // Recomputed whenever either topology or the primvar itself changed,
    // since this depends on both and they aren't always dirty together.
    if ((*dirtyBits & (HdChangeTracker::DirtyTopology | HdChangeTracker::DirtyPrimvar)) &&
        _uvsAreFaceVarying && !_uvs.empty() && !_triangulatedIndices.empty())
    {
        HdMeshUtil meshUtil(&_topology, id);
        VtValue triangulated;
        HdMeshComputationResult result = meshUtil.ComputeTriangulatedFaceVaryingPrimvar(
            _uvs.cdata(), (int)_uvs.size(), HdTypeFloatVec2, &triangulated);

        if (result == HdMeshComputationResult::Success && triangulated.IsHolding<VtVec2fArray>())
        {
            _triangulatedFaceVaryingUVs = triangulated.UncheckedGet<VtVec2fArray>();
        }
        else if (result == HdMeshComputationResult::Unchanged)
        {
            // "Same as input" - the input was already in triangulated,
            // per-corner form (e.g. a mesh with all-triangle faces already).
            _triangulatedFaceVaryingUVs = _uvs;
        }
        else
        {
            TF_WARN("HdMirageMesh %s: failed to triangulate face-varying 'st' primvar, ignoring", id.GetText());
            _triangulatedFaceVaryingUVs = VtVec2fArray();
        }
    }

    // Compute normals if needed
    if ((_smoothNormals || ((*dirtyBits) & HdChangeTracker::DirtyNormals)) &&
        !_points.empty() && !_triangulatedIndices.empty())
    {

        _computedNormals = Hd_SmoothNormals::ComputeSmoothNormals(
            &_adjacency, _points.size(), _points.data());
    }

    // Update the Mirage mesh with new data.
    //
    // On the first sync, _mesh (still owned by this HdMirageMesh) is
    // populated and handed to the scene via AddMesh(std::move(_mesh)), which
    // leaves _mesh null from then on. Any later sync that re-enters this
    // branch (an animated mesh, a points/topology edit, ...) must not touch
    // the now-null _mesh again - it repopulates the already scene-owned mesh
    // in place via the cached _sceneMeshPtr instead, and refreshes the
    // existing primitive's geometry view rather than adding a duplicate
    // primitive/mesh pair to the scene.
    if (!_points.empty() && !_triangulatedIndices.empty())
    {
        Mirage::Mesh *targetMesh = _addedToScene ? _sceneMeshPtr : _mesh.get();

        targetMesh->vertices.clear();
        targetMesh->indices.clear();
        targetMesh->normals.clear();
        targetMesh->uvs.clear();

        bool useFaceVaryingUVs = _uvsAreFaceVarying &&
                                  _triangulatedFaceVaryingUVs.size() == _triangulatedIndices.size() * 3;

        if (useFaceVaryingUVs)
        {
            // Face-varying UVs can assign a different UV to the same point on
            // each face that references it (e.g. box-mapped cube UVs - this
            // is exactly why they're face-varying and not vertex-
            // interpolated in the first place). Mirage::Mesh has one UV per
            // *vertex*, so representing this requires fully unwelding the
            // mesh into one vertex per triangle corner (positions/normals
            // duplicated wherever a point is shared across faces), with a
            // trivial identity index buffer. This trades away the point-
            // welded vertex buffer's smaller size for correctness - a
            // texture that needs face-varying UVs to look right (the common
            // case for anything box/seam-mapped) is worth more than the
            // memory savings here.
            targetMesh->vertices.reserve(_triangulatedIndices.size() * 3);
            targetMesh->normals.reserve(_triangulatedIndices.size() * 3);
            targetMesh->uvs.reserve(_triangulatedIndices.size() * 3);
            targetMesh->indices.reserve(_triangulatedIndices.size() * 3);

            int cornerIdx = 0;
            for (const GfVec3i &tri : _triangulatedIndices)
            {
                for (int c = 0; c < 3; ++c)
                {
                    int pointIndex = tri[c];
                    const GfVec3f &point = _points[pointIndex];
                    targetMesh->vertices.push_back(Mirage::Vec3(point[0], point[1], point[2]));

                    if (!_computedNormals.empty())
                    {
                        const GfVec3f &n = _computedNormals[pointIndex];
                        targetMesh->normals.push_back(Mirage::Vec3(n[0], n[1], n[2]));
                    }

                    const GfVec2f &uv = _triangulatedFaceVaryingUVs[cornerIdx];
                    targetMesh->uvs.push_back(Mirage::Vec2(uv[0], uv[1]));

                    targetMesh->indices.push_back(cornerIdx);
                    ++cornerIdx;
                }
            }
        }
        else
        {
            // Point-welded path (no UVs, or vertex-interpolated UVs - one
            // value per point, no unwelding needed).
            for (const GfVec3f &point : _points)
            {
                targetMesh->vertices.push_back(Mirage::Vec3(point[0], point[1], point[2]));
            }

            // Add UVs, only if there's exactly one per vertex - a mismatched
            // count (e.g. a stale _uvs from before a topology change) would
            // desync PrimitiveIntersect's index-based uv0/uv1/uv2 lookup from
            // the actual vertex/index data, which is worse than having no
            // UVs at all (silently wrong texture coordinates vs. no
            // texturing).
            if (!_uvsAreFaceVarying && _uvs.size() == _points.size())
            {
                for (const GfVec2f &uv : _uvs)
                {
                    targetMesh->uvs.push_back(Mirage::Vec2(uv[0], uv[1]));
                }
            }

            // Add triangles
            for (const GfVec3i &indices : _triangulatedIndices)
            {
                targetMesh->indices.push_back(indices[0]);
                targetMesh->indices.push_back(indices[1]);
                targetMesh->indices.push_back(indices[2]);
            }

            // Add normals if available
            if (!_computedNormals.empty())
            {
                for (const GfVec3f &normal : _computedNormals)
                {
                    targetMesh->normals.push_back(Mirage::Vec3(normal[0], normal[1], normal[2]));
                }
            }
        }

        // Don't build mesh BVH here - it will be built after scene BVH.
        // This avoids race conditions between mesh and scene BVH construction.
        if (_addedToScene)
        {
            // Refresh the existing primitive's geometry view in place; no new
            // primitive/mesh is added to the scene on repeat syncs.
            scene.primitives[_primitiveIndex].mesh = Mirage::GeometryFromMesh(targetMesh);
        }
        else
        {
            Mirage::Primitive primitive;
            primitive.type = Mirage::eMesh;
            primitive.mesh = Mirage::GeometryFromMesh(targetMesh);
            primitive.hydraId = GetPrimId();

            scene.AddPrimitive(primitive);
            _primitiveIndex = scene.primitives.size() - 1;

            scene.AddMesh(std::move(_mesh));
            _sceneMeshPtr = targetMesh;
            _addedToScene = true;
        }

        // Geometry actually changed either way (first add or in-place
        // update) - tell HdMirageRenderer it needs to recreate/re-upload the
        // active backend on the next dispatch.
        renderParam->MarkSceneStructurallyDirty();
    }

    // Clear dirty bits
    *dirtyBits &= ~(HdChangeTracker::DirtyPoints |
                    HdChangeTracker::DirtyTopology |
                    HdChangeTracker::DirtyNormals);
}

PXR_NAMESPACE_CLOSE_SCOPE