#include "cameraData.h"

#include "debugCodes.h"
#include "renderDelegate.h"
#include "renderParam.h"
// #include "rprimBase.h"
// #include "tokens.h"

#include <cmath>

PXR_NAMESPACE_OPEN_SCOPE

HdMirageCameraData::HdMirageCameraData(
	const SdfPath &id)
	: m_base{id.IsEmpty() ? ":defaultcamera:" : id.GetString()}
{
}

/**
	\brief Update this data and issue Mirage commands for the change.

	\returns
		true if any of the data used by the screen export has changed.

	The camera data from new_data, except id and handles, is assigned to this
	object. Then Mirage calls are issues to update the scene according to the
	changes.
*/
bool HdMirageCameraData::UpdateExportedCamera(
	const HdMirageCameraData &new_data,
	HdMirageRenderParam *renderParam)
{
	/* Check for changes which require a screen update. */
	bool has_change =
		m_aperture_min != new_data.m_aperture_min ||
		m_aperture_max != new_data.m_aperture_max;

	/* Copy the data which does not get exported directly here. The projection
	   matrix affects the camera type in Create() however. */
	m_projection_matrix = new_data.m_projection_matrix;
	m_aperture_min = new_data.m_aperture_min;
	m_aperture_max = new_data.m_aperture_max;

	/* Copy physical camera params unconditionally too, same as above - Create()
	   (re)applies them to m_camera every call below, so this object's members
	   must always hold the latest values even when Create() doesn't rebuild
	   the underlying Mirage::Camera. */
	m_physical_focal_length = new_data.m_physical_focal_length;
	m_physical_sensor_width = new_data.m_physical_sensor_width;
	m_physical_sensor_height = new_data.m_physical_sensor_height;
	m_physical_fstop = new_data.m_physical_fstop;

	/* Create the nodes now that we know which kind of projection is used. */
	Create(renderParam);

	/* Apply physical camera params every call (not just on change) - Create()
	   may have just rebuilt m_camera from scratch (fresh Mirage::Camera()
	   defaults), so these must be reapplied unconditionally rather than
	   relying on the change-detection used for fov/DoF below. Cheap (four
	   floats), and EffectiveFov()/EffectiveApertureDiameter() are no-ops
	   (fall back to the legacy fov/aperture fields) whenever focalLength/
	   fStop are left at 0, so this is safe for cameras that never author
	   them. */
	if (m_camera)
	{
		m_camera->focalLength = static_cast<float>(m_physical_focal_length);
		m_camera->sensorWidth = static_cast<float>(m_physical_sensor_width);
		m_camera->sensorHeight = static_cast<float>(m_physical_sensor_height);
		m_camera->fStop = static_cast<float>(m_physical_fstop);
	}

	// Update camera transform
	if (m_transform.count != new_data.m_transform.count ||
		(m_transform.count > 0 &&
		 m_transform.values[0] != new_data.m_transform.values[0]))
	{
		m_transform = new_data.m_transform;

		// Apply transform to camera
		if (m_transform.count > 0 && m_camera != nullptr)
		{
			// Extract position and rotation from view matrix
			GfMatrix4d viewMatrix = m_transform.values[0];

			// Extract camera position (inverse of view matrix translation)
			GfVec3d position = GfVec3d(viewMatrix[3][0], viewMatrix[3][1], viewMatrix[3][2]);

			// viewMatrix here is actually the camera's local-to-world transform
			// (GfMatrix4d, row-vector convention). The formula below is the
			// standard column-vector-convention "matrix trace" quaternion
			// extraction; fed a row-vector matrix, it recovers the conjugate
			// (inverse) of the intended rotation - negated below.
			double trace = viewMatrix[0][0] + viewMatrix[1][1] + viewMatrix[2][2];
			double w, x, y, z;
			
			if (trace > 0) {
				double s = 0.5 / sqrt(trace + 1.0);
				w = 0.25 / s;
				x = (viewMatrix[2][1] - viewMatrix[1][2]) * s;
				y = (viewMatrix[0][2] - viewMatrix[2][0]) * s;
				z = (viewMatrix[1][0] - viewMatrix[0][1]) * s;
			} else if (viewMatrix[0][0] > viewMatrix[1][1] && viewMatrix[0][0] > viewMatrix[2][2]) {
				double s = 2.0 * sqrt(1.0 + viewMatrix[0][0] - viewMatrix[1][1] - viewMatrix[2][2]);
				w = (viewMatrix[2][1] - viewMatrix[1][2]) / s;
				x = 0.25 * s;
				y = (viewMatrix[0][1] + viewMatrix[1][0]) / s;
				z = (viewMatrix[0][2] + viewMatrix[2][0]) / s;
			} else if (viewMatrix[1][1] > viewMatrix[2][2]) {
				double s = 2.0 * sqrt(1.0 + viewMatrix[1][1] - viewMatrix[0][0] - viewMatrix[2][2]);
				w = (viewMatrix[0][2] - viewMatrix[2][0]) / s;
				x = (viewMatrix[0][1] + viewMatrix[1][0]) / s;
				y = 0.25 * s;
				z = (viewMatrix[1][2] + viewMatrix[2][1]) / s;
			} else {
				double s = 2.0 * sqrt(1.0 + viewMatrix[2][2] - viewMatrix[0][0] - viewMatrix[1][1]);
				w = (viewMatrix[1][0] - viewMatrix[0][1]) / s;
				x = (viewMatrix[0][2] + viewMatrix[2][0]) / s;
				y = (viewMatrix[1][2] + viewMatrix[2][1]) / s;
				z = 0.25 * s;
			}
			
			// Create the Mirage quaternion
			// Note: Mirage::Quat constructor expects (x, y, z, w) order
			Mirage::Quat mirageQuat(
				static_cast<float>(-x),  // x component
				static_cast<float>(-y),  // y component
				static_cast<float>(-z),  // z component
				static_cast<float>(w)   // w component
			);

			// Update Mirage camera
			m_camera->position = Mirage::Vec3(
				static_cast<float>(position[0]),
				static_cast<float>(position[1]),
				static_cast<float>(position[2]));

			m_camera->rotation = mirageQuat;

			TF_DEBUG(HD_MIRAGE_RENDER).Msg("Updated camera: position=(%f,%f,%f), rotation=(%f,%f,%f,%f)\n",
					m_camera->position.x, m_camera->position.y, m_camera->position.z,
					m_camera->rotation.w, m_camera->rotation.x, m_camera->rotation.y, m_camera->rotation.z);
		}
	}

	if (m_clipping_range != new_data.m_clipping_range)
	{
		m_clipping_range = new_data.m_clipping_range;
		// Update clipping range if needed
		if (!m_camera)
		{
			// Set near and far clipping planes
			// Note: Assuming Mirage camera supports these properties
			// m_camera_handle.nearClip = static_cast<float>(m_clipping_range.GetMin());
			// m_camera_handle.farClip = static_cast<float>(m_clipping_range.GetMax());
		}
	}

	if (m_fov != new_data.m_fov)
	{
		m_fov = new_data.m_fov;
		// Update FOV if needed (convert from degrees to radians)
		if (m_camera && m_is_perspective)
		{
			m_camera->fov = m_fov * (M_PI / 180.0f);
		}
	}

	// Handle depth of field settings
	bool new_dof_enable = new_data.m_dof_enable;

	if (m_dof_enable != new_dof_enable ||
		m_dof_focallength != new_data.m_dof_focallength ||
		m_dof_fstop != new_data.m_dof_fstop ||
		m_dof_focaldistance != new_data.m_dof_focaldistance)
	{
		m_dof_enable = new_dof_enable;
		m_dof_focallength = new_data.m_dof_focallength;
		m_dof_fstop = new_data.m_dof_fstop;
		m_dof_focaldistance = new_data.m_dof_focaldistance;

		// Update DOF settings
		if (m_camera)
		{
			if (m_dof_enable && m_dof_fstop > 0.0)
			{
				m_camera->aperture = static_cast<float>(m_dof_focallength / m_dof_fstop);
				m_camera->focalPoint = static_cast<float>(m_dof_focaldistance);
			}
			else
			{
				m_camera->aperture = 0.0f; // Disable DOF
			}
		}
	}

	if (m_shutter_range != new_data.m_shutter_range)
	{
		m_shutter_range = new_data.m_shutter_range;
		// Update motion blur settings if needed
		// Note: Assuming Mirage camera supports motion blur
	}

	return has_change;
}

/**
	\brief Delete the Mirage nodes created for this object.
*/
// void HdMirageCameraData::Delete(
// 	Mirage::Context &Mirage)
// {
// 	Mirage.Delete(m_camera_handle);
// 	m_camera_handle.clear();

// 	Mirage.Delete(m_xform_handle);
// 	m_xform_handle.clear();
// }

GfRange2d HdMirageCameraData::GetAperture() const
{
	return {m_aperture_min, m_aperture_max};
}

void HdMirageCameraData::SetViewMatrix(const GfMatrix4d &view)
{
	m_transform.Resize(1);
	m_transform.times[0] = 0.0;
	m_transform.values[0] = view;
}

void HdMirageCameraData::SetProjectionMatrix(const GfMatrix4d &proj)
{
	m_projection_matrix = proj;
	const GfMatrix4d invProj = proj.GetInverse();

	/* Extract aperture. */
	double z1 = proj.Transform(GfVec3d(0, 0, -1))[2];
	m_aperture_min = GfVec2d(invProj.Transform(GfVec3d(-1, -1, z1)).data());
	m_aperture_max = GfVec2d(invProj.Transform(GfVec3d(1, 1, z1)).data());

	/* Extract clipping range. */
	double clip_near = -(proj[3][2] - -1.0 * proj[3][3]) /
					   (-1.0 * proj[2][3] - proj[2][2]);
	double clip_far = -(proj[3][2] - 1.0 * proj[3][3]) /
					  (1.0 * proj[2][3] - proj[2][2]);

	m_clipping_range = GfRange1d{clip_near, clip_far};

	if (IsPerspective())
	{
		/* Compute FoV from the matrix. */
		double fov = 2.0 * std::atan(1.0 / proj[1][1]);
		m_fov = GfRadiansToDegrees(fov);

		/* Adjust aperture accordingly (Mirage FoV is for vertical [-1, 1]). */
		m_aperture_min *= proj[1][1];
		m_aperture_max *= proj[1][1];
	}
}

void HdMirageCameraData::SetDoF(
	double focallength,
	double fstop,
	double focaldistance)
{
	m_dof_enable = true;
	m_dof_focallength = focallength;
	m_dof_fstop = fstop;
	m_dof_focaldistance = focaldistance;
}

void HdMirageCameraData::SetPhysicalCameraParams(
	double focalLengthMm,
	double sensorWidthMm,
	double sensorHeightMm,
	double fStop)
{
	m_physical_focal_length = focalLengthMm;
	m_physical_sensor_width = sensorWidthMm;
	m_physical_sensor_height = sensorHeightMm;
	m_physical_fstop = fStop;
}

bool HdMirageCameraData::IsPerspective() const
{
	return GetProjectionMatrix()[3][3] == 0.0;
}

void HdMirageCameraData::Create(HdMirageRenderParam *renderParam)
{
	bool is_perspective = IsPerspective();

	if (is_perspective == m_is_perspective && m_camera != nullptr)
		return;

	// Create a new camera
	m_new = true;
	m_xform_handle = m_base;
	m_is_perspective = is_perspective;

	// Create a new Mirage camera
	std::shared_ptr<Mirage::Camera> camera = std::make_shared<Mirage::Camera>();
	camera->position = Mirage::Vec3(0.0f, 0.0f, 5.0f); // Position camera away from origin

	// Set default rotation to identity (looking at -Z direction). Mirage::Quat's
	// constructor is Quat(x, y, z, w), so Quat(1,0,0,0) is actually a 180-degree
	// rotation about X, not identity - the default constructor is the real
	// identity (x=y=z=0, w=1).
	camera->rotation = Mirage::Quat();

	// Set field of view for perspective camera (convert from degrees to radians)
	if (is_perspective)
	{
		camera->fov = m_fov * (M_PI / 180.0f);
	}
	else
	{
		// Default FOV if not perspective (convert from degrees to radians)
		camera->fov = 60.0f * (M_PI / 180.0f);
	}

	// Set camera parameters
	camera->aperture = 2.0f;
	camera->focalPoint = m_dof_focaldistance;

	if (m_dof_enable)
	{
		camera->aperture = m_dof_focallength / m_dof_fstop;
	}

	m_camera = camera;

	TF_DEBUG(HD_MIRAGE_RENDER).Msg("Created camera: position=(%f,%f,%f), fov=%f\n",
			camera->position.x, camera->position.y, camera->position.z, camera->fov);
}

PXR_NAMESPACE_CLOSE_SCOPE