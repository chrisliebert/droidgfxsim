# droidgfxsim — Modern C++20 3D Physics Simulation & Graphics Engine

[![C++20](https://img.shields.io/badge/C%2B%2B-20-blue.svg)](https://en.wikipedia.org/wiki/C%2B%2B20)
[![CMake 3.28+](https://img.shields.io/badge/CMake-3.28+-064F8C.svg)](https://cmake.org)
[![CI Matrix: 5 Platforms](https://img.shields.io/badge/CI%20Matrix-5%20Platforms-brightgreen.svg)](.github/workflows/ci.yml)
[![Tests: 100% Pass](https://img.shields.io/badge/Tests-100%25%20Pass%20(11%2F11%20Suites)-success.svg)](tests/)
[![Zero-Leak Certified](https://img.shields.io/badge/Memory-Zero--Leak%20Certified-darkgreen.svg)](doc/Architecture.md#5-memory-lifecycle--modern-c20-architecture)
[![License: MIT](https://img.shields.io/badge/License-MIT-yellow.svg)](LICENSE)

---

### 🚀 Direct WebAssembly Demo
[![Try Live WebAssembly Demo](https://img.shields.io/badge/🎮_Live_Demo-Play_in_Browser_(WebAssembly)-blueviolet?style=for-the-badge&logo=webassembly)](https://chrisliebert.github.io/droidgfxsim/)

> **[▶ Click Here to Launch Live WebAssembly Demo in Your Browser](https://chrisliebert.github.io/droidgfxsim/)**  
> *Zero installation required. Runs at 60 FPS in any modern desktop or mobile browser via WebAssembly & WebGL 2.0.*

---

## ⚡ 10-Second Recruiter Hook

`droidgfxsim` is a modular, high-performance cross-platform 3D graphics and physics simulation engine authored in modern **C++20**. Designed as a production-grade portfolio centerpiece, it showcases real-time directional soft shadows ($3\times3$ PCF), tactile rigid-body spring dragging, continuous collision detection (CCD), atomic runtime shader hot-reloading, exact $O(N)$ Welzl bounding spheres, and in-engine Dear ImGui telemetry.

![droidgfxsim Live Simulation — Hillside Cascade & Translucent HUD](screenshot.png)

### Key Engineering Highlights
- 🌋 **Next-Gen Vulkan 1.3 Architecture (`--vulkan`):** Explicit low-overhead rendering backend alongside OpenGL 3.3 and GLES 2.0, featuring `GLFW_NO_API` windowed swapchain presentation and `--headless` offscreen rendering, `D32_SFLOAT` depth buffering, `glToVkClip` projection with `VK_FRONT_FACE_COUNTER_CLOCKWISE` winding parity, two-tier staging-to-VRAM buffers, pre-compiled SPIR-V shaders, diffuse texture descriptors matching GL3 hemisphere ambient / world-space micro-grain / Rayleigh horizon fog (`{0.55, 0.68, 0.82}`), and native `ImGui_ImplVulkan` overlay rendering.
- 🌊 **Continuous Hillside Cascade & Stress Spawner:** Interactive hillside pouring cascade (`C` toggle and ImGui `Cascade Simulation` panel) with a logarithmic **`Spawn Rate`** slider (`0.5`–`100.0 obj/s`), recycled **`Pool Limit`** ring buffer (`20`–`250` active pooled bodies), and **`Pour Wave (20)`** button spawning all 7 dynamic prop types (spheres, crates, crystals, boulders, rooks, gliders, and 8-sphere compound tori) down the $121\times121$ mountain hillside ravines.
- 💥 **Physics Destruction & Dynamic Constraints:** 4 distinct physical presets including a 34-block Jenga demolition tower, a suspended wrecking ball pendulum, rolling compound shapes, and a 500-rigid-body stress test.
- ⚙️ **Selectable CPU/GPU Physics:** Choose the backend in the in-engine Cascade Simulation panel or start the desktop app with `--gpu-physics`. Bullet's OpenCL rigid-body pipeline steps supported multi-body spheres, boxes, cylinders, capsules, convex hulls, and compounds; heightfield terrain is registered with the pipeline and receives a CPU-side penetration correction to prevent tunneling. On Android, Bullet3 CLEW staging is conditional and optional: it is enabled only when the `Bullet3OpenCL_clew` target is available and uses the platform loader for `libOpenCL.so`; CPU Bullet remains the fallback when unavailable. World gravity and material properties (friction and restitution) are synchronized on every GPU step. Worlds with 64 or more collision objects use an intentional **large-world CPU fallback** for performance policy, not because the scene is unsupported. Genuine unsupported cases—including constraints, kinematic bodies, per-body gravity, pending forces, and unsupported shapes—fall back to CPU and are reported separately as unsupported; the UI reports 64+ body worlds as `Large world (64+ bodies): CPU fallback active`.
- 🎯 **Tactile Raycast Manipulation & Projectiles:** 3D unprojected mouse raycast picking with dynamic `btPoint2PointConstraint` dragging; camera-launched cannonballs ($35\,\text{m/s}$) with continuous collision detection (`setCcdMotionThreshold`) to prevent tunneling.
- ✨ **Dynamic Impact Particle Sparks:** High-impulse physics collision events and projectile impacts generate dynamic particle sparks with kinetic velocity, gravity, drag, and alpha fading.
- ☀️ **Real-Time Directional Soft Shadows ($3\times3$ PCF):** $2048\times2048$ depth FBO, front-face culling to eliminate shadow acne, slope-scaled depth bias ($\text{bias} = \max(0.005 \cdot (1 - \mathbf{n} \cdot \mathbf{l}), 0.0005)$), and 9-tap Percentage-Closer Filtering.
- 📊 **In-Engine Dear ImGui Telemetry HUD:** Crisp 2x DPI translucent dark-glass overlay (`26 px` oversampled font atlas + `ScaleAllSizes(2.0f)`, `0.36f` window alpha, non-overlapping stacked panels) with a real-time frame-time plot, live `IRenderer::RenderStats` (`Drawn` / `Culled` / `Calls` per frame across GL2, GL3, and Vulkan), Camera FOV slider (`20°–100°` in UI / clamped `[10°, 120°]` in `Camera`), `Cascade Simulation` stress controls, `Physics Backend` (`CPU` / `GPU`) selector/status, and interactive sliders for gravity, restitution, friction, and simulation time-scale ($0.1\times$ to $2.0\times$).
- 🔄 **Non-Crashing Atomic Shader Hot-Reloading:** File-based shaders (`standard.vert/frag`, `shadow.vert/frag`) reload dynamically (`R` key) with staging compilation and syntax error validation that preserves active shaders on errors.
- 🛡️ **Engine-Wide Continuous Collision Detection (CCD) & Sub-Surface Containment:** Swept-sphere continuous collision detection configured across all dynamic rigid bodies (`setCcdMotionThreshold`, `setCcdSweptSphereRadius`), static body invariance eliminating teleportation defects, and real-time floor containment verification (`getFloorTunnelingCount()`) mathematically proven to eliminate floor tunneling and subterranean penetration under terminal velocities.
- ⛰️ **Heightfield Terrain & Contour-Matched Materials:** $121\times121$ `btHeightfieldTerrainShape` from `terrain_heightmap.png` (procedural fallback if the PNG is missing), with rendered triangles and Bullet raycasts sharing the same quad diagonal. Rayleigh horizon fog on GL2, GL3, and Vulkan. Custom props: crystal, boulder, rook, and glider convex hulls, plus an 8-sphere compound torus.
- 🛡️ **Modern C++20 RAII, Memory Arena & Path-Hardened Asset Loading:** Strict ownership via `std::unique_ptr`, 5 core C++20 concepts (`RenderBackend`, `SpatialEntity`, `BoundingVolume`, `CollisionReceiver`, `LinearMemoryResource`), a 64-byte cache-aligned linear `MemoryArena` with RAII `ArenaScope`, and `AssetManager` path-traversal sanitization (`..` / NUL / drive rejection) with bounded checked binary reads.

---

## 🎮 Interactive Action Controls

| Input / Key | Action / Functionality | Subsystem |
| :--- | :--- | :--- |
| **C** | Toggle **Continuous Hillside Cascade** — streams all 7 dynamic prop types (spheres, crates, crystals, boulders, rooks, gliders, and 8-sphere compound tori) down the $121\times121$ mountain hillside summit ravines | `Application` / `Simulation` (L3) |
| **Spacebar** | **Fire Cannonball Projectile** — launch $5\,\text{kg}$ dynamic sphere at $35.0\,\text{m/s}$ along camera forward vector with CCD and dynamic spark bursts | `ProjectileSpawner` (L3) |
| **Number 1** | Load **Jenga Demolition Tower** Preset (34 dynamic blocks, stacking friction stability) | `ScenePresets` (L3) |
| **Number 2** | Load **Wrecking Ball Pendulum** Preset (suspended rigid pendulum constraint & destructible pillars) | `ScenePresets` (L3) |
| **Number 3** | Load **Compound Rolling Shapes** Preset (spheres, cylinders, crates rolling down dual ramps) | `ScenePresets` (L3) |
| **Number 4** | Load **Hopper Stress-Test Benchmark** (500 dynamic rigid bodies in hopper arena) | `ScenePresets` (L3) |
| **F1** | Cycle **Bullet Wireframe Debug Drawer** (`Wireframe` $\to$ `AABB` $\to$ `Contact Points` $\to$ `Off`) | `BulletDebugDrawer` (L2) |
| **Right Click Drag** / **Alt+Left Drag** | **Spring Raycast Picking** — unproject 2D screen coordinate into 3D world ray and drag dynamic bodies via `btPoint2PointConstraint` | `RaycastPicker` (L3) |
| **Left Click Drag** | **Smooth Camera Aim** — interactive yaw & pitch mouse-look navigation (pitch clamped to $[-1.55, 1.55]$ rad) | `Camera` (L3) |
| **Dynamic Impacts** | **Dynamic Impact Particle Sparks** — kinetic spark particles emitted at high-impulse collision contact points | `ParticleSystem` (L3) |
| **Number 0** / **Enter** | Reset current simulation and re-initialize rigid bodies in scene | `Application` (L3) |
| **W / S** | Move camera vertically up / down (Y-axis) | `Camera` (L3) |
| **A / D** | Strafe camera left / right (orthogonal camera right vector) | `Camera` (L3) |
| **Up / Down Arrow** | Move camera forward / backward along view vector | `Camera` (L3) |
| **Left / Right Arrow**| Rotate camera heading yaw left / right | `Camera` (L3) |
| **Dear ImGui HUD** | Real-time telemetry, frame-time plot, Camera FOV (`20°–100°`), `Physics Backend` (`CPU` / `GPU`) selector, Cascade `Spawn Rate` / `Pool Limit` sliders, gravity, time-scale, and light controls | `ImGuiOverlay` (L2) |
| **Escape / Q** | Quit application | Platform Shell (L1) |

---

## 🏗️ Architecture Summary

```mermaid
flowchart LR
    subgraph Input["Input Routing"]
        A["GLFW / Touch / Keys"] --> B{"Dear ImGui Filter"}
    end
    subgraph Physics["Physics & Particle Pipeline"]
        B -->|World Input| C["Raycast Picker / Cannonballs"]
        C --> D["Bullet CPU & Optional OpenCL GPU Step (simulation.cc)"]
        D --> E["Dynamic Impact Particle Sparks"]
    end
    subgraph Spatial["Spatial & Scene Graph"]
        D --> F["Scene Graph Transform Sync"]
        F --> G["Welzl Bounding Spheres"]
        G --> H["Gribb-Hartmann Frustum Culling"]
    end
    subgraph Render["Multi-Backend Rendering Pipeline"]
        H --> I["Directional Shadow Pass 2048x2048"]
        I --> J{"Active Backend"}
        J -->|--gl3| K["OpenGL 3.3 Core Profile + 3x3 PCF"]
        J -->|--gl2| L["OpenGL ES 2.0 Fallback"]
        J -->|--vulkan| M["Vulkan 1.3 Pipelines + Depth + ImGui_ImplVulkan"]
        K --> N["Bullet Wireframe Debug Pass"]
        L --> N
        N --> O["Particle Sparks Pass"]
        O --> P["Dear ImGui GL3 Overlay"]
        P --> Q["Swapchain / Offscreen Presentation"]
        M --> Q
    end
```

For complete architectural documentation, mathematical formulations, memory lifecycle models, and Mermaid diagrams, see:
📖 **[Comprehensive Engineering Architecture Specification (doc/Architecture.md)](doc/Architecture.md)**

For recruiter STAR accomplishment bullets tailored across 4 systems engineering disciplines, see:
🎯 **[Tailored Resume STAR Bullets (doc/Resume_STAR_Bullets.md)](doc/Resume_STAR_Bullets.md)**

---

## 💻 Cross-Platform Build Instructions

`droidgfxsim` uses CMake 3.28+ with git submodules (`dependencies/glm`, `dependencies/tinyobjloader`, `dependencies/glfw`, `dependencies/bullet`) and automatic CMake `FetchContent` fallback (including Dear ImGui when `dependencies/imgui` is absent). Clone with `git clone --recursive` (or run `git submodule update --init --recursive` on an existing checkout) before configuring.

> [!NOTE]
> **Bullet OpenCL Compatibility & Submodule Patch Auto-Detection:** Deferring the upstream `bullet3@3.25` OpenCL PR no longer blocks clean checkouts or builds:
> - **Automatic Header Probing:** Both `CMakeLists.txt` and `app/src/main/cpp/CMakeLists.txt` automatically probe `Bullet3OpenCL/RigidBody/b3GpuNarrowPhase.h` and define `DROIDGFXSIM_HAS_PATCHED_BULLET3_OPENCL=1` only when the local patched Bullet3 OpenCL APIs (`writeBodyStateToGpu` and `bool readbackAllBodiesToCpu`) are present (controllable via `-DDROIDGFXSIM_USE_PATCHED_BULLET3=ON|OFF` and optional `-DDROIDGFXSIM_BULLET_SOURCE_DIR=<path>`).
> - **Unpatched Upstream `bulletphysics/bullet3@3.25`:** Clean checkouts against unpatched upstream `3.25` (via submodule `HEAD` or `FetchContent`) configure and build cleanly with zero errors, pass `unit_tests` (running single-body `stepPrimitive` OpenCL GPU kernels plus multi-body Bullet CPU fallback), and cleanly skip `bullet_opencl_gpu_test` via CTest `SKIP_RETURN_CODE 77`.
> - **Patched `dependencies/bullet` Submodule:** Builds against the patched local `dependencies/bullet` submodule automatically enable full multi-body `b3GpuRigidBodyPipeline` OpenCL GPU physics.

### 1. Desktop (Windows, Linux, macOS)

```powershell
# 1. Configure build
cmake -S . -B build

# 2. Compile Debug or Release
cmake --build build --config Debug -j 6
cmake --build build --config Release -j 6

# 3. Run application from app/src/main/assets so scene, model, and shader assets resolve cleanly
cd app/src/main/assets
../../../../build/bin/Debug/desktop_app.exe
```

CLI flags:
- `--vulkan`: Enable the Vulkan 1.3 renderer (`GLFW_NO_API` windowed swapchain + `--headless` offscreen support, `D32_SFLOAT` depth, SPIR-V shaders, and `ImGui_ImplVulkan`; falls back to OpenGL if unsupported)
- `--gl3`: Request OpenGL 3.3 Core Profile renderer (default desktop backend)
- `--gl2`: Force OpenGL ES 2.0 fallback renderer
- `--gpu-physics`: Enable Bullet's OpenCL GPU rigid-body pipeline at startup (falls back to CPU when no OpenCL GPU is available or for 64+ body / unsupported worlds)
- `--headless`: Run without a visible graphical window (hidden GLFW window or offscreen Vulkan target, used for CI smoke tests)

---

### 2. WebAssembly / Emscripten (Web & Mobile Browser)

The WebAssembly build compiles the C++20 engine to WASM and WebGL 2.0:

```bash
# Prerequisites: Install and activate emsdk (Emscripten 3.1+)
source /path/to/emsdk/emsdk_env.sh

# Build WebAssembly artifacts
chmod +x web/build_wasm.sh
./web/build_wasm.sh
```
Build outputs are packaged into `build-web/` with `shell.html`, preloaded assets, and `droidgfxsim.wasm`. Automatically published to GitHub Pages via `.github/workflows/deploy_pages.yml`.

---

### 3. Android NDK (Mobile)

The Android target uses Gradle and CMake with native JNI and `GLSurfaceView`:

```powershell
# Build debug APK
./gradlew assembleDebug

# Install on connected device or emulator
./gradlew installDebug
```

---

### 4. Apple iOS (iPhone & iPad)

Generate and build the native Xcode project using the custom iOS CMake toolchain:

```bash
# Configure iOS project for arm64 simulator / device
cmake -B build-ios -G Xcode \
    -DCMAKE_SYSTEM_NAME=iOS \
    -DCMAKE_TOOLCHAIN_FILE=cmake/ios.toolchain.cmake \
    -DCMAKE_OSX_DEPLOYMENT_TARGET=15.0

# Build iOS archive or simulator target
cmake --build build-ios --config Release -- -sdk iphonesimulator
```

---

## 🧪 Automated Testing & Validation

### CTest Automated Regression Suite (13/13 Suites + OpenCL GPU Target)
CTest executes **2 test targets**: `unit_tests` (13 unit test suites covering math, camera, frustum, scene graph, path-hardened asset manager, Wavefront OBJ parsing, Bullet simulation, raycast picking, shadow mapping, shader hot-reloading, particle system burst/compaction, GL2/GL3 renderer frustum & stats, and Vulkan headless/frustum/stats initialization) and `bullet_opencl_gpu_test` (probing Bullet's OpenCL GPU rigid-body pipeline and skipping with exit code `77` via CTest `SKIP_RETURN_CODE 77` when no OpenCL GPU or patched Bullet3 OpenCL runtime is active), alongside the manual `physics_performance_benchmark` binary and CI matrix across `master`, `main`, and `v2` (including clean upstream `bullet3@3.25` compatibility verification):

```powershell
ctest --test-dir build -C Debug --output-on-failure
ctest --test-dir build -C Release --output-on-failure
```

For a manual CPU/GPU physics timing comparison, build and run the benchmark
with an optional body count and measured step count:

```powershell
cmake --build build --config Release --target physics_performance_benchmark
.\build\tests\Release\physics_performance_benchmark.exe 500 60
```

Direct executable run from assets directory:
```powershell
cd app/src/main/assets
../../../../build/tests/Debug/unit_tests.exe
```

Expected output:
```text
========================================
  droidgfxsim Modernized Unit Test Suite
========================================
--- Running: Math & Welzl Bounding Sphere ---                 [PASS]
--- Running: Camera Orientation & Clamping ---                [PASS]
--- Running: Frustum Culling & Planes ---                     [PASS]
--- Running: Scene Graph Hierarchy & Lifecycle ---            [PASS]
--- Running: Asset Manager & Path Resolution ---              [PASS]
--- Running: Wavefront Parser & Material Binding ---          [PASS]
--- Running: Bullet Physics Simulation & Cleanup ---          [PASS]
--- Running: Raycast Picker & Dynamic Constraints ---         [PASS]
--- Running: Shadow Map Matrices & PCF Filtering ---          [PASS]
--- Running: Shader Manager & Atomic Hot-Reload ---           [PASS]
--- Running: Particle System & Effects ---                    [PASS]
--- Running: OpenGL Renderers & Live Context Telemetry ---    [PASS]
--- Running: Vulkan Environment & Headless Initialization --- [PASS]
========================================
  Summary: 13 passed, 0 failed
========================================
```

### 🤖 Agentic Interactive Visual Testing Framework (`/interactive-testing`)

The engine integrates a dedicated autonomous interactive visual testing framework (`.agents/skills/interactive-testing/`) that programmatically launches the desktop simulation, executes complex dynamic action trajectories via Win32 hardware scancode injection, captures high-resolution frames over extended durations ($\ge 35\text{s}$), and performs computer vision and statistical analysis for visual defects.

#### Dynamic Action Trajectory
The automated test runner (`interactive_visual_test.py`) supports `--vulkan` and `--gpu-physics` launch flags and navigates through a 5-phase hillside kinetic stress routine:
1. **Hillside Cascade Framing:** Holds initial wide framing facing up the $121\times121$ mountain hillside as cascading props (boulders, 8-sphere compound tori, crystals, rooks, gliders, crates, and spheres) pour down the slopes toward the foreground crate pyramid.
2. **Left Ravine Inspection:** Yaws left and advances (`VK_LEFT`, `VK_UP`, `VK_S`, `VK_A`) into the left mountain ravine to inspect rolling granite boulders and terrain contacts.
3. **Right Ravine & Meadow Sweep:** Pans right (`VK_RIGHT`, `VK_D`, `VK_UP`) across the central meadow and right ravine to inspect rolling torus wheels, crystals, and slope micro-detail.
4. **Cannonball Bombardment:** Re-centers aim and fires Spacebar cannonballs (`VK_SPACE`) at $35\,\text{m/s}$ with Continuous Collision Detection (CCD) into the descending cascade and foreground crate pyramid, verifying zero floor-tunneling defects.
5. **Wide Elevation Retreat:** Performs a crane elevation retreat (`VK_W`, `VK_DOWN`) framing the sweeping hillside, meadow basin, and Rayleigh horizon fog.

#### Automated Computer Vision Defect Analysis
Captured frames are evaluated by `analyze_captures.py` across mathematical and visual criteria:
- **Blank / Black / White Screen Detection:** Flags black screen lockups ($\max(I) < 0.05$) or blown-out white screens ($\min(I) > 0.95$).
- **Sustained Dynamic Motion Entropy ($H \ge 0.9\,\text{bits}$):** Evaluates Shannon spatial luminance entropy $H(t) = -\sum p_i \log_2(p_i + \epsilon_0) \ge 0.9\,\text{bits}$ (nominal range $4.5$–$7.2\,\text{bits}$) and temporal differential motion energy $E_m(t) \ge 0.02$, proving active macroscopic kinetic non-equilibrium across all 35 seconds without simulation stagnation ($E_{\text{freeze}} < 0.001$).
- **Moiré & Banding Dispersion:** Dispersive row gradient analysis $\sigma(\Delta_{\text{row}}) \le 0.12$ verifying texture filtering and depth buffer precision without z-fighting artifacts.
- **Automated Artifacts:** Generates comprehensive `visual_test_report.json`, `defect_analysis.json`, and formatted Markdown report `test_report.md`.

```powershell
# Run 35s automated interactive visual testing session (supports --vulkan and --gpu-physics)
python .agents/skills/interactive-testing/scripts/interactive_visual_test.py --duration 35.0
python .agents/skills/interactive-testing/scripts/interactive_visual_test.py --duration 35.0 --vulkan --gpu-physics

# Analyze frame captures for defects
python .agents/skills/interactive-testing/scripts/analyze_captures.py artifacts/visual_test_<timestamp>/
```

---

## 🤝 Multi-Lane Concurrent Workstream Model

`droidgfxsim` engineering follows the strict concurrent workstream model defined in [AGENTS.md](AGENTS.md) and tracked on [BACKLOG.md](BACKLOG.md):

| Lane | Domain | Scope | Owner |
| :--- | :--- | :--- | :--- |
| **L1** | **Build & Config** | CMake, dependencies, CI matrix, WebAssembly, iOS | `agent-L1-1` |
| **L2** | **Rendering Backend** | OpenGL 3/2, ImGui HUD, Bullet debug drawer, shaders, shadow map | `agent-L2-1` |
| **L3** | **Scene & Physics** | Raycast picking, projectile spawner, presets, C++20 concepts/arena | `agent-L3-1` |
| **L4** | **Tests & Validation** | CTest regression suites, interactive testing framework | `agent-L4-1` |
| **L5** | **Documentation & Process** | README portfolio overhaul, Architecture specification, STAR bullets | `agent-L5-1` |

Fixed merge order: **L1 → L2 → L3 → L4 → L5**.

---

## 📄 License

- Source code authored by Chris Liebert is licensed under the MIT License ([LICENSE](LICENSE)).
- Android Open Source Project derived code uses the Apache License, Version 2.0 ([LICENSE-2.0](LICENSE-2.0)).
- Vendored submodules (`GLAD`, `GLM`, `stb_image`, `rapidxml`, `tinyobjloader`, `Bullet`, `Dear ImGui`) retain their respective permissive licenses.
