#pragma once

#include <pxr/imaging/hd/renderDelegate.h>
#include <pxr/imaging/hd/resourceRegistry.h>

#include <mirage/core/Scene.h>

PXR_NAMESPACE_OPEN_SCOPE

class HdMirageRenderParam;
class HdMirageRenderer;

/// Hydra renderer interface for the Mirage renderer.
class HdMirageRenderDelegate final : public HdRenderDelegate
{
public:
    /// Default constructor.
    HdMirageRenderDelegate();

    /// Constructor with render settings.
    HdMirageRenderDelegate(const HdRenderSettingsMap &settingsMap);

    /// Destrucutor.
    virtual ~HdMirageRenderDelegate() override;

    /// Cannot copy.
    HdMirageRenderDelegate(const HdMirageRenderDelegate &) = delete;
    HdMirageRenderDelegate &operator=(const HdMirageRenderDelegate &) = delete;

    /// Query supported hydra prim types.
    virtual const TfTokenVector &GetSupportedRprimTypes() const override;
    virtual const TfTokenVector &GetSupportedSprimTypes() const override;
    virtual const TfTokenVector &GetSupportedBprimTypes() const override;

    /// Return this delegate's render param, which provides top-level scene
    /// state.
    ///   \return An instance of HdEmbreeRenderParam.
    virtual HdRenderParam *GetRenderParam() const override;

    /// Returns a list of user-configurable render settings, available in the
    /// UI.
    virtual HdRenderSettingDescriptorList GetRenderSettingDescriptors()
        const override;

    /// Get the resource registry.
    virtual HdResourceRegistrySharedPtr GetResourceRegistry() const override;

    /// Get the renderer instance
    HdMirageRenderer* GetRenderer() const;

    /// Create render pass.
    virtual HdRenderPassSharedPtr CreateRenderPass(
        HdRenderIndex *index,
        const HdRprimCollection &collection) override;

    /// Create an instancer.
    virtual HdInstancer *CreateInstancer(HdSceneDelegate *delegate,
                                         const SdfPath &id) override;

    /// Destroy an instancer.
    virtual void DestroyInstancer(HdInstancer *instancer) override;

    /// Create a new Rprim.
    virtual HdRprim *CreateRprim(const TfToken &typeId,
                                 const SdfPath &rprimId) override;

    virtual void DestroyRprim(HdRprim *rprim) override;

    /// Create a new Sprim.
    virtual HdSprim *CreateSprim(const TfToken &typeId,
                                 const SdfPath &sprimId) override;

    /// TODO.
    virtual HdSprim *CreateFallbackSprim(const TfToken &typeId) override;

    /// Destroy an existing Sprim.
    virtual void DestroySprim(HdSprim *sprim) override;

    /// Create a new buffer prim.
    virtual HdBprim *CreateBprim(const TfToken &typeId,
                                 const SdfPath &bprimId) override;

    /// Create a fallback buffer prim.
    virtual HdBprim *CreateFallbackBprim(const TfToken &typeId) override;

    /// Destroy an existing Bprim.
    virtual void DestroyBprim(HdBprim *bprim) override;

    /// Do work.
    virtual void CommitResources(HdChangeTracker *tracker) override;

    /// Return the AOV description for \param aovName.
    /// This will be used to initialize the aov buffers.
    virtual HdAovDescriptor GetDefaultAovDescriptor(
        const TfToken &aovName) const override;

private:
    // Setup routine (used in both constructors).
    void _Setup();

    static const TfTokenVector SUPPORTED_RPRIM_TYPES;
    static const TfTokenVector SUPPORTED_SPRIM_TYPES;
    static const TfTokenVector SUPPORTED_BPRIM_TYPES;

    // Resource registry used in this render delegate
    static std::mutex _mutexResourceRegistry;

    std::shared_ptr<HdMirageRenderParam> _renderParam;
    HdRenderSettingDescriptorList _settingDescriptors;

    HdResourceRegistrySharedPtr _resourceRegistry;

    // Handle for the top-level Mirage scene, mirroring the Hydra scene.
    std::shared_ptr<Mirage::Scene> _scene;

    // Renderer object, performs the actual raytracing
    HdMirageRenderer *_renderer;
};

PXR_NAMESPACE_CLOSE_SCOPE