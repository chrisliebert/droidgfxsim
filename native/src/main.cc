// Copyright (C) 2017-2026 Chris Liebert

#if defined(__EMSCRIPTEN__)
#include <GLES3/gl3.h>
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
#include "physics/raycast_picker.h"
#include "physics/projectile_spawner.h"
#include <imgui.h>

#if defined(DROIDGFXSIM_HAS_VULKAN) && defined(__has_include)
#if __has_include("graphics/vulkan_renderer.h")
#include "graphics/vulkan_renderer.h"
#define DROIDGFXSIM_ENABLE_VULKAN 1
#endif
#endif

#ifndef MAX_SEQUENTIAL_UPDATE_COUNT
#define MAX_SEQUENTIAL_UPDATE_COUNT 60
#endif

int width = 1200;
int height = 800;
Application* application = nullptr;
bool is_mouse_dragging = false;
double last_mouse_x = 0.0;
double last_mouse_y = 0.0;
bool headless = false;
bool using_vulkan = false;
static bool desired_gpu_physics = false;
ImGuiOverlay imgui_overlay;
ParticleSystem particle_system;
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
	setPhysicsBackend(simulation, desired_gpu_physics);
}

static bool loadScenePresetWithSync(int preset_index) {
	if (!application) {
		return false;
	}
	const bool loaded = application->loadScenePreset(preset_index);
	syncSimulationPhysicsBackend(application->simulation);
	return loaded;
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
	if (!headless && ImGui::GetCurrentContext() && ImGui::GetIO().WantCaptureMouse) {
		return;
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
			if (key == GLFW_KEY_F1 && action == GLFW_PRESS) {
				application->toggleDebugDrawer();
			}
			if (key == GLFW_KEY_C && action == GLFW_PRESS) {
				application->cascade_mode_active = !application->cascade_mode_active;
				LOGI("Continuous Cascade Mode %s", application->cascade_mode_active ? "ENABLED" : "DISABLED");
			}
			if (key == GLFW_KEY_1 && action == GLFW_PRESS) {
				if (loadScenePresetWithSync(0)) syncVulkanSceneResources();
			}
			if (key == GLFW_KEY_2 && action == GLFW_PRESS) {
				if (loadScenePresetWithSync(1)) syncVulkanSceneResources();
			}
			if (key == GLFW_KEY_3 && action == GLFW_PRESS) {
				if (loadScenePresetWithSync(2)) syncVulkanSceneResources();
			}
			if (key == GLFW_KEY_4 && action == GLFW_PRESS) {
				if (loadScenePresetWithSync(3)) syncVulkanSceneResources();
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
	if (!headless && ImGui::GetCurrentContext() && ImGui::GetIO().WantCaptureMouse) {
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
		glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
		glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
	}

	if (is_headless) {
		glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
	}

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
		glfwSwapInterval(1);
		LOGI("OpenGL %i.%i initialized", GLVersion.major, GLVersion.minor);
#else
		LOGI("OpenGL WebGL2/GLES3 initialized");
#endif
		if (!is_headless) {
			imgui_overlay.init(win);
		}
	}

	return win;
}

static void renderImGuiWidgets(double frame_time, const IRenderer* renderer, bool& reset_vk_cache) {
	reset_vk_cache = false;
	if (headless || !application || !imgui_overlay.isInitialized()) {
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
	const float max_cascade_height = 460.0f;
	ImGui::SetNextWindowBgAlpha(0.36f);
	ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 12.0f, 12.0f), ImGuiCond_Always, ImVec2(1.0f, 0.0f));
	ImGui::SetNextWindowSizeConstraints(ImVec2(430.0f, 0.0f), ImVec2(540.0f, max_cascade_height));
	float cascade_bottom = 12.0f;
	if (ImGui::Begin("Cascade Simulation", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
		ImGui::PushItemWidth(190.0f);
		ImGui::Checkbox("Continuous Cascade (C)", &application->cascade_mode_active);
		ImGui::SliderFloat("Spawn Rate", &application->cascade_spawn_rate, 0.5f, 100.0f, "%.1f obj/s", ImGuiSliderFlags_Logarithmic);
		ImGui::SliderInt("Pool Limit", &application->max_debris_pool, 20, 250, "%d objs");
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

			if (gpu_available) {
				if (physicsGpuActive(application->simulation)) {
					ImGui::TextUnformatted("Active: GPU");
				} else if (physics_backend_selection == 1) {
					ImGui::PushTextWrapPos(0.0f);
					if (application->getRigidBodyCount() >= kGpuPhysicsConservativeBodyFallbackThreshold) {
						ImGui::TextColored(ImVec4(1.0f, 0.65f, 0.20f, 1.0f),
							"Large world (64+ bodies): CPU fallback active");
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
		cascade_bottom = std::max(rendered_bottom, content_bottom);
	} else {
		cascade_bottom = ImGui::GetWindowPos().y + ImGui::GetWindowSize().y;
	}
	ImGui::End();

	// Particle System Telemetry & Interactive Controls (cleanly below Cascade Simulation)
	static int ui_burst_count = 40;
	const float particle_top_y = cascade_bottom + 14.0f;
	ImGui::SetNextWindowBgAlpha(0.36f);
	ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 12.0f, particle_top_y), ImGuiCond_Always, ImVec2(1.0f, 0.0f));
	ImGui::SetNextWindowSizeConstraints(ImVec2(410.0f, 0.0f), ImVec2(540.0f, 340.0f));
	if (ImGui::Begin("Particle FX & Telemetry", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
		ImGui::Text("Particles: %zu / %zu", particle_system.getActiveCount(), particle_system.getMaxCapacity());
		float frac = static_cast<float>(particle_system.getActiveCount()) / static_cast<float>(particle_system.getMaxCapacity());
		ImGui::ProgressBar(frac, ImVec2(-1.0f, 0.0f));
		ImGui::PushItemWidth(180.0f);
		ImGui::SliderInt("Burst", &ui_burst_count, 5, 200);
		ImGui::PopItemWidth();
		if (ImGui::Button("Spark Burst")) {
			if (application && application->camera) {
				particle_system.emitBurst(
					application->camera->position + application->camera->direction * 5.0f,
					glm::vec3(0.0f, 1.0f, 0.0f),
					ui_burst_count,
					glm::vec4(1.0f, 0.6f, 0.1f, 1.0f)
				);
			} else {
				particle_system.emitBurst(
					glm::vec3(0.0f, 2.0f, 0.0f),
					glm::vec3(0.0f, 1.0f, 0.0f),
					ui_burst_count,
					glm::vec4(1.0f, 0.6f, 0.1f, 1.0f)
				);
			}
		}
		ImGui::SameLine();
		if (ImGui::Button("Clear")) {
			particle_system.clear();
		}
	}
	ImGui::End();

	auto& controls = imgui_overlay.getControls();
	if (controls.step_requested) {
		controls.step_requested = false;
		application->step();
	}
	if (controls.preset_changed) {
		controls.preset_changed = false;
		if (loadScenePresetWithSync(controls.selected_preset)) {
			reset_vk_cache = true;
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

	imgui_overlay.endFrame();
}

int main(int argc, char** argv) {
	bool force_gl2 = false;
	bool force_gl3 = false;
	bool force_vulkan = false;
	bool force_gpu_physics = false;

	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--gl2") == 0) force_gl2 = true;
		if (strcmp(argv[i], "--gl3") == 0) force_gl3 = true;
		if (strcmp(argv[i], "--vulkan") == 0) force_vulkan = true;
		if (strcmp(argv[i], "--gpu-physics") == 0) force_gpu_physics = true;
		if (strcmp(argv[i], "--headless") == 0) headless = true;
	}
	desired_gpu_physics = force_gpu_physics;

	if (!glfwInit()) {
		LOGE("Failed to initialize GLFW.");
		return -1;
	}

	if (force_vulkan) {
#if defined(DROIDGFXSIM_ENABLE_VULKAN)
		if (VulkanRenderer::isSupported()) {
			using_vulkan = true;
		} else {
			LOGI("[WARNING] --vulkan requested, but Vulkan is not supported on this system. Falling back to OpenGL.");
		}
#else
		LOGI("[WARNING] --vulkan requested, but Vulkan backend is not built into this configuration. Falling back to OpenGL.");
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
		const double dt = 0.0175;
		double current_time = glfwGetTime();
		double accumulator = 0.0;

		IRenderer* renderer = nullptr;

		while (window != nullptr && glfwWindowShouldClose(window) == GLFW_FALSE) {
			glfwPollEvents();
			double new_time = glfwGetTime();
			double frame_time = new_time - current_time;
			current_time = new_time;
			accumulator += frame_time;
			unsigned sequential_update_count = 0;

			while (accumulator >= dt) {
				glfwPollEvents();
				if (glfwWindowShouldClose(window) == GLFW_TRUE) {
					break;
				}

				if (!application) {
					if (!using_vulkan && renderer) {
						delete renderer;
						renderer = nullptr;
					}
					application = new Application();
					assert(application);
					syncSimulationPhysicsBackend(application->simulation);
					if (force_gpu_physics && desired_gpu_physics && application->simulation &&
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
							renderer = g_vk_renderer;
						} else {
							VulkanRenderer* vk_renderer = nullptr;
							bool vk_ok = false;
							try {
								LOGI("Attempting Vulkan renderer initialization...");
								vk_renderer = new VulkanRenderer();
								vk_ok = vk_renderer->init(headless ? nullptr : window);
							} catch (...) {
								LOGE("VulkanRenderer exception caught, falling back to OpenGL");
								vk_ok = false;
							}
							if (vk_ok && vk_renderer) {
								g_vk_renderer = vk_renderer;
								g_vk_renderer->loadTextures(application->images);
								if (!headless && !imgui_overlay.isInitialized()) {
									imgui_overlay.initVulkan(window, g_vk_renderer->getImGuiInitInfo());
								}
								g_vk_renderer->setOverlay((!headless && imgui_overlay.isInitialized()) ? &imgui_overlay : nullptr);
								renderer = g_vk_renderer;
							} else {
								delete vk_renderer;
								vk_renderer = nullptr;
								g_vk_renderer = nullptr;
								renderer = nullptr;
								LOGE("VulkanRenderer initialization failed, falling back to OpenGL");
								using_vulkan = false;
								glfwDestroyWindow(window);
								window = createAppWindow(force_gl3, headless, false);
								if (!window) {
									LOGE("Failed to open fallback OpenGL GLFW window.");
									break;
								}
							}
						}
#else
						using_vulkan = false;
#endif
					}

					if (!renderer) {
#if defined(__EMSCRIPTEN__)
						if (force_gl2) {
#else
						if (force_gl2 || GLVersion.major < 3) {
#endif
							renderer = new GL2SceneGraphRenderer(application->images);
						} else {
							renderer = new GL3SceneGraphRenderer(application->images);
						}
					}
					assert(renderer);
					int fb_w = 0, fb_h = 0;
					glfwGetFramebufferSize(window, &fb_w, &fb_h);
					if (!using_vulkan) {
						glViewport(0, 0, fb_w, fb_h);
					}
					application->resize(fb_w, fb_h);
					if (!headless && imgui_overlay.isInitialized()) {
						application->setCameraFov(imgui_overlay.getControls().camera_fov);
					}
					current_time = glfwGetTime();
					accumulator = 0.0;
				}

				application->step();
				particle_system.update(static_cast<float>(dt));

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

				accumulator -= dt;
				sequential_update_count++;

				if (sequential_update_count > MAX_SEQUENTIAL_UPDATE_COUNT) {
					if (!using_vulkan) {
						application->render(renderer);
						application->renderDebug();
						if (application->camera) {
							glm::mat4 vp = application->camera->projection_matrix * application->camera->modelview_matrix;
							particle_system.render(vp);
						}
						glfwSwapBuffers(window);
					}
				}
			}

			if (!window) {
				break;
			}

			if (application && renderer) {
				if (using_vulkan) {
					bool reset_vk_cache = false;
					renderImGuiWidgets(frame_time, renderer, reset_vk_cache);
					if (reset_vk_cache) {
						syncVulkanSceneResources();
					}
					application->render(renderer);
				} else {
					application->render(renderer);
					application->renderDebug();
					if (application->camera) {
						glm::mat4 vp = application->camera->projection_matrix * application->camera->modelview_matrix;
						particle_system.render(vp);
					}

					bool reset_vk_cache = false;
					renderImGuiWidgets(frame_time, renderer, reset_vk_cache);
					(void)reset_vk_cache;

					glfwSwapBuffers(window);
				}
			}

			if (headless && current_time > 2.0) {
				// Headless test verification exit
				break;
			}
		}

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
		if (renderer) {
			delete renderer;
			renderer = nullptr;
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
