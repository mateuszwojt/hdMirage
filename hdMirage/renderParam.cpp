#include "renderParam.h"
#include "renderDelegate.h"

PXR_NAMESPACE_OPEN_SCOPE

HdMirageRenderParam::HdMirageRenderParam(
    HdMirageRenderDelegate* renderDelegate,
    std::shared_ptr<Mirage::Scene> scene)
    : _renderDelegate(renderDelegate)
    , _scene(scene)
    , _converged(false)
{
}

HdMirageRenderParam::~HdMirageRenderParam() = default;

Mirage::Scene& HdMirageRenderParam::AcquireSceneForEdit()
{
    return *_scene;
}

void HdMirageRenderParam::SetConverged(bool converged)
{
    _converged.store(converged);
}

bool HdMirageRenderParam::IsConverged() const
{
    return _converged.load();
}

void HdMirageRenderParam::MarkSceneStructurallyDirty()
{
    _sceneVersion.fetch_add(1);
}

uint64_t HdMirageRenderParam::GetSceneVersion() const
{
    return _sceneVersion.load();
}

HdMirageRenderDelegate* HdMirageRenderParam::GetRenderDelegate() const
{
    return _renderDelegate;
}

PXR_NAMESPACE_CLOSE_SCOPE
