#pragma once

#include <pxr/imaging/hd/enums.h>
#include <pxr/imaging/hd/mesh.h>
#include <pxr/imaging/hd/vertexAdjacency.h>
#include <pxr/pxr.h>

#include <mirage/core/Scene.h>
#include <mirage/prims/Mesh.h>

PXR_NAMESPACE_OPEN_SCOPE

class HdMirageRenderParam;
class HdMirageInstancer;

class HdMirageMesh final : public HdMesh /*, public HdMirageRprimBase*/
{
public:
    HdMirageMesh(SdfPath const &id);

    virtual ~HdMirageMesh() = default;

    virtual void Finalize(HdRenderParam *renderParam) override;

    virtual void Sync(HdSceneDelegate *sceneDelegate,
                      HdRenderParam *renderParam,
                      HdDirtyBits *dirtyBits,
                      TfToken const &reprName) override;

    virtual HdDirtyBits GetInitialDirtyBitsMask() const override;

    // Mirage::Mesh* GetMirageMesh() { return _mesh; }

protected:
    virtual HdDirtyBits _PropagateDirtyBits(HdDirtyBits bits) const override;

    virtual void _InitRepr(TfToken const &reprName,
                           HdDirtyBits *dirtyBits) override;

private:
    // Populate the geometry object based on scene data.
    void _PopulateRtMesh(HdSceneDelegate *sceneDelegate,
                         HdMirageRenderParam *renderParam,
                         Mirage::Scene &scene,
                         HdDirtyBits *dirtyBits,
                         HdMeshReprDesc const &desc);

    // (Re-)registers a Mirage::PointInstancer covering this mesh's
    // instances, when this mesh is a UsdGeomPointInstancer prototype
    // (GetInstancerId() non-empty) - see Sync()'s instancing block and
    // instancer.h's class doc comment for why the prototype (not
    // HdMirageInstancer) is what builds and adds the Scene entry.
    void _SyncInstancer(HdSceneDelegate *sceneDelegate,
                        HdMirageRenderParam *renderParam,
                        Mirage::Scene &scene);

private:
    // Cached scene data. VtArrays are reference counted, so as long as we
    // only call const accessors keeping them around doesn't incur a buffer
    // copy.
    HdMeshTopology _topology;
    VtIntArray _faceVertexIndices;
    VtVec3fArray _points;

    // End-of-shutter vertex snapshot for deforming (2-keyframe) motion blur,
    // parallel to _points (same index space) - see the SamplePrimvar block
    // in _PopulateRtMesh. Empty (the default) means "static mesh, no
    // deformation", mirroring Mirage::Mesh::verticesEnd/HasMotion()'s own
    // convention; only non-empty when the scene delegate reported >= 2 time
    // samples of matching size for this prim's "points" primvar.
    VtVec3fArray _pointsEnd;

    // "st" UV primvar - see _PopulateRtMesh's UV block. Two representations
    // are needed because face-varying UVs (one value per face corner, e.g.
    // box-mapped UVs where the same point has a different coordinate on each
    // adjacent face) can't be represented by Mirage::Mesh's one-UV-per-vertex
    // layout without fully unwelding the mesh - vertex-interpolated UVs (one
    // per point) don't need that. _uvs holds whichever was authored, in its
    // *raw*, pre-triangulation form; _uvsAreFaceVarying says which it is.
    // _triangulatedFaceVaryingUVs (below) is the triangulated, per-triangle-
    // corner form actually used when _uvsAreFaceVarying is true.
    VtVec2fArray _uvs;
    bool _uvsAreFaceVarying = false;
    VtVec2fArray _triangulatedFaceVaryingUVs;

    VtVec3iArray _triangulatedIndices;
    VtIntArray _trianglePrimitiveParams;
    VtVec3fArray _computedNormals;

    Hd_VertexAdjacency _adjacency;
    bool _smoothNormals;

    std::unique_ptr<Mirage::Mesh> _mesh;

    // Set once this mesh's data has been handed to the scene (Mirage::Scene
    // owns _mesh's Mirage::Mesh after that point via AddMesh's std::move, so
    // _mesh itself becomes null and must not be touched again). _sceneMeshPtr
    // is a raw, non-owning pointer to that now-scene-owned Mirage::Mesh
    // (stable: Scene::meshes reallocating its unique_ptr<Mesh> vector does not
    // move the pointed-to heap Mesh object), used to mutate geometry in place
    // on subsequent syncs instead of re-adding a duplicate primitive/mesh.
    // _primitiveIndex is an index (not a pointer - Scene::primitives is a
    // std::vector<Primitive> by value, so pointers into it are invalidated by
    // later AddPrimitive calls from other meshes) into scene.primitives for
    // the Primitive this mesh added.
    bool _addedToScene = false;
    Mirage::Mesh *_sceneMeshPtr = nullptr;
    size_t _primitiveIndex = 0;

    // Index into Scene::meshes (Scene::AddMesh's return value) - stable
    // across resyncs since scene.meshes reallocating its unique_ptr<Mesh>
    // vector never invalidates an already-assigned index. -1 until the
    // first successful add. Only meaningful once _addedToScene is true;
    // used to populate Mirage::PointInstancer::meshIndex when this mesh is
    // a UsdGeomPointInstancer prototype (see _SyncInstancer) - unused
    // (harmless) for a non-prototype mesh.
    int32_t _meshIndex = -1;

    // Cached Scene::materials index for this mesh's bound material (see the
    // DirtyMaterialId handling in Sync()) - kept here in addition to (not
    // instead of) scene.primitives[_primitiveIndex].materialIndex because a
    // prototype mesh has no Scene::primitives entry of its own for
    // HdMirageInstancer to read a material index from.
    int32_t _materialIndex = -1;

    // This class does not support copying.
    HdMirageMesh(const HdMirageMesh &) = delete;
    HdMirageMesh &operator=(const HdMirageMesh &) = delete;
};

PXR_NAMESPACE_CLOSE_SCOPE