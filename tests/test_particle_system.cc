// Copyright (C) 2017-2026 Chris Liebert
// Headless unit tests for ParticleSystem capacity, burst emission, update integration, and compaction

#include "test_helpers.h"
#include "graphics/particle_system.h"

#include <glm/glm.hpp>
#include <iostream>

int runParticleSystemTests() {
    int failures = 0;

    // =========================================================================
    // Test 1: Default Initialization, init(max), Zero Capacity, and clear()
    // =========================================================================
    {
        ParticleSystem ps;
        ASSERT_TRUE(ps.getMaxCapacity() == 5000);
        ASSERT_TRUE(ps.getActiveCount() == 0);

        ps.init(128);
        ASSERT_TRUE(ps.getMaxCapacity() == 128);
        ASSERT_TRUE(ps.getActiveCount() == 0);

        ps.emitBurst(glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), 25);
        ASSERT_TRUE(ps.getActiveCount() == 25);

        ps.clear();
        ASSERT_TRUE(ps.getActiveCount() == 0);
        ASSERT_TRUE(ps.getMaxCapacity() == 128);

        ps.init(0);
        ASSERT_TRUE(ps.getMaxCapacity() == 0);
        ps.emitBurst(glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), 10);
        ps.emitDebrisBurst(glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), 10, 0);
        ps.update(0.016f);
        ASSERT_TRUE(ps.getActiveCount() == 0);
    }

    // =========================================================================
    // Test 2: Zero/Negative Emit Counts, Zero Normal, and Capacity Clamping
    // =========================================================================
    {
        ParticleSystem ps;
        ps.init(50);

        // Zero and negative counts must be ignored safely
        ps.emitBurst(glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), 0);
        ps.emitBurst(glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), -10);
        ps.emitDebrisBurst(glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), 0, 0);
        ps.emitDebrisBurst(glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), -5, 1);
        ps.emitDebrisBurst(glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), -1, 2);
        ASSERT_TRUE(ps.getActiveCount() == 0);

        // Zero-length normal falls back cleanly without NaN
        ps.emitBurst(glm::vec3(1.0f, 2.0f, 3.0f), glm::vec3(0.0f), 15);
        ASSERT_TRUE(ps.getActiveCount() == 15);
        ASSERT_TRUE(ps.getActiveCount() <= ps.getMaxCapacity());

        // Emitting past max capacity clamps to max_capacity_
        ps.emitBurst(glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), 100);
        ASSERT_TRUE(ps.getActiveCount() == 50);
        ASSERT_TRUE(ps.getActiveCount() <= ps.getMaxCapacity());

        // emitDebrisBurst capacity clamping across burst types
        ps.init(40);
        ps.emitDebrisBurst(glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), 100, 0);
        ASSERT_TRUE(ps.getActiveCount() == 40);
        ASSERT_TRUE(ps.getActiveCount() <= ps.getMaxCapacity());

        ps.init(30);
        ps.emitDebrisBurst(glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), 20, 1);
        ps.emitDebrisBurst(glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), 25, 2);
        ASSERT_TRUE(ps.getActiveCount() == 30);
        ASSERT_TRUE(ps.getActiveCount() <= ps.getMaxCapacity());
    }

    // =========================================================================
    // Test 3: Debris Burst Types (0 = Sparks, 1 = Smoke/Dust, 2 = Plasma)
    // =========================================================================
    {
        ParticleSystem ps;
        ps.init(200);

        ps.emitDebrisBurst(glm::vec3(0.0f, 5.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), 30, 0);
        ASSERT_TRUE(ps.getActiveCount() == 30);

        ps.emitDebrisBurst(glm::vec3(0.0f, 5.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), 30, 1);
        ASSERT_TRUE(ps.getActiveCount() == 60);

        ps.emitDebrisBurst(glm::vec3(0.0f, 5.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), 30, 2);
        ASSERT_TRUE(ps.getActiveCount() == 90);
        ASSERT_TRUE(ps.getActiveCount() <= ps.getMaxCapacity());
    }

    // =========================================================================
    // Test 4: update(0.0f) No-Op, Integration, Lifetime Expiration & Compaction
    // =========================================================================
    {
        ParticleSystem ps;
        ps.init(100);

        // Emit mixed lifetimes:
        // type 0: [0.35s, 1.10s], type 1: [1.00s, 2.50s], type 2: [0.25s, 0.85s]
        ps.emitDebrisBurst(glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), 20, 0);
        ps.emitDebrisBurst(glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), 20, 1);
        ps.emitDebrisBurst(glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), 20, 2);
        ASSERT_TRUE(ps.getActiveCount() == 60);

        // Non-positive dt must be a no-op
        ps.update(0.0f);
        ps.update(-0.016f);
        ASSERT_TRUE(ps.getActiveCount() == 60);

        // Single physics integration step preserves all particles (min lifetime >= 0.25s)
        ps.update(0.016f);
        ASSERT_TRUE(ps.getActiveCount() == 60);

        // Step to ~0.976s: all 20 plasma particles (max 0.85s) must compact out via O(1) swap,
        // while all 20 smoke particles (min 1.0s) remain active
        for (int i = 0; i < 60; ++i) {
            ps.update(0.016f);
        }
        ASSERT_TRUE(ps.getActiveCount() <= 40);
        ASSERT_TRUE(ps.getActiveCount() >= 20);

        // Step past max smoke lifetime (2.5s): all particles expire to 0
        for (int i = 0; i < 140; ++i) {
            ps.update(0.016f);
        }
        ASSERT_TRUE(ps.getActiveCount() == 0);

        // Updating empty system remains safe
        ps.update(0.016f);
        ASSERT_TRUE(ps.getActiveCount() == 0);

        // Verify system remains reusable after full expiration and clear()
        ps.emitBurst(glm::vec3(2.0f, 1.0f, -3.0f), glm::vec3(0.0f, 1.0f, 0.0f), 12);
        ASSERT_TRUE(ps.getActiveCount() == 12);
        ps.clear();
        ASSERT_TRUE(ps.getActiveCount() == 0);
    }

    return failures;
}
