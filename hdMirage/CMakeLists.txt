# Workaround for OpenGL target not found as it's not referenced by anything in USD
# https://github.com/PixarAnimationStudios/OpenUSD/pull/3205
find_package(OpenGL REQUIRED)

# Find pxr (Pixar's USD)
find_package(pxr CONFIG)

if(NOT pxr_FOUND)
	message(FATAL_ERROR
		"Required: USD installation.")
endif()

# MirageTargets.cmake references OpenMP::OpenMP_CXX in Mirage::Mirage's link
# interface on platforms where Mirage links OpenMP (e.g. Linux); that target
# only exists if something calls find_package(OpenMP) first.
find_package(OpenMP)

# Pinned to the Mirage version this delegate has actually been built/tested
# against. v1.2.0 adds: punctual lights (Scene::lights, PunctualLight.h),
# rect/disk area lights (Primitive::eRect/eDisk, PointInstancer::rectWidth/
# rectHeight/diskRadius), Preetham sky IBL (Skylight::BakePreethamSky),
# physical camera params (Camera::focalLength/sensorWidth/sensorHeight/
# fStop/shutterSpeed/iso, EffectiveFov/EffectiveApertureDiameter/
# ComputeExposureMultiplier), and texture mips + UDIM (Texture::mipCount/
# mipData/udimGridWidth/udimGridHeight, LoadTextureFromFile's generateMips
# arg, TextureSampling.h's UdimAtlasUV/mipLevel params). Bump deliberately.
find_package(Mirage 1.2.0 CONFIG REQUIRED)

set(LIB_TARGET ${HYDRAMIRAGE_TARGET_PREFIX}hdMirage)
add_library(
	${LIB_TARGET} SHARED

	camera.cpp
	cameraData.cpp
	debugCodes.cpp
	instancer.cpp
	light.cpp
	material.cpp
	mesh.cpp
	renderBuffer.cpp
	renderDelegate.cpp
	renderParam.cpp
	renderer.cpp
	rendererPlugin.cpp
	renderPass.cpp
	)

# if(PXR_VERSION GREATER_EQUAL "2205")
# 	target_sources(${LIB_TARGET} PRIVATE
# 		accelerationBlurPlugin.cpp
# 		)
# 	target_compile_definitions(${LIB_TARGET} PRIVATE ENABLE_ABP)
# endif()

# Using alternate target name should not change library name.
# Alghouth I think that would be ok as long as plugInfo.json matches.
set_target_properties(${LIB_TARGET} PROPERTIES OUTPUT_NAME hdMirage)

# c++14 is needed on my linux system to build with USD includes.
# I'm not certain what the actual requirement is for USD.
set_target_properties(${LIB_TARGET} PROPERTIES
	CXX_STANDARD 17
	CXX_STANDARD_REQUIRED ON
	CXX_EXTENSIONS OFF)

# This is used by the PLUG_THIS_PLUGIN macro. Must match name in plugInfo.json.
target_compile_definitions(${LIB_TARGET}
	PRIVATE "MFB_PACKAGE_NAME=hdMirage")

set_target_properties(${LIB_TARGET} PROPERTIES
	# The convention seems to be for Hydra plugins to not have the 'lib'
	# prefix. It really just needs to match the name in plugInfo.json
	PREFIX "")

if(NOT APPLE)
	# Don't need to export anything when not on macOS.
	set_target_properties(${LIB_TARGET} PROPERTIES CXX_VISIBILITY_PRESET hidden)
endif()

target_link_libraries(${LIB_TARGET} Mirage::Mirage)

target_link_libraries(${LIB_TARGET}
ar arch cameraUtil plug tf vt gf js work hf hd hdx usd usdLux usdRender sdf sdr trace pxOsd)

# This should probably be in USD's interface.
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
	target_compile_options(${LIB_TARGET} PRIVATE -Wno-deprecated)
endif()

# Workaround for https://github.com/PixarAnimationStudios/USD/issues/1279
if (MSVC_VERSION GREATER_EQUAL 1930)
	target_compile_options(${LIB_TARGET} PRIVATE "/Zc:inline-")
endif()

install(TARGETS ${LIB_TARGET}
	DESTINATION "${HYDRAMIRAGE_INSTALL_PREFIX}hdMirage")

# plugInfo.json
set(PLUG_INFO_LIBRARY_PATH "hdMirage${CMAKE_SHARED_LIBRARY_SUFFIX}")
set(PLUG_INFO_RESOURCE_PATH "resources")
set(PLUG_INFO_ROOT "..")
configure_file(plugInfo.json plugInfo.json @ONLY)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/plugInfo.json"
	DESTINATION "${HYDRAMIRAGE_TARGET_PREFIX}hdMirage/resources")
