// Copyright (C) 2017-2026 Chris Liebert
// Opt-in preset/shadows walk-through for the mobile shells, which have no ImGui menu.
//
// Off unless a shell starts it: Android with the intent extra "ci_autocycle" (seconds per step),
// iOS with the launch argument "-DGSAutoCycle <seconds>". Each step logs one "DGS_AUTOCYCLE" line
// so automated tests (GitHub Actions emulator/simulator jobs) know when to take a screenshot.
//
// Steps: 0 = startup scene, 1 = shadows off, 2 = shadows on, then each scene preset, then done.

#ifndef _DROIDGFXSIM_PRESET_AUTOCYCLE_H_
#define _DROIDGFXSIM_PRESET_AUTOCYCLE_H_

#include <chrono>
#include <cstdio>

#include "application/application.h"
#include "common/log.h"
#include "graphics/renderer_interface.h"
#include "graphics/scene_presets.h"
#include "graphics/shadow_map.h"

namespace droidgfxsim {

class PresetAutoCycle {
public:
    void start(double seconds_per_step) {
        if (seconds_per_step <= 0.0) return;
        step_seconds_ = seconds_per_step;
        step_ = -1;
        active_ = true;
        last_ = Clock::now() - std::chrono::hours(1); // run step 0 on the first tick
    }

    bool active() const { return active_; }

    // Call on the GL thread once per frame, before rendering.
    void tick(Application* app, IRenderer* renderer) {
        if (!active_ || !app) return;
        ++frames_;
        const auto now = Clock::now();
        const double elapsed = std::chrono::duration<double>(now - last_).count();
        if (elapsed < step_seconds_) return;
        if (step_ >= 0) {
            // Frames drawn during the previous step: shows whether rendering kept up (fps).
            log("step=%d frames=%d fps=%.1f", step_, frames_ - 1, (frames_ - 1) / elapsed);
        }
        frames_ = 1;
        last_ = now;
        ++step_;

        const int presets = ScenePresets::getPresetCount();
        if (step_ == 0) {
            log("step=0 action=startup ok=1 shadows=%d", shadowsEnabled() ? 1 : 0);
        } else if (step_ == 1) {
            setShadowsEnabled(false); // on/off pair on the startup (terrain) scene
            log("step=%d action=shadows ok=1 shadows=%d", step_, shadowsEnabled() ? 1 : 0);
        } else if (step_ == 2) {
            setShadowsEnabled(true);
            log("step=%d action=shadows ok=1 shadows=%d", step_, shadowsEnabled() ? 1 : 0);
        } else if (step_ <= presets + 2) {
            const int preset = step_ - 3;
            const bool ok = app->loadScenePreset(preset);
            if (renderer) renderer->onSceneReloaded(app->images);
            log("step=%d action=preset index=%d name=%s ok=%d", step_, preset,
                ScenePresets::getPresetName(preset), ok ? 1 : 0);
        } else {
            log("step=%d action=done ok=1", step_);
            active_ = false;
        }
    }

private:
    using Clock = std::chrono::steady_clock;

    template <typename... Args>
    static void log(const char* fmt, Args... args) {
        char line[256];
        std::snprintf(line, sizeof(line), fmt, args...);
        LOGI("DGS_AUTOCYCLE %s", line);
        std::fflush(stdout); // iOS LOGI goes to stdout; keep it line-timely when redirected to a file
    }

    bool active_ = false;
    int step_ = -1;
    int frames_ = 0;
    double step_seconds_ = 0.0;
    Clock::time_point last_{};
};

} // namespace droidgfxsim

#endif // _DROIDGFXSIM_PRESET_AUTOCYCLE_H_
