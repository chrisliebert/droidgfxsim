#include "test_helpers.h"
#include "physics/simulation.h"
#include "physics/terrain.h"
#include "common/asset_manager.hpp"
#include "application/application.h"
#ifdef DROIDGFXSIM_HAS_PATCHED_BULLET3_OPENCL
#include "graphics/wavefront_factory.h"
#endif
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

// Derived test harness to expose protected Simulation methods and provide
// shape helpers (addPhysicsSphereNode, addPhysicsCylinderNode)
class PhysicsTestSimulation : public Simulation {
public:
    using Simulation::addPhysicsNode;
    using Simulation::addPhysicsBoxNode;
    using Simulation::addPhysicsConvexHullNode;
};

int runPhysicsTests() {
    int failures = 0;

    // =========================================================================
    // Test 1: Simulation Initialization & World Configuration
    // =========================================================================
    {
        PhysicsTestSimulation sim;
        ASSERT_TRUE(sim.dynamics_world != nullptr);

        sim.dynamics_world->setGravity(btVector3(0.0f, -9.81f, 0.0f));
        btVector3 grav = sim.dynamics_world->getGravity();
        ASSERT_NEAR(grav.x(), 0.0f, 1e-4f);
        ASSERT_NEAR(grav.y(), -9.81f, 1e-4f);
        ASSERT_NEAR(grav.z(), 0.0f, 1e-4f);
    }

    // =========================================================================
    // Test 2: Sphere Collision Shape Creation (addPhysicsSphereNode) & Inertia
    // =========================================================================
    {
        PhysicsTestSimulation sim;
        scenegraph::TransformNode sphere_node;
        sphere_node.name = "DynamicSphere";
        sphere_node.matrix = glm::translate(glm::mat4(1.0f), glm::vec3(1.0f, 10.0f, 2.0f));

        const float mass = 2.5f;
        const float radius = 1.5f;
        sim.addPhysicsSphereNode(&sphere_node, mass, radius);

        // Verify registration in rigid_bodies and collision_shapes
        ASSERT_TRUE(sim.rigid_bodies.find("DynamicSphere") != sim.rigid_bodies.end());
        btRigidBody* sphere_body = sim.rigid_bodies["DynamicSphere"];
        ASSERT_TRUE(sphere_body != nullptr);

        // Verify shape properties
        btCollisionShape* shape = sphere_body->getCollisionShape();
        ASSERT_TRUE(shape != nullptr);
        ASSERT_TRUE(shape->getShapeType() == SPHERE_SHAPE_PROXYTYPE);
        btSphereShape* sphere_shape = static_cast<btSphereShape*>(shape);
        ASSERT_NEAR(sphere_shape->getRadius(), radius, 1e-4f);

        // Verify mass and inverse mass
        ASSERT_NEAR(sphere_body->getInvMass(), 1.0f / mass, 1e-4f);

        // Verify analytical solid sphere inertia: I = 2/5 * M * R^2 along all 3 axes
        const float expected_inertia_val = 0.4f * mass * radius * radius;
        btVector3 computed_inertia(0.0f, 0.0f, 0.0f);
        sphere_shape->calculateLocalInertia(mass, computed_inertia);
        ASSERT_NEAR(computed_inertia.x(), expected_inertia_val, 1e-4f);
        ASSERT_NEAR(computed_inertia.y(), expected_inertia_val, 1e-4f);
        ASSERT_NEAR(computed_inertia.z(), expected_inertia_val, 1e-4f);

        // Verify rigid body inverse inertia matches analytical inertia
        btVector3 inv_inertia = sphere_body->getInvInertiaDiagLocal();
        ASSERT_NEAR(inv_inertia.x(), 1.0f / expected_inertia_val, 1e-4f);
        ASSERT_NEAR(inv_inertia.y(), 1.0f / expected_inertia_val, 1e-4f);
        ASSERT_NEAR(inv_inertia.z(), 1.0f / expected_inertia_val, 1e-4f);

        // Verify initial world transform origin
        btTransform trans;
        sphere_body->getMotionState()->getWorldTransform(trans);
        ASSERT_NEAR(trans.getOrigin().x(), 1.0f, 1e-4f);
        ASSERT_NEAR(trans.getOrigin().y(), 10.0f, 1e-4f);
        ASSERT_NEAR(trans.getOrigin().z(), 2.0f, 1e-4f);
    }

    // =========================================================================
    // Test 3: Cylinder Collision Shape Creation (addPhysicsCylinderNode) & Inertia
    // =========================================================================
    {
        PhysicsTestSimulation sim;
        scenegraph::TransformNode cylinder_node;
        cylinder_node.name = "DynamicCylinder";
        cylinder_node.matrix = glm::translate(glm::mat4(1.0f), glm::vec3(-2.0f, 5.0f, -1.0f));

        const float mass = 3.0f;
        const float radius = 0.8f;
        const float height = 2.0f;
        sim.addPhysicsCylinderNode(&cylinder_node, mass, radius, height);

        // Verify registration in rigid_bodies
        ASSERT_TRUE(sim.rigid_bodies.find("DynamicCylinder") != sim.rigid_bodies.end());
        btRigidBody* cylinder_body = sim.rigid_bodies["DynamicCylinder"];
        ASSERT_TRUE(cylinder_body != nullptr);

        // Verify shape properties
        btCollisionShape* shape = cylinder_body->getCollisionShape();
        ASSERT_TRUE(shape != nullptr);
        ASSERT_TRUE(shape->getShapeType() == CYLINDER_SHAPE_PROXYTYPE);
        btCylinderShape* cylinder_shape = static_cast<btCylinderShape*>(shape);
        ASSERT_NEAR(cylinder_shape->getRadius(), radius, 1e-4f);

        // Verify mass
        ASSERT_NEAR(cylinder_body->getInvMass(), 1.0f / mass, 1e-4f);

        // Verify analytical cylinder inertia (Bullet default Y-axis orientation):
        // Iy = 1/2 * M * R^2
        // Ix = Iz = 1/12 * M * (3 * R^2 + H^2)
        const float expected_iy = 0.5f * mass * (radius * radius);
        const float expected_ixz = (mass / 12.0f) * (3.0f * (radius * radius) + (height * height));

        btVector3 computed_inertia(0.0f, 0.0f, 0.0f);
        cylinder_shape->calculateLocalInertia(mass, computed_inertia);
        ASSERT_NEAR(computed_inertia.y(), expected_iy, 1e-3f);
        ASSERT_NEAR(computed_inertia.x(), expected_ixz, 1e-3f);
        ASSERT_NEAR(computed_inertia.z(), expected_ixz, 1e-3f);
        ASSERT_NEAR(computed_inertia.x(), computed_inertia.z(), 1e-4f);

        // Verify rigid body inverse inertia
        btVector3 inv_inertia = cylinder_body->getInvInertiaDiagLocal();
        ASSERT_NEAR(inv_inertia.y(), 1.0f / expected_iy, 1e-3f);
        ASSERT_NEAR(inv_inertia.x(), 1.0f / expected_ixz, 1e-3f);
        ASSERT_NEAR(inv_inertia.z(), 1.0f / expected_ixz, 1e-3f);
    }

    // =========================================================================
    // Test 4: Convex Hull Shape Creation with Multiple Vertices
    // =========================================================================
    {
        PhysicsTestSimulation sim;
        scenegraph::TransformNode hull_node;
        hull_node.name = "ConvexHullMesh";
        hull_node.matrix = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 2.0f, 0.0f));

        scenegraph::GeometryNode geom_child;
        geom_child.name = "HullGeometry";

        // Create an octahedron with 6 vertices
        scenegraph::Vertex v0 = {{ 0.0f,  1.0f,  0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f}};
        scenegraph::Vertex v1 = {{ 0.0f, -1.0f,  0.0f}, {0.0f, -1.0f, 0.0f}, {0.0f, 0.0f}};
        scenegraph::Vertex v2 = {{ 1.0f,  0.0f,  0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f}};
        scenegraph::Vertex v3 = {{-1.0f,  0.0f,  0.0f}, {-1.0f, 0.0f, 0.0f}, {0.0f, 0.0f}};
        scenegraph::Vertex v4 = {{ 0.0f,  0.0f,  1.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}};
        scenegraph::Vertex v5 = {{ 0.0f,  0.0f, -1.0f}, {0.0f, 0.0f, -1.0f}, {0.0f, 0.0f}};

        geom_child.vertex_data = {v0, v1, v2, v3, v4, v5};
        // 8 triangular faces of an octahedron (24 indices total)
        geom_child.index_data = {
            0, 2, 4,   0, 4, 3,   0, 3, 5,   0, 5, 2,
            1, 4, 2,   1, 3, 4,   1, 5, 3,   1, 2, 5
        };

        hull_node.children.push_back(&geom_child);

        const float mass = 4.0f;
        sim.addPhysicsConvexHullNode(&hull_node, mass);

        // Verify shape creation and vertex population
        ASSERT_TRUE(sim.convex_hull_shapes.find("ConvexHullMesh") != sim.convex_hull_shapes.end());
        btConvexHullShape* hull_shape = sim.convex_hull_shapes["ConvexHullMesh"];
        ASSERT_TRUE(hull_shape != nullptr);
        ASSERT_TRUE(hull_shape->getShapeType() == CONVEX_HULL_SHAPE_PROXYTYPE);

        // In populateConvexHullShapeFromNode, points are added for each index
        ASSERT_TRUE(hull_shape->getNumPoints() > 0);
        ASSERT_TRUE(hull_shape->getNumPoints() == 24);

        // Verify rigid body registration
        ASSERT_TRUE(sim.rigid_bodies.find("ConvexHullMesh") != sim.rigid_bodies.end());
        btRigidBody* hull_body = sim.rigid_bodies["ConvexHullMesh"];
        ASSERT_TRUE(hull_body != nullptr);
        ASSERT_NEAR(hull_body->getInvMass(), 1.0f / mass, 1e-4f);
    }

    // =========================================================================
    // Test 5: Multi-Body Stepping: Gravity Fall and Ground Collision
    // =========================================================================
    {
        PhysicsTestSimulation sim;
        sim.dynamics_world->setGravity(btVector3(0.0f, -9.81f, 0.0f));

        // 1. Static Ground Plane (mass = 0)
        // Center at y = -0.5, half-height = 0.5, so top surface is at y = 0.0
        scenegraph::TransformNode ground_node;
        ground_node.name = "Ground";
        ground_node.matrix = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, -0.5f, 0.0f));
        sim.addPhysicsBoxNode(&ground_node, 0.0f, 20.0f, 0.5f, 20.0f);

        // 2. Dynamic Falling Box (mass = 1.0, half-extents 0.5)
        scenegraph::TransformNode box_node;
        box_node.name = "FallingBox";
        box_node.matrix = glm::translate(glm::mat4(1.0f), glm::vec3(-3.0f, 5.0f, 0.0f));
        sim.addPhysicsBoxNode(&box_node, 1.0f, 0.5f, 0.5f, 0.5f);

        // 3. Dynamic Falling Sphere (mass = 1.5, radius = 0.5)
        scenegraph::TransformNode sphere_node;
        sphere_node.name = "FallingSphere";
        sphere_node.matrix = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 6.0f, 0.0f));
        sim.addPhysicsSphereNode(&sphere_node, 1.5f, 0.5f);

        // 4. Dynamic Falling Cylinder (mass = 2.0, radius = 0.5, height = 1.0)
        scenegraph::TransformNode cylinder_node;
        cylinder_node.name = "FallingCylinder";
        cylinder_node.matrix = glm::translate(glm::mat4(1.0f), glm::vec3(3.0f, 7.0f, 0.0f));
        sim.addPhysicsCylinderNode(&cylinder_node, 2.0f, 0.5f, 1.0f);

        // Ensure 4 rigid bodies in dynamics world
        ASSERT_TRUE(sim.dynamics_world->getNumCollisionObjects() == 4);

        btTransform trans;
        sim.rigid_bodies["FallingBox"]->getMotionState()->getWorldTransform(trans);
        const float init_box_y = trans.getOrigin().y();

        sim.rigid_bodies["FallingSphere"]->getMotionState()->getWorldTransform(trans);
        const float init_sphere_y = trans.getOrigin().y();

        sim.rigid_bodies["FallingCylinder"]->getMotionState()->getWorldTransform(trans);
        const float init_cylinder_y = trans.getOrigin().y();

        // Step simulation for a few ticks to verify free fall under gravity
        for (int i = 0; i < 10; ++i) {
            sim.dynamics_world->stepSimulation(1.0f / 60.0f, 10);
        }

        // Verify downward displacement and negative vertical velocity
        sim.rigid_bodies["FallingBox"]->getMotionState()->getWorldTransform(trans);
        ASSERT_TRUE(trans.getOrigin().y() < init_box_y);
        ASSERT_TRUE(sim.rigid_bodies["FallingBox"]->getLinearVelocity().y() < 0.0f);

        sim.rigid_bodies["FallingSphere"]->getMotionState()->getWorldTransform(trans);
        ASSERT_TRUE(trans.getOrigin().y() < init_sphere_y);
        ASSERT_TRUE(sim.rigid_bodies["FallingSphere"]->getLinearVelocity().y() < 0.0f);

        sim.rigid_bodies["FallingCylinder"]->getMotionState()->getWorldTransform(trans);
        ASSERT_TRUE(trans.getOrigin().y() < init_cylinder_y);
        ASSERT_TRUE(sim.rigid_bodies["FallingCylinder"]->getLinearVelocity().y() < 0.0f);

        // Step simulation for 180 ticks (3.0 seconds) to allow bodies to collide with ground
        for (int i = 0; i < 180; ++i) {
            sim.dynamics_world->stepSimulation(1.0f / 60.0f, 10);
        }

        // Verify bodies collided and rest above or on the static ground plane (y = 0.0)
        // With half-extents/radii of 0.5, resting positions should be near y = 0.5
        sim.rigid_bodies["FallingBox"]->getMotionState()->getWorldTransform(trans);
        const float final_box_y = trans.getOrigin().y();
        ASSERT_TRUE(final_box_y >= 0.40f && final_box_y <= 1.0f);

        sim.rigid_bodies["FallingSphere"]->getMotionState()->getWorldTransform(trans);
        const float final_sphere_y = trans.getOrigin().y();
        ASSERT_TRUE(final_sphere_y >= 0.40f && final_sphere_y <= 1.0f);

        sim.rigid_bodies["FallingCylinder"]->getMotionState()->getWorldTransform(trans);
        const float final_cylinder_y = trans.getOrigin().y();
        ASSERT_TRUE(final_cylinder_y >= 0.40f && final_cylinder_y <= 1.0f);

        // Verify contact manifolds exist between the dynamic bodies and the ground
        int num_manifolds = sim.dynamics_world->getDispatcher()->getNumManifolds();
        ASSERT_TRUE(num_manifolds > 0);

        int total_contacts = 0;
        for (int m = 0; m < num_manifolds; ++m) {
            btPersistentManifold* contact_manifold = sim.dynamics_world->getDispatcher()->getManifoldByIndexInternal(m);
            if (contact_manifold) {
                total_contacts += contact_manifold->getNumContacts();
            }
        }
        ASSERT_TRUE(total_contacts > 0);
    }

    // =========================================================================
    // Test 6: Convex Hull Local Space Alignment (Regression Test)
    // =========================================================================
    {
        PhysicsTestSimulation sim;
        scenegraph::TransformNode hull_node;
        hull_node.name = "AlignedConvexHull";
        hull_node.matrix = glm::translate(glm::mat4(1.0f), glm::vec3(5.0f, 10.0f, -3.0f));

        scenegraph::GeometryNode geom_child;
        geom_child.name = "OctahedronGeom";

        // Octahedron vertices bounded in [-1.0, 1.0]
        scenegraph::Vertex v0 = {{ 0.0f,  1.0f,  0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f}};
        scenegraph::Vertex v1 = {{ 0.0f, -1.0f,  0.0f}, {0.0f, -1.0f, 0.0f}, {0.0f, 0.0f}};
        scenegraph::Vertex v2 = {{ 1.0f,  0.0f,  0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f}};
        scenegraph::Vertex v3 = {{-1.0f,  0.0f,  0.0f}, {-1.0f, 0.0f, 0.0f}, {0.0f, 0.0f}};
        scenegraph::Vertex v4 = {{ 0.0f,  0.0f,  1.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f}};
        scenegraph::Vertex v5 = {{ 0.0f,  0.0f, -1.0f}, {0.0f, 0.0f, -1.0f}, {0.0f, 0.0f}};

        geom_child.vertex_data = {v0, v1, v2, v3, v4, v5};
        // 8 triangular faces (24 indices total)
        geom_child.index_data = {
            0, 2, 4,   0, 4, 3,   0, 3, 5,   0, 5, 2,
            1, 4, 2,   1, 3, 4,   1, 5, 3,   1, 2, 5
        };

        hull_node.children.push_back(&geom_child);

        const float mass = 2.0f;
        sim.addPhysicsConvexHullNode(&hull_node, mass);

        // Verify shape creation
        ASSERT_TRUE(sim.convex_hull_shapes.find("AlignedConvexHull") != sim.convex_hull_shapes.end());
        btConvexHullShape* hull_shape = sim.convex_hull_shapes["AlignedConvexHull"];
        ASSERT_TRUE(hull_shape != nullptr);
        ASSERT_TRUE(hull_shape->getNumPoints() == 24);

        // Verify that all points in the convex hull shape remain in local space [-1, 1],
        // and are NOT shifted by the parent TransformNode's translation (5.0, 10.0, -3.0).
        for (int i = 0; i < hull_shape->getNumPoints(); ++i) {
            btVector3 pt = hull_shape->getScaledPoint(i);
            ASSERT_TRUE(pt.x() >= -1.01f && pt.x() <= 1.01f);
            ASSERT_TRUE(pt.y() >= -1.01f && pt.y() <= 1.01f);
            ASSERT_TRUE(pt.z() >= -1.01f && pt.z() <= 1.01f);
        }

        // Verify local AABB is centered around (0, 0, 0) in local frame
        btTransform identity_trans;
        identity_trans.setIdentity();
        btVector3 aabb_min, aabb_max;
        hull_shape->getAabb(identity_trans, aabb_min, aabb_max);

        // Bounds should be roughly within [-1.1, 1.1] (accounting for collision margin)
        ASSERT_TRUE(aabb_min.x() >= -1.1f && aabb_min.x() <= -0.9f);
        ASSERT_TRUE(aabb_min.y() >= -1.1f && aabb_min.y() <= -0.9f);
        ASSERT_TRUE(aabb_min.z() >= -1.1f && aabb_min.z() <= -0.9f);
        ASSERT_TRUE(aabb_max.x() >=  0.9f && aabb_max.x() <=  1.1f);
        ASSERT_TRUE(aabb_max.y() >=  0.9f && aabb_max.y() <=  1.1f);
        ASSERT_TRUE(aabb_max.z() >=  0.9f && aabb_max.z() <=  1.1f);

        // Verify local AABB is NOT shifted by (5.0, 10.0, -3.0)
        ASSERT_TRUE(aabb_max.x() < 3.0f);
        ASSERT_TRUE(aabb_max.y() < 5.0f);
        ASSERT_TRUE(aabb_min.z() > -2.0f);

        // Verify rigid body world transform origin is at (5.0, 10.0, -3.0)
        ASSERT_TRUE(sim.rigid_bodies.find("AlignedConvexHull") != sim.rigid_bodies.end());
        btRigidBody* hull_body = sim.rigid_bodies["AlignedConvexHull"];
        ASSERT_TRUE(hull_body != nullptr);

        btTransform world_trans;
        hull_body->getMotionState()->getWorldTransform(world_trans);
        ASSERT_NEAR(world_trans.getOrigin().x(), 5.0f, 1e-4f);
        ASSERT_NEAR(world_trans.getOrigin().y(), 10.0f, 1e-4f);
        ASSERT_NEAR(world_trans.getOrigin().z(), -3.0f, 1e-4f);

        ASSERT_NEAR(hull_body->getWorldTransform().getOrigin().x(), 5.0f, 1e-4f);
        ASSERT_NEAR(hull_body->getWorldTransform().getOrigin().y(), 10.0f, 1e-4f);
        ASSERT_NEAR(hull_body->getWorldTransform().getOrigin().z(), -3.0f, 1e-4f);
    }

    // =========================================================================
    // Test 7: Static Convex Hull Collision
    // =========================================================================
    {
        PhysicsTestSimulation sim;
        sim.dynamics_world->setGravity(btVector3(0.0f, -9.81f, 0.0f));

        // Create a static convex hull platform (mass = 0.0) centered at (0.0, 1.0, 0.0)
        scenegraph::TransformNode platform_node;
        platform_node.name = "StaticConvexHullPlatform";
        platform_node.matrix = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 1.0f, 0.0f));

        scenegraph::GeometryNode platform_geom;
        platform_geom.name = "PlatformGeom";

        // Box slab with half-extents: x=2.0, y=0.25, z=2.0 (local y top at +0.25 -> world y top at 1.25)
        const float hx = 2.0f;
        const float hy = 0.25f;
        const float hz = 2.0f;
        platform_geom.vertex_data = {
            {{-hx, -hy, -hz}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f}},
            {{ hx, -hy, -hz}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f}},
            {{ hx,  hy, -hz}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f}},
            {{-hx,  hy, -hz}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f}},
            {{-hx, -hy,  hz}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f}},
            {{ hx, -hy,  hz}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f}},
            {{ hx,  hy,  hz}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f}},
            {{-hx,  hy,  hz}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f}}
        };
        platform_geom.index_data = {
            4, 5, 6,  4, 6, 7, // Front (+Z)
            1, 0, 3,  1, 3, 2, // Back (-Z)
            3, 2, 6,  3, 6, 7, // Top (+Y)
            0, 1, 5,  0, 5, 4, // Bottom (-Y)
            1, 2, 6,  1, 6, 5, // Right (+X)
            0, 4, 7,  0, 7, 3  // Left (-X)
        };
        platform_node.children.push_back(&platform_geom);

        sim.addPhysicsConvexHullNode(&platform_node, 0.0f); // Static platform (mass = 0)

        // Create a dynamic falling sphere dropping directly above the platform
        scenegraph::TransformNode sphere_node;
        sphere_node.name = "DroppingSphere";
        sphere_node.matrix = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 5.0f, 0.0f));

        const float sphere_mass = 1.0f;
        const float sphere_radius = 0.5f;
        sim.addPhysicsSphereNode(&sphere_node, sphere_mass, sphere_radius);

        ASSERT_TRUE(sim.dynamics_world->getNumCollisionObjects() == 2);

        btTransform trans;
        sim.rigid_bodies["DroppingSphere"]->getMotionState()->getWorldTransform(trans);
        const float init_sphere_y = trans.getOrigin().y();
        ASSERT_NEAR(init_sphere_y, 5.0f, 1e-4f);

        // Step simulation for 10 ticks to verify free fall under gravity
        for (int i = 0; i < 10; ++i) {
            sim.dynamics_world->stepSimulation(1.0f / 60.0f, 10);
        }

        sim.rigid_bodies["DroppingSphere"]->getMotionState()->getWorldTransform(trans);
        ASSERT_TRUE(trans.getOrigin().y() < init_sphere_y);
        ASSERT_TRUE(sim.rigid_bodies["DroppingSphere"]->getLinearVelocity().y() < 0.0f);

        // Step simulation for 180 ticks (3.0 seconds) to allow the sphere to impact and settle
        for (int i = 0; i < 180; ++i) {
            sim.dynamics_world->stepSimulation(1.0f / 60.0f, 10);
        }

        // Verify the sphere came to rest on top of the static convex hull platform
        // Platform top is at y = 1.0 (origin) + 0.25 (half-height) = 1.25.
        // Sphere resting center should be near y = 1.25 + 0.5 = 1.75.
        sim.rigid_bodies["DroppingSphere"]->getMotionState()->getWorldTransform(trans);
        const float final_sphere_y = trans.getOrigin().y();
        ASSERT_TRUE(final_sphere_y >= 1.65f && final_sphere_y <= 1.95f);
        ASSERT_TRUE(std::abs(sim.rigid_bodies["DroppingSphere"]->getLinearVelocity().y()) < 0.1f);

        // Verify contact manifold exists between the sphere and the static convex hull
        int num_manifolds = sim.dynamics_world->getDispatcher()->getNumManifolds();
        ASSERT_TRUE(num_manifolds > 0);

        int total_contacts = 0;
        for (int m = 0; m < num_manifolds; ++m) {
            btPersistentManifold* contact_manifold = sim.dynamics_world->getDispatcher()->getManifoldByIndexInternal(m);
            if (contact_manifold) {
                total_contacts += contact_manifold->getNumContacts();
            }
        }
        ASSERT_TRUE(total_contacts > 0);
    }

    // =========================================================================
    // Test 8: Multi-Tiered Cascade and Restitution Scattering
    // =========================================================================
    {
        PhysicsTestSimulation sim;
        sim.dynamics_world->setGravity(btVector3(0.0f, -9.81f, 0.0f));

        // Create an inclined static ramp (restitution 0.75)
        scenegraph::TransformNode ramp_node;
        ramp_node.name = "CascadeInclinedRamp";
        ramp_node.matrix = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 8.5f, 0.0f));
        sim.addPhysicsBoxNode(&ramp_node, 0.0f, 30.0f, 1.5f, 30.0f);

        btRigidBody* ramp_body = sim.rigid_bodies["CascadeInclinedRamp"];
        ASSERT_TRUE(ramp_body != nullptr);

        // Incline the ramp by rotating around Z axis (-0.4 radians ~ -22.9 degrees)
        btTransform ramp_trans = ramp_body->getWorldTransform();
        ramp_trans.setRotation(btQuaternion(btVector3(0.0f, 0.0f, 1.0f), -0.4f));
        ramp_body->setWorldTransform(ramp_trans);
        if (ramp_body->getMotionState()) {
            ramp_body->getMotionState()->setWorldTransform(ramp_trans);
        }
        ramp_body->setRestitution(0.75f);
        ramp_body->setFriction(0.2f);

        // Spawn 8 dynamic spheres stacked vertically at staggered elevations Y = 12, 18, 25, 32, 40, 48, 56, 65 (restitution 0.80)
        const std::vector<float> elevations = {12.0f, 18.0f, 25.0f, 32.0f, 40.0f, 48.0f, 56.0f, 65.0f};
        const int num_spheres = static_cast<int>(elevations.size());
        std::vector<scenegraph::TransformNode> sphere_nodes(num_spheres);
        std::vector<std::string> sphere_names(num_spheres);

        for (int i = 0; i < num_spheres; ++i) {
            sphere_names[i] = "CascadeSphere_" + std::to_string(i);
            sphere_nodes[i].name = sphere_names[i];
            // Stacked vertically above the inclined ramp section
            sphere_nodes[i].matrix = glm::translate(glm::mat4(1.0f), glm::vec3(-2.0f, elevations[i], 0.0f));

            const float sphere_mass = 2.0f;
            const float sphere_radius = 0.6f;
            sim.addPhysicsSphereNode(&sphere_nodes[i], sphere_mass, sphere_radius);

            btRigidBody* body = sim.rigid_bodies[sphere_names[i]];
            ASSERT_TRUE(body != nullptr);
            body->setRestitution(0.80f);
            body->setFriction(0.2f);
            body->setDamping(0.0f, 0.0f);
            body->setRollingFriction(0.0f);
            // Enable continuous collision detection to eliminate tunneling under high cascade velocities
            body->setCcdMotionThreshold(0.1f);
            body->setCcdSweptSphereRadius(0.3f);
        }

        ASSERT_TRUE(sim.dynamics_world->getNumCollisionObjects() == num_spheres + 1);

        std::vector<float> max_horiz_vel(num_spheres, 0.0f);
        std::vector<int> bounce_count(num_spheres, 0);
        std::vector<float> prev_vy(num_spheres, 0.0f);
        std::vector<bool> tunneled(num_spheres, false);

        btTransform ramp_trans_inv = ramp_body->getWorldTransform().inverse();

        // Step the simulation for 200 physics steps (over 3.3 seconds at 60Hz)
        for (int step = 0; step < 200; ++step) {
            sim.dynamics_world->stepSimulation(1.0f / 60.0f, 10);

            for (int i = 0; i < num_spheres; ++i) {
                btRigidBody* body = sim.rigid_bodies[sphere_names[i]];
                btTransform trans;
                body->getMotionState()->getWorldTransform(trans);
                btVector3 vel = body->getLinearVelocity();

                // Ball must not tunnel through the ramp: in ramp local coordinates, ball must remain above ramp bottom
                btVector3 local_pos = ramp_trans_inv(trans.getOrigin());
                if (std::abs(local_pos.x()) <= 30.0f && std::abs(local_pos.z()) <= 30.0f) {
                    if (local_pos.y() < -1.5f - 0.6f) {
                        tunneled[i] = true;
                    }
                }

                float horiz_vel = std::max(std::abs(vel.x()), std::abs(vel.z()));
                if (horiz_vel > max_horiz_vel[i]) {
                    max_horiz_vel[i] = horiz_vel;
                }

                // Detect bounce: transition from downward fall to upward rebound
                if (prev_vy[i] < -0.5f && vel.y() > 0.5f) {
                    bounce_count[i]++;
                }
                prev_vy[i] = vel.y();
            }
        }

        // Calculate final kinetic energy of the system
        float total_final_ke = 0.0f;
        int spheres_with_high_horizontal_vel = 0;
        int total_bounces = 0;

        for (int i = 0; i < num_spheres; ++i) {
            btRigidBody* body = sim.rigid_bodies[sphere_names[i]];
            btVector3 vel = body->getLinearVelocity();
            float ke = 0.5f * 2.0f * vel.length2();
            total_final_ke += ke;

            total_bounces += bounce_count[i];
            if (max_horiz_vel[i] > 2.0f) {
                spheres_with_high_horizontal_vel++;
            }
            ASSERT_TRUE(!tunneled[i]);
        }

        // Assert that balls bounce vigorously
        ASSERT_TRUE(total_bounces >= 8);

        // Assert that balls gain substantial horizontal velocity (vx > 2.0 m/s or vz > 2.0 m/s)
        ASSERT_TRUE(spheres_with_high_horizontal_vel == num_spheres);

        // Assert kinetic energy is maintained through multiple bounces
        ASSERT_TRUE(total_final_ke > 5.0f);
    }

    // =========================================================================
    // Test 9: Attenuated Restitution & Laminar Chute Non-Explosive Decay
    // =========================================================================
    {
        PhysicsTestSimulation sim;

        // Static ground arena with default attenuated restitution
        scenegraph::TransformNode ground_node;
        ground_node.name = "Arena_Floor";
        ground_node.matrix = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 0.0f, 0.0f));
        sim.addPhysicsBoxNode(&ground_node, 0.0f, 20.0f, 0.2f, 20.0f);

        btRigidBody* floor_body = sim.rigid_bodies["Arena_Floor"];
        ASSERT_TRUE(floor_body != nullptr);
        ASSERT_TRUE(floor_body->getRestitution() <= 0.25f);
        ASSERT_TRUE(floor_body->getFriction() >= 0.45f);

        // Dynamic falling sphere with engine defaults (attenuated restitution, rolling friction, damping)
        scenegraph::TransformNode sphere_node;
        sphere_node.name = "ChuteSphere";
        sphere_node.matrix = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 8.0f, 0.0f));
        sim.addPhysicsSphereNode(&sphere_node, 2.0f, 0.5f);

        btRigidBody* sphere_body = sim.rigid_bodies["ChuteSphere"];
        ASSERT_TRUE(sphere_body != nullptr);
        ASSERT_TRUE(sphere_body->getRestitution() <= 0.30f);
        ASSERT_TRUE(sphere_body->getRollingFriction() >= 0.05f);

        // Step simulation for 180 steps (3 seconds at 60Hz)
        float max_rebound_vy = 0.0f;
        for (int step = 0; step < 180; ++step) {
            sim.dynamics_world->stepSimulation(1.0f / 60.0f, 10);
            btVector3 vel = sphere_body->getLinearVelocity();
            if (vel.y() > max_rebound_vy) {
                max_rebound_vy = vel.y();
            }
        }

        // With attenuated restitution (e <= 0.28, floor e = 0.20), impact kinetic energy is absorbed
        // Rebound upward velocity is subdued (vy < 1.5 m/s, unlike explosive bounce > 8 m/s)
        ASSERT_TRUE(max_rebound_vy < 1.5f);

        // Verify resting stability near y = 0.7m (0.2m floor half-height + 0.5m radius)
        btTransform final_trans;
        sphere_body->getMotionState()->getWorldTransform(final_trans);
        ASSERT_TRUE(final_trans.getOrigin().y() >= 0.6f && final_trans.getOrigin().y() <= 0.85f);

        // Velocity has decayed to near zero (no endless bouncing or vibrating)
        btVector3 final_vel = sphere_body->getLinearVelocity();
        ASSERT_TRUE(final_vel.length() < 0.2f);
    }

    // =========================================================================
    // Test 10: Complete Application Scene Arena_Terrain Containment & Static Invariance
    // =========================================================================
    {
        Application app;
        ASSERT_TRUE(app.simulation != nullptr);
        ASSERT_TRUE(app.simulation->dynamics_world != nullptr);
        ASSERT_TRUE(app.simulation->terrain != nullptr);

        // Verify Arena_Terrain initial static position & properties
        auto terrain_it = app.simulation->rigid_bodies.find("Arena_Terrain");
        ASSERT_TRUE(terrain_it != app.simulation->rigid_bodies.end());
        if (terrain_it != app.simulation->rigid_bodies.end() && terrain_it->second != nullptr) {
            ASSERT_TRUE(terrain_it->second->isStaticObject());
            btTransform terrain_trans;
            if (terrain_it->second->getMotionState()) {
                terrain_it->second->getMotionState()->getWorldTransform(terrain_trans);
            } else {
                terrain_trans = terrain_it->second->getWorldTransform();
            }
            const float expected_origin_y = 11.25f;
            ASSERT_NEAR(terrain_trans.getOrigin().y(), expected_origin_y, 1e-3f);
            ASSERT_NEAR(0.5f * (app.simulation->terrain->getMinHeight() +
                                app.simulation->terrain->getMaxHeight()),
                        expected_origin_y, 1e-3f);
        }

        // Step 1: Base scene containment across 300 simulation steps (5s at 60Hz)
        app.cascade_mode_active = false;
        int base_tunnel_events = 0;
        for (int frame = 0; frame < 300; ++frame) {
            app.step();
            int tunneling = app.getFloorTunnelingCount();
            if (tunneling > 0) {
                base_tunnel_events += tunneling;
            }
        }
        ASSERT_TRUE(base_tunnel_events == 0);

        // Verify Arena_Terrain remained perfectly immovable at (0, 11.25, 0)
        if (terrain_it != app.simulation->rigid_bodies.end() && terrain_it->second != nullptr) {
            btTransform terrain_trans;
            if (terrain_it->second->getMotionState()) {
                terrain_it->second->getMotionState()->getWorldTransform(terrain_trans);
            } else {
                terrain_trans = terrain_it->second->getWorldTransform();
            }
            ASSERT_NEAR(terrain_trans.getOrigin().y(), 11.25f, 1e-3f);
        }

        // Step 2: Dynamic cascade shower containment across 300 simulation steps
        app.cascade_mode_active = true;
        int cascade_tunnel_events = 0;
        for (int frame = 0; frame < 300; ++frame) {
            app.step();
            int tunneling = app.getFloorTunnelingCount();
            if (tunneling > 0) {
                cascade_tunnel_events += tunneling;
            }
        }
        ASSERT_TRUE(cascade_tunnel_events == 0);

        // Verify Arena_Terrain remained perfectly immovable at (0, 11.25, 0) after 300+300 steps
        if (terrain_it != app.simulation->rigid_bodies.end() && terrain_it->second != nullptr) {
            btTransform terrain_trans;
            if (terrain_it->second->getMotionState()) {
                terrain_it->second->getMotionState()->getWorldTransform(terrain_trans);
            } else {
                terrain_trans = terrain_it->second->getWorldTransform();
            }
            ASSERT_NEAR(terrain_trans.getOrigin().y(), 11.25f, 1e-3f);
        }
    }

    // =========================================================================
    // Test 11: Heightmap Terrain Parity & Ball-Edge Zero-Penetration Invariant
    // =========================================================================
    {
        AssetManager mgr;
        auto terrain = std::make_unique<droidgfxsim::HeightmapTerrain>();
        const bool loaded = terrain->loadFromPNG("terrain_heightmap.png", &mgr, 121, 121, 0.75f, 0.75f, -1.5f, 24.0f);
        ASSERT_TRUE(loaded);

        PhysicsTestSimulation sim;
        sim.dynamics_world->setGravity(btVector3(0.0f, -9.81f, 0.0f));

        scenegraph::TransformNode terrain_node;
        terrain_node.name = "Arena_Terrain";
        btRigidBody* terrain_body = sim.addTerrainNode(&terrain_node, std::move(terrain));
        ASSERT_TRUE(terrain_body != nullptr);
        ASSERT_TRUE(sim.terrain != nullptr);

        // Dense coordinate grid across [-36, +36] covering flat meadow clearing, facing mountain slope,
        // twin curving ravines, side canyon ridges, and both u+v <= 1 and u+v > 1 quad diagonal triangles
        struct SampleCoord { float x; float z; };
        std::vector<SampleCoord> coords;
        for (int ix = -36; ix <= 36; ix += 6) {
            for (int iz = -36; iz <= 36; iz += 6) {
                coords.push_back({static_cast<float>(ix) + 0.18f, static_cast<float>(iz) + 0.15f});
                coords.push_back({static_cast<float>(ix) + 0.55f, static_cast<float>(iz) + 0.60f});
            }
        }
        const SampleCoord extra_coords[] = {
            {0.0f, 18.0f}, {0.0f, 0.0f}, {0.0f, -32.0f}, {35.0f, 0.0f}, {-35.0f, 0.0f},
            {0.0f, -18.0f}, {-6.5f, -16.0f}, {7.0f, -20.0f},
            {-7.5f, -15.0f}, {7.5f, -15.0f}, {16.35f, 4.25f}, {-18.65f, 6.75f}
        };
        for (const auto& c : extra_coords) {
            coords.push_back(c);
        }

        for (const auto& c : coords) {
            const float expected_h = sim.getTerrainHeightAt(c.x, c.z);
            btVector3 ray_from(c.x, 50.0f, c.z);
            btVector3 ray_to(c.x, -20.0f, c.z);
            btCollisionWorld::ClosestRayResultCallback ray_cb(ray_from, ray_to);
            sim.dynamics_world->rayTest(ray_from, ray_to, ray_cb);
            ASSERT_TRUE(ray_cb.hasHit());
            if (ray_cb.hasHit()) {
                ASSERT_NEAR(expected_h, ray_cb.m_hitPointWorld.y(), 2e-3f);
            }
        }

        // Facing hillside landmarks: meadow crate clearing, mountain slope, and side canyon ridges
        ASSERT_NEAR(sim.getTerrainHeightAt(0.0f, 18.0f), 0.25f, 1e-3f);
        ASSERT_TRUE(sim.getTerrainHeightAt(0.0f, -32.0f) > 14.0f);
        ASSERT_TRUE(sim.getTerrainHeightAt(0.0f, 0.0f) > 3.5f);
        ASSERT_TRUE(sim.getTerrainHeightAt(35.0f, 0.0f) > 7.0f);
        ASSERT_TRUE(sim.getTerrainHeightAt(-35.0f, 0.0f) > 7.0f);

        // Drop 3 spheres of radii 0.55f, 0.75f, 1.0f onto the facing hillside slopes slightly above surface
        struct DropSphereSpec {
            const char* name;
            float x;
            float z;
            float radius;
        };
        const DropSphereSpec drop_specs[3] = {
            {"TerrainBall_055", 0.0f, -18.0f, 0.55f},
            {"TerrainBall_075", -6.5f, -16.0f, 0.75f},
            {"TerrainBall_100", 7.0f, -20.0f, 1.0f}
        };
        scenegraph::TransformNode ball_nodes[3];
        float initial_y[3] = {0.0f, 0.0f, 0.0f};
        float initial_z[3] = {0.0f, 0.0f, 0.0f};
        for (int i = 0; i < 3; ++i) {
            const float h0 = sim.getTerrainHeightAt(drop_specs[i].x, drop_specs[i].z);
            initial_y[i] = h0 + drop_specs[i].radius + 0.5f;
            initial_z[i] = drop_specs[i].z;
            ball_nodes[i].name = drop_specs[i].name;
            ball_nodes[i].matrix = glm::translate(
                glm::mat4(1.0f),
                glm::vec3(drop_specs[i].x, initial_y[i], drop_specs[i].z)
            );
            sim.addPhysicsSphereNode(&ball_nodes[i], 2.0f, drop_specs[i].radius);
        }

        for (int step_idx = 0; step_idx < 180; ++step_idx) {
            sim.step();
            for (int i = 0; i < 3; ++i) {
                btRigidBody* body = sim.rigid_bodies[drop_specs[i].name];
                ASSERT_TRUE(body != nullptr);
                if (body != nullptr) {
                    btTransform trans;
                    if (body->getMotionState()) {
                        body->getMotionState()->getWorldTransform(trans);
                    } else {
                        trans = body->getWorldTransform();
                    }
                    const btVector3 pos = trans.getOrigin();
                    const float ground_h = sim.getTerrainHeightAt(
                        static_cast<float>(pos.x()), static_cast<float>(pos.z())
                    );
                    ASSERT_TRUE(static_cast<float>(pos.y()) >= ground_h + drop_specs[i].radius - 0.04f);
                }
            }
        }

        // Verify each sphere actively rolled downhill toward the camera (+Z) and descended in elevation
        for (int i = 0; i < 3; ++i) {
            btRigidBody* body = sim.rigid_bodies[drop_specs[i].name];
            ASSERT_TRUE(body != nullptr);
            if (body != nullptr) {
                btTransform trans;
                if (body->getMotionState()) {
                    body->getMotionState()->getWorldTransform(trans);
                } else {
                    trans = body->getWorldTransform();
                }
                const float final_y = static_cast<float>(trans.getOrigin().y());
                const float final_z = static_cast<float>(trans.getOrigin().z());
                ASSERT_TRUE(final_z > initial_z[i] + 2.5f);
                ASSERT_TRUE(final_y < initial_y[i] - 0.5f);
            }
        }

        // Visual / collision parity check on spawnDynamicDebris sphere archetype
        Application app;
        app.cascade_mode_active = false;
        std::srand(12345);
        bool found_sphere_debris = false;
        for (int attempt = 0; attempt < 36 && !found_sphere_debris; ++attempt) {
            app.spawnDynamicDebris(0.0f, 10.0f, 0.0f, 0.62f, 2.0f);
            if (!app.spawned_debris_nodes.empty()) {
                PhysicsNode* pn = app.spawned_debris_nodes.back();
                if (pn && pn->collision_shape &&
                    pn->collision_shape->getShapeType() == SPHERE_SHAPE_PROXYTYPE) {
                    found_sphere_debris = true;
                    btSphereShape* sphere_shape = static_cast<btSphereShape*>(pn->collision_shape);
                    ASSERT_NEAR(sphere_shape->getRadius(), 0.62f, 1e-4f);
                    ASSERT_TRUE(pn->transform_node != nullptr && !pn->transform_node->children.empty());
                    if (pn->transform_node && !pn->transform_node->children.empty()) {
                        scenegraph::GeometryNode* geom =
                            dynamic_cast<scenegraph::GeometryNode*>(pn->transform_node->children[0]);
                        ASSERT_TRUE(geom != nullptr && !geom->vertex_data.empty());
                        if (geom && !geom->vertex_data.empty()) {
                            float max_vert_radius = 0.0f;
                            for (const auto& v : geom->vertex_data) {
                                float r = std::sqrt(v.position[0] * v.position[0] +
                                                    v.position[1] * v.position[1] +
                                                    v.position[2] * v.position[2]);
                                if (r > max_vert_radius) {
                                    max_vert_radius = r;
                                }
                            }
                            ASSERT_NEAR(max_vert_radius, sphere_shape->getRadius(), 1e-3f);
                        }
                    }
                }
            }
        }
        ASSERT_TRUE(found_sphere_debris);
    }

    // =========================================================================
    // Test 12: Custom 3D Models & Compound Torus Simulation
    // =========================================================================
    {
        Application app;
        ASSERT_TRUE(app.simulation != nullptr);
        ASSERT_TRUE(app.simulation->dynamics_world != nullptr);

        const char* prop_names[5] = {
            "Prop_Crystal_00",
            "Prop_Boulder_00",
            "Prop_Rook_00",
            "Prop_Torus_00",
            "Prop_Glider_00"
        };

        for (const char* name : prop_names) {
            auto it = app.simulation->rigid_bodies.find(name);
            ASSERT_TRUE(it != app.simulation->rigid_bodies.end() && it->second != nullptr);
            if (it != app.simulation->rigid_bodies.end() && it->second != nullptr) {
                ASSERT_TRUE(!it->second->isStaticObject());
            }
        }

        // Verify Prop_Torus_00 uses an 8-sphere btCompoundShape
        auto torus_it = app.simulation->rigid_bodies.find("Prop_Torus_00");
        if (torus_it != app.simulation->rigid_bodies.end() && torus_it->second != nullptr) {
            btCollisionShape* torus_shape = torus_it->second->getCollisionShape();
            ASSERT_TRUE(torus_shape != nullptr);
            ASSERT_TRUE(torus_shape->getShapeType() == COMPOUND_SHAPE_PROXYTYPE);
            if (torus_shape && torus_shape->getShapeType() == COMPOUND_SHAPE_PROXYTYPE) {
                btCompoundShape* compound = static_cast<btCompoundShape*>(torus_shape);
                ASSERT_TRUE(compound->getNumChildShapes() == 8);
                for (int c = 0; c < compound->getNumChildShapes(); ++c) {
                    ASSERT_TRUE(compound->getChildShape(c) != nullptr);
                    ASSERT_TRUE(compound->getChildShape(c)->getShapeType() == SPHERE_SHAPE_PROXYTYPE);
                }
            }
        }

        // Verify Prop_Crystal_00 and Prop_Glider_00 use ConvexHull shapes
        auto crystal_it = app.simulation->rigid_bodies.find("Prop_Crystal_00");
        if (crystal_it != app.simulation->rigid_bodies.end() && crystal_it->second != nullptr) {
            ASSERT_TRUE(crystal_it->second->getCollisionShape() != nullptr);
            ASSERT_TRUE(crystal_it->second->getCollisionShape()->getShapeType() == CONVEX_HULL_SHAPE_PROXYTYPE);
        }
        auto glider_it = app.simulation->rigid_bodies.find("Prop_Glider_00");
        if (glider_it != app.simulation->rigid_bodies.end() && glider_it->second != nullptr) {
            ASSERT_TRUE(glider_it->second->getCollisionShape() != nullptr);
            ASSERT_TRUE(glider_it->second->getCollisionShape()->getShapeType() == CONVEX_HULL_SHAPE_PROXYTYPE);
        }

        int tunnel_events = 0;
        for (int frame = 0; frame < 120; ++frame) {
            app.step();
            tunnel_events += app.getFloorTunnelingCount();
        }
        ASSERT_TRUE(tunnel_events == 0);

        for (const char* name : prop_names) {
            auto it = app.simulation->rigid_bodies.find(name);
            if (it != app.simulation->rigid_bodies.end() && it->second != nullptr) {
                btTransform trans;
                if (it->second->getMotionState()) {
                    it->second->getMotionState()->getWorldTransform(trans);
                } else {
                    trans = it->second->getWorldTransform();
                }
                const btVector3 p = trans.getOrigin();
                const btQuaternion q = trans.getRotation();
                ASSERT_TRUE(std::isfinite(p.x()) && std::isfinite(p.y()) && std::isfinite(p.z()));
                ASSERT_TRUE(std::isfinite(q.x()) && std::isfinite(q.y()) &&
                            std::isfinite(q.z()) && std::isfinite(q.w()));
                const float floor_h = app.simulation->getTerrainHeightAt(
                    static_cast<float>(p.x()), static_cast<float>(p.z())
                );
                ASSERT_TRUE(static_cast<float>(p.y()) >= floor_h - 0.5f);
            }
        }
    }

    // =========================================================================
    // Test 13: Application::shootProjectile Regression Invariance (T66)
    // =========================================================================
    {
        Application app;
        ASSERT_TRUE(app.camera != nullptr);
        ASSERT_TRUE(app.simulation != nullptr);
        ASSERT_TRUE(app.simulation->terrain != nullptr);

        app.camera->position = glm::vec3(0.0f, 5.2f, 22.0f);
        app.camera->aim(0.0, 0.0);
        app.camera->update();

        btRigidBody* proj = app.shootProjectile(35.0f);
        ASSERT_TRUE(proj != nullptr);
        if (proj != nullptr) {
            btTransform trans;
            if (proj->getMotionState()) {
                proj->getMotionState()->getWorldTransform(trans);
            } else {
                trans = proj->getWorldTransform();
            }
            const btVector3 pos = trans.getOrigin();
            const float dx = static_cast<float>(pos.x()) - app.camera->position.x;
            const float dy = static_cast<float>(pos.y()) - app.camera->position.y;
            const float dz = static_cast<float>(pos.z()) - app.camera->position.z;
            const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
            ASSERT_TRUE(dist <= 3.5f);

            const float ground_h = app.simulation->getTerrainHeightAt(
                static_cast<float>(pos.x()), static_cast<float>(pos.z())
            );
            ASSERT_TRUE(static_cast<float>(pos.y()) >= ground_h);

            const btVector3 vel = proj->getLinearVelocity();
            ASSERT_TRUE(static_cast<float>(vel.length()) > 30.0f);
        }

        int tunnel_events = 0;
        for (int frame = 0; frame < 180; ++frame) {
            app.step();
            tunnel_events += app.getFloorTunnelingCount();
        }
        ASSERT_TRUE(tunnel_events == 0);
        ASSERT_TRUE(app.getFloorTunnelingCount() == 0);
    }

    // =========================================================================
    // Test 14: High-Throughput Cascade Spawn Rate & Dynamic Pool Stress Test
    // =========================================================================
    {
        Application app;
        ASSERT_TRUE(app.simulation != nullptr);
        ASSERT_TRUE(app.simulation->dynamics_world != nullptr);

        app.cascade_mode_active = true;
        app.cascade_spawn_rate = 60.0f;
        app.max_debris_pool = 120;

        int tunnel_events = 0;
        for (int frame = 0; frame < 150; ++frame) {
            app.update(1.0f / 60.0f);
            app.step();
            tunnel_events += app.getFloorTunnelingCount();
            ASSERT_TRUE(app.spawned_debris_nodes.size() <= 120);
        }
        ASSERT_TRUE(app.spawned_debris_nodes.size() >= 100);
        ASSERT_TRUE(app.spawned_debris_nodes.size() <= 120);
        ASSERT_TRUE(tunnel_events == 0);

        // Dynamically shrink pool cap and continue stepping to verify safe recycling
        app.max_debris_pool = 30;
        for (int frame = 0; frame < 45; ++frame) {
            app.update(1.0f / 60.0f);
            app.step();
            tunnel_events += app.getFloorTunnelingCount();
            ASSERT_TRUE(app.debris_recycle_index < app.spawned_debris_nodes.size());
        }
        ASSERT_TRUE(tunnel_events == 0);

        // Explicit summit wave burst under dynamic pool cap
        const size_t pool_before_wave = app.spawned_debris_nodes.size();
        app.spawnSummitWave(20);
        ASSERT_TRUE(app.spawned_debris_nodes.size() == pool_before_wave);
        ASSERT_TRUE(app.spawned_debris_nodes.size() <= 120);

        for (int frame = 0; frame < 60; ++frame) {
            app.step();
            tunnel_events += app.getFloorTunnelingCount();
        }
        ASSERT_TRUE(tunnel_events == 0);
        ASSERT_TRUE(app.getFloorTunnelingCount() == 0);
    }

    // =========================================================================
    // Test 15: Application Camera FOV & Resize Preservation
    // =========================================================================
    {
        Application app;
        ASSERT_TRUE(app.camera != nullptr);
        if (app.camera != nullptr) {
            app.setCameraFov(78.0f);
            ASSERT_TRUE(app.camera->fov_degrees == 78.0f);
            ASSERT_NEAR(app.camera->projection_matrix[1][1],
                        1.0f / std::tan(glm::radians(78.0f) * 0.5f), 1e-4f);

            app.resize(1600, 900);
            ASSERT_TRUE(app.camera->fov_degrees == 78.0f);
            ASSERT_NEAR(app.camera->projection_matrix[1][1],
                        1.0f / std::tan(glm::radians(78.0f) * 0.5f), 1e-4f);
            ASSERT_NEAR(app.camera->projection_matrix[0][0],
                        app.camera->projection_matrix[1][1] / (1600.0f / 900.0f), 1e-4f);
        }
    }

    // =========================================================================
    // Test 12: Physics Backend Selection, Primitive GPU Stepping, and CPU Fallback
    // =========================================================================
    {
        // CPU fallback remains functional for the supported dynamic primitives.
        {
            Simulation sim;
            ASSERT_TRUE(sim.getBackend() == PhysicsBackend::CPU);
            sim.setPhysicsBackend(false);
            ASSERT_TRUE(sim.getBackend() == PhysicsBackend::CPU);
            ASSERT_FALSE(sim.isGPUPhysicsActive());

            scenegraph::TransformNode sphere_node;
            sphere_node.name = "CpuSphere";
            sphere_node.matrix = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 10.0f, 0.0f));
            sim.addPhysicsSphereNode(&sphere_node, 1.0f, 0.5f);
            for (int step = 0; step < 60; ++step) sim.step();
            btTransform transform;
            sim.rigid_bodies["CpuSphere"]->getMotionState()->getWorldTransform(transform);
            ASSERT_TRUE(transform.getOrigin().y() < 10.0f);
        }
        {
            PhysicsTestSimulation sim;
            scenegraph::TransformNode box_node;
            box_node.name = "CpuBox";
            box_node.matrix = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 10.0f, 0.0f));
            sim.addPhysicsBoxNode(&box_node, 1.0f, 0.5f, 0.5f, 0.5f);
            for (int step = 0; step < 60; ++step) sim.step();
            btTransform transform;
            sim.rigid_bodies["CpuBox"]->getMotionState()->getWorldTransform(transform);
            ASSERT_TRUE(transform.getOrigin().y() < 10.0f);
        }
        {
            Simulation sim;
            scenegraph::TransformNode cylinder_node;
            cylinder_node.name = "CpuCylinder";
            cylinder_node.matrix = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 10.0f, 0.0f));
            sim.addPhysicsCylinderNode(&cylinder_node, 1.0f, 0.5f, 1.0f);
            for (int step = 0; step < 60; ++step) sim.step();
            btTransform transform;
            sim.rigid_bodies["CpuCylinder"]->getMotionState()->getWorldTransform(transform);
            ASSERT_TRUE(transform.getOrigin().y() < 10.0f);
        }
        {
            Simulation sim;
            btCapsuleShape* capsule_shape = new btCapsuleShape(0.5f, 0.5f);
            sim.collision_shapes.push_back(capsule_shape);
            btVector3 inertia(0.0f, 0.0f, 0.0f);
            capsule_shape->calculateLocalInertia(1.0f, inertia);
            btTransform start;
            start.setIdentity();
            start.setOrigin(btVector3(0.0f, 10.0f, 0.0f));
            btDefaultMotionState* motion_state = new btDefaultMotionState(start);
            btRigidBody::btRigidBodyConstructionInfo info(1.0f, motion_state, capsule_shape, inertia);
            btRigidBody* capsule_body = new btRigidBody(info);
            sim.dynamics_world->addRigidBody(capsule_body);
            for (int step = 0; step < 60; ++step) sim.step();
            btTransform transform;
            motion_state->getWorldTransform(transform);
            ASSERT_TRUE(transform.getOrigin().y() < 10.0f);
        }
        {
            PhysicsTestSimulation sim;
            sim.setPhysicsBackend(true);
            scenegraph::TransformNode first_node;
            first_node.name = "FallbackSphereA";
            first_node.matrix = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 10.0f, 0.0f));
            sim.addPhysicsSphereNode(&first_node, 1.0f, 0.5f);
            scenegraph::TransformNode second_node;
            second_node.name = "FallbackSphereB";
            second_node.matrix = glm::translate(glm::mat4(1.0f), glm::vec3(4.0f, 15.0f, 0.0f));
            sim.addPhysicsSphereNode(&second_node, 1.0f, 0.5f);
            ASSERT_FALSE(sim.isGPUPhysicsActive());

            for (int step = 0; step < 60; ++step) sim.step();
            btTransform first_transform;
            btTransform second_transform;
            sim.rigid_bodies["FallbackSphereA"]->getMotionState()->getWorldTransform(first_transform);
            sim.rigid_bodies["FallbackSphereB"]->getMotionState()->getWorldTransform(second_transform);
            ASSERT_TRUE(first_transform.getOrigin().y() < 10.0f);
            ASSERT_TRUE(second_transform.getOrigin().y() < 15.0f);
        }

        Simulation availability_sim;
        availability_sim.setPhysicsBackend(true);
        if (availability_sim.isGPUPhysicsAvailable()) {
            ASSERT_TRUE(availability_sim.getBackend() == PhysicsBackend::GPU);
            ASSERT_FALSE(availability_sim.isGPUPhysicsActive());

            {
                PhysicsTestSimulation sim;
                sim.setPhysicsBackend(true);
                scenegraph::TransformNode node;
                node.name = "GpuSphere";
                node.matrix = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 10.0f, 0.0f));
                sim.addPhysicsSphereNode(&node, 1.0f, 0.5f);
                ASSERT_TRUE(sim.isGPUPhysicsActive());
                for (int step = 0; step < 60; ++step) sim.step();
                btTransform transform;
                sim.rigid_bodies["GpuSphere"]->getMotionState()->getWorldTransform(transform);
                ASSERT_TRUE(transform.getOrigin().y() < 10.0f);
            }
            {
                auto simulateGravityAndMaterialSync = [&](bool use_gpu) {
                    PhysicsTestSimulation sim;
                    sim.setPhysicsBackend(use_gpu);
                    sim.dynamics_world->setGravity(
                            btVector3(0.0f, -10.0f, 0.0f));

                    scenegraph::TransformNode sphere_node;
                    sphere_node.name = "GpuSyncSphere";
                    sphere_node.matrix = glm::translate(glm::mat4(1.0f),
                            glm::vec3(0.0f, 10.0f, 0.0f));
                    sim.addPhysicsSphereNode(&sphere_node, 1.0f, 0.5f);
                    btRigidBody* sphere =
                            sim.rigid_bodies["GpuSyncSphere"];

                    sim.step();
                    if (use_gpu)
                        ASSERT_TRUE(sim.isGPUPhysicsActive());

                    sim.dynamics_world->setGravity(
                            btVector3(0.0f, -2.0f, 0.0f));
                    sphere->setRestitution(0.90f);
                    sphere->setFriction(0.05f);
                    sphere->setRollingFriction(0.0f);
                    sphere->setSpinningFriction(0.0f);
                    sphere->setDamping(0.0f, 0.0f);

                    ASSERT_NEAR(sim.dynamics_world->getGravity().y(),
                            -2.0f, 1e-4f);
                    ASSERT_NEAR(sphere->getRestitution(), 0.90f, 1e-4f);
                    ASSERT_NEAR(sphere->getFriction(), 0.05f, 1e-4f);
                    if (use_gpu)
                        ASSERT_TRUE(sim.isGPUPhysicsActive());

                    for (int step = 1; step < 61; ++step)
                        sim.step();
                    if (use_gpu)
                        ASSERT_TRUE(sim.isGPUPhysicsActive());

                    btTransform transform;
                    sphere->getMotionState()->getWorldTransform(transform);
                    return btVector3(transform.getOrigin().y(),
                            sphere->getLinearVelocity().y(),
                            sphere->getLinearVelocity().x());
                };

                const btVector3 cpu_sync_state =
                        simulateGravityAndMaterialSync(false);
                const btVector3 gpu_sync_state =
                        simulateGravityAndMaterialSync(true);
                ASSERT_NEAR(gpu_sync_state.x(), cpu_sync_state.x(), 2.0f);
                ASSERT_NEAR(gpu_sync_state.y(), cpu_sync_state.y(), 1.5f);
                ASSERT_NEAR(gpu_sync_state.z(), cpu_sync_state.z(), 1.5f);
            }
            {
                struct HighBodyResult {
                    btVector3 origin;
                    bool gpu_active;
                };
                auto simulateHighBodies = [&](bool use_gpu) {
                    PhysicsTestSimulation sim;
                    sim.setPhysicsBackend(use_gpu);
                    std::vector<scenegraph::TransformNode> nodes(64);
                    for (int i = 0; i < 64; ++i) {
                        scenegraph::TransformNode& node = nodes[i];
                        node.name = "GpuHighBody" + std::to_string(i);
                        const int column = i % 8;
                        const int row = i / 8;
                        node.matrix = glm::translate(glm::mat4(1.0f),
                                glm::vec3((column - 3.5f) * 1.1f,
                                        10.0f, (row - 3.5f) * 1.1f));
                        sim.addPhysicsSphereNode(&node, 1.0f, 0.5f);
                    }
                    for (int step = 0; step < 30; ++step)
                        sim.step();

                    btTransform transform;
                    sim.rigid_bodies["GpuHighBody0"]->getMotionState()
                            ->getWorldTransform(transform);
                    return HighBodyResult{transform.getOrigin(),
                            sim.isGPUPhysicsActive()};
                };

                const HighBodyResult cpu_result =
                        simulateHighBodies(false);
                const HighBodyResult gpu_result =
                        simulateHighBodies(true);
                ASSERT_TRUE(std::isfinite(
                        static_cast<float>(gpu_result.origin.x())));
                ASSERT_TRUE(std::isfinite(
                        static_cast<float>(gpu_result.origin.y())));
                ASSERT_TRUE(std::isfinite(
                        static_cast<float>(gpu_result.origin.z())));
                ASSERT_TRUE(gpu_result.origin.y() < 10.0f);

                if (gpu_result.gpu_active) {
                    ASSERT_NEAR(gpu_result.origin.y(),
                            cpu_result.origin.y(), 2.0f);
                } else {
                    ASSERT_NEAR(gpu_result.origin.y(),
                            cpu_result.origin.y(), 1e-3f);
                }
            }
            {
                PhysicsTestSimulation sim;
                ASSERT_TRUE(sim.getGpuBodyThreshold() ==
                        kGpuPhysicsConservativeBodyFallbackThreshold);
                sim.setGpuBodyThreshold(0);
                ASSERT_TRUE(sim.getGpuBodyThreshold() == 1);
                sim.setGpuBodyThreshold(64);
                ASSERT_TRUE(sim.getGpuBodyThreshold() == 64);

                sim.setPhysicsBackend(true);
                std::vector<scenegraph::TransformNode> nodes(64);
                for (int i = 0; i < 64; ++i) {
                    scenegraph::TransformNode& node = nodes[i];
                    node.name = "GpuThresholdBody" + std::to_string(i);
                    const int column = i % 8;
                    const int row = i / 8;
                    node.matrix = glm::translate(glm::mat4(1.0f),
                            glm::vec3((column - 3.5f) * 1.1f,
                                    10.0f, (row - 3.5f) * 1.1f));
                    sim.addPhysicsSphereNode(&node, 1.0f, 0.5f);
                }
                sim.step();
                ASSERT_FALSE(sim.isGPUPhysicsActive());

#ifdef DROIDGFXSIM_HAS_PATCHED_BULLET3_OPENCL
                sim.setGpuBodyThreshold(128);
                ASSERT_TRUE(sim.getGpuBodyThreshold() == 128);
                sim.step();
                ASSERT_TRUE(sim.isGPUPhysicsActive());
#endif
            }
            {
                PhysicsTestSimulation sim;
                sim.setPhysicsBackend(true);
                scenegraph::TransformNode terrain_node;
                terrain_node.name = "GpuTerrain";
                auto heightfield = std::make_unique<droidgfxsim::HeightmapTerrain>();
                heightfield->generateProcedural(61, 61, 0.75f, 0.75f, -1.5f, 24.0f);
                droidgfxsim::HeightmapTerrain* terrain_heightmap = heightfield.get();
                const float terrain_z = -18.0f;
                const float ground_height = heightfield->getHeightAt(0.0f, terrain_z);
                ASSERT_TRUE(ground_height > 1.0f);
                ASSERT_TRUE(sim.addTerrainNode(&terrain_node, std::move(heightfield)) != nullptr);

                scenegraph::TransformNode sphere_node;
                sphere_node.name = "GpuTerrainSphere";
                sphere_node.matrix = glm::translate(glm::mat4(1.0f),
                        glm::vec3(0.0f, ground_height + 10.0f, terrain_z));
                sim.addPhysicsSphereNode(&sphere_node, 1.0f, 0.5f);
                ASSERT_TRUE(sim.isGPUPhysicsActive());

                for (int step = 0; step < 240; ++step) sim.step();
                btTransform transform;
                sim.rigid_bodies["GpuTerrainSphere"]->getMotionState()->getWorldTransform(transform);
                const float final_ground_height = terrain_heightmap->getHeightAt(
                        static_cast<float>(transform.getOrigin().x()),
                        static_cast<float>(transform.getOrigin().z()));
                ASSERT_TRUE(transform.getOrigin().y() >=
                        final_ground_height + 0.5f - 0.05f);
            }
            {
                PhysicsTestSimulation sim;
                sim.setPhysicsBackend(true);
                scenegraph::TransformNode node;
                node.name = "GpuBox";
                node.matrix = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 10.0f, 0.0f));
                sim.addPhysicsBoxNode(&node, 1.0f, 0.5f, 0.5f, 0.5f);
                ASSERT_TRUE(sim.isGPUPhysicsActive());
                for (int step = 0; step < 60; ++step) sim.step();
                btTransform transform;
                sim.rigid_bodies["GpuBox"]->getMotionState()->getWorldTransform(transform);
                ASSERT_TRUE(transform.getOrigin().y() < 10.0f);
            }
            {
                Simulation sim;
                sim.setPhysicsBackend(true);
                scenegraph::TransformNode node;
                node.name = "GpuCylinder";
                node.matrix = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 10.0f, 0.0f));
                sim.addPhysicsCylinderNode(&node, 1.0f, 0.5f, 1.0f);
                ASSERT_TRUE(sim.isGPUPhysicsActive());
                for (int step = 0; step < 60; ++step) sim.step();
                btTransform transform;
                sim.rigid_bodies["GpuCylinder"]->getMotionState()->getWorldTransform(transform);
                ASSERT_TRUE(transform.getOrigin().y() < 10.0f);
            }
            {
                Simulation sim;
                sim.setPhysicsBackend(true);
                btCapsuleShape* capsule_shape = new btCapsuleShape(0.5f, 0.5f);
                sim.collision_shapes.push_back(capsule_shape);
                btVector3 inertia(0.0f, 0.0f, 0.0f);
                capsule_shape->calculateLocalInertia(1.0f, inertia);
                btTransform start;
                start.setIdentity();
                start.setOrigin(btVector3(0.0f, 10.0f, 0.0f));
                btDefaultMotionState* motion_state = new btDefaultMotionState(start);
                btRigidBody::btRigidBodyConstructionInfo info(1.0f, motion_state, capsule_shape, inertia);
                btRigidBody* capsule_body = new btRigidBody(info);
                sim.dynamics_world->addRigidBody(capsule_body);
                ASSERT_TRUE(sim.isGPUPhysicsActive());
                for (int step = 0; step < 60; ++step) sim.step();
                btTransform transform;
                motion_state->getWorldTransform(transform);
                ASSERT_TRUE(transform.getOrigin().y() < 10.0f);
            }
            {
                PhysicsTestSimulation sim;
                sim.setPhysicsBackend(true);
                scenegraph::TransformNode node;
                node.name = "GpuPrimitiveSupportParitySphere";
                node.matrix = glm::translate(glm::mat4(1.0f),
                        glm::vec3(0.0f, 10.0f, 0.0f));
                sim.addPhysicsSphereNode(&node, 1.0f, 0.5f);
                btRigidBody* sphere =
                        sim.rigid_bodies["GpuPrimitiveSupportParitySphere"];
                ASSERT_TRUE(sphere != nullptr);
                ASSERT_TRUE(sim.isGPUPhysicsActive());

                const int original_flags = sphere->getCollisionFlags();
                sphere->setCollisionFlags(original_flags |
                        btCollisionObject::CF_NO_CONTACT_RESPONSE);
                ASSERT_FALSE(sim.isGPUPhysicsActive());
                sim.step();
                ASSERT_FALSE(sim.isGPUPhysicsActive());
                sphere->setCollisionFlags(original_flags);
                ASSERT_TRUE(sim.isGPUPhysicsActive());

                sphere->setAngularFactor(btVector3(0.0f, 1.0f, 0.0f));
                ASSERT_FALSE(sim.isGPUPhysicsActive());
                sim.step();
                ASSERT_FALSE(sim.isGPUPhysicsActive());
                sphere->setAngularFactor(btVector3(1.0f, 1.0f, 1.0f));
                ASSERT_TRUE(sim.isGPUPhysicsActive());

                const btVector3 world_gravity =
                        sim.dynamics_world->getGravity();
                sphere->setGravity(btVector3(0.0f, -5.0f, 0.0f));
                ASSERT_FALSE(sim.isGPUPhysicsActive());
                sim.step();
                ASSERT_FALSE(sim.isGPUPhysicsActive());
                sphere->setGravity(world_gravity);
                ASSERT_TRUE(sim.isGPUPhysicsActive());

                sim.step();
                ASSERT_TRUE(sim.isGPUPhysicsActive());
                btTransform transform;
                sphere->getMotionState()->getWorldTransform(transform);
                ASSERT_TRUE(std::isfinite(
                        static_cast<float>(transform.getOrigin().y())));
                ASSERT_TRUE(transform.getOrigin().y() < 10.0f);
            }
#ifdef DROIDGFXSIM_HAS_PATCHED_BULLET3_OPENCL
            {
                PhysicsTestSimulation sim;
                sim.setPhysicsBackend(true);
                ASSERT_TRUE(sim.dynamics_world->getNumCollisionObjects() == 0);
                ASSERT_FALSE(sim.isGPUPhysicsActive());
                sim.step();
                ASSERT_FALSE(sim.isGPUPhysicsActive());

                scenegraph::TransformNode sphere_a_node;
                sphere_a_node.name = "EmptyCacheSphereA";
                sphere_a_node.matrix = glm::translate(glm::mat4(1.0f),
                        glm::vec3(0.0f, 4.0f, 0.0f));
                sim.addPhysicsSphereNode(&sphere_a_node, 1.0f, 0.5f);

                scenegraph::TransformNode sphere_b_node;
                sphere_b_node.name = "EmptyCacheSphereB";
                sphere_b_node.matrix = glm::translate(glm::mat4(1.0f),
                        glm::vec3(0.0f, 6.0f, 0.0f));
                sim.addPhysicsSphereNode(&sphere_b_node, 1.0f, 0.5f);

                sim.step();
                ASSERT_TRUE(sim.isGPUPhysicsActive());
                for (int step = 1; step < 60; ++step) sim.step();
                ASSERT_TRUE(sim.isGPUPhysicsActive());

                btTransform transform_a;
                btTransform transform_b;
                sim.rigid_bodies["EmptyCacheSphereA"]->getMotionState()
                        ->getWorldTransform(transform_a);
                sim.rigid_bodies["EmptyCacheSphereB"]->getMotionState()
                        ->getWorldTransform(transform_b);
                ASSERT_TRUE(transform_a.getOrigin().y() < 4.0f);
                ASSERT_TRUE(transform_b.getOrigin().y() < 6.0f);
                ASSERT_TRUE(transform_b.getOrigin().y() -
                        transform_a.getOrigin().y() >= 0.9f);
            }
            {
                PhysicsTestSimulation sim;
                sim.setPhysicsBackend(true);

                scenegraph::TransformNode floor_node;
                floor_node.name = "GpuWakeFloor";
                floor_node.matrix = glm::translate(glm::mat4(1.0f),
                        glm::vec3(0.0f, -0.5f, 0.0f));
                sim.addPhysicsBoxNode(&floor_node, 0.0f, 20.0f, 0.5f, 20.0f);

                scenegraph::TransformNode lower_node;
                lower_node.name = "GpuWakeBallA";
                lower_node.matrix = glm::translate(glm::mat4(1.0f),
                        glm::vec3(0.0f, 0.5f, 0.0f));
                sim.addPhysicsSphereNode(&lower_node, 1.0f, 0.5f);

                scenegraph::TransformNode upper_node;
                upper_node.name = "GpuWakeBallB";
                upper_node.matrix = glm::translate(glm::mat4(1.0f),
                        glm::vec3(0.25f, 2.5f, 0.0f));
                sim.addPhysicsSphereNode(&upper_node, 1.0f, 0.5f);

                btRigidBody* ball_a = sim.rigid_bodies["GpuWakeBallA"];
                btRigidBody* ball_b = sim.rigid_bodies["GpuWakeBallB"];
                ASSERT_TRUE(ball_a != nullptr);
                ASSERT_TRUE(ball_b != nullptr);

                ball_a->setActivationState(ISLAND_SLEEPING);
                ASSERT_FALSE(ball_a->isActive());

                sim.step();
                ASSERT_TRUE(sim.isGPUPhysicsActive());
                for (int step = 1; step < 60; ++step) sim.step();
                ASSERT_TRUE(sim.isGPUPhysicsActive());

                btTransform ball_a_transform;
                btTransform ball_b_transform;
                ball_a->getMotionState()->getWorldTransform(ball_a_transform);
                ball_b->getMotionState()->getWorldTransform(ball_b_transform);
                ASSERT_TRUE(ball_a->isActive());
                ASSERT_TRUE((ball_a_transform.getOrigin() -
                        btVector3(0.0f, 0.5f, 0.0f)).length() > 0.05f);
                ASSERT_TRUE(ball_a_transform.getOrigin().y() >= 0.45f);
                ASSERT_TRUE(ball_b_transform.getOrigin().y() < 2.5f);
            }
            {
                PhysicsTestSimulation sim;
                sim.setPhysicsBackend(true);
                scenegraph::TransformNode lower_node;
                lower_node.name = "GpuStackLower";
                lower_node.matrix = glm::translate(glm::mat4(1.0f),
                        glm::vec3(0.0f, 4.0f, 0.0f));
                sim.addPhysicsSphereNode(&lower_node, 1.0f, 0.5f);
                scenegraph::TransformNode upper_node;
                upper_node.name = "GpuStackUpper";
                upper_node.matrix = glm::translate(glm::mat4(1.0f),
                        glm::vec3(0.0f, 6.0f, 0.0f));
                sim.addPhysicsSphereNode(&upper_node, 1.0f, 0.5f);

                sim.step();
                ASSERT_TRUE(sim.isGPUPhysicsActive());
                for (int step = 0; step < 120; ++step) sim.step();
                btTransform lower_transform;
                btTransform upper_transform;
                sim.rigid_bodies["GpuStackLower"]->getMotionState()
                        ->getWorldTransform(lower_transform);
                sim.rigid_bodies["GpuStackUpper"]->getMotionState()
                        ->getWorldTransform(upper_transform);
                ASSERT_TRUE(lower_transform.getOrigin().y() < 4.0f);
                ASSERT_TRUE(upper_transform.getOrigin().y() < 6.0f);
                ASSERT_TRUE(upper_transform.getOrigin().y() -
                        lower_transform.getOrigin().y() >= 0.9f);

                scenegraph::TransformNode added_node;
                added_node.name = "GpuStackAdded";
                added_node.matrix = glm::translate(glm::mat4(1.0f),
                        glm::vec3(3.0f, 8.0f, 0.0f));
                sim.addPhysicsSphereNode(&added_node, 1.0f, 0.5f);
                ASSERT_FALSE(sim.isGPUPhysicsActive());
                sim.step();
                ASSERT_TRUE(sim.isGPUPhysicsActive());
            }
            {
                auto simulateSphereRoll = [&](bool use_gpu) {
                    PhysicsTestSimulation sim;
                    sim.setPhysicsBackend(use_gpu);
                    scenegraph::TransformNode floor_node;
                    floor_node.name = "SphereRollFloor";
                    floor_node.matrix = glm::translate(glm::mat4(1.0f),
                            glm::vec3(0.0f, -1.0f, 0.0f));
                    sim.addPhysicsBoxNode(&floor_node, 0.0f,
                            20.0f, 1.0f, 20.0f);

                    scenegraph::TransformNode sphere_node;
                    sphere_node.name = "RollingSphere";
                    sphere_node.matrix = glm::translate(glm::mat4(1.0f),
                            glm::vec3(-5.0f, 0.51f, 0.0f));
                    sim.addPhysicsSphereNode(&sphere_node, 1.0f, 0.5f);
                    btRigidBody* sphere = sim.rigid_bodies["RollingSphere"];
                    sphere->setRestitution(0.0f);
                    sphere->setFriction(0.55f);
                    sphere->setRollingFriction(0.0f);
                    sphere->setSpinningFriction(0.0f);
                    sphere->setDamping(0.0f, 0.0f);
                    sphere->setLinearVelocity(btVector3(4.0f, 0.0f, 0.0f));

                    sim.step();
                    if (use_gpu)
                        ASSERT_TRUE(sim.isGPUPhysicsActive());
                    for (int step = 1; step < 31; ++step)
                        sim.step();
                    return btVector3(sphere->getLinearVelocity().x(),
                            sphere->getAngularVelocity().z(), 0.0f);
                };
                const btVector3 cpu_roll_state =
                        simulateSphereRoll(false);
                const btVector3 gpu_roll_state =
                        simulateSphereRoll(true);
                const float cpu_roll_fraction =
                        0.5f * std::fabs(cpu_roll_state.y()) /
                                std::max(std::fabs(cpu_roll_state.x()), 0.01f);
                const float gpu_roll_fraction =
                        0.5f * std::fabs(gpu_roll_state.y()) /
                                std::max(std::fabs(gpu_roll_state.x()), 0.01f);
                ASSERT_TRUE(cpu_roll_fraction > 0.5f);
                ASSERT_TRUE(gpu_roll_fraction > cpu_roll_fraction * 0.8f);

                auto simulateTerrainSphereRoll = [&](bool use_gpu) {
                    PhysicsTestSimulation sim;
                    sim.setPhysicsBackend(use_gpu);
                    auto heightmap =
                            std::make_unique<droidgfxsim::HeightmapTerrain>();
                    heightmap->generateProcedural(
                            61, 61, 0.75f, 0.75f, -1.5f, 24.0f);
                    const float z = 10.0f;
                    const float terrain_height =
                            heightmap->getHeightAt(0.0f, z);
                    const float slope_z =
                            (heightmap->getHeightAt(0.0f, z + 0.1f) -
                                    heightmap->getHeightAt(0.0f, z - 0.1f)) /
                            0.2f;
                    scenegraph::TransformNode terrain_node;
                    terrain_node.name = "SphereRollTerrain";
                    ASSERT_TRUE(sim.addTerrainNode(&terrain_node,
                            std::move(heightmap)) != nullptr);

                    scenegraph::TransformNode sphere_node;
                    sphere_node.name = "TerrainRollingSphere";
                    sphere_node.matrix = glm::translate(glm::mat4(1.0f),
                            glm::vec3(0.0f,
                                    terrain_height + 0.5f * std::sqrt(
                                            1.0f + slope_z * slope_z) + 0.01f,
                                    z));
                    sim.addPhysicsSphereNode(&sphere_node, 1.0f, 0.5f);
                    btRigidBody* sphere =
                            sim.rigid_bodies["TerrainRollingSphere"];
                    sphere->setRestitution(0.0f);
                    sphere->setFriction(0.55f);
                    sphere->setRollingFriction(0.0f);
                    sphere->setSpinningFriction(0.0f);
                    sphere->setDamping(0.0f, 0.0f);
                    sphere->setLinearVelocity(
                            btVector3(0.0f, 3.0f * slope_z, 3.0f));

                    sim.step();
                    if (use_gpu)
                        ASSERT_TRUE(sim.isGPUPhysicsActive());
                    for (int step = 1; step < 31; ++step)
                        sim.step();
                    return btVector3(sphere->getLinearVelocity().z(),
                            sphere->getAngularVelocity().x(), 0.0f);
                };
                const btVector3 cpu_terrain_roll_state =
                        simulateTerrainSphereRoll(false);
                const btVector3 gpu_terrain_roll_state =
                        simulateTerrainSphereRoll(true);
                const float cpu_terrain_roll_fraction =
                        0.5f * std::fabs(cpu_terrain_roll_state.y()) /
                                std::max(std::fabs(
                                        cpu_terrain_roll_state.x()), 0.01f);
                const float gpu_terrain_roll_fraction =
                        0.5f * std::fabs(gpu_terrain_roll_state.y()) /
                                std::max(std::fabs(
                                        gpu_terrain_roll_state.x()), 0.01f);
                ASSERT_TRUE(cpu_terrain_roll_fraction > 0.3f);
                ASSERT_TRUE(gpu_terrain_roll_fraction >
                        cpu_terrain_roll_fraction * 0.5f);
            }
            {
                AssetManager asset_manager;
                WavefrontSceneGraphFactory factory;
                const bool rook_model_loaded = factory.addWavefront(
                        "models.obj", glm::mat4(1.0f), &asset_manager);
                ASSERT_TRUE(rook_model_loaded);
                if (rook_model_loaded) {
                    scenegraph::Node* model_root = factory.build();
                    ASSERT_TRUE(model_root != nullptr);
                    if (model_root) {
                        scenegraph::TransformNode* lower_rook =
                                scenegraph::find_transform_node(
                                        "Prop_Rook_00", model_root);
                        scenegraph::TransformNode* upper_rook =
                                scenegraph::find_transform_node(
                                        "Prop_Rook_01", model_root);
                        ASSERT_TRUE(lower_rook != nullptr);
                        ASSERT_TRUE(upper_rook != nullptr);
                        if (lower_rook && upper_rook) {
                            auto simulateRookStack = [&](bool use_gpu) {
                                PhysicsTestSimulation sim;
                                sim.setPhysicsBackend(use_gpu);
                                scenegraph::TransformNode floor_node;
                                floor_node.name = "RookStackFloor";
                                floor_node.matrix = glm::translate(
                                        glm::mat4(1.0f),
                                        glm::vec3(0.0f, -0.5f, 0.0f));
                                sim.addPhysicsBoxNode(&floor_node, 0.0f,
                                        20.0f, 1.0f, 20.0f);

                                lower_rook->matrix = glm::translate(
                                        glm::mat4(1.0f),
                                        glm::vec3(0.0f, 2.0f, 0.0f));
                                upper_rook->matrix = glm::translate(
                                        glm::mat4(1.0f),
                                        glm::vec3(0.0f, 4.0f, 0.0f));
                                sim.addPhysicsConvexHullNode(lower_rook, 3.0f);
                                sim.addPhysicsConvexHullNode(upper_rook, 3.0f);
                                sim.step();
                                if (use_gpu)
                                    ASSERT_TRUE(sim.isGPUPhysicsActive());

                                for (int step = 1; step < 180; ++step)
                                    sim.step();
                                btTransform lower_transform;
                                btTransform upper_transform;
                                sim.rigid_bodies["Prop_Rook_00"]
                                        ->getMotionState()->getWorldTransform(
                                                lower_transform);
                                sim.rigid_bodies["Prop_Rook_01"]
                                        ->getMotionState()->getWorldTransform(
                                                upper_transform);
                                btVector3 lower_min, lower_max;
                                btVector3 upper_min, upper_max;
                                sim.rigid_bodies["Prop_Rook_00"]
                                        ->getCollisionShape()->getAabb(
                                                lower_transform, lower_min,
                                                lower_max);
                                sim.rigid_bodies["Prop_Rook_01"]
                                        ->getCollisionShape()->getAabb(
                                                upper_transform, upper_min,
                                                upper_max);
                                return static_cast<float>(
                                        upper_min.y() - lower_max.y());
                            };
                            const float cpu_rook_gap =
                                    simulateRookStack(false);
                            const float gpu_rook_gap =
                                    simulateRookStack(true);
                            ASSERT_TRUE(std::fabs(gpu_rook_gap -
                                    cpu_rook_gap) <= 0.1f);

                            auto simulateRookImpact = [&](bool use_gpu) {
                                PhysicsTestSimulation sim;
                                sim.setPhysicsBackend(use_gpu);
                                lower_rook->matrix = glm::translate(
                                        glm::mat4(1.0f),
                                        glm::vec3(-2.5f, 0.0f, 0.0f));
                                upper_rook->matrix = glm::mat4(1.0f);
                                sim.addPhysicsConvexHullNode(lower_rook, 3.0f);
                                sim.addPhysicsConvexHullNode(upper_rook, 0.0f);
                                btRigidBody* moving_rook =
                                        sim.rigid_bodies["Prop_Rook_00"];
                                moving_rook->setLinearVelocity(
                                        btVector3(300.0f, 0.0f, 0.0f));
                                sim.step();
                                if (use_gpu)
                                    ASSERT_TRUE(sim.isGPUPhysicsActive());
                                btTransform transform;
                                moving_rook->getMotionState()
                                        ->getWorldTransform(transform);
                                return static_cast<float>(
                                        transform.getOrigin().x());
                            };
                            const float cpu_rook_impact_x =
                                    simulateRookImpact(false);
                            const float gpu_rook_impact_x =
                                    simulateRookImpact(true);
                            ASSERT_TRUE(cpu_rook_impact_x < 0.0f);
                            ASSERT_TRUE(gpu_rook_impact_x < 0.0f);
                            ASSERT_NEAR(gpu_rook_impact_x,
                                    cpu_rook_impact_x, 0.5f);

                            auto simulateRookRoll = [&](bool use_gpu) {
                                PhysicsTestSimulation sim;
                                sim.setPhysicsBackend(use_gpu);
                                scenegraph::TransformNode floor_node;
                                floor_node.name = "RookRollFloor";
                                floor_node.matrix = glm::translate(
                                        glm::mat4(1.0f),
                                        glm::vec3(0.0f, -1.0f, 0.0f));
                                sim.addPhysicsBoxNode(&floor_node, 0.0f,
                                        20.0f, 1.0f, 20.0f);

                                lower_rook->matrix = glm::translate(
                                        glm::mat4(1.0f),
                                        glm::vec3(-5.0f, 1.0f, 0.0f));
                                sim.addPhysicsConvexHullNode(lower_rook, 3.0f);
                                btRigidBody* rolling_rook =
                                        sim.rigid_bodies["Prop_Rook_00"];
                                btTransform transform;
                                transform.setIdentity();
                                transform.setRotation(btQuaternion(
                                        btVector3(0.0f, 0.0f, 1.0f),
                                        SIMD_HALF_PI));
                                btVector3 local_min, local_max;
                                rolling_rook->getCollisionShape()->getAabb(
                                        transform, local_min, local_max);
                                transform.setOrigin(btVector3(-5.0f,
                                        -local_min.y() + 0.02f, 0.0f));
                                rolling_rook->setWorldTransform(transform);
                                rolling_rook->getMotionState()
                                        ->setWorldTransform(transform);
                                sim.dynamics_world->updateSingleAabb(
                                        rolling_rook);
                                rolling_rook->setLinearVelocity(
                                        btVector3(0.0f, 0.0f, 4.0f));

                                sim.step();
                                if (use_gpu)
                                    ASSERT_TRUE(sim.isGPUPhysicsActive());
                                for (int step = 1; step < 31; ++step)
                                    sim.step();
                                return static_cast<float>(std::fabs(
                                        rolling_rook->getAngularVelocity().x()));
                            };
                            const float cpu_rook_roll_speed =
                                    simulateRookRoll(false);
                            const float gpu_rook_roll_speed =
                                    simulateRookRoll(true);
                            ASSERT_TRUE(cpu_rook_roll_speed > 0.1f);
                            ASSERT_TRUE(gpu_rook_roll_speed >
                                    cpu_rook_roll_speed * 0.5f);

                            auto simulateRookTerrainRoll = [&](bool use_gpu) {
                                PhysicsTestSimulation sim;
                                sim.setPhysicsBackend(use_gpu);
                                auto heightmap =
                                        std::make_unique<droidgfxsim::HeightmapTerrain>();
                                heightmap->generateProcedural(
                                        61, 61, 0.75f, 0.75f, -1.5f, 24.0f);
                                const float z = 10.0f;
                                const float terrain_height =
                                        heightmap->getHeightAt(0.0f, z);
                                const float slope_z =
                                        (heightmap->getHeightAt(0.0f, z + 0.1f) -
                                                heightmap->getHeightAt(
                                                        0.0f, z - 0.1f)) /
                                        0.2f;
                                scenegraph::TransformNode terrain_node;
                                terrain_node.name = "RookRollTerrain";
                                ASSERT_TRUE(sim.addTerrainNode(&terrain_node,
                                        std::move(heightmap)) != nullptr);

                                lower_rook->matrix = glm::mat4(1.0f);
                                sim.addPhysicsConvexHullNode(lower_rook, 3.0f);
                                btRigidBody* rolling_rook =
                                        sim.rigid_bodies["Prop_Rook_00"];
                                rolling_rook->setRestitution(0.0f);
                                rolling_rook->setFriction(0.55f);
                                rolling_rook->setRollingFriction(0.0f);
                                rolling_rook->setSpinningFriction(0.0f);
                                rolling_rook->setDamping(0.0f, 0.0f);
                                btTransform transform;
                                transform.setIdentity();
                                transform.setRotation(btQuaternion(
                                        btVector3(0.0f, 0.0f, 1.0f),
                                        SIMD_HALF_PI));
                                btVector3 local_min, local_max;
                                rolling_rook->getCollisionShape()->getAabb(
                                        transform, local_min, local_max);
                                transform.setOrigin(btVector3(0.0f,
                                        terrain_height - local_min.y() + 0.02f,
                                        z));
                                rolling_rook->setWorldTransform(transform);
                                rolling_rook->getMotionState()
                                        ->setWorldTransform(transform);
                                sim.dynamics_world->updateSingleAabb(
                                        rolling_rook);
                                rolling_rook->setLinearVelocity(
                                        btVector3(0.0f, 3.0f * slope_z, 3.0f));

                                sim.step();
                                if (use_gpu)
                                    ASSERT_TRUE(sim.isGPUPhysicsActive());
                                for (int step = 1; step < 31; ++step)
                                    sim.step();
                                return btVector3(
                                        rolling_rook->getLinearVelocity().z(),
                                        rolling_rook->getAngularVelocity().x(),
                                        0.0f);
                            };
                            const btVector3 cpu_rook_terrain_roll =
                                    simulateRookTerrainRoll(false);
                            const btVector3 gpu_rook_terrain_roll =
                                    simulateRookTerrainRoll(true);
                            const float cpu_rook_terrain_roll_fraction =
                                    0.5f * std::fabs(cpu_rook_terrain_roll.y()) /
                                            std::max(std::fabs(
                                                    cpu_rook_terrain_roll.x()),
                                                    0.01f);
                            const float gpu_rook_terrain_roll_fraction =
                                    0.5f * std::fabs(gpu_rook_terrain_roll.y()) /
                                            std::max(std::fabs(
                                                    gpu_rook_terrain_roll.x()),
                                                    0.01f);
                            ASSERT_TRUE(cpu_rook_terrain_roll_fraction > 0.3f);
                            ASSERT_TRUE(gpu_rook_terrain_roll_fraction >
                                    cpu_rook_terrain_roll_fraction * 0.5f);
                        }
                        scenegraph::destroy(model_root);
                    }
                }
            }
            {
                auto runParityCase = [](bool use_gpu) -> std::pair<float, float> {
                    PhysicsTestSimulation sim;
                    sim.setPhysicsBackend(use_gpu);
                    sim.setGpuBodyThreshold(256);

                    scenegraph::TransformNode terrain_node;
                    terrain_node.name = "ParityTerrain";
                    auto hf = std::make_unique<droidgfxsim::HeightmapTerrain>();
                    hf->generateProcedural(61, 61, 0.75f, 0.75f, -1.5f, 6.0f);
                    sim.addTerrainNode(&terrain_node, std::move(hf));

                    scenegraph::TransformNode drop_node;
                    drop_node.name = "ParityDrop";
                    drop_node.matrix = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 20.0f, 0.0f));
                    sim.addPhysicsSphereNode(&drop_node, 1.0f, 0.5f);

                    scenegraph::TransformNode roll_node;
                    roll_node.name = "ParityRoll";
                    roll_node.matrix = glm::translate(glm::mat4(1.0f), glm::vec3(0.0f, 10.0f, -8.0f));
                    sim.addPhysicsSphereNode(&roll_node, 1.0f, 0.5f);

                    for (int step = 0; step < 60; ++step) {
                        sim.step();
                    }
                    btTransform drop_t, roll_t;
                    sim.rigid_bodies["ParityDrop"]->getMotionState()->getWorldTransform(drop_t);
                    sim.rigid_bodies["ParityRoll"]->getMotionState()->getWorldTransform(roll_t);
                    return {static_cast<float>(drop_t.getOrigin().y()),
                            static_cast<float>(roll_t.getOrigin().z())};
                };
                const auto [cpu_drop_y, cpu_roll_z] = runParityCase(false);
                const auto [gpu_drop_y, gpu_roll_z] = runParityCase(true);
                std::cout << "    [PARITY] CPU drop_y=" << cpu_drop_y << " roll_z=" << cpu_roll_z
                          << " | GPU drop_y=" << gpu_drop_y << " roll_z=" << gpu_roll_z << std::endl;
                ASSERT_TRUE(std::abs(cpu_drop_y - gpu_drop_y) < 0.75f);

                auto measureHillsideApp = [](bool use_gpu) -> std::pair<float, float> {
                    std::srand(42);
                    Application app;
                    app.cascade_mode_active = false;
                    app.simulation->setPhysicsBackend(use_gpu);
                    app.simulation->setGpuBodyThreshold(256);
                    app.spawnSummitWave(10);
                    const int before = static_cast<int>(app.spawned_debris_nodes.size());
                    for (int s = 0; s < 120; ++s) {
                        app.step();
                    }
                    float total_speed = 0.0f;
                    float total_z = 0.0f;
                    int count = 0;
                    for (int i = 0; i < before; ++i) {
                        btRigidBody* b = app.spawned_debris_nodes[i]->body;
                        if (!b) continue;
                        btTransform t;
                        if (b->getMotionState()) b->getMotionState()->getWorldTransform(t);
                        else t = b->getWorldTransform();
                        total_speed += static_cast<float>(b->getLinearVelocity().length());
                        total_z += static_cast<float>(t.getOrigin().z());
                        count++;
                    }
                    return {count ? total_speed / count : 0.0f,
                            count ? total_z / count : 0.0f};
                };
                const auto [cpu_spd, cpu_z] = measureHillsideApp(false);
                const auto [gpu_spd, gpu_z] = measureHillsideApp(true);
                std::cout << "    [HILLSIDE_PARITY] CPU avg_speed=" << cpu_spd << " avg_z=" << cpu_z
                          << " | GPU avg_speed=" << gpu_spd << " avg_z=" << gpu_z << std::endl;
                ASSERT_TRUE(cpu_spd > 0.2f);
                ASSERT_TRUE(gpu_spd > 0.2f);
                ASSERT_TRUE(gpu_spd < cpu_spd * 1.75f);
            }
#else
            std::cout << "Patched Bullet3 OpenCL runtime not present (upstream Bullet 3.25 compatibility mode); verifying multi-body CPU fallback.\n";
            {
                PhysicsTestSimulation sim;
                sim.setPhysicsBackend(true);
                ASSERT_TRUE(sim.getBackend() == PhysicsBackend::GPU);

                scenegraph::TransformNode floor_node;
                floor_node.name = "FallbackStackFloor";
                floor_node.matrix = glm::translate(glm::mat4(1.0f),
                        glm::vec3(0.0f, -0.5f, 0.0f));
                sim.addPhysicsBoxNode(&floor_node, 0.0f, 20.0f, 0.5f, 20.0f);

                scenegraph::TransformNode lower_node;
                lower_node.name = "FallbackStackLower";
                lower_node.matrix = glm::translate(glm::mat4(1.0f),
                        glm::vec3(0.0f, 1.5f, 0.0f));
                sim.addPhysicsSphereNode(&lower_node, 1.0f, 0.5f);

                scenegraph::TransformNode upper_node;
                upper_node.name = "FallbackStackUpper";
                upper_node.matrix = glm::translate(glm::mat4(1.0f),
                        glm::vec3(0.0f, 3.0f, 0.0f));
                sim.addPhysicsSphereNode(&upper_node, 1.0f, 0.5f);

                sim.step();
                ASSERT_FALSE(sim.isGPUPhysicsActive());
                for (int step = 1; step < 120; ++step) sim.step();
                ASSERT_FALSE(sim.isGPUPhysicsActive());

                btTransform lower_transform;
                btTransform upper_transform;
                sim.rigid_bodies["FallbackStackLower"]->getMotionState()
                        ->getWorldTransform(lower_transform);
                sim.rigid_bodies["FallbackStackUpper"]->getMotionState()
                        ->getWorldTransform(upper_transform);
                ASSERT_TRUE(std::isfinite(static_cast<float>(
                        lower_transform.getOrigin().y())));
                ASSERT_TRUE(std::isfinite(static_cast<float>(
                        upper_transform.getOrigin().y())));
                ASSERT_TRUE(lower_transform.getOrigin().y() < 1.5f);
                ASSERT_TRUE(upper_transform.getOrigin().y() < 3.0f);
                ASSERT_TRUE(lower_transform.getOrigin().y() >= 0.45f);
                ASSERT_TRUE(upper_transform.getOrigin().y() -
                        lower_transform.getOrigin().y() >= 0.9f);
            }
#endif
        } else {
            ASSERT_TRUE(availability_sim.getBackend() == PhysicsBackend::CPU);
            ASSERT_FALSE(availability_sim.isGPUPhysicsActive());
        }
    }

    return failures;
}
