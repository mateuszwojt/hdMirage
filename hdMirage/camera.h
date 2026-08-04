#pragma once

#include "cameraData.h"

#include <pxr/imaging/hd/camera.h>

PXR_NAMESPACE_OPEN_SCOPE

class HdMirageRenderParam;
class HdRenderPassState;

class HdMirageCamera final : public HdCamera
{
public:
	HdMirageCamera(
		const SdfPath &id);

	virtual ~HdMirageCamera() override = default;

	HdMirageCamera(const HdMirageCamera&) = delete;
	void operator=(const HdMirageCamera&) = delete;

	virtual void Sync(
		HdSceneDelegate *sceneDelegate,
		HdRenderParam *renderParam,
		HdDirtyBits *dirtyBits) override;

	virtual HdDirtyBits GetInitialDirtyBitsMask() const override;

	virtual void Finalize(HdRenderParam *renderParam) override;

	const HdMirageCameraData& Data() const { return m_exported_data; }

private:
	void SyncProjectionMatrix(
		HdMirageCameraData &sync_data);
		
	// Compute the projection matrix from the scene delegate
	GfMatrix4d ComputeProjectionMatrix() const;

	HdMirageCameraData m_exported_data;
};

PXR_NAMESPACE_CLOSE_SCOPE
