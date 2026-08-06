#include "material.h"
#include "renderParam.h"

#include <pxr/base/gf/vec3f.h>
#include <pxr/base/tf/staticTokens.h>
#include <pxr/imaging/hd/material.h>
#include <pxr/imaging/hd/sceneDelegate.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/usd/sdf/assetPath.h>

#include <mirage/shaders/TextureLoader.h>

#include <algorithm>
#include <cctype>
#include <filesystem>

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
    // Loads a UDIM tile set into one composited atlas Texture (Mirage
    // v1.2.0's Tier-2 UDIM support - Texture::udimGridWidth/udimGridHeight,
    // sampled via TextureSampling.h's UdimAtlasUV()). Ported from Mirage's
    // own tools/scene_renderer/SceneRenderer.cpp::LoadUdimAtlas - this
    // algorithm is not part of the Mirage::Mirage library target (only the
    // CLI tool has it), so it must be duplicated here rather than called.
    // `patternPath` must contain the literal token "<UDIM>" exactly once;
    // every file in its directory matching "<prefix><digits><suffix>" is
    // treated as one tile, keyed by the standard UDIM numbering
    // (1001 + u + 10*v). Returns nullptr (warning via TF_WARN, same
    // "missing/broken texture doesn't fail the whole scene load" convention
    // as LoadTextureFromFile) if no tiles are found or tiles disagree on
    // resolution.
    std::unique_ptr<Mirage::Texture> LoadUdimAtlas(const std::string &patternPath, Mirage::TextureColorSpace space)
    {
        const std::string kToken = "<UDIM>";
        size_t tokenPos = patternPath.find(kToken);
        if (tokenPos == std::string::npos)
            return nullptr;

        std::string prefix = patternPath.substr(0, tokenPos);
        std::string suffix = patternPath.substr(tokenPos + kToken.size());

        std::filesystem::path dir = std::filesystem::path(prefix).parent_path();
        std::string filePrefix = std::filesystem::path(prefix).filename().string();
        if (dir.empty())
            dir = ".";

        struct Tile
        {
            int u, v;
            std::unique_ptr<Mirage::Texture> tex;
        };
        std::vector<Tile> tiles;

        std::error_code ec;
        for (const auto &entry : std::filesystem::directory_iterator(dir, ec))
        {
            if (ec || !entry.is_regular_file())
                continue;

            std::string name = entry.path().filename().string();
            if (name.size() <= filePrefix.size() + suffix.size())
                continue;
            if (name.compare(0, filePrefix.size(), filePrefix) != 0)
                continue;
            if (name.compare(name.size() - suffix.size(), suffix.size(), suffix) != 0)
                continue;

            std::string digits = name.substr(filePrefix.size(), name.size() - filePrefix.size() - suffix.size());
            if (digits.empty() || !std::all_of(digits.begin(), digits.end(), [](unsigned char c) { return std::isdigit(c); }))
                continue;

            int udim = std::stoi(digits);
            int u = (udim - 1001) % 10;
            int v = (udim - 1001) / 10;
            if (u < 0 || v < 0)
            {
                TF_WARN("HdMirageMaterial: skipping UDIM tile with out-of-range number %d (%s)",
                         udim, name.c_str());
                continue;
            }

            // generateMips=false - mips are generated once for the whole
            // composited atlas below, not per-tile (only the atlas's own mip
            // chain is ever sampled).
            auto tex = Mirage::LoadTextureFromFile(entry.path().string(), space, /*generateMips=*/false);
            if (!tex)
                continue;

            tiles.push_back(Tile{u, v, std::move(tex)});
        }

        if (tiles.empty())
        {
            TF_WARN("HdMirageMaterial: no UDIM tiles found matching pattern '%s'", patternPath.c_str());
            return nullptr;
        }

        int tileW = tiles[0].tex->width;
        int tileH = tiles[0].tex->height;
        int gridW = 0, gridH = 0;
        for (const auto &t : tiles)
        {
            gridW = std::max(gridW, t.u + 1);
            gridH = std::max(gridH, t.v + 1);
            if (t.tex->width != tileW || t.tex->height != tileH)
            {
                TF_WARN("HdMirageMaterial: UDIM tile resolution mismatch (expected %dx%d, got %dx%d) - "
                         "rejecting UDIM set '%s'", tileW, tileH, t.tex->width, t.tex->height, patternPath.c_str());
                return nullptr;
            }
        }

        auto atlas = std::make_unique<Mirage::Texture>();
        atlas->width = gridW * tileW;
        atlas->height = gridH * tileH;
        atlas->depth = 1;
        atlas->udimGridWidth = gridW;
        atlas->udimGridHeight = gridH;
        size_t atlasTexelCount = (size_t)atlas->width * (size_t)atlas->height * 4;
        atlas->data = new float[atlasTexelCount];
        // Unpopulated cells (a sparse UDIM set, e.g. tiles 1001 and 1050 with
        // nothing authored in between) stay black rather than garbage.
        std::fill(atlas->data, atlas->data + atlasTexelCount, 0.0f);

        for (const auto &t : tiles)
        {
            int originX = t.u * tileW;
            int originY = t.v * tileH;
            for (int y = 0; y < tileH; ++y)
            {
                const float *srcRow = t.tex->data + (size_t)y * tileW * 4;
                float *dstRow = atlas->data + ((size_t)(originY + y) * atlas->width + originX) * 4;
                std::copy(srcRow, srcRow + (size_t)tileW * 4, dstRow);
            }
        }

        // Known artifact, accepted same as Mirage's own CLI tool: box-
        // filtering across the whole atlas doesn't know about tile
        // boundaries, so coarse mip levels visibly bleed neighboring tiles'
        // edge texels together. A per-tile-padded atlas layout would fix
        // this but is out of scope here.
        atlas->GenerateMips();
        return atlas;
    }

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

        // <UDIM> is USD's standard multi-tile texture convention - USD's asset
        // resolver may or may not resolve a literal "<UDIM>"-templated path
        // the same way it resolves a concrete file (no ArResolverContext-aware
        // UDIM handling is wired up here), so this check runs on whatever
        // ended up in resolvedPath above, resolved or raw-authored either way.
        std::unique_ptr<Mirage::Texture> tex;
        if (resolvedPath.find("<UDIM>") != std::string::npos)
        {
            tex = LoadUdimAtlas(resolvedPath, space);
        }
        else
        {
            // generateMips defaults to true - every ordinary (non-UDIM)
            // texture load gets a full mip chain for free here. Deliberate,
            // not an oversight: UDIM atlases must NOT also request per-tile
            // mips (see LoadUdimAtlas, which explicitly passes false and
            // generates mips once on the assembled atlas instead).
            tex = Mirage::LoadTextureFromFile(resolvedPath, space);
        }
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
