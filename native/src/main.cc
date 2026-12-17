// Copyright (C) 2017-2026 Chris Liebert

#if defined(__EMSCRIPTEN__)
#include <GLES3/gl3.h>
#include <emscripten.h>
#else
#include <glad/glad.h>
#endif
#include <GLFW/glfw3.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>
#include <utility>

#define DESKTOP_APP 1
#include "application/application.h"
#include "graphics/gl_code.h"
#include "graphics/gl2_renderer.h"
#include "graphics/gl3_renderer.h"
#include "graphics/particle_system.h"
#include "graphics/imgui_overlay.h"
#include "graphics/shadow_map.h"
#include "physics/raycast_picker.h"
#include "physics/projectile_spawner.h"
#include <imgui.h>
#include <imgui_internal.h>

#if defined(DROIDGFXSIM_HAS_VULKAN) && defined(__has_include)
#if __has_include("graphics/vulkan_renderer.h")
#include "graphics/vulkan_renderer.h"
#define DROIDGFXSIM_ENABLE_VULKAN 1
#endif
#endif

#ifndef MAX_SEQUENTIAL_UPDATE_COUNT
#define MAX_SEQUENTIAL_UPDATE_COUNT 4
#endif

int width = 1600;
int height = 1000;
Application* application = nullptr;
bool is_mouse_dragging = false;
double last_mouse_x = 0.0;
double last_mouse_y = 0.0;
bool headless = false;
bool using_vulkan = false;
static bool g_vulkan_supported = false;
static bool desired_gpu_physics = false;
static int desired_gpu_body_threshold = kGpuPhysicsConservativeBodyFallbackThreshold;
ImGuiOverlay imgui_overlay;
ParticleSystem particle_system;

// Whether the ImGui panels are drawn. Toggled from the web page ("Hide UI" button) via the exported
// droidgfx_set_ui_visible() so a phone can get the panels out of the way of the 3D view.
static bool g_ui_visible = true;

#if defined(__EMSCRIPTEN__)
extern "C" {
EMSCRIPTEN_KEEPALIVE void droidgfx_set_ui_visible(int visible) { g_ui_visible = visible != 0; }
EMSCRIPTEN_KEEPALIVE int droidgfx_get_ui_visible() { return g_ui_visible ? 1 : 0; }
}
#endif

// True when (x, y) lies over a visible ImGui window (including a collapsed window's title bar). Unlike
// ImGuiIO::WantCaptureMouse this is exact at the moment of a press: touch screens have no hover, so the
// flag is stale when the finger lands and the first touch would otherwise also rotate the camera.
static bool imguiWindowAt(float x, float y) {
	ImGuiContext* g = ImGui::GetCurrentContext();
	if (!g) {
		return false;
	}
	for (int i = g->Windows.Size - 1; i >= 0; --i) {
		const ImGuiWindow* w = g->Windows[i];
		if (!w->WasActive || w->Hidden || (w->Flags & ImGuiWindowFlags_NoMouseInputs)) {
			continue;
		}
		if (w->Rect().Contains(ImVec2(x, y))) {
			return true;
		}
	}
	return false;
}

static bool uiCapturesMouse() {
	if (headless || !g_ui_visible || !ImGui::GetCurrentContext()) {
		return false;
	}
	return ImGui::GetIO().WantCaptureMouse;
}
#if defined(DROIDGFXSIM_ENABLE_VULKAN)
static VulkanRenderer* g_vk_renderer = nullptr;
#endif

bool physicsGpuAvailable(const Simulation* simulation) {
	return simulation && simulation->isGPUPhysicsAvailable();
}

bool physicsGpuActive(const Simulation* simulation) {
	return simulation && simulation->isGPUPhysicsActive();
}

void setPhysicsBackend(Simulation* simulation, bool use_gpu) {
	if (simulation) {
		simulation->setPhysicsBackend(use_gpu);
	}
}

static void syncSimulationPhysicsBackend(Simulation* simulation) {
	if (simulation) {
		simulation->setGpuBodyThreshold(desired_gpu_body_threshold);
		simulation->setPhysicsBackend(desired_gpu_physics);
	}
}

// Set when a scene preset replaced the scene graph; the render loop then lets the renderer drop
// GPU caches keyed by the destroyed scene nodes and upload the new scene's textures.
static bool g_scene_reloaded = false;

static bool loadScenePresetWithSync(int preset_index) {
	if (!application) {
		return false;
	}
	const bool loaded = application->loadScenePreset(preset_index);
	syncSimulationPhysicsBackend(application->simulation);
	return loaded;
}

static void syncOverlayBackendState() {
	if (imgui_overlay.isInitialized()) {
		auto& controls = imgui_overlay.getControls();
		controls.vulkan_supported = g_vulkan_supported;
		controls.vulkan_backend_active = using_vulkan;
		controls.requested_vulkan_backend = using_vulkan;
	}
}

static void syncVulkanSceneResources() {
#if defined(DROIDGFXSIM_ENABLE_VULKAN)
	if (using_vulkan && g_vk_renderer && application) {
		g_vk_renderer->clearMeshCache();
		g_vk_renderer->loadTextures(application->images);
	}
#endif
}

void clickFunc(GLFWwindow* window, int button, int action, int mods) {
	(void) mods;
	if (!headless && g_ui_visible && ImGui::GetCurrentContext()) {
		// GLFW calls this before the ImGui backend queues the button event. Queue the pointer position first so
		// ImGui sees "move, then press" in that order. Without it a touch tap (which has no preceding hover or
		// mouse-move) is delivered at the previous position and every ImGui control ignores it.
		double px = 0.0, py = 0.0;
		glfwGetCursorPos(window, &px, &py);
		ImGui::GetIO().AddMousePosEvent(static_cast<float>(px), static_cast<float>(py));
		if (action == GLFW_PRESS && (uiCapturesMouse() || imguiWindowAt(static_cast<float>(px), static_cast<float>(py)))) {
			return;
		}
	}

	if (button == GLFW_MOUSE_BUTTON_RIGHT || (button == GLFW_MOUSE_BUTTON_LEFT && (mods & GLFW_MOD_ALT))) {
		if (action == GLFW_PRESS) {
			double mx, my;
			glfwGetCursorPos(window, &mx, &my);
			if (application) {
				bool picked = application->pickBody(static_cast<float>(mx), static_cast<float>(my), width, height);
				if (picked && application->picker && application->picker->getPickedBody()) {
					btTransform trans = application->picker->getPickedBody()->getWorldTransform();
					btVector3 pivot = trans(application->picker->getLocalPivot());
					particle_system.emitBurst(
						glm::vec3(pivot.x(), pivot.y(), pivot.z()),
						glm::vec3(0.0f, 1.0f, 0.0f),
						20,
						glm::vec4(0.3f, 0.8f, 1.0f, 1.0f)
					);
				}
			}
		} else if (action == GLFW_RELEASE) {
			if (application) {
				application->releaseBody();
			}
		}
	} else if (button == GLFW_MOUSE_BUTTON_LEFT) {
		if (action == GLFW_PRESS) {
			is_mouse_dragging = true;
			glfwGetCursorPos(window, &last_mouse_x, &last_mouse_y);
		} else if (action == GLFW_RELEASE) {
			is_mouse_dragging = false;
		}
	}
}

// Spark burst size shared by the ImGui "Particle FX" window and the web controls drawer.
static int ui_burst_count = 40;
// Last frame time seen by renderImGuiWidgets(), for the web telemetry readout.
static double g_last_frame_time = 0.0;

// Space key / web "Fire" button: launch a projectile from the camera with a muzzle burst.
static void fireProjectileFromCamera() {
	if (!application) {
		return;
	}
	application->shootProjectile(35.0f);
	if (application->camera) {
		particle_system.emitBurst(
			application->camera->position + application->camera->direction * 2.0f,
			application->camera->direction,
			25,
			glm::vec4(1.0f, 0.6f, 0.2f, 1.0f)
		);
	}
}

// ImGui "Spark Burst" button / web "Sparks" button.
static void emitSparkBurst(int count) {
	if (application && application->camera) {
		particle_system.emitBurst(
			application->camera->position + application->camera->direction * 5.0f,
			glm::vec3(0.0f, 1.0f, 0.0f),
			count,
			glm::vec4(1.0f, 0.6f, 0.1f, 1.0f)
		);
	} else {
		particle_system.emitBurst(
			glm::vec3(0.0f, 2.0f, 0.0f),
			glm::vec3(0.0f, 1.0f, 0.0f),
			count,
			glm::vec4(1.0f, 0.6f, 0.1f, 1.0f)
		);
	}
}

void keyboardFunc(GLFWwindow* window, int key, int scancode, int action, int mods) {
	(void) window; (void) scancode; (void) mods;
	if (!headless && ImGui::GetCurrentContext() && ImGui::GetIO().WantCaptureKeyboard) {
		if (key != GLFW_KEY_ESCAPE && key != GLFW_KEY_Q) {
			return;
		}
	}

	if (action == GLFW_PRESS || action == GLFW_REPEAT) {
		if (key == GLFW_KEY_Q || key == GLFW_KEY_ESCAPE) {
			glfwSetWindowShouldClose(window, GLFW_TRUE);
			return;
		}

		if (application) {
			if (key == GLFW_KEY_SPACE && action == GLFW_PRESS) {
				fireProjectileFromCamera();
			}
			if (key == GLFW_KEY_F1 && action == GLFW_PRESS) {
				application->toggleDebugDrawer();
			}
			if (key == GLFW_KEY_C && action == GLFW_PRESS) {
				application->cascade_mode_active = !application->cascade_mode_active;
				LOGI("Continuous Cascade Mode %s", application->cascade_mode_active ? "ENABLED" : "DISABLED");
			}
			if (key == GLFW_KEY_1 && action == GLFW_PRESS) {
				if (loadScenePresetWithSync(0)) { syncVulkanSceneResources(); g_scene_reloaded = true; }
			}
			if (key == GLFW_KEY_2 && action == GLFW_PRESS) {
				if (loadScenePresetWithSync(1)) { syncVulkanSceneResources(); g_scene_reloaded = true; }
			}
			if (key == GLFW_KEY_3 && action == GLFW_PRESS) {
				if (loadScenePresetWithSync(2)) { syncVulkanSceneResources(); g_scene_reloaded = true; }
			}
			if (key == GLFW_KEY_4 && action == GLFW_PRESS) {
				if (loadScenePresetWithSync(3)) { syncVulkanSceneResources(); g_scene_reloaded = true; }
			}
			if (key == GLFW_KEY_0 && action == GLFW_PRESS) {
				delete application;
				application = nullptr;
			}
			if (key == GLFW_KEY_ENTER) {
				delete application;
				application = nullptr;
			}

			if (application && application->camera) {
				if (key == GLFW_KEY_UP) {
					application->camera->moveForward(1.0);
					application->camera->update();
				}
				if (key == GLFW_KEY_DOWN) {
					application->camera->moveBackward(1.0);
					application->camera->update();
				}
				if (key == GLFW_KEY_LEFT) {
					application->camera->aim(0.1, 0);
					application->camera->update();
				}
				if (key == GLFW_KEY_RIGHT) {
					application->camera->aim(-0.1, 0);
					application->camera->update();
				}
				if (key == GLFW_KEY_A) {
					application->camera->moveLeft(1.0);
					application->camera->update();
				}
				if (key == GLFW_KEY_D) {
					application->camera->moveRight(1.0);
					application->camera->update();
				}
				if (key == GLFW_KEY_W) {
					application->camera->position.y += 1.0f;
					application->camera->update();
				}
				if (key == GLFW_KEY_S) {
					application->camera->position.y -= 1.0f;
					application->camera->update();
				}
			}
		}
	}
}

void motionFunc(GLFWwindow* window, double mouse_x, double mouse_y) {
	(void) window;
	if (uiCapturesMouse()) {
		return;
	}

	if (application && application->isPicking()) {
		application->dragBody(static_cast<float>(mouse_x), static_cast<float>(mouse_y), width, height);
		if (application->picker && application->picker->getPickedBody()) {
			btTransform trans = application->picker->getPickedBody()->getWorldTransform();
			btVector3 pivot = trans(application->picker->getLocalPivot());
			particle_system.emitBurst(
				glm::vec3(pivot.x(), pivot.y(), pivot.z()),
				glm::vec3(0.0f, 1.0f, 0.0f),
				4,
				glm::vec4(0.2f, 0.7f, 1.0f, 0.9f)
			);
		}
	} else if (is_mouse_dragging) {
		double dx = mouse_x - last_mouse_x;
		double dy = mouse_y - last_mouse_y;
		if (application && application->camera) {
			const double sensitivity = 0.005;
			application->camera->aim(-dx * sensitivity, -dy * sensitivity);
			application->camera->update();
		}
	}
	last_mouse_x = mouse_x;
	last_mouse_y = mouse_y;
}

void framebufferSizeFunc(GLFWwindow* window, int fb_w, int fb_h) {
	(void) window;
	if (!using_vulkan) {
		glViewport(0, 0, fb_w, fb_h);
	}
#if defined(DROIDGFXSIM_ENABLE_VULKAN)
	else if (g_vk_renderer) {
		g_vk_renderer->onResize(fb_w, fb_h);
	}
#endif
	if (application) {
		application->resize(fb_w, fb_h);
	}
}

void reshapeFunc(GLFWwindow* window, int w, int h) {
	int fb_w = 0, fb_h = 0;
	glfwGetFramebufferSize(window, &fb_w, &fb_h);
	framebufferSizeFunc(window, fb_w, fb_h);
	width = w;
	height = h;
}

static GLFWwindow* createAppWindow(bool force_gl3, bool is_headless, bool vulkan_mode) {
	glfwDefaultWindowHints();
	if (vulkan_mode) {
		glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
	} else if (force_gl3) {
		glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
#if defined(__EMSCRIPTEN__)
		glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
#else
		glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
		glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
#endif
	}

	if (is_headless) {
		glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
	}

#if defined(__EMSCRIPTEN__) && defined(GLFW_SCALE_TO_MONITOR)
	// Render at devicePixelRatio (the page caps it at 2) so text and edges are sharp on phones. Emscripten's GLFW
	// keeps the window size and cursor in CSS pixels and only the framebuffer is scaled, which matches how this
	// file uses them (glViewport/aspect from the framebuffer, picking from window size + cursor).
	glfwWindowHint(GLFW_SCALE_TO_MONITOR, GLFW_TRUE);
#endif
	GLFWwindow* win = glfwCreateWindow(width, height, "Simulator", NULL, NULL);
	if (win == NULL) {
		return nullptr;
	}

	glfwSetWindowSizeCallback(win, reshapeFunc);
	glfwSetFramebufferSizeCallback(win, framebufferSizeFunc);
	glfwSetKeyCallback(win, keyboardFunc);
	glfwSetMouseButtonCallback(win, clickFunc);
	glfwSetCursorPosCallback(win, motionFunc);

	if (!vulkan_mode) {
		glfwMakeContextCurrent(win);
#if !defined(__EMSCRIPTEN__)
		if (!gladLoadGLLoader((GLADloadproc) glfwGetProcAddress)) {
			LOGE("Failed to initialize GLAD!");
		}
		glfwSwapInterval(0);
		LOGI("OpenGL %i.%i initialized", GLVersion.major, GLVersion.minor);
#else
		LOGI("OpenGL WebGL2/GLES3 initialized");
#endif
		if (!is_headless) {
			imgui_overlay.init(win);
			syncOverlayBackendState();
		}
	}

	return win;
}

// Act on control changes requested through the ImGui panels or the web controls drawer.
static void applyPendingControls(bool& reset_vk_cache, bool& switch_backend_requested, bool& switch_to_vulkan) {
	auto& controls = imgui_overlay.getControls();
	if (controls.step_requested) {
		controls.step_requested = false;
		application->step();
	}
	if (controls.preset_changed) {
		controls.preset_changed = false;
		// The combo lists "Default Scene" first, then the four presets, so combo index N is preset N-1.
		// Passing the combo index straight through loaded the wrong preset and made "Stress Test"
		// (index 4) an invalid preset index.
		if (controls.selected_preset <= 0) {
			// Same as the '0' key: drop the application so the default scene is rebuilt.
			delete application;
			application = nullptr;
		} else if (application && loadScenePresetWithSync(controls.selected_preset - 1)) {
			reset_vk_cache = true;
			g_scene_reloaded = true;
		}
	}
	if (application && application->camera &&
	    std::abs(controls.camera_fov - application->camera->fov_degrees) > 0.01f) {
		application->setCameraFov(controls.camera_fov);
	}
	if (controls.vsync_changed) {
		controls.vsync_changed = false;
		if (using_vulkan) {
#if defined(DROIDGFXSIM_ENABLE_VULKAN)
			if (g_vk_renderer) {
				g_vk_renderer->setVSync(controls.vsync_enabled);
			}
#endif
		} else {
#if !defined(__EMSCRIPTEN__)
			glfwSwapInterval(controls.vsync_enabled ? 1 : 0);
#endif
		}
	}
	if (controls.backend_switch_requested) {
		controls.backend_switch_requested = false;
		switch_backend_requested = true;
		switch_to_vulkan = controls.requested_vulkan_backend;
	}

}

static void renderImGuiWidgets(double frame_time, const IRenderer* renderer, bool& reset_vk_cache, bool& switch_backend_requested, bool& switch_to_vulkan) {
	reset_vk_cache = false;
	switch_backend_requested = false;
	switch_to_vulkan = using_vulkan;
	g_last_frame_time = frame_time;
	if (headless || !application || !imgui_overlay.isInitialized()) {
		return;
	}
	if (!g_ui_visible) {
		// Panels hidden (phone default / "Hide UI"): still apply requests made from the web controls.
		applyPendingControls(reset_vk_cache, switch_backend_requested, switch_to_vulkan);
		return;
	}

	int fps = (frame_time > 0.0001) ? static_cast<int>(1.0 / frame_time) : 60;
	TelemetryData data;
	data.fps = fps;
	data.frame_time_ms = static_cast<float>(frame_time * 1000.0);
	data.rigid_body_count = application->getRigidBodyCount();
	if (renderer) {
		const IRenderer::RenderStats stats = renderer->getRenderStats();
		data.rendered_count = stats.rendered_nodes;
		data.culled_count = stats.culled_nodes;
		data.draw_calls = stats.draw_calls;
	}

	imgui_overlay.beginFrame();
	imgui_overlay.renderHUD(data);

	// Aerial Cascade Spawner & Telemetry (top-right, rendered first to measure dynamic bottom)
	const ImGuiIO& io = ImGui::GetIO();
	const bool compact = imgui_overlay.compact_layout;
	const float ui_scale = imgui_overlay.ui_scale;
	float max_cascade_height = 460.0f;
	ImGui::SetNextWindowBgAlpha(0.36f);
	if (compact) {
		// Phone: stack the windows full-width under the telemetry window; each starts collapsed.
		const float w = std::max(120.0f, io.DisplaySize.x - 16.0f);
		const float top = imgui_overlay.hud_bottom + 6.0f;
		max_cascade_height = std::max(120.0f, io.DisplaySize.y - top - 8.0f);
		ImGui::SetNextWindowPos(ImVec2(8.0f, top), ImGuiCond_Always);
		ImGui::SetNextWindowSizeConstraints(ImVec2(w, 0.0f), ImVec2(w, max_cascade_height));
		ImGui::SetNextWindowCollapsed(true, ImGuiCond_Once);
	} else {
		// Desktop: sizes follow ui_scale (shrunk on small canvases) and heights are capped to the canvas.
		max_cascade_height = std::max(120.0f, std::min(460.0f * ui_scale, io.DisplaySize.y - 24.0f));
		ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 12.0f, 12.0f), ImGuiCond_Always, ImVec2(1.0f, 0.0f));
		ImGui::SetNextWindowSizeConstraints(ImVec2(430.0f * ui_scale, 0.0f), ImVec2(540.0f * ui_scale, max_cascade_height));
	}
	float cascade_bottom = 12.0f;
	if (ImGui::Begin("Cascade Simulation", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
		ImGui::PushItemWidth(190.0f * ui_scale);
		ImGui::Checkbox("Continuous Cascade (C)", &application->cascade_mode_active);
		ImGui::SliderFloat("Spawn Rate", &application->cascade_spawn_rate, 0.5f, 400.0f, "%.1f obj/s", ImGuiSliderFlags_Logarithmic);
		ImGui::SliderInt("Pool Limit", &application->max_debris_pool, Application::kMinDebrisPool, Application::kMaxDebrisPool, "%d objs");
		ImGui::Separator();
		ImGui::TextUnformatted("Physics Backend");
		if (application->simulation) {
			int physics_backend_selection = desired_gpu_physics ? 1 : 0;
			const bool gpu_available = physicsGpuAvailable(application->simulation);

			if (ImGui::RadioButton("CPU", physics_backend_selection == 0)) {
				desired_gpu_physics = false;
				physics_backend_selection = 0;
				syncSimulationPhysicsBackend(application->simulation);
			}
			ImGui::SameLine();
			if (ImGui::RadioButton("GPU", physics_backend_selection == 1)) {
				desired_gpu_physics = true;
				physics_backend_selection = 1;
				syncSimulationPhysicsBackend(application->simulation);
			}
			int gpu_limit = desired_gpu_body_threshold;
			if (ImGui::SliderInt("GPU Body Limit", &gpu_limit, 16, 4096, "%d bodies")) {
				desired_gpu_body_threshold = gpu_limit;
				syncSimulationPhysicsBackend(application->simulation);
			}

			if (gpu_available) {
				if (physicsGpuActive(application->simulation)) {
					ImGui::TextUnformatted("Active: GPU");
				} else if (physics_backend_selection == 1) {
					ImGui::PushTextWrapPos(0.0f);
					const int active_limit = application->simulation->getGpuBodyThreshold();
					if (application->getRigidBodyCount() >= active_limit) {
						ImGui::TextColored(ImVec4(1.0f, 0.65f, 0.20f, 1.0f),
							"Large world (%d+ bodies): CPU fallback active", active_limit);
					} else {
						ImGui::TextColored(ImVec4(1.0f, 0.65f, 0.20f, 1.0f),
							"Scene unsupported by GPU; fallback active: CPU");
					}
					ImGui::PopTextWrapPos();
				} else {
					ImGui::TextUnformatted("Active: CPU");
				}
			} else if (physics_backend_selection == 1) {
				ImGui::PushTextWrapPos(0.0f);
				ImGui::TextColored(ImVec4(1.0f, 0.65f, 0.20f, 1.0f),
					"GPU unavailable; fallback active: CPU");
				ImGui::PopTextWrapPos();
			} else {
				ImGui::TextUnformatted("Active: CPU");
			}
		}
		if (ImGui::Button("Pour Wave (20)")) {
			application->spawnSummitWave(20);
		}
		ImGui::SameLine();
		ImGui::Text("Bodies: %d", application->getRigidBodyCount());
		ImGui::PopItemWidth();
		const float rendered_bottom = ImGui::GetWindowPos().y + ImGui::GetWindowSize().y;
		const float content_bottom = std::min(
			ImGui::GetCursorScreenPos().y - ImGui::GetStyle().ItemSpacing.y + ImGui::GetStyle().WindowPadding.y,
			ImGui::GetWindowPos().y + max_cascade_height);
		cascade_bottom = compact ? rendered_bottom : std::max(rendered_bottom, content_bottom);
	} else {
		cascade_bottom = ImGui::GetWindowPos().y + ImGui::GetWindowSize().y;
	}
	ImGui::End();

	// Particle System Telemetry & Interactive Controls (cleanly below Cascade Simulation)
	const float particle_top_y = cascade_bottom + 14.0f;
	ImGui::SetNextWindowBgAlpha(0.36f);
	if (compact) {
		const float w = std::max(120.0f, io.DisplaySize.x - 16.0f);
		ImGui::SetNextWindowPos(ImVec2(8.0f, particle_top_y - 8.0f), ImGuiCond_Always);
		ImGui::SetNextWindowSizeConstraints(ImVec2(w, 0.0f), ImVec2(w, std::max(120.0f, io.DisplaySize.y - particle_top_y)));
		ImGui::SetNextWindowCollapsed(true, ImGuiCond_Once);
	} else {
		ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 12.0f, particle_top_y), ImGuiCond_Always, ImVec2(1.0f, 0.0f));
		ImGui::SetNextWindowSizeConstraints(ImVec2(410.0f * ui_scale, 0.0f),
			ImVec2(540.0f * ui_scale, std::max(80.0f, std::min(340.0f * ui_scale, io.DisplaySize.y - particle_top_y - 12.0f))));
	}
	if (ImGui::Begin("Particle FX & Telemetry", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
		ImGui::Text("Particles: %zu / %zu", particle_system.getActiveCount(), particle_system.getMaxCapacity());
		float frac = static_cast<float>(particle_system.getActiveCount()) / static_cast<float>(particle_system.getMaxCapacity());
		ImGui::ProgressBar(frac, ImVec2(-1.0f, 0.0f));
		ImGui::PushItemWidth(180.0f * ui_scale);
		ImGui::SliderInt("Burst", &ui_burst_count, 5, 800);
		ImGui::PopItemWidth();
		if (ImGui::Button("Spark Burst")) {
			emitSparkBurst(ui_burst_count);
		}
		ImGui::SameLine();
		if (ImGui::Button("Clear")) {
			particle_system.clear();
		}
	}
	ImGui::End();

	applyPendingControls(reset_vk_cache, switch_backend_requested, switch_to_vulkan);

	imgui_overlay.endFrame();
}

#if defined(__EMSCRIPTEN__)
// Small C API for the web page's touch-friendly controls drawer (web/shell.html). Every function reads or writes
// the same state the ImGui panels use, so both stay in sync.
extern "C" {
EMSCRIPTEN_KEEPALIVE int droidgfx_is_ready() { return application ? 1 : 0; }
EMSCRIPTEN_KEEPALIVE int droidgfx_get_cascade() { return (application && application->cascade_mode_active) ? 1 : 0; }
EMSCRIPTEN_KEEPALIVE void droidgfx_set_cascade(int on) { if (application) application->cascade_mode_active = on != 0; }
EMSCRIPTEN_KEEPALIVE double droidgfx_get_spawn_rate() { return application ? application->cascade_spawn_rate : 0.0; }
EMSCRIPTEN_KEEPALIVE void droidgfx_set_spawn_rate(double rate) {
	if (application) application->cascade_spawn_rate = static_cast<float>(std::min(400.0, std::max(0.5, rate)));
}
EMSCRIPTEN_KEEPALIVE int droidgfx_get_pool_limit() { return application ? application->max_debris_pool : 0; }
EMSCRIPTEN_KEEPALIVE void droidgfx_set_pool_limit(int limit) {
	if (application) application->max_debris_pool = std::min(Application::kMaxDebrisPool, std::max(Application::kMinDebrisPool, limit));
}
EMSCRIPTEN_KEEPALIVE void droidgfx_fire() { fireProjectileFromCamera(); }
EMSCRIPTEN_KEEPALIVE void droidgfx_pour_wave() { if (application) application->spawnSummitWave(20); }
EMSCRIPTEN_KEEPALIVE void droidgfx_spark_burst() { emitSparkBurst(ui_burst_count); }
EMSCRIPTEN_KEEPALIVE void droidgfx_clear_particles() { particle_system.clear(); }
EMSCRIPTEN_KEEPALIVE double droidgfx_get_fps() { return g_last_frame_time > 0.0001 ? 1.0 / g_last_frame_time : 0.0; }
EMSCRIPTEN_KEEPALIVE int droidgfx_get_body_count() { return application ? application->getRigidBodyCount() : 0; }
EMSCRIPTEN_KEEPALIVE int droidgfx_get_particle_count() { return static_cast<int>(particle_system.getActiveCount()); }
EMSCRIPTEN_KEEPALIVE void sim_set_shadows_enabled(int on) { droidgfxsim::setShadowsEnabled(on != 0); }
EMSCRIPTEN_KEEPALIVE int sim_get_shadows_enabled() { return droidgfxsim::shadowsEnabled() ? 1 : 0; }
}
#endif

struct MainLoopState {
	GLFWwindow* window = nullptr;
	IRenderer* renderer = nullptr;
	bool force_gl2 = false;
	bool force_gl3 = false;
	bool force_gpu_physics = false;
	const double dt = 0.0175;
	double current_time = 0.0;
	double accumulator = 0.0;
};

static bool switchRenderBackend(MainLoopState& state, bool target_vulkan) {
#if defined(__EMSCRIPTEN__)
	return !target_vulkan;
#else
	if (target_vulkan == using_vulkan) {
		return true;
	}
	if (target_vulkan && !g_vulkan_supported) {
		return false;
	}

	SimulationControls saved_controls = imgui_overlay.getControls();
	saved_controls.backend_switch_requested = false;
	saved_controls.vsync_changed = false;

	if (state.window) {
		glfwGetWindowSize(state.window, &width, &height);
	}

	if (!headless) {
		imgui_overlay.shutdown();
	}
	if (!using_vulkan) {
		particle_system.cleanupGL();
	}
#if defined(DROIDGFXSIM_ENABLE_VULKAN)
	if (using_vulkan && g_vk_renderer) {
		g_vk_renderer->setOverlay(nullptr);
	}
#endif
	if (state.renderer) {
		delete state.renderer;
		state.renderer = nullptr;
	}
#if defined(DROIDGFXSIM_ENABLE_VULKAN)
	g_vk_renderer = nullptr;
#endif
	if (state.window) {
		glfwDestroyWindow(state.window);
		state.window = nullptr;
	}

	using_vulkan = target_vulkan;
	state.window = createAppWindow(state.force_gl3, headless, using_vulkan);

	if (using_vulkan) {
#if defined(DROIDGFXSIM_ENABLE_VULKAN)
		if (state.window) {
			VulkanRenderer* vk_renderer = nullptr;
			bool vk_ok = false;
			try {
				LOGI("Attempting Vulkan renderer initialization...");
				vk_renderer = new VulkanRenderer();
				vk_ok = vk_renderer->init(headless ? nullptr : state.window);
			} catch (...) {
				LOGE("VulkanRenderer exception caught during backend switch, falling back to OpenGL");
				vk_ok = false;
			}
			if (vk_ok && vk_renderer) {
				g_vk_renderer = vk_renderer;
				if (application) {
					if (application->images.empty()) {
						application->reloadImages();
					}
					g_vk_renderer->loadTextures(application->images);
				}
				if (!headless && !imgui_overlay.isInitialized()) {
					imgui_overlay.initVulkan(state.window, g_vk_renderer->getImGuiInitInfo());
				}
				g_vk_renderer->setOverlay((!headless && imgui_overlay.isInitialized()) ? &imgui_overlay : nullptr);
				g_vk_renderer->setVSync(saved_controls.vsync_enabled);
				state.renderer = g_vk_renderer;
			} else {
				delete vk_renderer;
				vk_renderer = nullptr;
				g_vk_renderer = nullptr;
				state.renderer = nullptr;
				if (!headless) {
					imgui_overlay.shutdown();
				}
				if (state.window) {
					glfwDestroyWindow(state.window);
					state.window = nullptr;
				}
				LOGE("VulkanRenderer initialization failed during backend switch, falling back to OpenGL");
				using_vulkan = false;
			}
		} else {
			LOGE("Failed to open Vulkan GLFW window during backend switch, falling back to OpenGL");
			using_vulkan = false;
		}
#else
		using_vulkan = false;
#endif
	}

	if (!using_vulkan) {
		if (!state.window) {
			state.window = createAppWindow(state.force_gl3, headless, false);
			if (!state.window) {
				LOGE("Failed to open fallback OpenGL GLFW window during backend switch.");
				return false;
			}
		}
		if (application) {
			if (application->images.empty()) {
				application->reloadImages();
			}
			if (state.force_gl2 || GLVersion.major < 3) {
				state.renderer = new GL2SceneGraphRenderer(application->images);
			} else {
				state.renderer = new GL3SceneGraphRenderer(application->images);
			}
		}
		glfwSwapInterval(saved_controls.vsync_enabled ? 1 : 0);
	}

	if (!headless && imgui_overlay.isInitialized()) {
		auto& controls = imgui_overlay.getControls();
		controls = saved_controls;
		controls.vulkan_supported = g_vulkan_supported;
		controls.vulkan_backend_active = using_vulkan;
		controls.backend_switch_requested = false;
		controls.requested_vulkan_backend = using_vulkan;
		controls.vsync_changed = false;
	}

	int fb_w = 0, fb_h = 0;
	glfwGetFramebufferSize(state.window, &fb_w, &fb_h);
	if (!using_vulkan) {
		glViewport(0, 0, fb_w, fb_h);
	}
#if defined(DROIDGFXSIM_ENABLE_VULKAN)
	else if (g_vk_renderer) {
		g_vk_renderer->onResize(fb_w, fb_h);
	}
#endif
	if (application) {
		application->resize(fb_w, fb_h);
		application->setCameraFov(saved_controls.camera_fov);
	}
	state.current_time = glfwGetTime();
	state.accumulator = 0.0;
	return using_vulkan == target_vulkan;
#endif
}

int main(int argc, char** argv) {
	bool force_gl2 = false;
	bool force_gl3 = false;
	bool force_opengl = false;
	bool force_vulkan = false;
	bool force_gpu_physics = false;

	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--gl2") == 0) { force_gl2 = true; force_opengl = true; }
		if (strcmp(argv[i], "--gl3") == 0) { force_gl3 = true; force_opengl = true; }
		if (strcmp(argv[i], "--opengl") == 0 || strcmp(argv[i], "--gl") == 0) force_opengl = true;
		if (strcmp(argv[i], "--vulkan") == 0) force_vulkan = true;
		if (strcmp(argv[i], "--gpu-physics") == 0) force_gpu_physics = true;
		if (strcmp(argv[i], "--headless") == 0) headless = true;
		if (strcmp(argv[i], "--no-shadows") == 0) droidgfxsim::setShadowsEnabled(false);
	}
	desired_gpu_physics = force_gpu_physics;

	if (!glfwInit()) {
		LOGE("Failed to initialize GLFW.");
		return -1;
	}

#if defined(DROIDGFXSIM_ENABLE_VULKAN)
	g_vulkan_supported = VulkanRenderer::isSupported();
#endif

	if (force_vulkan || !force_opengl) {
#if defined(DROIDGFXSIM_ENABLE_VULKAN)
		if (g_vulkan_supported) {
			using_vulkan = true;
		} else if (force_vulkan) {
			LOGI("[WARNING] --vulkan requested, but Vulkan is not supported on this system. Falling back to OpenGL.");
		}
#else
		if (force_vulkan) {
			LOGI("[WARNING] --vulkan requested, but Vulkan backend is not built into this configuration. Falling back to OpenGL.");
		}
#endif
	}

	GLFWwindow* window = createAppWindow(force_gl3, headless, using_vulkan);
	if (window == NULL) {
		LOGE("Failed to open GLFW window.");
		glfwTerminate();
		return 1;
	}

	particle_system.init(2000);

	{
		auto stepAndRenderFrame = [](MainLoopState& state) -> bool {
			if (!state.window || glfwWindowShouldClose(state.window) == GLFW_TRUE) {
				return false;
			}
			glfwPollEvents();
			double new_time = glfwGetTime();
			double frame_time = std::clamp(new_time - state.current_time, 0.0, 0.25);
			state.current_time = new_time;
			state.accumulator += frame_time;
			unsigned sequential_update_count = 0;
			const double step_loop_start = glfwGetTime();

			while (state.accumulator >= state.dt) {
				if (glfwWindowShouldClose(state.window) == GLFW_TRUE) {
					break;
				}

				if (!application) {
					if (!using_vulkan && state.renderer) {
						delete state.renderer;
						state.renderer = nullptr;
					}
					application = new Application();
					assert(application);
					syncSimulationPhysicsBackend(application->simulation);
					if (state.force_gpu_physics && desired_gpu_physics && application->simulation &&
					    !physicsGpuAvailable(application->simulation)) {
						static bool logged_gpu_unavailable_warning = false;
						if (!logged_gpu_unavailable_warning) {
							LOGI("[WARNING] --gpu-physics requested, but no GPU physics device is available; using CPU.");
							logged_gpu_unavailable_warning = true;
						}
					}

					if (using_vulkan) {
#if defined(DROIDGFXSIM_ENABLE_VULKAN)
						if (g_vk_renderer) {
							g_vk_renderer->clearMeshCache();
							g_vk_renderer->loadTextures(application->images);
							state.renderer = g_vk_renderer;
						} else {
							VulkanRenderer* vk_renderer = nullptr;
							bool vk_ok = false;
							try {
								LOGI("Attempting Vulkan renderer initialization...");
								vk_renderer = new VulkanRenderer();
								vk_ok = vk_renderer->init(headless ? nullptr : state.window);
							} catch (...) {
								LOGE("VulkanRenderer exception caught, falling back to OpenGL");
								vk_ok = false;
							}
							if (vk_ok && vk_renderer) {
								g_vk_renderer = vk_renderer;
								g_vk_renderer->loadTextures(application->images);
								if (!headless && !imgui_overlay.isInitialized()) {
									imgui_overlay.initVulkan(state.window, g_vk_renderer->getImGuiInitInfo());
									syncOverlayBackendState();
								}
								g_vk_renderer->setOverlay((!headless && imgui_overlay.isInitialized()) ? &imgui_overlay : nullptr);
								state.renderer = g_vk_renderer;
							} else {
								delete vk_renderer;
								vk_renderer = nullptr;
								g_vk_renderer = nullptr;
								state.renderer = nullptr;
								LOGE("VulkanRenderer initialization failed, falling back to OpenGL");
								using_vulkan = false;
								glfwDestroyWindow(state.window);
								state.window = createAppWindow(state.force_gl3, headless, false);
								if (!state.window) {
									LOGE("Failed to open fallback OpenGL GLFW window.");
									break;
								}
							}
						}
#else
						using_vulkan = false;
#endif
					}

					if (!state.renderer) {
#if defined(__EMSCRIPTEN__)
						if (state.force_gl2) {
#else
						if (state.force_gl2 || GLVersion.major < 3) {
#endif
							state.renderer = new GL2SceneGraphRenderer(application->images);
						} else {
							state.renderer = new GL3SceneGraphRenderer(application->images);
						}
					}
					assert(state.renderer);
					int fb_w = 0, fb_h = 0;
					glfwGetFramebufferSize(state.window, &fb_w, &fb_h);
					if (!using_vulkan) {
						glViewport(0, 0, fb_w, fb_h);
					}
					application->resize(fb_w, fb_h);
					if (!headless && imgui_overlay.isInitialized()) {
						application->setCameraFov(imgui_overlay.getControls().camera_fov);
					}
					state.current_time = glfwGetTime();
					state.accumulator = 0.0;
				}

				application->step();
				particle_system.update(static_cast<float>(state.dt));

				// Detect dynamic physics impacts for contact sparks
				if (application->simulation && application->simulation->dynamics_world) {
					auto* dispatcher = application->simulation->dynamics_world->getDispatcher();
					if (dispatcher) {
						int numManifolds = dispatcher->getNumManifolds();
						for (int m = 0; m < numManifolds; m++) {
							btPersistentManifold* contactManifold = dispatcher->getManifoldByIndexInternal(m);
							int numContacts = contactManifold->getNumContacts();
							for (int c = 0; c < numContacts; c++) {
								const btManifoldPoint& pt = contactManifold->getContactPoint(c);
								if (pt.getAppliedImpulse() > 6.0f) {
									btVector3 cp = pt.getPositionWorldOnA();
									btVector3 norm = pt.m_normalWorldOnB;
									int spark_count = std::clamp(static_cast<int>(pt.getAppliedImpulse() * 0.5f), 5, 35);
									particle_system.emitBurst(
										glm::vec3(cp.x(), cp.y(), cp.z()),
										glm::vec3(norm.x(), norm.y(), norm.z()),
										spark_count,
										glm::vec4(1.0f, 0.65f, 0.2f, 1.0f)
									);
								}
							}
						}
					}
				}

				state.accumulator -= state.dt;
				sequential_update_count++;

				if (sequential_update_count >= MAX_SEQUENTIAL_UPDATE_COUNT ||
				    (glfwGetTime() - step_loop_start) >= state.dt) {
					state.accumulator = std::fmod(state.accumulator, state.dt);
					break;
				}
			}

			if (!state.window) {
				return false;
			}

			if (application && state.renderer && g_scene_reloaded) {
				g_scene_reloaded = false;
				state.renderer->onSceneReloaded(application->images);
			}

			if (application && state.renderer) {
				bool switch_backend_requested = false;
				bool switch_to_vulkan = using_vulkan;
				if (using_vulkan) {
					bool reset_vk_cache = false;
					renderImGuiWidgets(frame_time, state.renderer, reset_vk_cache, switch_backend_requested, switch_to_vulkan);
					if (reset_vk_cache) {
						syncVulkanSceneResources();
					}
					application->render(state.renderer);
				} else {
					application->render(state.renderer);
					application->renderDebug();
					if (application->camera) {
						glm::mat4 vp = application->camera->projection_matrix * application->camera->modelview_matrix;
						particle_system.render(vp);
					}

					bool reset_vk_cache = false;
					renderImGuiWidgets(frame_time, state.renderer, reset_vk_cache, switch_backend_requested, switch_to_vulkan);
					(void)reset_vk_cache;

					glfwSwapBuffers(state.window);
				}
				if (switch_backend_requested) {
					switchRenderBackend(state, switch_to_vulkan);
				}
			}

			if (headless && state.current_time > 2.0) {
				// Headless test verification exit
				return false;
			}
			return true;
		};

		MainLoopState loop_state;
		loop_state.window = window;
		loop_state.force_gl2 = force_gl2;
		loop_state.force_gl3 = force_gl3;
		loop_state.force_gpu_physics = force_gpu_physics;
		loop_state.current_time = glfwGetTime();

#if defined(__EMSCRIPTEN__)
		struct EmscriptenLoopBridge {
			MainLoopState* state;
			bool (*step_fn)(MainLoopState&);
		};
		EmscriptenLoopBridge bridge{&loop_state, +stepAndRenderFrame};
		emscripten_set_main_loop_arg(
			[](void* arg) {
				auto* b = static_cast<EmscriptenLoopBridge*>(arg);
				if (!b->step_fn(*b->state)) {
					emscripten_cancel_main_loop();
				}
			},
			&bridge, 0, true);
		window = loop_state.window;
#else
		while (stepAndRenderFrame(loop_state)) {
		}
		window = loop_state.window;
#endif

		if (!headless) {
			imgui_overlay.shutdown();
		}
		if (!using_vulkan) {
			particle_system.cleanupGL();
		}

		if (window) {
			glfwHideWindow(window);
		}
#if defined(DROIDGFXSIM_ENABLE_VULKAN)
		if (g_vk_renderer) {
			g_vk_renderer->setOverlay(nullptr);
		}
#endif
		if (loop_state.renderer) {
			delete loop_state.renderer;
			loop_state.renderer = nullptr;
		}
#if defined(DROIDGFXSIM_ENABLE_VULKAN)
		g_vk_renderer = nullptr;
#endif
	}

	if (application) {
		delete application;
		application = nullptr;
	}

	if (window) {
		glfwDestroyWindow(window);
	}
	glfwTerminate();
	return 0;
}
