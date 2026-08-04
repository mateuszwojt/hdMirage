#include "camera.h"
#include "renderDelegate.h"
#include "renderParam.h"
#include "renderer.h"
// #include "rprimBase.h"

#include <pxr/imaging/hd/renderPassState.h>
#include <pxr/imaging/hd/sceneDelegate.h>
#include <pxr/imaging/hd/tokens.h>
#include <pxr/base/gf/math.h>

PXR_NAMESPACE_OPEN_SCOPE

HdMirageCamera::HdMirageCamera(
	const SdfPath &id)
:
	HdCamera{id},
	m_exported_data{id}
{
}

void HdMirageCamera::Sync(
	HdSceneDelegate *sceneDelegate,
	HdRenderParam *renderParam,
	HdDirtyBits *dirtyBits)
{
	auto mirageRenderParam = static_cast<HdMirageRenderParam*>(renderParam);

	/* Cache this because HdCamera clears all of them. */
	auto bits = *dirtyBits;
	/* Let HdCamera retrieve its data. */
	HdCamera::Sync(sceneDelegate, renderParam, dirtyBits);
	assert(*dirtyBits == Clean);

	/* Make a copy of camera data, that we'll do the updates into. */
	HdMirageCameraData data = m_exported_data;

	/* The matrix is computed from params exclusively, in HdCamera. */
	if (bits & DirtyParams)
	{
		SyncProjectionMatrix(data);
	}

	if (bits & DirtyTransform)
	{
		sceneDelegate->SampleTransform(GetId(), data.TransformSamples());
	}

	if (bits & DirtyWindowPolicy)
	{
		/* This is handled in HdMirageRenderPass, which manages the screen. */
	}

	if (bits & DirtyParams)
	{
		/* DoF */
		VtValue v_focallength = sceneDelegate->GetCameraParamValue(
			GetId(), HdCameraTokens->focalLength);
		VtValue v_fstop = sceneDelegate->GetCameraParamValue(
			GetId(), HdCameraTokens->fStop);
		VtValue v_focusdistance = sceneDelegate->GetCameraParamValue(
			GetId(), HdCameraTokens->focusDistance);

		if (v_focallength.IsHolding<float>() &&
		    v_fstop.IsHolding<float>() && v_fstop.Get<float>() > 0.0f &&
		    v_focusdistance.IsHolding<float>())
		{
			data.SetDoF(
				v_focallength.Get<float>(),
				v_fstop.Get<float>(),
				v_focusdistance.Get<float>());
		}
		else
		{
			data.DisableDoF();
		}

		/* Shutter for motion blur. */
		VtValue v_shutteropen = sceneDelegate->GetCameraParamValue(
			GetId(), HdCameraTokens->shutterOpen);
		VtValue v_shutterclose = sceneDelegate->GetCameraParamValue(
			GetId(), HdCameraTokens->shutterClose);
		if (v_shutteropen.IsHolding<double>() &&
		    v_shutterclose.IsHolding<double>())
		{
			data.SetShutterRange(
				{v_shutteropen.Get<double>(), v_shutterclose.Get<double>()});
		}
		else
		{
			/*
				Look for a default shutter setting. This is a bit of a hack to
				get motion blur in the houdini viewport until it gives us a
				proper camera.
			*/
			static TfToken shutter_token{
				"mirage:global:defaultshutter", TfToken::Immortal};
			VtValue default_shutter = mirageRenderParam->GetRenderDelegate()
				->GetRenderSetting(shutter_token);
			if (default_shutter.IsHolding<GfVec2d>())
			{
				auto r = default_shutter.Get<GfVec2d>();
				data.SetShutterRange(GfRange1d{r[0], r[1]});
			}
		}
	}

	/* Update the camera in the scene. */
	bool has_change = m_exported_data.UpdateExportedCamera(data, mirageRenderParam);

	// If the camera has changed, update the renderer's camera
	if (has_change) {
		auto renderer = mirageRenderParam->GetRenderDelegate()->GetRenderer();
		if (renderer) {
			renderer->SetCamera(m_exported_data.GetCameraNode());
		}
	}
}

void HdMirageCamera::SyncProjectionMatrix(
	HdMirageCameraData &sync_data)
{
	const GfMatrix4d &proj = ComputeProjectionMatrix();
	sync_data.SetProjectionMatrix(proj);
}

GfMatrix4d HdMirageCamera::ComputeProjectionMatrix() const
{
    // Default to identity matrix
    GfMatrix4d projMatrix(1.0);
    
    // In a real implementation, we would get the projection matrix from the scene delegate
    // For now, just return a default perspective projection matrix
    double aspect = 16.0 / 9.0;  // Default aspect ratio
    double fovy = 60.0;          // Default field of view in degrees
    double nearPlane = 0.1;      // Default near plane
    double farPlane = 1000.0;    // Default far plane
    
    // Calculate perspective projection matrix
    double tanHalfFovy = tan(GfDegreesToRadians(fovy) / 2.0);
    
    projMatrix[0][0] = 1.0 / (aspect * tanHalfFovy);
    projMatrix[1][1] = 1.0 / tanHalfFovy;
    projMatrix[2][2] = -(farPlane + nearPlane) / (farPlane - nearPlane);
    projMatrix[2][3] = -1.0;
    projMatrix[3][2] = -(2.0 * farPlane * nearPlane) / (farPlane - nearPlane);
    projMatrix[3][3] = 0.0;
    
    return projMatrix;
}

HdDirtyBits HdMirageCamera::GetInitialDirtyBitsMask() const
{
	return
		DirtyParams |
		HdCamera::GetInitialDirtyBitsMask();
}

void HdMirageCamera::Finalize(HdRenderParam *renderParam)
{
	auto mirageRenderParam = static_cast<HdMirageRenderParam*>(renderParam);

	HdCamera::Finalize(renderParam);
}

PXR_NAMESPACE_CLOSE_SCOPE