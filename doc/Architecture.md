# droidgfxsim — Engineering Architecture & Subsystem Specification

`droidgfxsim` is a cross-platform, high-performance 3D graphics engine and rigid-body physics simulation environment written in modern C++20. It delivers a modular architecture running identically across Desktop (Windows, Linux, macOS), Mobile (Android NDK, Apple iOS), and Web (WebAssembly / WebGL 2.0).

---

## 1. High-Level Engine Pipeline

The engine architecture decouples input event dispatch, physics simulation, spatial culling, multi-pass rendering, and telemetry overlays. Each frame processes through a strictly ordered pipeline:

```mermaid
flowchart TD
    A["Window / Input Event Routing<br/>GLFW 3.5.1 / Android JNI / iOS UIKit / Wasm"] --> B{"Dear ImGui Filter<br/>WantCaptureMouse / Keyboard"}
    B -- Input Captured by UI --> C["Engine UI Interaction<br/>Simulation Sliders / Backend Toggle / Camera FOV"]
    B -- Input Passed to World --> D["Interactive World Controls<br/>Raycast Picking / Projectile Spawn / Camera Aim"]
    
    C --> E["Bullet Physics Simulation Step<br/>CPU btDiscreteDynamicsWorld or Optional OpenCL GPU (< 64 Bodies)<br/>+ 121x121 HeightmapTerrain"]
    D --> E
    
    E --> F["Scene Graph Transform Synchronization<br/>Update TransformNodes & Emit ParticleSystem Impact Sparks"]
    
    F --> G["Directional Shadow Depth Pass (ShadowMap)<br/>Light Space Matrix Render to 2048x2048 FBO<br/>Front-Face Culling"]
    
    G --> H["Frustum Culling & Visibility Determination<br/>Gribb-Hartmann Extraction & Welzl Bounding Spheres"]
    
    H --> I{"Active IRenderer Backend<br/>--gl3 / --gl2 / --vulkan"}
    I -- "OpenGL 3.3 Core / ES 2.0" --> J1["Forward GL Render Pass<br/>VAO/VBO Batching, 3x3 PCF & Rayleigh Fog"]
    I -- "Vulkan 1.3" --> J2["Explicit Vulkan Render Pass<br/>Swapchain, Depth, SPIR-V & Descriptor Sets"]
    
    J1 --> K["Bullet Wireframe Debug & Particle Pass<br/>Collision Hulls / AABBs / Contact Sparks"]
    K --> L["Dear ImGui Draw Pass<br/>2x-DPI Translucent HUD (ImGui_ImplOpenGL3)"]
    J2 --> M["Dear ImGui Vulkan Pass<br/>2x-DPI Translucent HUD (ImGui_ImplVulkan)"]
    
    L --> N["Buffer Swap & Presentation<br/>glfwSwapBuffers / eglSwapBuffers"]
    M --> O["Swapchain Queue Present<br/>vkQueuePresentKHR"]
```

---

## 2. Core Subsystems & Modular Architecture

```mermaid
graph TB
    subgraph PlatformLayer["Platform & OS Abstraction Layer"]
        GLFW["Desktop (GLFW 3.5.1)<br/>Windows / Linux / macOS"]
        AndroidNDK["Android NDK (JNI / EGL)<br/>GLSurfaceView"]
        iOS["Apple iOS (UIKit)<br/>GLKViewController"]
        WASM["WebAssembly (Emscripten)<br/>HTML5 Shell / WebGL 2.0"]
    end

    subgraph CoreEngine["Engine Core Runtime (droidgfxsim_core)"]
        App["Application Controller<br/>Main Loop & Lifecycle"]
        AssetMgr["AssetManager<br/>Path-Sanitized & Checked Resolution"]
        MemArena["MemoryArena & Concepts<br/>64-Byte Cache Aligned / RAII Scoping"]
    end

    subgraph PhysicsModule["Physics & Interaction Pipeline"]
        Sim["Simulation<br/>btDiscreteDynamicsWorld &<br/>Optional Bullet3 OpenCL GPU (< 64 Bodies)"]
        Terrain["HeightmapTerrain<br/>121x121 btHeightfieldTerrainShape"]
        Raycast["RaycastPicker<br/>btPoint2PointConstraint Drag"]
        Projectile["ProjectileSpawner<br/>CCD Dynamic Cannonballs"]
        Presets["ScenePresets<br/>Jenga / Wrecking Ball / Compound / Stress"]
    end

    subgraph SpatialSceneGraph["Spatial Scene Graph & Visibility"]
        SceneGraph["Hierarchical Scene Graph<br/>scenegraph::Node Hierarchy"]
        Welzl["MathUtil::welzlBoundingSphere<br/>Exact O(N) Minimal Enclosing Sphere"]
        Frustum["Frustum<br/>Gribb-Hartmann 6-Plane Extraction"]
    end

    subgraph RenderingBackend["Modular Rendering Backend (IRenderer)"]
        IRenderer["IRenderer Interface<br/>Render + Live RenderStats"]
        Vulkan["VulkanRenderer<br/>Vulkan 1.3 Frustum Culling / Depth / SPIR-V"]
        GL3["GL3SceneGraphRenderer<br/>Core Profile 3.3 / ES 3.0 VAOs"]
        GL2["GL2SceneGraphRenderer<br/>Legacy ES 2.0 Fallback"]
        ShadowMap["ShadowMap FBO<br/>2048x2048 Depth & Light Matrix"]
        ShaderMgr["ShaderManager<br/>Atomic Hot-Reloading & GLSL Injection"]
        DebugDrawer["BulletDebugDrawer<br/>btIDebugDraw Line Renderer"]
        Particles["ParticleSystem<br/>Dynamic Impact Sparks"]
        ImGuiHUD["ImGuiOverlay<br/>2x-DPI Translucent HUD (GL3 / Vulkan)"]
    end

    PlatformLayer --> CoreEngine
    CoreEngine --> PhysicsModule
    CoreEngine --> SpatialSceneGraph
    CoreEngine --> RenderingBackend
    PhysicsModule --> SpatialSceneGraph
    SpatialSceneGraph --> RenderingBackend
```

---

## 3. Subsystem Breakdown & Design Contracts

### 3.1 Input Event Routing, Startup Flags & Telemetry Filtering
Desktop startup options parsed in `native/src/main.cc` select the active renderer, physics backend, and window visibility before initializing GLFW 3.5.1:
- **`--vulkan`:** Probes `VulkanRenderer::isSupported()` and initializes `VulkanRenderer` (`Vulkan 1.3` with `1.0` loader fallback), automatically falling back to OpenGL if Vulkan is unavailable or swapchain/device creation fails.
- **`--gl3`:** Requests an OpenGL 3.3 Core Profile context and `GL3SceneGraphRenderer`.
- **`--gl2`:** Forces the `GL2SceneGraphRenderer` OpenGL ES 2.0 fallback path.
- **`--gpu-physics`:** Enables Bullet3 OpenCL GPU physics via `Simulation::setPhysicsBackend(true)` (retaining automatic CPU fallback when no OpenCL GPU is available or when scene body counts reach the conservative threshold).
- **`--headless`:** Creates a hidden window (`GLFW_VISIBLE = GLFW_FALSE`), skips ImGui UI creation, and exits cleanly after $2.0\,\text{s}$ for automated CI smoke tests.

All user input (keyboard presses, mouse motion, mouse buttons) is intercepted by `ImGuiOverlay` before reaching gameplay code:
1. `ImGui_ImplGlfw_CursorPosCallback` / `MouseButtonCallback` (installed for OpenGL via `ImGui_ImplGlfw_InitForOpenGL` or Vulkan via `ImGui_ImplGlfw_InitForVulkan`) process raw OS events.
2. If `ImGui::GetIO().WantCaptureMouse` is true, mouse delta and clicks are consumed by the telemetry HUD and blocked from camera look or raycast picking.
3. If `ImGui::GetIO().WantCaptureKeyboard` is true, keystrokes are blocked from scene preset triggers or camera navigation (with `Escape` and `Q` still permitted to close the window).
4. When uncaptured (`native/src/main.cc` `clickFunc`, `motionFunc`, `keyboardFunc`):
   - **Left Click Drag:** Rotates camera view angles (`Camera::aim()`, yaw and pitch clamped to $[-1.55, 1.55]\,\text{rad}$).
   - **Right Click Drag / Alt + Left Click Drag:** Invokes `Application::pickBody()`, `dragBody()`, and `releaseBody()` (`RaycastPicker::pick()` / `drag()`), emitting `ParticleSystem` bursts at the constraint pivot.
   - **Spacebar:** Launches a $5.0\,\text{kg}$ CCD projectile via `Application::shootProjectile(35.0f)` ($35.0\,\text{m/s}$) with a 25-particle muzzle burst.
   - **C:** Toggles **Continuous Cascade Mode** (`Application::cascade_mode_active`, also controllable in the `Cascade Simulation` HUD panel).
   - **Number Keys (1–4):** Triggers `Application::loadScenePreset(0..3)` (`ScenePresets::loadPreset()`) and refreshes Vulkan mesh/texture state when `--vulkan` is active.
   - **0 / Enter:** Tears down and reconstructs `Application` to reset the simulation.
   - **F1:** Cycles `BulletDebugDrawer` visualization modes (`DBG_DrawWireframe`, `DBG_DrawAabb`, `DBG_DrawContactPoints`, off).
   - **W / S, A / D, Arrow Keys:** Vertical camera translation (`W`/`S`), lateral strafe (`A`/`D`), forward/backward movement (`Up`/`Down`), and heading yaw (`Left`/`Right`).
   - **Q / Escape:** Closes the GLFW window.
   - **Dear ImGui HUD Controls:** Exposes `Camera FOV` (`controls.camera_fov` $\to$ `Application::setCameraFov()`, $20^\circ\text{–}100^\circ$), `Step Frame` (`controls.step_requested` $\to$ `Application::step()`), `Scene Preset` selector, `Physics Backend` (`CPU` / `GPU` radio toggle and fallback status), `Cascade Simulation` (`Spawn Rate`, `Pool Limit`, `Pour Wave (20)`), `Particle FX & Telemetry`, `Bullet Debug Visualizer` checkboxes, and the `Atomic Hot-Reload Shaders (R)` HUD button (sets `controls.hot_reload_requested`, paired with `ShaderManager::atomicReload()`).

### 3.2 Physics Simulation, Heightfield Terrain & GPU Backend
- **Discrete Dynamics World:** Backed by Bullet's `btDiscreteDynamicsWorld`, `btDbvtBroadphase`, and `btSequentialImpulseConstraintSolver` (stepping at $\Delta t = 1/60\,\text{s}$ with up to 10 substeps at $1/120\,\text{s}$).
- **Heightfield Terrain (`HeightmapTerrain`):** Loads a $121\times121$ elevation grid (`scale_x = 0.75`, `scale_z = 0.75`, height range $[-1.5, 24.0]$) from `terrain_heightmap.png` via `AssetManager`, falling back to `HeightmapTerrain::generateProcedural()` (`evalAnalyticalHeight()`) if missing. Generates both a matched triangle mesh (`buildGeometryNode()`) and a static `btHeightfieldTerrainShape` (`createCollisionShape()`) sharing the same quad diagonal orientation so visual geometry, Bullet raycasts, and terrain collisions match.
- **Optional Bullet3 OpenCL GPU Physics & Conservative Fallback Policy:**
  - `Simulation` supports `PhysicsBackend::CPU` and `PhysicsBackend::GPU` (`setBackend()`, `setPhysicsBackend()`, `isGPUPhysicsAvailable()`, `isGPUPhysicsActive()`).
  - When `DROIDGFXSIM_HAS_BULLET3_OPENCL` is enabled and an OpenCL GPU device is detected, `GpuPhysicsBackend` constructs a Bullet3 OpenCL pipeline (`b3GpuRigidBodyPipeline`, `b3GpuNarrowPhase`, `b3GpuSapBroadphase`, `b3DynamicBvhBroadphase`) alongside a fallback single-primitive OpenCL kernel (`stepPrimitive`).
  - Supports spheres, boxes, cylinders, capsules, convex hulls, compounds, and `HeightmapTerrain` (registered as a concave triangle mesh with CPU-side heightfield penetration and friction correction applied on GPU readback).
  - Enforces an intentional **conservative CPU fallback threshold** (`kGpuPhysicsConservativeBodyFallbackThreshold = 64`): scenes with $< 64$ collision objects can step on the OpenCL GPU pipeline when supported, whereas scenes with $\ge 64$ collision objects—or unsupported constraints, kinematic/no-contact-response bodies, per-body gravity, or pending external forces—fall back automatically to CPU Bullet (`"Large world (64+ bodies): CPU fallback active"` in the HUD).
- **Dynamic Raycast Picking:**
  - Converts screen coordinates $(x, y)$ to NDC $[-1, 1]$.
  - Unprojects clip-space points via $(\mathbf{P} \times \mathbf{V})^{-1}$ to determine world-space near and far ray bounds.
  - Queries `dynamics_world->rayTest()`. Upon dynamic rigid-body intersection, binds a single-body `btPoint2PointConstraint` at local pivot $\mathbf{T}^{-1}_{\text{body}} \mathbf{x}_{\text{hit}}$.
  - Clamps maximum constraint impulse to $30.0\,\text{N}\cdot\text{s}$ with low tau ($0.001$) to create a stiff, responsive dragging spring while preventing solver instability.
- **Continuous Collision Detection (CCD):** Dynamic projectiles configure `setCcdMotionThreshold(0.2f)` and `setCcdSweptSphereRadius(0.2f)` (and dynamic debris/props configure proportional swept-sphere radii) to prevent tunneling against terrain and thin geometry.
- **Dynamic Scene Presets:** 4 sandboxes managed via `ScenePresets::loadPreset()`:
  - *Jenga:* 34 stacked rectangular blocks testing contact solver friction and stacking equilibrium.
  - *Wrecking Ball:* Suspended pendulum constraint smashing into destructible pillar structures.
  - *Compound Shapes:* Multi-geometry obstacles, incline rolling ramps, and domino chains.
  - *Stress Test:* Hopper arena with 500 dynamic rigid bodies falling under gravity.

### 3.3 Spatial Scene Graph & Culling Architecture
The scene is represented as an N-ary hierarchy of `scenegraph::Node` objects:
- `TransformNode`: Holds local translation, rotation, and scaling matrices. On every simulation tick, active rigid body motion states write directly into `TransformNode` world matrices.
- `GeometryNode`: Holds mesh data, vertex/index buffers, material descriptors, and precomputed Welzl bounding spheres.
- `MaterialNode`: Binds named diffuse textures resolved through `AssetManager`.

### 3.4 Multi-Backend Rendering Architecture (OpenGL & Vulkan 1.3)
All renderers implement the `IRenderer::render(scenegraph::Node*, Camera*)` and `IRenderer::getRenderStats()` contract (`native/include/graphics/renderer_interface.h`), reporting per-frame `rendered_nodes`, `culled_nodes`, and `draw_calls` to the stacked non-overlapping Dear ImGui HUD (`native/src/main.cc`, `ImGuiOverlay`). `WavefrontSceneGraphFactory` resets `GeometryNode::center` to local `(0, 0, 0)` after vertex centering (preserving initial world translations on parent `TransformNode` matrices) so frustum-culling bounding spheres track tumbling rigid bodies accurately across every backend:
- **`GL3SceneGraphRenderer` (OpenGL 3.3 Core / ES 3.0):** Batches static VAO/VBO/IBO geometry per `GeometryNode`, uploads projection/modelview matrices via `std140` `TransformBlock` UBOs, accumulates hierarchical `TransformNode` matrices per recursion frame in `walk_render()`, culls geometry against Gribb-Hartmann frustum planes using Welzl spheres, and renders hemisphere ambient, Blinn-Phong specular, world-space micro-grain noise, and Rayleigh horizon fog (`vec3(0.55, 0.68, 0.82)`).
- **`GL2SceneGraphRenderer` (OpenGL ES 2.0 Fallback):** Provides legacy attribute/uniform rendering parity for older GLES 2.0 / desktop contexts without UBOs or VAOs, including recursive `TransformNode` scoping, Gribb-Hartmann frustum culling, and `RenderStats` reporting.
- **`ShadowMap` & `ShaderManager`:** `ShadowMap` manages a $2048\times2048$ `GL_DEPTH_COMPONENT24` depth FBO with front-face culling and light-space orthographic projection, while `ShaderManager` provides file-based shader staging and non-crashing `atomicReload()` swaps.
- **`VulkanRenderer` (Vulkan 1.3):** Targets `VK_API_VERSION_1_3` (falling back to `VK_API_VERSION_1_0` on older loaders), selects discrete/integrated physical devices, initializes explicit graphics/present queues and `VkSwapchainKHR` (with headless offscreen image fallback when `window == nullptr`), allocates `findDepthFormat()` (`VK_FORMAT_D32_SFLOAT`) depth buffers, culls `GeometryNode` bounding spheres against camera `Frustum` planes in `recordNodeDraw()`, compiles prebuilt SPIR-V vertex/fragment bytecode (`kVertexShaderSpv`, `kFragmentShaderSpv`), binds per-frame `FrameUBO` + `VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER` descriptor sets with `glm::mat4` push constants, stages RGBA textures from host-visible buffers into device-local `VkImage` VRAM via pipeline barriers, and renders `ImGuiOverlay` inside the active `VkRenderPass` via `ImGui_ImplVulkan` (with physics catch-up frames cleanly skipping intermediate unpresented Vulkan overlays).

---

## 4. Mathematical Formulations

### 4.1 Welzl Minimal Enclosing Bounding Sphere ($O(N)$)
Rather than relying on loose AABB center-extent spheres or Ritter approximations, `droidgfxsim` computes the exact minimal enclosing bounding ball in expected linear time using Emo Welzl's randomized recursive algorithm.

Given a point set $P \subset \mathbb{R}^3$ of $N$ vertices and a support set of boundary points $R$ ($|R| \le 4$):

$$\text{welzl}(P, R) = \begin{cases} 
\text{sphereFromBoundary}(R) & \text{if } P = \emptyset \text{ or } |R| = 4 \\
\text{welzl}(P \setminus \{p\}, R) & \text{if } p \in \text{welzl}(P \setminus \{p\}, R) \\
\text{welzl}(P \setminus \{p\}, R \cup \{p\}) & \text{otherwise}
\end{cases}$$

The base case boundary solver solves circumspheres analytically:
- **$|R| = 0$:** $B = (\mathbf{0}, 0)$
- **$|R| = 1$:** $B = (\mathbf{p}_0, 0)$
- **$|R| = 2$:** $B = \left( \frac{\mathbf{p}_0 + \mathbf{p}_1}{2}, \frac{\|\mathbf{p}_1 - \mathbf{p}_0\|}{2} \right)$
- **$|R| = 3$:** The circumcenter of triangle $(\mathbf{p}_0, \mathbf{p}_1, \mathbf{p}_2)$ lies in the triangle plane at:
  $$\mathbf{c} = \mathbf{p}_0 + \frac{\|\mathbf{d}_2\|^2 (\mathbf{d}_1 \times \mathbf{n}) \times \mathbf{d}_1 + \|\mathbf{d}_1\|^2 \mathbf{d}_2 \times (\mathbf{d}_1 \times \mathbf{n})}{2 \|\mathbf{d}_1 \times \mathbf{d}_2\|^2}$$
  where $\mathbf{d}_1 = \mathbf{p}_1 - \mathbf{p}_0$, $\mathbf{d}_2 = \mathbf{p}_2 - \mathbf{p}_0$, and $\mathbf{n} = \mathbf{d}_1 \times \mathbf{d}_2$.
- **$|R| = 4$:** Circumsphere of tetrahedron solved via Cramer's rule on the $4 \times 4$ determinant system:
  $$\begin{vmatrix} 
  \|\mathbf{x}\|^2 & x & y & z & 1 \\
  \|\mathbf{p}_0\|^2 & p_{0,x} & p_{0,y} & p_{0,z} & 1 \\
  \|\mathbf{p}_1\|^2 & p_{1,x} & p_{1,y} & p_{1,z} & 1 \\
  \|\mathbf{p}_2\|^2 & p_{2,x} & p_{2,y} & p_{2,z} & 1 \\
  \|\mathbf{p}_3\|^2 & p_{3,x} & p_{3,y} & p_{3,z} & 1 
  \end{vmatrix} = 0$$

### 4.2 Gribb-Hartmann Frustum Plane Extraction
View frustum culling extracts 6 clipping planes directly from the combined view-projection matrix $\mathbf{M} = \mathbf{P} \times \mathbf{V}$ in a single pass without matrix inversion:

Let $\mathbf{m}_{\text{row}, i}$ denote the $i$-th row vector of $\mathbf{M}$:

$$\begin{aligned}
\mathbf{\pi}_{\text{left}}   &= \mathbf{m}_{\text{row}, 4} + \mathbf{m}_{\text{row}, 1} \\
\mathbf{\pi}_{\text{right}}  &= \mathbf{m}_{\text{row}, 4} - \mathbf{m}_{\text{row}, 1} \\
\mathbf{\pi}_{\text{bottom}} &= \mathbf{m}_{\text{row}, 4} + \mathbf{m}_{\text{row}, 2} \\
\mathbf{\pi}_{\text{top}}    &= \mathbf{m}_{\text{row}, 4} - \mathbf{m}_{\text{row}, 2} \\
\mathbf{\pi}_{\text{near}}   &= \mathbf{m}_{\text{row}, 4} + \mathbf{m}_{\text{row}, 3} \\
\mathbf{\pi}_{\text{far}}    &= \mathbf{m}_{\text{row}, 4} - \mathbf{m}_{\text{row}, 3}
\end{aligned}$$

Each plane equation $\mathbf{\pi}_k = (A_k, B_k, C_k, D_k)$ is normalized:
$$A_k' = \frac{A_k}{\sqrt{A_k^2 + B_k^2 + C_k^2}}, \quad D_k' = \frac{D_k}{\sqrt{A_k^2 + B_k^2 + C_k^2}}$$

A bounding sphere $(\mathbf{c}, r)$ is culled if for any plane $k \in \{1 \dots 6\}$:
$$\mathbf{n}_k \cdot \mathbf{c} + D_k' < -r$$

### 4.3 Directional Shadow Mapping & $3\times3$ PCF Filtering
1. **Light-Space Projection:**
   Directional sun light is defined with light direction $\mathbf{l}$. An orthographic projection matrix $\mathbf{P}_{\text{light}}$ spanning $[-30, 30] \times [-30, 30] \times [1, 100]$ is combined with look-at view matrix $\mathbf{V}_{\text{light}}$:
   $$\mathbf{M}_{\text{light}} = \mathbf{P}_{\text{light}} \times \mathbf{V}_{\text{light}}$$

2. **Depth Pass:**
   Scene geometry is rendered into a $2048 \times 2048$ 24-bit depth texture with front-face culling (`glCullFace(GL_FRONT)`) to eliminate self-shadowing acne on planar surfaces.

3. **Slope-Scaled Depth Bias:**
   In `standard.frag`, the depth comparison bias dynamically scales with surface slope relative to incident light:
   $$\text{bias} = \max\left(0.005 \cdot (1.0 - \mathbf{n} \cdot \mathbf{l}),\, 0.0005\right)$$

4. **Percentage-Closer Filtering (PCF):**
   Shadow softness is evaluated by sampling a $3 \times 3$ kernel centered at projected light coordinates $(u, v)$:
   $$\text{shadow}(u, v, z) = \frac{1}{9} \sum_{x=-1}^{1} \sum_{y=-1}^{1} \text{step}\left(z - \text{bias},\, D\left(u + x \cdot \Delta u,\, v + y \cdot \Delta v\right)\right)$$
   where $\Delta u = \Delta v = \frac{1}{2048} \approx 0.00048828$.

---

## 5. Memory Lifecycle & Modern C++20 Architecture

```mermaid
classDiagram
    class Application {
        +scenegraph::Node* scenegraph_root
        +Simulation* simulation
        +Camera* camera
        +RaycastPicker* picker
        +ProjectileSpawner* spawner
        +BulletDebugDrawer* debug_drawer
        +step() void
        +render(IRenderer* renderer) void
        +loadScenePreset(int preset_index) bool
    }

    class Simulation {
        +std::unique_ptr~HeightmapTerrain~ terrain
        +btDiscreteDynamicsWorld* dynamics_world
        #btSequentialImpulseConstraintSolver* solver
        #btBroadphaseInterface* overlapping_pair_cache
        #btCollisionDispatcher* dispatcher
        #btDefaultCollisionConfiguration* collision_configuration
        #GpuPhysicsBackend* gpu_backend
        +step() void
        +addTerrainNode(TransformNode*, std::unique_ptr~HeightmapTerrain~) btRigidBody*
        +setBackend(PhysicsBackend backend) void
    }

    class HeightmapTerrain {
        -int width_
        -int length_
        -std::vector~float~ height_data_
        +buildGeometryNode(std::string name) GeometryNode*
        +createCollisionShape() btHeightfieldTerrainShape*
    }

    class Node {
        +std::string name
        +NodeType type
        +std::vector~Node*~ children
        +virtual ~Node()
    }

    class MemoryArena {
        -std::byte* buffer_
        -size_t capacity_
        -size_t offset_
        +allocate(size_t bytes, size_t alignment) void*
        +create~T~(args...) T*
        +allocate_span~T~(size_t count) std::span~T~
        +reset() void
        +get_marker() size_t
        +reset_to_marker(size_t marker) void
    }

    class ArenaScope {
        -MemoryArena& arena_
        -size_t saved_offset_
        -bool active_
        +~ArenaScope()
    }

    Application *-- Simulation
    Application *-- Node
    Simulation *-- HeightmapTerrain
    Node *-- Node
    ArenaScope o-- MemoryArena
```

### 5.1 RAII Ownership, Smart Pointers & Legacy Teardown
- **Modern `std::unique_ptr` Helpers:** `Simulation::terrain` owns its `droidgfxsim::HeightmapTerrain` via `std::unique_ptr<droidgfxsim::HeightmapTerrain>` (allocated with `std::make_unique` in `Application::parseXMLNode` and `Simulation::parseXMLNode`, and released via `terrain.reset()` in `~Simulation()` only after `dynamics_world` and `collision_shapes` are destroyed so `btHeightfieldTerrainShape`'s backing height buffer remains valid). `Application::loadXML` also scopes transient `rapidxml::xml_document<>` allocations with `std::make_unique`.
- **Legacy Pointer Cleanup & Scene Graph Destruction:** To preserve cross-platform compatibility with legacy headers (`application.h`, `scene_graph.h`), `Application` manages `simulation`, `camera`, `picker`, `spawner`, `debug_drawer`, and `asset_manager` pointers explicitly in `~Application()`, while `scenegraph::Node::children` stores `std::vector<Node*>` with `virtual ~Node()` and recursive cleanup via `scenegraph::destroy(Node*)`.
- **RAII Physics Wrappers & Reverse-Order Bullet Teardown:** `RaycastPicker` and `ProjectileSpawner` enforce RAII constraint/body cleanup and move semantics, while `~Simulation()` tears down constraints, rigid bodies, motion states, `collision_shapes`, `gpu_backend`, solver, broadphase (`overlapping_pair_cache`), dispatcher, and collision configuration in strict reverse dependency order before resetting `terrain`.

### 5.2 Contiguous Cache-Aligned Memory Arena
High-frequency per-frame allocations (e.g., dynamic line segments for Bullet debug draw, transient raycast hit arrays, frustum plane queries) utilize `MemoryArena`:
- **64-Byte Cache Alignment:** Every allocation is aligned to `kDefaultCacheAlignment = 64`, eliminating false sharing and matching modern CPU L1 cache line boundaries.
- **$O(1)$ Bump Allocation:** Advance bump pointer with `std::align` validation.
- **Non-Owning Views:** Exposes `allocate_span<T>(count)` returning standard C++20 `std::span<T>`, preventing intermediate heap copies.
- **RAII Scoped Rewind:** `ArenaScope` captures current arena watermark upon construction and automatically rewinds `offset_` on scope termination.

### 5.3 C++20 Concepts
Subsystem boundaries are statically checked at compile time using dedicated C++20 concepts:
- `RenderBackend<T>`: Verifies renderer types implement `void render(scenegraph::Node*, Camera*)`.
- `SpatialEntity<T>`: Verifies spatial transform types provide valid 64-bit alignment and matrix extraction.
- `BoundingVolume<T>`: Validates sphere radius and center accessors.
- `CollisionReceiver<T>`: Enforces Bullet force application contracts.
- `LinearMemoryResource<T>`: Constrains memory arenas to enforce `allocate`, `reset`, `used_bytes`, and `capacity`. Statically validated via:
  ```cpp
  static_assert(LinearMemoryResource<MemoryArena>, "MemoryArena must fulfill LinearMemoryResource concept");
  ```

---

## 6. Cross-Platform Runtime Matrix

| Subsystem / Layer | Desktop (Win / Linux / macOS) | WebAssembly (Emscripten) | Android NDK | Apple iOS |
| :--- | :--- | :--- | :--- | :--- |
| **Window & Events** | GLFW 3.5.1 | Emscripten HTML5 Canvas | Android `GLSurfaceView` JNI | UIKit `GLKViewController` |
| **Graphics API** | OpenGL 3.3 Core Profile / ES 2.0 Fallback / Vulkan 1.3 | WebGL 2.0 (GLES 3.0) | OpenGL ES 3.0 | OpenGL ES 3.0 (`CAEAGLLayer`) |
| **Extension Loader** | GLAD / Desktop OpenGL / Vulkan SDK Loader | Native Browser GL3 | NDK `<GLES3/gl3.h>` | iOS `<OpenGLES/ES3/gl.h>` |
| **Physics Engine** | Bullet 3.25 CPU + Optional Bullet3 OpenCL GPU (<64 Bodies, CPU Fallback) | Bullet 3.25 (WASM-32) | Bullet 3.25 (arm64-v8a) + Conditional Bullet3 OpenCL CLEW | Bullet 3.25 (arm64) |
| **Asset Pipeline** | Relative / Canonical path | `--preload-file` virtual FS | `AAssetManager` / APK Assets | `CFBundleCopyResourcesDirectoryURL` |
| **Telemetry HUD** | Dear ImGui 2x-DPI Translucent HUD (GLFW + GL3 / Vulkan) | Web Shell HUD / ImGui | Mobile Debug Overlay | Native UIKit Gestures |
| **Continuous Integration** | GitHub Actions (MSVC/Clang/GCC) | Emscripten CI / Pages Deploy | Gradle Android NDK CI | Xcode Toolchain CI |
