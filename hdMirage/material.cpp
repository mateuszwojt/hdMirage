#include "material.h"
#include "renderParam.h"

#include <pxr/base/gf/vec3f.h>
#include <pxr/base/tf/staticTokens.h>
#include <pxr/imaging/hd/material.h>
#include <pxr/imaging/hd/sceneDelegate.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/usd/sdf/assetPath.h>

#include <mirage/shaders/TextureLoader.h>

PXR_NAMESPACE_OPEN_SCOPE

// UsdPreviewSurface/UsdUVTexture are hardcoded here rather than pulled from a
// usdImaging tokens header - hdMirage doesn't currently link usdImaging, and
// these shader-node type/parameter names are effectively public API of the
// UsdPreviewSurface spec, not something expected to change.
TF_DEFINE_PRIVATE_TOKENS(
    _tokens,
    (UsdPreviewSurface)
    (UsdUVTexture)
    (diffuseColor)
    (roughness)
    (metallic)
    (opacity)
    (normal)
    (file)
    (sourceColorSpace)
    (sRGB)
    (raw)
);

HdMirageMaterial::HdMirageMaterial(SdfPath const &id)
    : HdMaterial(id)
{
}

HdDirtyBits HdMirageMaterial::GetInitialDirtyBitsMask() const
{
    return DirtyParams | DirtyResource;
}

void HdMirageMaterial::Finalize(HdRenderParam *renderParam)
{
}

namespace
{
    // Resolves `inputName` on `node` (within `network`) to a loaded texture,
    // if it's connected to a UsdUVTexture node - nullptr if unconnected, or
    // connected to something else (falls back to the node's own authored
    // scalar/color parameter in that case - see the caller). `space` is the
    // default decode (sRGB for diffuseColor, raw for roughness/metallic),
    // overridden by an authored sourceColorSpace if present.
    std::unique_ptr<Mirage::Texture> ResolveTextureInput(
        const HdMaterialNetwork2 &network, const HdMaterialNode2 &node, const TfToken &inputName,
        Mirage::TextureColorSpace space, std::string *outResolvedPath)
    {
        auto connIt = node.inputConnections.find(inputName);
        if (connIt == node.inputConnections.end() || connIt->second.empty())
            return nullptr;

        const HdMaterialConnection2 &conn = connIt->second.front();
        auto upstreamIt = network.nodes.find(conn.upstreamNode);
        if (upstreamIt == network.nodes.end())
            return nullptr;

        const HdMaterialNode2 &texNode = upstreamIt->second;
        if (texNode.nodeTypeId != _tokens->UsdUVTexture)
        {
            TF_WARN("HdMirageMaterial: input '%s' is connected to a '%s' node, not UsdUVTexture - "
                     "only direct UsdUVTexture bindings are supported, falling back to the scalar/color value",
                     inputName.GetText(), texNode.nodeTypeId.GetText());
            return nullptr;
        }

        auto fileIt = texNode.parameters.find(_tokens->file);
        if (fileIt == texNode.parameters.end() || !fileIt->second.IsHolding<SdfAssetPath>())
            return nullptr;

        const SdfAssetPath &assetPath = fileIt->second.UncheckedGet<SdfAssetPath>();
        // SdfAssetPath::GetResolvedPath() goes through USD's real asset
        // resolver (relative-to-layer resolution, search paths, any custom
        // resolver plugins the stage has configured) - never hand-roll
        // relative-path joining here, that's exactly the class of bug the
        // resolver exists to avoid. Fall back to the unresolved authored
        // path only if resolution genuinely produced nothing.
        std::string resolvedPath = assetPath.GetResolvedPath();
        if (resolvedPath.empty())
            resolvedPath = assetPath.GetAssetPath();
        if (resolvedPath.empty())
            return nullptr;

        auto csIt = texNode.parameters.find(_tokens->sourceColorSpace);
        if (csIt != texNode.parameters.end() && csIt->second.IsHolding<TfToken>())
        {
            TfToken cs = csIt->second.UncheckedGet<TfToken>();
            if (cs == _tokens->sRGB)
                space = Mirage::TextureColorSpace::eSRGB;
            else if (cs == _tokens->raw)
                space = Mirage::TextureColorSpace::eLinear;
        }

        auto tex = Mirage::LoadTextureFromFile(resolvedPath, space);
        if (!tex)
        {
            TF_WARN("HdMirageMaterial: failed to load texture '%s' (authored path '%s')",
                     resolvedPath.c_str(), assetPath.GetAssetPath().c_str());
            return nullptr;
        }

        *outResolvedPath = resolvedPath;
        return tex;
    }

    // Reads `paramName` off `node` as a texture (if connected to a
    // UsdUVTexture) or a scalar/color value (if authored directly),
    // registering any loaded texture in `scene` and writing the result into
    // `*textureIndex` / `*scalarOut` respectively. Mirrors the same
    // "texture replaces the value, not tints it" semantics for every input.
    void ResolveColorInput(HdMaterialNetwork2 const &network, HdMaterialNode2 const &node, TfToken const &paramName,
                            Mirage::Scene &scene, int *textureIndex, Mirage::Vec3 *colorOut)
    {
        std::string resolvedPath;
        if (auto tex = ResolveTextureInput(network, node, paramName, Mirage::TextureColorSpace::eSRGB, &resolvedPath))
        {
            *textureIndex = scene.FindOrAddTexture(resolvedPath, std::move(tex));
            return;
        }
        auto it = node.parameters.find(paramName);
        if (it != node.parameters.end() && it->second.IsHolding<GfVec3f>())
        {
            GfVec3f c = it->second.UncheckedGet<GfVec3f>();
            *colorOut = Mirage::Vec3(c[0], c[1], c[2]);
        }
    }

    void ResolveScalarInput(HdMaterialNetwork2 const &network, HdMaterialNode2 const &node, TfToken const &paramName,
                             Mirage::Scene &scene, int *textureIndex, float *scalarOut)
    {
        std::string resolvedPath;
        if (auto tex = ResolveTextureInput(network, node, paramName, Mirage::TextureColorSpace::eLinear, &resolvedPath))
        {
            *textureIndex = scene.FindOrAddTexture(resolvedPath, std::move(tex));
            return;
        }
        auto it = node.parameters.find(paramName);
        if (it != node.parameters.end() && it->second.IsHolding<float>())
            *scalarOut = it->second.UncheckedGet<float>();
    }

    // Tangent-space normal map input. Unlike ResolveColorInput/
    // ResolveScalarInput, there is no scalar fallback - an unconnected
    // `normal` input just leaves `*textureIndex` untouched (-1, Mirage's
    // documented "no perturbation" state; see NormalMapping.h/Material.h).
    // Always loaded as eLinear, never eSRGB - a normal map is not a color,
    // and NormalMapping.h's ApplyNormalMap expects the raw, un-decoded
    // [0,1] texel.
    void ResolveNormalInput(HdMaterialNetwork2 const &network, HdMaterialNode2 const &node, TfToken const &paramName,
                             Mirage::Scene &scene, int *textureIndex)
    {
        std::string resolvedPath;
        if (auto tex = ResolveTextureInput(network, node, paramName, Mirage::TextureColorSpace::eLinear, &resolvedPath))
        {
            *textureIndex = scene.FindOrAddTexture(resolvedPath, std::move(tex));
        }
    }
}

void HdMirageMaterial::_TranslateMaterial(HdSceneDelegate *sceneDelegate, HdMirageRenderParam *renderParam)
{
    Mirage::Scene &scene = renderParam->AcquireSceneForEdit();

    auto mat = std::make_unique<Mirage::Material>();

    VtValue vtMat = sceneDelegate->GetMaterialResource(GetId());
    if (vtMat.IsHolding<HdMaterialNetworkMap>())
    {
        const HdMaterialNetworkMap &networkMap = vtMat.UncheckedGet<HdMaterialNetworkMap>();
        bool isVolume = false;
        HdMaterialNetwork2 network2 = HdConvertToHdMaterialNetwork2(networkMap, &isVolume);

        auto termIt = network2.terminals.find(HdMaterialTerminalTokens->surface);
        if (termIt != network2.terminals.end())
        {
            auto nodeIt = network2.nodes.find(termIt->second.upstreamNode);
            if (nodeIt != network2.nodes.end() && nodeIt->second.nodeTypeId == _tokens->UsdPreviewSurface)
            {
                const HdMaterialNode2 &surfaceNode = nodeIt->second;
                ResolveColorInput(network2, surfaceNode, _tokens->diffuseColor, scene,
                                   &mat->albedoTextureIndex, &mat->color);
                ResolveScalarInput(network2, surfaceNode, _tokens->roughness, scene,
                                    &mat->roughnessTextureIndex, &mat->roughness);
                ResolveScalarInput(network2, surfaceNode, _tokens->metallic, scene,
                                    &mat->metallicTextureIndex, &mat->metallic);
                // `opacityThreshold` is deliberately not translated - Mirage's
                // opacity model is purely stochastic accept/reject (see
                // Material::opacity's doc comment), it has no hard-threshold
                // cutout mode to map that input onto.
                ResolveScalarInput(network2, surfaceNode, _tokens->opacity, scene,
                                    &mat->opacityTextureIndex, &mat->opacity);
                ResolveNormalInput(network2, surfaceNode, _tokens->normal, scene,
                                    &mat->normalTextureIndex);
            }
            else if (nodeIt != network2.nodes.end())
            {
                // Falls back to Mirage::Material()'s defaults (the pre-M10
                // hardcoded gold-ish material) - not a crash, just an
                // undiagnosable-without-this-warning wrong-looking render.
                TF_WARN("HdMirageMaterial %s: unsupported surface shader '%s' (only UsdPreviewSurface is "
                         "translated), using the default material",
                         GetId().GetText(), nodeIt->second.nodeTypeId.GetText());
            }
        }
    }

    // FindOrAddMaterial dedups by name but does NOT update an
    // already-registered entry's content (that's not its job - see
    // Scene::FindOrAddMaterial) - so a resync (e.g. a live param edit) must
    // mutate the existing Scene::materials slot in place via GetMaterial(),
    // not call FindOrAddMaterial again (which would silently discard the
    // freshly re-translated `mat` and keep serving the stale first-sync
    // values). Only the very first sync registers a new slot.
    if (_sceneMaterialIndex >= 0)
    {
        if (Mirage::Material *existing = scene.GetMaterial(_sceneMaterialIndex))
            *existing = *mat;
    }
    else
    {
        _sceneMaterialIndex = scene.FindOrAddMaterial(GetId().GetString(), std::move(mat));
    }

    // A material's own content changing (not just which mesh binds it) still
    // needs VulkanRenderer to re-upload, since it has no finer-grained
    // dirty-tracking than "re-upload everything".
    renderParam->MarkSceneStructurallyDirty();
}

void HdMirageMaterial::Sync(HdSceneDelegate *sceneDelegate, HdRenderParam *renderParam, HdDirtyBits *dirtyBits)
{
    auto mirageRenderParam = static_cast<HdMirageRenderParam *>(renderParam);

    if ((*dirtyBits) & (DirtyParams | DirtyResource))
    {
        _TranslateMaterial(sceneDelegate, mirageRenderParam);
    }

    *dirtyBits = Clean;
}

PXR_NAMESPACE_CLOSE_SCOPE
