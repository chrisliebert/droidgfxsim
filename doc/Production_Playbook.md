# Production Playbook: droidgfxsim

## 1. Build & Release Engineering

### Desktop Application (Windows, Linux, macOS)
Requirements:
- CMake 3.28+
- Modern C++20 compiler (MSVC 2022/2026, Clang 16+, GCC 13+)

Configure and build:
```powershell
# Configure
cmake -S . -B build

# Build Debug
cmake --build build --config Debug

# Build Release
cmake --build build --config Release
```

Run desktop simulation:
```powershell
cd app/src/main/assets

# Default OpenGL 3.3 Core Profile
../../../build/bin/Debug/desktop_app.exe

# Vulkan 1.3 renderer
../../../build/bin/Debug/desktop_app.exe --vulkan

# Force OpenGL 3.3 Core or OpenGL ES 2.0 fallback
../../../build/bin/Debug/desktop_app.exe --gl3
../../../build/bin/Debug/desktop_app.exe --gl2

# Enable Bullet3 OpenCL GPU physics (<64-body policy, CPU fallback)
../../../build/bin/Debug/desktop_app.exe --gpu-physics

# Headless smoke-test run (hidden window, exits after 2.0s)
../../../build/bin/Debug/desktop_app.exe --headless
```

Run unit test & GPU CTest targets (2/2 CTest targets: `unit_tests` + conditional `bullet_opencl_gpu_test`, plus clean upstream Bullet `3.25` compatibility build/test):
```powershell
# Debug and Release configurations
ctest --test-dir build -C Debug --output-on-failure
ctest --test-dir build -C Release --output-on-failure

# Upstream Bullet 3.25 compatibility build & test (unit_tests passes; bullet_opencl_gpu_test skips with code 77)
cmake -S . -B build-compat -DDROIDGFXSIM_USE_PATCHED_BULLET3=OFF
cmake --build build-compat --config Release
ctest --test-dir build-compat -C Release --output-on-failure

# Manual CPU/GPU physics benchmark (body count, measured steps)
.\build\tests\Release\physics_performance_benchmark.exe 500 30
```

---

### Android NDK Application
Requirements:
- Android Studio Hedgehog / Iguana / Jellyfish (AGP 8.2+)
- Android NDK 26+
- JDK 17

Build via Gradle:
```powershell
./gradlew assembleDebug
```

Install to connected device / emulator:
```powershell
./gradlew installDebug
```

---

## 2. Automated Regression & Visual Verification

### Building and Running Unit Test Binaries
```powershell
cmake --build build --config Debug --target unit_tests bullet_opencl_gpu_test physics_performance_benchmark
ctest --test-dir build -C Debug --output-on-failure
```

### Running Automated Interactive Visual Testing
```powershell
# Default OpenGL interactive visual test
python .agents/skills/interactive-testing/scripts/interactive_visual_test.py --duration 35.0

# Vulkan 1.3 + GPU physics interactive visual test
python .agents/skills/interactive-testing/scripts/interactive_visual_test.py --duration 35.0 --vulkan --gpu-physics
```

Produces:
- `frame_XXX_YY.Ys.png` (time-series captures)
- `defect_analysis.json` (luminance, banding, and stability metrics)
- `visual_test_report.json` & `test_report.md` (motion entropy and verdict summary)

---

## 3. Concurrent Agent Workstream Rules (Quick Reference)

- Lane L1: Build & Config (`CMakeLists.txt`, `build.gradle`)
- Lane L2: Rendering Backend (`gl2_renderer.*`, `gl3_renderer.*`, `gl_code.*`, `vulkan_renderer.*`, `imgui_overlay.*`, `particle_system.*`, `shadow_map.*`, `shader_manager.*`, `bullet_debug_drawer.*`)
- Lane L3: Scene, Asset Pipeline & Physics (`scene_graph.*`, `wavefront_factory.*`, `terrain.*`, `application.*`, `simulation.*`, `camera.*`, `raycast_picker.*`, `projectile_spawner.*`, `scene_presets.*`)
- Lane L4: Tests & Validation (`tests/`, `.agents/skills/interactive-testing/`)
- Lane L5: Documentation & Process (`README.md`, `BACKLOG.md`, `doc/`)

Merge order: **L1 → L2 → L3 → L4 → L5**.
