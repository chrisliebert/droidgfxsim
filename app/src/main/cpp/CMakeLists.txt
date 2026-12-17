# Modernized Android NDK CMakeLists.txt

cmake_minimum_required(VERSION 3.22)

# Allow dependencies with older cmake policies to configure
set(CMAKE_POLICY_VERSION_MINIMUM 3.5 CACHE STRING "" FORCE)

project(glappjni LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(SRC_LOCATION "${CMAKE_CURRENT_SOURCE_DIR}/../../../../native")
set(ROOT_LOCATION "${CMAKE_CURRENT_SOURCE_DIR}/../../../..")

# Dependencies (submodules)
set(GLM_INCLUDE_DIRS "${ROOT_LOCATION}/dependencies/glm")
set(TINYOBJLOADER_INCLUDE_DIRS "${ROOT_LOCATION}/dependencies/tinyobjloader")

# Bullet Physics via override dir, BULLET_ROOT, submodule, or FetchContent
option(DROIDGFXSIM_USE_PATCHED_BULLET3 "Use patched Bullet3 OpenCL extensions when present in Bullet headers" ON)
set(DROIDGFXSIM_BULLET_SOURCE_DIR "" CACHE PATH "Optional override directory for Bullet3 source tree")

set(BUILD_BULLET3 ON CACHE BOOL "" FORCE)
set(BUILD_UNIT_TESTS OFF CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(BUILD_CPU_DEMOS OFF CACHE BOOL "" FORCE)
set(BUILD_OPENGL3_DEMOS OFF CACHE BOOL "" FORCE)
set(BUILD_BULLET2_DEMOS OFF CACHE BOOL "" FORCE)
set(BUILD_EXTRAS OFF CACHE BOOL "" FORCE)
set(BUILD_DEMOS OFF CACHE BOOL "" FORCE)
set(INSTALL_LIBS ON CACHE BOOL "" FORCE)

set(_droidgfxsim_bullet_override_dir "")
if(NOT "${DROIDGFXSIM_BULLET_SOURCE_DIR}" STREQUAL "")
    get_filename_component(_droidgfxsim_bullet_override_dir "${DROIDGFXSIM_BULLET_SOURCE_DIR}" ABSOLUTE BASE_DIR "${ROOT_LOCATION}")
endif()

if(_droidgfxsim_bullet_override_dir AND EXISTS "${_droidgfxsim_bullet_override_dir}/CMakeLists.txt")
    message(STATUS "Using Bullet3 source override from ${_droidgfxsim_bullet_override_dir}")
    set(BULLET_ROOT "${_droidgfxsim_bullet_override_dir}")
    add_subdirectory("${BULLET_ROOT}" bullet-build)
    set(BULLET_INCLUDE_DIRS "${BULLET_ROOT}/src")
elseif(DEFINED BULLET_ROOT AND NOT "${BULLET_ROOT}" STREQUAL "" AND EXISTS "${BULLET_ROOT}/CMakeLists.txt")
    message(STATUS "Using Bullet3 source from BULLET_ROOT=${BULLET_ROOT}")
    add_subdirectory("${BULLET_ROOT}" bullet-build)
    set(BULLET_INCLUDE_DIRS "${BULLET_ROOT}/src")
elseif(EXISTS "${ROOT_LOCATION}/dependencies/bullet/CMakeLists.txt")
    if(NOT "${DROIDGFXSIM_BULLET_SOURCE_DIR}" STREQUAL "")
        message(WARNING "DROIDGFXSIM_BULLET_SOURCE_DIR ('${DROIDGFXSIM_BULLET_SOURCE_DIR}') does not contain CMakeLists.txt; falling back to dependencies/bullet")
    endif()
    set(BULLET_ROOT "${ROOT_LOCATION}/dependencies/bullet")
    add_subdirectory("${BULLET_ROOT}" bullet-build)
    set(BULLET_INCLUDE_DIRS "${BULLET_ROOT}/src")
else()
    if(NOT "${DROIDGFXSIM_BULLET_SOURCE_DIR}" STREQUAL "")
        message(WARNING "DROIDGFXSIM_BULLET_SOURCE_DIR ('${DROIDGFXSIM_BULLET_SOURCE_DIR}') does not contain CMakeLists.txt; falling back to FetchContent")
    endif()
    include(FetchContent)
    FetchContent_Declare(
        bullet3
        GIT_REPOSITORY https://github.com/bulletphysics/bullet3.git
        GIT_TAG 3.25
    )
    FetchContent_MakeAvailable(bullet3)
    set(BULLET_ROOT "${bullet3_SOURCE_DIR}")
    set(BULLET_INCLUDE_DIRS "${BULLET_ROOT}/src")
endif()

function(droidgfxsim_detect_patched_bullet3_opencl out_var)
    set(${out_var} FALSE PARENT_SCOPE)

    if(NOT TARGET Bullet3OpenCL_clew)
        message(STATUS "Bullet3 OpenCL: Bullet3OpenCL_clew target unavailable; upstream Bullet 3.25 compatibility mode active (DROIDGFXSIM_HAS_PATCHED_BULLET3_OPENCL=OFF)")
        return()
    endif()

    if(NOT DROIDGFXSIM_USE_PATCHED_BULLET3)
        message(STATUS "Bullet3 OpenCL: DROIDGFXSIM_USE_PATCHED_BULLET3=OFF; upstream Bullet 3.25 compatibility mode active (DROIDGFXSIM_HAS_PATCHED_BULLET3_OPENCL=OFF)")
        return()
    endif()

    set(_b3_narrowphase_header "${BULLET_ROOT}/src/Bullet3OpenCL/RigidBody/b3GpuNarrowPhase.h")
    if(NOT EXISTS "${_b3_narrowphase_header}")
        set(_b3_narrowphase_header "")
        foreach(_b3_inc IN LISTS BULLET_INCLUDE_DIRS)
            if(EXISTS "${_b3_inc}/Bullet3OpenCL/RigidBody/b3GpuNarrowPhase.h")
                set(_b3_narrowphase_header "${_b3_inc}/Bullet3OpenCL/RigidBody/b3GpuNarrowPhase.h")
                break()
            endif()
        endforeach()
    endif()

    if(NOT _b3_narrowphase_header)
        message(STATUS "Bullet3 OpenCL: b3GpuNarrowPhase.h not found in ${BULLET_ROOT}/src; upstream Bullet 3.25 compatibility mode active (DROIDGFXSIM_HAS_PATCHED_BULLET3_OPENCL=OFF)")
        return()
    endif()

    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_b3_narrowphase_header}")
    file(READ "${_b3_narrowphase_header}" _b3_header_contents)
    string(REGEX MATCH "writeBodyStateToGpu" _b3_has_write_body_state "${_b3_header_contents}")
    string(REGEX MATCH "bool[ \t\r\n]+readbackAllBodiesToCpu" _b3_has_bool_readback "${_b3_header_contents}")

    if(_b3_has_write_body_state AND _b3_has_bool_readback)
        set(${out_var} TRUE PARENT_SCOPE)
        message(STATUS "Bullet3 OpenCL: patched Bullet3 OpenCL extensions active (DROIDGFXSIM_HAS_PATCHED_BULLET3_OPENCL=1; ${_b3_narrowphase_header})")
    else()
        message(STATUS "Bullet3 OpenCL: patched Bullet3 OpenCL extensions not detected in ${_b3_narrowphase_header}; upstream Bullet 3.25 compatibility mode active (DROIDGFXSIM_HAS_PATCHED_BULLET3_OPENCL=OFF)")
    endif()
endfunction()

droidgfxsim_detect_patched_bullet3_opencl(DROIDGFXSIM_HAS_PATCHED_BULLET3_OPENCL)

set(JNI_SOURCES
    ${SRC_LOCATION}/src/android/gl3stub_wrapper.c
    ${SRC_LOCATION}/src/android/glappjni.cc
    ${SRC_LOCATION}/src/common/MathUtil.cc
    ${SRC_LOCATION}/src/graphics/Frustum.cc
    ${SRC_LOCATION}/src/graphics/camera.cc
    ${SRC_LOCATION}/src/graphics/gl_code.cc
    ${SRC_LOCATION}/src/graphics/gl2_renderer.cc
    ${SRC_LOCATION}/src/graphics/gl3_renderer.cc
    ${SRC_LOCATION}/src/graphics/scene_graph.cc
    ${SRC_LOCATION}/src/graphics/wavefront_factory.cc
    ${SRC_LOCATION}/src/physics/simulation.cc
    ${SRC_LOCATION}/src/application/application.cc
)

if(EXISTS "${SRC_LOCATION}/src/physics/raycast_picker.cc")
    list(APPEND JNI_SOURCES "${SRC_LOCATION}/src/physics/raycast_picker.cc")
endif()
if(EXISTS "${SRC_LOCATION}/src/physics/projectile_spawner.cc")
    list(APPEND JNI_SOURCES "${SRC_LOCATION}/src/physics/projectile_spawner.cc")
endif()
if(EXISTS "${SRC_LOCATION}/src/graphics/shader_manager.cc")
    list(APPEND JNI_SOURCES "${SRC_LOCATION}/src/graphics/shader_manager.cc")
endif()
if(EXISTS "${SRC_LOCATION}/src/graphics/shadow_map.cc")
    list(APPEND JNI_SOURCES "${SRC_LOCATION}/src/graphics/shadow_map.cc")
endif()
if(EXISTS "${SRC_LOCATION}/src/graphics/scene_presets.cc")
    list(APPEND JNI_SOURCES "${SRC_LOCATION}/src/graphics/scene_presets.cc")
endif()
if(EXISTS "${SRC_LOCATION}/src/physics/terrain.cc")
    list(APPEND JNI_SOURCES "${SRC_LOCATION}/src/physics/terrain.cc")
endif()

add_library(glappjni SHARED ${JNI_SOURCES})

target_include_directories(glappjni PRIVATE
    ${SRC_LOCATION}/include
    ${SRC_LOCATION}/include/common
    ${SRC_LOCATION}/include/graphics
    ${SRC_LOCATION}/include/application
    ${SRC_LOCATION}/include/android
    ${SRC_LOCATION}/include/physics
    ${GLM_INCLUDE_DIRS}
    ${TINYOBJLOADER_INCLUDE_DIRS}
    ${BULLET_INCLUDE_DIRS}
)

target_compile_definitions(glappjni PRIVATE
    GLM_ENABLE_EXPERIMENTAL=1
    $<$<NOT:$<BOOL:${ANDROID}>>:__ANDROID__=1>
)

target_link_libraries(glappjni PRIVATE
    GLESv3
    EGL
    android
    log
    m
    BulletDynamics
    BulletCollision
    LinearMath
)

if(TARGET Bullet3OpenCL_clew)
    target_compile_definitions(glappjni PRIVATE
        B3_USE_CLEW=1
        DROIDGFXSIM_HAS_BULLET3_OPENCL=1
    )
    if(DROIDGFXSIM_HAS_PATCHED_BULLET3_OPENCL)
        target_compile_definitions(glappjni PRIVATE
            DROIDGFXSIM_HAS_PATCHED_BULLET3_OPENCL=1
        )
    endif()
    target_link_libraries(glappjni PRIVATE
        Bullet3OpenCL_clew
        Bullet3Collision
        Bullet3Common
        Bullet3Dynamics
        Bullet3Geometry
    )
    if(CMAKE_DL_LIBS)
        target_link_libraries(glappjni PRIVATE ${CMAKE_DL_LIBS})
    endif()
endif()
