# droidgfxsim

Cross-platform C++20 3D graphics and Bullet Physics simulation engine targeting Desktop (Windows, Linux, macOS), Android, WebAssembly, and iOS.

Live browser build: https://chrisliebert.github.io/droidgfxsim/

![droidgfxsim simulation running the hillside cascade with telemetry HUD](screenshot.png)

## Overview

`droidgfxsim` loads XML-defined 3D scenes (`app/src/main/assets/data.xml`), Wavefront `.obj`/`.mtl` meshes, and PNG heightfields/textures, synchronizing Bullet rigid-body physics with scene-graph rendering across OpenGL 3.3 Core, OpenGL ES 2.0/3.0, and Vulkan 1.3. The Android target uses JNI and `GLSurfaceView` (originally derived from the AOSP [`gles3jni`](https://github.com/googlesamples/android-ndk/tree/master/gles3jni) sample), while desktop and WebAssembly builds use GLFW 3.

### Implemented Features

- **Rendering Backends:**
  - **OpenGL 3.3 Core (`--gl3`, default) & OpenGL ES 2.0 (`--gl2`):** Shared `IRenderer` interface with VAO/VBO/IBO management, Gribb-Hartmann frustum culling, exact Welzl bounding spheres, Blinn-Phong directional lighting, world-space micro-grain modulation, and Rayleigh horizon fog.
  - **Vulkan 1.3 (`--vulkan`):** Windowed (`GLFW_NO_API`) and `--headless` offscreen rendering with `D32_SFLOAT` depth buffering, precompiled SPIR-V shaders, two-tier staging-to-VRAM buffers, frustum culling, and `ImGui_ImplVulkan` overlay rendering (falls back to OpenGL if unsupported).
  - **Shadows, Particles & Hot-Reloading:** `2048x2048` directional shadow map with 3x3 PCF filtering, impact-driven particle sparks (`ParticleSystem`), Bullet wireframe/AABB/contact debug drawing (`F1`), and atomic runtime GLSL shader hot-reloading (`R` key).
- **Physics & Terrain:**
  - **Bullet Physics + Optional OpenCL GPU Path (`--gpu-physics`):** Supports CPU Bullet and an OpenCL GPU rigid-body mode selectable via CLI or the in-engine `Cascade Simulation` HUD. Worlds with 64 or more collision objects or unsupported features (constraints, kinematic bodies, per-body gravity, pending forces, unsupported shapes) fall back automatically to CPU Bullet. Android conditionally uses `Bullet3OpenCL_clew` (`libOpenCL.so`) when available and falls back to CPU otherwise.
  - **Heightfield Terrain & Dynamic Props:** `121x121` `btHeightfieldTerrainShape` loaded from `terrain_heightmap.png` (with a procedural fallback if missing), sharing quad diagonals between collision and rendering. Continuous hillside cascade (`C` key) streams spheres, crates, crystals, boulders, rooks, gliders, and 8-sphere compound tori into a configurable recycled pool (`20`–`250` bodies) with swept-sphere CCD enabled across dynamic bodies.
  - **Presets & Interaction:** 4 built-in presets (`1`–`4`: Jenga Tower, Wrecking Ball, Compound Shapes, 500-Body Stress Test), right-click raycast spring picking (`btPoint2PointConstraint`), and camera-launched cannonballs (`Spacebar`).
- **HUD & Asset Safety:** Dear ImGui overlay (2x DPI scaled, translucent dark panels) displaying frame times, `IRenderer::RenderStats` (`Drawn`, `Culled`, `Calls`), Camera FOV (`20°–100°`), physics controls, and cascade spawner sliders. `AssetManager` sanitizes relative asset paths and performs bounded binary reads.

## Controls

| Input | Action |
| :--- | :--- |
| **C** | Toggle continuous hillside cascade spawner |
| **Spacebar** | Launch cannonball projectile (`35.0 m/s`) along camera view |
| **1** – **4** | Load preset (`1`: Jenga Tower, `2`: Wrecking Ball, `3`: Compound Shapes, `4`: 500-Body Stress Test) |
| **0** / **Enter** | Reset current simulation |
| **F1** | Cycle Bullet debug drawer (`Wireframe` → `AABB` → `Contact Points` → `Off`) |
| **R** | Reload GLSL shaders |
| **Right Drag** / **Alt + Left Drag** | Pick and drag dynamic rigid bodies (`RaycastPicker`) |
| **Left Drag** | Look around (camera yaw/pitch) |
| **W / S** | Move camera up / down |
| **A / D** | Strafe camera left / right |
| **Up / Down Arrow** | Move camera forward / backward |
| **Left / Right Arrow** | Rotate camera heading left / right |
| **Esc / Q** | Quit |

## Architecture

```mermaid
flowchart LR
    subgraph Input["Input"]
        A["GLFW / Touch / Keys"] --> B{"Dear ImGui Filter"}
    end
    subgraph Physics["Physics & Particles"]
        B -->|World Input| C["Raycast Picker / Cannonballs"]
        C --> D["Bullet CPU & Optional OpenCL GPU Step"]
        D --> E["Contact Sparks"]
    end
    subgraph Spatial["Scene Graph & Culling"]
        D --> F["Transform Sync"]
        F --> G["Welzl Bounding Spheres"]
        G --> H["Gribb-Hartmann Frustum Culling"]
    end
    subgraph Render["Rendering"]
        H --> I["Shadow Map Pass 2048x2048"]
        I --> J{"Backend"}
        J -->|--gl3| K["OpenGL 3.3 Core"]
        J -->|--gl2| L["OpenGL ES 2.0"]
        J -->|--vulkan| M["Vulkan 1.3 + ImGui_ImplVulkan"]
        K --> N["Debug Drawer + Sparks + ImGui"]
        L --> N
        N --> O["Swapchain / Offscreen Output"]
        M --> O
    end
```

See [doc/Architecture.md](doc/Architecture.md) for detailed subsystem diagrams and design notes, and [doc/Production_Playbook.md](doc/Production_Playbook.md) for release commands.

## Building & Running

`droidgfxsim` requires **CMake 3.28+** and a **C++20** compiler. Submodules (`dependencies/glm`, `dependencies/tinyobjloader`, `dependencies/glfw`, `dependencies/bullet`) are included in the repository, with CMake `FetchContent` fallback (including Dear ImGui v1.91.5 when `dependencies/imgui` is absent).

Clone with submodules:

```bash
git clone --recursive https://github.com/chrisliebert/droidgfxsim.git
# or on an existing checkout:
git submodule update --init --recursive
```

> [!NOTE]
> **Bullet3 OpenCL Submodule Compatibility:** CMake probes `Bullet3OpenCL/RigidBody/b3GpuNarrowPhase.h` and enables `DROIDGFXSIM_HAS_PATCHED_BULLET3_OPENCL=1` when the local Bullet3 OpenCL patches (`writeBodyStateToGpu`, `bool readbackAllBodiesToCpu`) are present. Clean checkouts against upstream `bulletphysics/bullet3@3.25` (or configuring with `-DDROIDGFXSIM_USE_PATCHED_BULLET3=OFF`) build cleanly, run single-body GPU primitives plus CPU multi-body fallback in `unit_tests`, and skip `bullet_opencl_gpu_test` via CTest exit code `77`. You can also point `-DDROIDGFXSIM_BULLET_SOURCE_DIR=<path>` to a custom Bullet tree.

### Desktop (Windows, Linux, macOS)

For single-config generators (`Ninja`, `Unix Makefiles`, `MinGW Makefiles`), use separate build directories for Debug and Release builds. On Linux desktop builds, `GLFW_BUILD_WAYLAND` defaults to `OFF` so standard X11/Xvfb development headers suffice (pass `-DGLFW_BUILD_WAYLAND=ON` if building for Wayland).

```powershell
# Configure and build (multi-config example on Windows/macOS; add -DCMAKE_BUILD_TYPE=Release on Linux/MinGW)
cmake -S . -B build
cmake --build build --config Debug -j 6
cmake --build build --config Release -j 6
```

`AssetManager` automatically checks both the working directory and `app/src/main/assets/`, or you can run directly from the assets directory:

```powershell
cd app/src/main/assets
../../../../build/bin/Release/desktop_app.exe
```

Desktop CLI flags:
- `--vulkan` — Use Vulkan 1.3 (falls back to OpenGL if unavailable)
- `--gl3` — Use OpenGL 3.3 Core (default)
- `--gl2` — Force OpenGL ES 2.0 fallback
- `--gpu-physics` — Enable Bullet3 OpenCL GPU physics at startup (falls back to CPU when unsupported or for 64+ objects)
- `--headless` — Hidden-window / offscreen smoke run

### WebAssembly (Emscripten)

```bash
source /path/to/emsdk/emsdk_env.sh
chmod +x web/build_wasm.sh
./web/build_wasm.sh
```

Outputs are staged to `dist/` (`index.html`, `droidgfxsim.js`, `droidgfxsim.wasm`, `droidgfxsim.data`) and published via [.github/workflows/deploy_pages.yml](.github/workflows/deploy_pages.yml).

### Android (NDK + Gradle)

Requires Android SDK (API 34), Android NDK (`26.1.10909125`), CMake `3.22.1+`, and JDK 17:

```bash
./gradlew assembleDebug
./gradlew installDebug
```

### Apple iOS

```bash
cmake -B build-ios -G Xcode \
    -DCMAKE_SYSTEM_NAME=iOS \
    -DCMAKE_TOOLCHAIN_FILE=cmake/ios.toolchain.cmake \
    -DCMAKE_OSX_DEPLOYMENT_TARGET=15.0
cmake --build build-ios --config Release -- -sdk iphonesimulator
```

## Testing

CTest runs two test targets: `unit_tests` (13 suites covering math, camera, frustum, scene graph, `AssetManager`, Wavefront loading, Bullet physics/GPU fallback, raycast picking, shadow maps, shader hot-reloading, particle system, GL2/GL3 renderers, and Vulkan initialization) and `bullet_opencl_gpu_test` (returns exit code `77` / `Skipped` when no OpenCL GPU or patched Bullet3 runtime is active).

```powershell
ctest --test-dir build -C Debug --output-on-failure
ctest --test-dir build -C Release --output-on-failure
```

To run the manual CPU/GPU physics timing benchmark (`<body_count> <steps>`):

```powershell
cmake --build build --config Release --target physics_performance_benchmark
.\build\tests\Release\physics_performance_benchmark.exe 500 60
```

For extended desktop visual checks (35s windowed runs with frame capture and defect analysis), see `.agents/skills/interactive-testing/`:

```powershell
python .agents/skills/interactive-testing/scripts/interactive_visual_test.py --duration 35.0
python .agents/skills/interactive-testing/scripts/interactive_visual_test.py --duration 35.0 --vulkan --gpu-physics
```

CI configuration lives in [.github/workflows/ci.yml](.github/workflows/ci.yml) (Windows MSVC, Linux GCC 13 / Clang 16 / Clang 16 ASan+UBSan + upstream Bullet 3.25 compat, macOS Apple Clang, and Android NDK Gradle).

## License

- Source code authored by Chris Liebert (`Copyright (C) 2017-2026`) is licensed under the MIT License ([LICENSE](LICENSE)).
- Android GLES3 compatibility files (`gl3stub_wrapper.c`, `gl3stub.c.inc`, `gl3stub.h`, derived from AOSP `gles3jni`) are licensed under the Apache License, Version 2.0 ([LICENSE-2.0](LICENSE-2.0)).
- Third-party dependencies (`stb_image.h`, `rapidxml.hpp`, GLAD, GLM, tinyobjloader, GLFW, Bullet Physics, Dear ImGui) retain their respective permissive licenses.
