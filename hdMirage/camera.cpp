#include "camera.h"
#include "renderDelegate.h"
#include "renderParam.h"
#include "renderer.h"
// #include "rprimBase.h"

#include <pxr/imaging/hd/renderPassState.h>
#include <pxr/imaging/hd/sceneDelegate.h>
#include <pxr/imaging/hd/tokens.h>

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

		/* Physical camera params (Mirage v1.2.0): focalLength/aperture are
		   already in mm ("tenths of a world unit", matching Mirage's mm
		   convention for the common cm-world-unit USD stage). fStop reuses
		   v_fstop read above - its 0.0 schema default already means "no
		   DOF/no physical aperture", so passing it through unconditionally
		   (rather than gating on > 0.0f like the legacy DoF path) is safe:
		   Mirage's EffectiveApertureDiameter()/ComputeExposureMultiplier()
		   already treat fStop <= 0 as unset. See cameraData.h's
		   SetPhysicalCameraParams doc comment for why shutterSpeed/iso are
		   deliberately not wired here. */
		VtValue v_hAperture = sceneDelegate->GetCameraParamValue(
			GetId(), HdCameraTokens->horizontalAperture);
		VtValue v_vAperture = sceneDelegate->GetCameraParamValue(
			GetId(), HdCameraTokens->verticalAperture);
		if (v_focallength.IsHolding<float>() &&
		    v_hAperture.IsHolding<float>() && v_vAperture.IsHolding<float>())
		{
			data.SetPhysicalCameraParams(
				v_focallength.Get<float>(),
				v_hAperture.Get<float>(),
				v_vAperture.Get<float>(),
				v_fstop.IsHolding<float>() ? v_fstop.Get<float>() : 0.0f);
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
	// HdCamera::ComputeProjectionMatrix() (non-virtual) already builds the
	// real projection matrix from this Sprim's just-synced horizontalAperture/
	// verticalAperture/focalLength/clippingRange/projection (via GfCamera's
	// frustum, honoring window-conform policy etc.) - call it explicitly by
	// qualified name so it can't be accidentally shadowed again by a same-
	// named derived method (see the removed HdMirageCamera::
	// ComputeProjectionMatrix() stub this replaces, which ignored the real
	// camera entirely and hardcoded a 60deg/16:9 projection for every
	// camera).
	const GfMatrix4d &proj = HdCamera::ComputeProjectionMatrix();
	sync_data.SetProjectionMatrix(proj);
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