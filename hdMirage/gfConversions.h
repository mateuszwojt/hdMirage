#pragma once

#include <pxr/base/gf/matrix4d.h>
#include <pxr/base/gf/quatd.h>
#include <pxr/base/gf/transform.h>
#include <pxr/base/gf/vec3d.h>

#include "mirage/utils/Util.h"

#include <cmath>

PXR_NAMESPACE_OPEN_SCOPE

// Decomposes a USD placement matrix into Mirage's rigid + uniform-scale
// Transform representation (position + quaternion + one scalar `s` - see
// mirage/math/Transform.h). GfTransform's matrix constructor does the actual
// decomposition (translation/rotation/scale, ignoring shear/
// scaleOrientation, which Mirage has no representation for either). A
// non-uniform scale degrades to the geometric mean of its three axes -
// Mirage's Transform has no anisotropic-scale representation to map it onto
// - same "safe approximation, not a crash" convention used elsewhere for
// unsupported/malformed data. Shared by mesh.cpp (instance transforms) and
// light.cpp (light placement + instanced area-light transforms).
inline Mirage::Transform GfMatrixToMirageTransform(const GfMatrix4d &m)
{
    GfTransform xf(m);
    GfVec3d t = xf.GetTranslation();
    GfQuatd q = xf.GetRotation().GetQuat();
    GfVec3d s = xf.GetScale();

    float uniformScale = static_cast<float>(std::cbrt(std::abs(s[0] * s[1] * s[2])));

    const GfVec3d &qi = q.GetImaginary();
    // Mirage::Quat constructor expects (x, y, z, w) order - see
    // cameraData.cpp's identical convention note.
    Mirage::Quat mirageQuat(
        static_cast<float>(qi[0]), static_cast<float>(qi[1]), static_cast<float>(qi[2]),
        static_cast<float>(q.GetReal()));

    return Mirage::Transform(
        Mirage::Vec3(static_cast<float>(t[0]), static_cast<float>(t[1]), static_cast<float>(t[2])),
        mirageQuat, uniformScale);
}

PXR_NAMESPACE_CLOSE_SCOPE
