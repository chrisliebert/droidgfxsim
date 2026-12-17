// Copyright (C) 2017-2026 Chris Liebert

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <memory>
#include <new>
#include "simulation.h"

#ifdef DROIDGFXSIM_HAS_BULLET3_OPENCL
#include "Bullet3OpenCL/Initialize/b3OpenCLUtils.h"
#include "Bullet3Collision/BroadPhaseCollision/b3DynamicBvhBroadphase.h"
#include "Bullet3Collision/NarrowPhaseCollision/b3Config.h"
#include "Bullet3Collision/NarrowPhaseCollision/shared/b3Collidable.h"
#include "Bullet3Collision/NarrowPhaseCollision/shared/b3RigidBodyData.h"
#include "Bullet3Common/b3Vector3.h"
#include "Bullet3OpenCL/BroadphaseCollision/b3GpuSapBroadphase.h"
#include "Bullet3OpenCL/RigidBody/b3GpuNarrowPhase.h"
#include "Bullet3OpenCL/RigidBody/b3GpuRigidBodyPipeline.h"

#include <unordered_map>

namespace {

btVector3 sampleTerrainNormal(const droidgfxsim::HeightmapTerrain* heightmap,
		float x, float z) {
	if (!heightmap) {
		return btVector3(btScalar(0), btScalar(1), btScalar(0));
	}
	const btScalar sample_x = btMax(
			btScalar(0.01), btScalar(std::fabs(heightmap->getScaleX())));
	const btScalar sample_z = btMax(
			btScalar(0.01), btScalar(std::fabs(heightmap->getScaleZ())));
	const float dx = static_cast<float>(sample_x);
	const float dz = static_cast<float>(sample_z);
	const btScalar slope_x = btScalar(
			heightmap->getHeightAt(x + dx, z) -
			heightmap->getHeightAt(x - dx, z)) / (btScalar(2) * sample_x);
	const btScalar slope_z = btScalar(
			heightmap->getHeightAt(x, z + dz) -
			heightmap->getHeightAt(x, z - dz)) / (btScalar(2) * sample_z);
	return btVector3(-slope_x, btScalar(1), -slope_z).normalized();
}

btVector3 findShapeSupportWorld(const btCollisionShape* shape,
		const btTransform& world_trans, const btVector3& dir_ws,
		const btVector3& fallback_ws) {
	if (!shape) {
		return fallback_ws;
	}
	if (shape->isConvex()) {
		btVector3 local_dir = world_trans.getBasis().transpose() * dir_ws;
		if (local_dir.length2() <= SIMD_EPSILON * SIMD_EPSILON) {
			local_dir = btVector3(btScalar(0), btScalar(-1), btScalar(0));
		}
		return world_trans(
				static_cast<const btConvexShape*>(shape)
						->localGetSupportingVertex(local_dir));
	}
	if (shape->getShapeType() == COMPOUND_SHAPE_PROXYTYPE) {
		const btCompoundShape* compound =
				static_cast<const btCompoundShape*>(shape);
		const int child_count = compound->getNumChildShapes();
		if (child_count <= 0) {
			return fallback_ws;
		}
		btVector3 best_point = fallback_ws;
		btScalar best_proj = -BT_LARGE_FLOAT;
		for (int c = 0; c < child_count; ++c) {
			const btCollisionShape* child_shape = compound->getChildShape(c);
			if (!child_shape) continue;
			const btTransform child_trans =
					world_trans * compound->getChildTransform(c);
			const btVector3 candidate = findShapeSupportWorld(
					child_shape, child_trans, dir_ws, fallback_ws);
			const btScalar proj = candidate.dot(dir_ws);
			if (proj > best_proj) {
				best_proj = proj;
				best_point = candidate;
			}
		}
		return best_point;
	}
	return fallback_ws;
}

}  // namespace

struct GpuPrimitiveBody {
	cl_float4 position;
	cl_float4 velocity;
	cl_float4 rotation;
	cl_float4 dimensions;
	cl_int shape_type;
	cl_float inv_mass;
	cl_float restitution;
	cl_float linear_damping;
};

struct GpuPhysicsBackend {
	cl_context context;
	cl_device_id device;
	cl_command_queue queue;
	cl_mem input_buffer;
	cl_mem output_buffer;
	cl_kernel step_kernel;
	std::vector<GpuPrimitiveBody> host_bodies;
	b3GpuNarrowPhase* bullet_narrow_phase;
	b3GpuSapBroadphase* bullet_broadphase;
	b3DynamicBvhBroadphase* bullet_dbvt;
	b3GpuRigidBodyPipeline* bullet_pipeline;
	std::vector<btRigidBody*> bullet_bodies;
	std::vector<const btCollisionShape*> bullet_body_shapes;
	std::vector<int> bullet_body_indices;
	const droidgfxsim::HeightmapTerrain* bullet_heightmap;
	std::vector<const btCollisionObject*> failed_world_objects;
	std::vector<const btCollisionShape*> failed_world_shapes;
	std::vector<bool> failed_world_has_forces;
	std::vector<bool> failed_world_unsupported;
	const droidgfxsim::HeightmapTerrain* failed_heightmap;
	btVector3 failed_world_gravity;
	int failed_constraint_count;
	int failed_body_threshold;
	int bullet_body_capacity;
	bool failure_cached;
	const char* bullet_fallback_reason;
	b3AlignedObjectArray<b3Vector3> terrain_vertices;
	b3AlignedObjectArray<int> terrain_indices;
	std::unordered_map<const btCollisionShape*, int> bullet_shape_indices;

	GpuPhysicsBackend()
		: context(nullptr),
		  device(nullptr),
		  queue(nullptr),
		  input_buffer(nullptr),
		  output_buffer(nullptr),
		  step_kernel(nullptr),
		  bullet_narrow_phase(nullptr),
		  bullet_broadphase(nullptr),
		  bullet_dbvt(nullptr),
		  bullet_pipeline(nullptr),
		  bullet_heightmap(nullptr),
		  failed_heightmap(nullptr),
		  failed_world_gravity(0, 0, 0),
		  failed_constraint_count(0),
		  failed_body_threshold(kGpuPhysicsConservativeBodyFallbackThreshold),
		  bullet_body_capacity(0),
		  failure_cached(false),
		  bullet_fallback_reason(nullptr) {}

	~GpuPhysicsBackend() {
		destroyBulletPipeline();
		if (step_kernel) clReleaseKernel(step_kernel);
		if (input_buffer) clReleaseMemObject(input_buffer);
		if (output_buffer) clReleaseMemObject(output_buffer);
		if (queue) {
			clReleaseCommandQueue(queue);
		}
		if (context) {
			clReleaseContext(context);
		}
	}

	bool initialize() {
#ifdef B3_USE_CLEW
#ifdef _WIN32
		const int loader_status = clewInit("OpenCL.dll");
#elif defined(__APPLE__)
		const int loader_status = clewInit("/System/Library/Frameworks/OpenCL.framework/Versions/Current/OpenCL");
#else
		int loader_status = clewInit("libOpenCL.so.1");
		if (loader_status != CLEW_SUCCESS) loader_status = clewInit("libOpenCL.so");
#endif
		if (loader_status != CLEW_SUCCESS || !clGetPlatformIDs ||
				!clGetDeviceIDs || !clCreateContext) return false;
#endif
		cl_int error = CL_SUCCESS;
		cl_uint platform_count = 0;
		if (clGetPlatformIDs(0, nullptr, &platform_count) != CL_SUCCESS ||
				platform_count == 0) return false;
		std::vector<cl_platform_id> platforms(platform_count);
		if (clGetPlatformIDs(platform_count, platforms.data(), nullptr) != CL_SUCCESS)
			return false;
		for (cl_platform_id platform : platforms) {
			context = b3OpenCLUtils_createContextFromPlatform(
					platform, CL_DEVICE_TYPE_GPU, &error, nullptr, nullptr, -1, -1);
			if (context) break;
		}
		if (!context || error != CL_SUCCESS ||
				b3OpenCLUtils::getNumDevices(context) < 1) {
			return false;
		}

		device = b3OpenCLUtils::getDevice(context, 0);
		if (!device) {
			return false;
		}
		queue = clCreateCommandQueue(context, device, 0, &error);
		if (!queue || error != CL_SUCCESS) {
			return false;
		}

		static const char* kernel_source =
			"typedef struct { float4 position; float4 velocity; float4 rotation; float4 dimensions; int shapeType; float invMass; float restitution; float linearDamping; } GpuPrimitiveBody;\n"
			"__kernel void stepPrimitive(__global const GpuPrimitiveBody* input, __global GpuPrimitiveBody* output, float dt, float4 gravity, float groundY) {\n"
			" GpuPrimitiveBody b = input[0];\n"
			" b.velocity.xyz += gravity.xyz * dt; b.velocity.xyz *= pow(1.0f - b.linearDamping, dt); b.position.xyz += b.velocity.xyz * dt;\n"
			" float x = b.rotation.x, y = b.rotation.y, z = b.rotation.z, w = b.rotation.w;\n"
			" float axisY = 1.0f - 2.0f * (x * x + z * z); float extent;\n"
			" if (b.shapeType == 0) extent = b.dimensions.x;\n"
			" else if (b.shapeType == 1) { float axisX = 2.0f * (x * y + w * z); float axisZ = 2.0f * (y * z - w * x); extent = fabs(axisX) * b.dimensions.x + fabs(axisY) * b.dimensions.y + fabs(axisZ) * b.dimensions.z; }\n"
			" else { float vertical = clamp(fabs(axisY), 0.0f, 1.0f); float radial = sqrt(fmax(0.0f, 1.0f - vertical * vertical));\n"
			"  if (b.shapeType == 2) extent = b.dimensions.y * vertical + b.dimensions.x * radial + b.dimensions.z;\n"
			"  else extent = b.dimensions.x + b.dimensions.y * vertical;\n"
			" }\n"
			" if (b.position.y - extent < groundY) { b.position.y = groundY + extent; if (b.velocity.y < 0.0f) b.velocity.y = -b.velocity.y * b.restitution; }\n"
			" output[0] = b;\n"
			"}\n";

		input_buffer = clCreateBuffer(context, CL_MEM_READ_ONLY,
				sizeof(GpuPrimitiveBody), nullptr, &error);
		if (!input_buffer || error != CL_SUCCESS) return false;
		output_buffer = clCreateBuffer(context, CL_MEM_WRITE_ONLY,
				sizeof(GpuPrimitiveBody), nullptr, &error);
		if (!output_buffer || error != CL_SUCCESS) return false;
#ifdef DROIDGFXSIM_HAS_PATCHED_BULLET3_OPENCL
		const char* primitive_cache_name = "droidgfxsim_primitive.cl";
#else
		const char* primitive_cache_name = nullptr;
#endif
		cl_program program = b3OpenCLUtils::compileCLProgramFromString(
				context, device, kernel_source, &error, "",
				primitive_cache_name);
		if (!program || error != CL_SUCCESS) return false;
		step_kernel = b3OpenCLUtils::compileCLKernelFromString(
				context, device, kernel_source, "stepPrimitive", &error, program);
		clReleaseProgram(program);
		return step_kernel && error == CL_SUCCESS;
	}

	void destroyBulletPipeline() {
		delete bullet_pipeline;
		bullet_pipeline = nullptr;
		delete bullet_dbvt;
		bullet_dbvt = nullptr;
		delete bullet_broadphase;
		bullet_broadphase = nullptr;
		delete bullet_narrow_phase;
		bullet_narrow_phase = nullptr;
		bullet_bodies.clear();
		bullet_body_shapes.clear();
		bullet_body_indices.clear();
		bullet_heightmap = nullptr;
		bullet_body_capacity = 0;
		bullet_shape_indices.clear();
		terrain_vertices.clear();
		terrain_indices.clear();
	}

	void clearBulletFailure() {
		failed_world_objects.clear();
		failed_world_shapes.clear();
		failed_world_has_forces.clear();
		failed_world_unsupported.clear();
		failed_heightmap = nullptr;
		failed_world_gravity.setValue(0, 0, 0);
		failed_constraint_count = 0;
		failed_body_threshold = kGpuPhysicsConservativeBodyFallbackThreshold;
		failure_cached = false;
		bullet_fallback_reason = nullptr;
	}

	bool failedWorldMatches(btDiscreteDynamicsWorld* world,
			const droidgfxsim::HeightmapTerrain* heightmap,
			int body_threshold) const {
		if (!failure_cached || !world || failed_heightmap != heightmap ||
				failed_body_threshold != body_threshold ||
				failed_world_gravity != world->getGravity() ||
				failed_constraint_count != world->getNumConstraints() ||
				static_cast<int>(failed_world_objects.size()) !=
						world->getNumCollisionObjects()) return false;
		const btVector3& world_gravity = world->getGravity();
		for (int i = 0; i < static_cast<int>(failed_world_objects.size()); ++i) {
			btCollisionObject* object = world->getCollisionObjectArray()[i];
			const btRigidBody* body = btRigidBody::upcast(object);
			const bool has_forces = body &&
					(body->getTotalForce().length2() != 0.f ||
							body->getTotalTorque().length2() != 0.f);
			const bool unsupported =
					unsupportedBulletBodyReason(body, world_gravity) != nullptr;
			if (failed_world_objects[i] != object ||
					failed_world_shapes[i] != object->getCollisionShape() ||
					failed_world_has_forces[i] != has_forces ||
					failed_world_unsupported[i] != unsupported) return false;
		}
		return true;
	}

	const char* unsupportedBulletBodyReason(const btRigidBody* body,
			const btVector3& world_gravity) const {
		if (!body || !body->getCollisionShape())
			return "world contains a non-rigid or shapeless collision object";
		if (body->isKinematicObject())
			return "kinematic bodies are not supported";
		if ((body->getCollisionFlags() &
				btCollisionObject::CF_NO_CONTACT_RESPONSE) != 0)
			return "no-contact-response bodies are not supported";
		if (body->getInvMass() > 0.f) {
			if ((body->getLinearFactor() - btVector3(1, 1, 1)).length2() > 1e-8f ||
					(body->getAngularFactor() - btVector3(1, 1, 1)).length2() > 1e-8f)
				return "dynamic body axis factors are not supported";
			if ((body->getGravity() - world_gravity).length2() > 1e-8f)
				return "per-body gravity is not supported";
			if (body->getTotalForce().length2() != 0.f ||
					body->getTotalTorque().length2() != 0.f)
				return "pending body forces require a CPU step";
		}
		return nullptr;
	}

	bool registerBulletBody(btDiscreteDynamicsWorld* world,
			const droidgfxsim::HeightmapTerrain* heightmap, int world_index,
			const char*& failure_reason) {
		btRigidBody* body = btRigidBody::upcast(
				world->getCollisionObjectArray()[world_index]);
		failure_reason = unsupportedBulletBodyReason(body, world->getGravity());
		if (failure_reason) return false;

		const int shape_index = registerBulletShape(body->getCollisionShape(),
				heightmap);
		if (shape_index < 0) {
			failure_reason = "collision shape is unsupported by Bullet GPU";
			return false;
		}
		const btTransform& transform = body->getWorldTransform();
		const btVector3& origin = transform.getOrigin();
		const btQuaternion& rotation = transform.getRotation();
		float position[4] = {origin.x(), origin.y(), origin.z(), 0.f};
		float orientation[4] = {rotation.x(), rotation.y(),
				rotation.z(), rotation.w()};
		const float mass = body->getInvMass() > 0.f
				? 1.f / body->getInvMass() : 0.f;
		const int body_index = bullet_pipeline->registerPhysicsInstance(mass,
				position, orientation, shape_index, world_index, false);
		if (body_index < 0) {
			failure_reason = "Bullet GPU pipeline could not register a rigid body";
			return false;
		}
		b3RigidBodyData& gpu_body = const_cast<b3RigidBodyData&>(
				bullet_narrow_phase->getBodiesCpu()[body_index]);
		gpu_body.m_frictionCoeff = body->getFriction();
		gpu_body.m_restituitionCoeff = body->getRestitution();
		const btVector3& linear = body->getLinearVelocity();
		const btVector3& angular = body->getAngularVelocity();
		float linear_velocity[4] = {linear.x(), linear.y(), linear.z(), 0.f};
		float angular_velocity[4] = {angular.x(), angular.y(), angular.z(), 0.f};
		bullet_narrow_phase->setObjectVelocityCpu(linear_velocity,
				angular_velocity, body_index);
		bullet_bodies.push_back(body);
		bullet_body_shapes.push_back(body->getCollisionShape());
		bullet_body_indices.push_back(body_index);
		return true;
	}

	void cacheBulletFailure(btDiscreteDynamicsWorld* world,
			const droidgfxsim::HeightmapTerrain* heightmap,
			const char* reason, bool is_transient = false,
			int body_threshold = kGpuPhysicsConservativeBodyFallbackThreshold) {
		clearBulletFailure();
		bullet_fallback_reason = reason ? reason : "unsupported world";
		if (world && !is_transient) {
			failure_cached = true;
			failed_heightmap = heightmap;
			failed_world_gravity = world->getGravity();
			failed_constraint_count = world->getNumConstraints();
			failed_body_threshold = body_threshold;
			const int count = world->getNumCollisionObjects();
			if (count > 0) {
				const size_t reserve_count = static_cast<size_t>(count);
				failed_world_objects.reserve(reserve_count);
				failed_world_shapes.reserve(reserve_count);
				failed_world_has_forces.reserve(reserve_count);
				failed_world_unsupported.reserve(reserve_count);
			}
			for (int i = 0; i < count; ++i) {
				btCollisionObject* object = world->getCollisionObjectArray()[i];
				const btRigidBody* body = btRigidBody::upcast(object);
				failed_world_objects.push_back(object);
				failed_world_shapes.push_back(object->getCollisionShape());
				failed_world_has_forces.push_back(body &&
						(body->getTotalForce().length2() != 0.f ||
								body->getTotalTorque().length2() != 0.f));
				failed_world_unsupported.push_back(
						unsupportedBulletBodyReason(body, failed_world_gravity) !=
						nullptr);
			}
		}
		LOGI("Bullet GPU physics falling back to CPU: %s",
				bullet_fallback_reason);
	}

	int registerConvexPoints(const std::vector<float>& points,
			const btVector3& scaling) {
		if (points.size() < 9 || points.size() % 3 != 0) return -1;
		const float shape_scaling[4] = {
			static_cast<float>(scaling.x()),
			static_cast<float>(scaling.y()),
			static_cast<float>(scaling.z()), 1.f};
		return bullet_narrow_phase->registerConvexHullShape(points.data(),
				3 * sizeof(float), static_cast<int>(points.size() / 3),
				shape_scaling);
	}

	int registerBulletShape(const btCollisionShape* shape,
			const droidgfxsim::HeightmapTerrain* heightmap) {
		auto found = bullet_shape_indices.find(shape);
		if (found != bullet_shape_indices.end()) return found->second;
		if (!shape) return -1;

		int collidable = -1;
		switch (shape->getShapeType()) {
			case SPHERE_SHAPE_PROXYTYPE:
				collidable = bullet_narrow_phase->registerSphereShape(
						static_cast<const btSphereShape*>(shape)->getRadius());
				break;
			case BOX_SHAPE_PROXYTYPE: {
				const btVector3 half =
						static_cast<const btBoxShape*>(shape)->getHalfExtentsWithMargin();
				std::vector<float> points;
				points.reserve(24);
				for (int x = -1; x <= 1; x += 2)
					for (int y = -1; y <= 1; y += 2)
						for (int z = -1; z <= 1; z += 2) {
							points.push_back(x * static_cast<float>(half.x()));
							points.push_back(y * static_cast<float>(half.y()));
							points.push_back(z * static_cast<float>(half.z()));
						}
				collidable = registerConvexPoints(points, btVector3(1, 1, 1));
				break;
			}
			case CYLINDER_SHAPE_PROXYTYPE: {
				const btCylinderShape* cylinder =
						static_cast<const btCylinderShape*>(shape);
				const btVector3 half = cylinder->getHalfExtentsWithMargin();
				const int axis = cylinder->getUpAxis();
				std::vector<float> points;
				const int u = (axis + 1) % 3;
				const int v = (axis + 2) % 3;
				for (int cap = -1; cap <= 1; cap += 2)
					for (int i = 0; i < 24; ++i) {
						const float angle = 6.28318530718f * i / 24.f;
						float p[3] = {0.f, 0.f, 0.f};
						p[axis] = cap * static_cast<float>(half[axis]);
						p[u] = std::cos(angle) * static_cast<float>(half[u]);
						p[v] = std::sin(angle) * static_cast<float>(half[v]);
						points.insert(points.end(), p, p + 3);
					}
				collidable = registerConvexPoints(points, btVector3(1, 1, 1));
				break;
			}
			case CAPSULE_SHAPE_PROXYTYPE: {
				const btCapsuleShape* capsule =
						static_cast<const btCapsuleShape*>(shape);
				const int axis = capsule->getUpAxis();
				const int u = (axis + 1) % 3;
				const int v = (axis + 2) % 3;
				const float radius = static_cast<float>(capsule->getRadius());
				const float half_height =
						static_cast<float>(capsule->getHalfHeight());
				std::vector<float> points;
				for (int cap = -1; cap <= 1; cap += 2)
					for (int ring = 0; ring <= 4; ++ring)
						for (int i = 0; i < 16; ++i) {
							const float angle = 6.28318530718f * i / 16.f;
							const float phi = 1.57079632679f * ring / 4.f;
							float p[3] = {0.f, 0.f, 0.f};
							p[axis] = cap * (half_height + radius * std::sin(phi));
							p[u] = radius * std::cos(phi) * std::cos(angle);
							p[v] = radius * std::cos(phi) * std::sin(angle);
							points.insert(points.end(), p, p + 3);
						}
				collidable = registerConvexPoints(points, btVector3(1, 1, 1));
				break;
			}
			case CONVEX_HULL_SHAPE_PROXYTYPE: {
				const btConvexHullShape* hull =
						static_cast<const btConvexHullShape*>(shape);
				std::vector<float> points;
				points.reserve(static_cast<size_t>(hull->getNumPoints()) * 3);
				const btVector3* vertices = hull->getUnscaledPoints();
				for (int i = 0; i < hull->getNumPoints(); ++i) {
					points.push_back(static_cast<float>(vertices[i].x()));
					points.push_back(static_cast<float>(vertices[i].y()));
					points.push_back(static_cast<float>(vertices[i].z()));
				}
				collidable = registerConvexPoints(points, hull->getLocalScaling());
				break;
			}
			case COMPOUND_SHAPE_PROXYTYPE: {
				const btCompoundShape* compound =
						static_cast<const btCompoundShape*>(shape);
				b3AlignedObjectArray<b3GpuChildShape> children;
				for (int i = 0; i < compound->getNumChildShapes(); ++i) {
					const btTransform& transform = compound->getChildTransform(i);
					int child_index = registerBulletShape(
							compound->getChildShape(i), heightmap);
					if (child_index < 0) return -1;
					b3GpuChildShape child = {};
					child.m_shapeIndex = child_index;
					const btVector3& origin = transform.getOrigin();
					const btQuaternion& rotation = transform.getRotation();
					child.m_childPosition.setValue(origin.x(), origin.y(),
							origin.z());
					child.m_childOrientation.setValue(rotation.x(), rotation.y(),
							rotation.z(), rotation.w());
					children.push_back(child);
				}
				collidable = bullet_narrow_phase->registerCompoundShape(&children);
				break;
			}
			case TERRAIN_SHAPE_PROXYTYPE: {
				if (!heightmap) return -1;
				const int width = heightmap->getWidth();
				const int length = heightmap->getLength();
				const int stride = (width > 65 && length > 65 &&
						(width - 1) % 2 == 0 && (length - 1) % 2 == 0) ? 2 : 1;
				const int sampled_w = (width - 1) / stride + 1;
				const int sampled_l = (length - 1) / stride + 1;
				const float origin_y = 0.5f * (heightmap->getMinHeight() +
						heightmap->getMaxHeight());
				const float half_width = 0.5f * (width - 1);
				const float half_length = 0.5f * (length - 1);
				terrain_vertices.reserve(sampled_w * sampled_l);
				for (int sz = 0; sz < sampled_l; ++sz) {
					const int z = sz * stride;
					for (int sx = 0; sx < sampled_w; ++sx) {
						const int x = sx * stride;
						terrain_vertices.push_back(b3MakeVector3(
								(-half_width + x) * heightmap->getScaleX(),
								heightmap->getGridHeight(x, z) - origin_y,
								(-half_length + z) * heightmap->getScaleZ()));
					}
				}
				terrain_indices.reserve((sampled_w - 1) * (sampled_l - 1) * 6);
				for (int sz = 0; sz < sampled_l - 1; ++sz)
					for (int sx = 0; sx < sampled_w - 1; ++sx) {
						const int i00 = sz * sampled_w + sx;
						const int i10 = i00 + 1;
						const int i01 = i00 + sampled_w;
						const int i11 = i01 + 1;
						terrain_indices.push_back(i00);
						terrain_indices.push_back(i01);
						terrain_indices.push_back(i10);
						terrain_indices.push_back(i10);
						terrain_indices.push_back(i01);
						terrain_indices.push_back(i11);
					}
				const float terrain_scaling[3] = {1.f, 1.f, 1.f};
				collidable = bullet_narrow_phase->registerConcaveMesh(
						&terrain_vertices, &terrain_indices, terrain_scaling);
				break;
			}
			default:
				return -1;
		}
		if (collidable >= 0) bullet_shape_indices.insert({shape, collidable});
		return collidable;
	}

	bool matchesBulletWorldPrefix(btDiscreteDynamicsWorld* world,
			const droidgfxsim::HeightmapTerrain* heightmap) const {
		if (!bullet_pipeline || !world || world->getNumConstraints() != 0 ||
				world->getNumCollisionObjects() <
						static_cast<int>(bullet_bodies.size()) ||
				world->getNumCollisionObjects() > bullet_body_capacity ||
				bullet_heightmap != heightmap) return false;
		for (int i = 0; i < world->getNumCollisionObjects(); ++i) {
			btRigidBody* body = btRigidBody::upcast(
					world->getCollisionObjectArray()[i]);
			if (unsupportedBulletBodyReason(body, world->getGravity()))
				return false;
			if (i < static_cast<int>(bullet_bodies.size()) &&
					(bullet_bodies[i] != body ||
							bullet_body_shapes[i] != body->getCollisionShape()))
				return false;
		}
		return true;
	}

	bool matchesBulletWorld(btDiscreteDynamicsWorld* world,
			const droidgfxsim::HeightmapTerrain* heightmap) const {
		return matchesBulletWorldPrefix(world, heightmap) &&
				world->getNumCollisionObjects() ==
						static_cast<int>(bullet_bodies.size());
	}

	bool prepareBulletPipeline(btDiscreteDynamicsWorld* world,
			const droidgfxsim::HeightmapTerrain* heightmap,
			int body_threshold) {
		if (world && world->getNumCollisionObjects() >= body_threshold) {
			static const char* threshold_reason =
					"world reached configurable GPU body fallback threshold";
			if (bullet_fallback_reason == threshold_reason &&
					failedWorldMatches(world, heightmap, body_threshold)) {
				destroyBulletPipeline();
				return false;
			}
			cacheBulletFailure(world, heightmap, threshold_reason, false, body_threshold);
			destroyBulletPipeline();
			return false;
		}
		if (bullet_pipeline) {
			if (matchesBulletWorld(world, heightmap)) return true;
			if (matchesBulletWorldPrefix(world, heightmap)) {
				const int old_body_count = static_cast<int>(bullet_bodies.size());
				const int body_count = world->getNumCollisionObjects();
				for (int i = old_body_count; i < body_count; ++i) {
					const char* failure_reason = nullptr;
					if (!registerBulletBody(world, heightmap, i,
								failure_reason)) {
						cacheBulletFailure(world, heightmap, failure_reason, false, body_threshold);
						destroyBulletPipeline();
						return false;
					}
				}
				bullet_pipeline->writeAllInstancesToGpu();
				bullet_narrow_phase->writeAllBodiesToGpu();
				bullet_broadphase->writeAabbsToGpu();
				return true;
			}
			destroyBulletPipeline();
			clearBulletFailure();
		}
		if (failedWorldMatches(world, heightmap, body_threshold)) return false;
		clearBulletFailure();
		if (!world || world->getNumCollisionObjects() < 1) {
			cacheBulletFailure(world, heightmap, "world has no collision objects");
			return false;
		}
		if (world->getNumConstraints() != 0) {
			cacheBulletFailure(world, heightmap,
					"Bullet GPU pipeline does not support constraints");
			return false;
		}
#ifndef DROIDGFXSIM_HAS_PATCHED_BULLET3_OPENCL
		destroyBulletPipeline();
		cacheBulletFailure(world, heightmap,
				"Multi-body Bullet GPU pipeline requires patched Bullet3 OpenCL (upstream 3.25 uses primitive GPU/CPU fallback)");
		return false;
#else
		const int body_count = world->getNumCollisionObjects();
		b3Config config;
		config.m_maxConvexBodies = std::max(1024, body_count + 256);
		config.m_maxConvexShapes = std::max(2048, config.m_maxConvexBodies * 2);
		config.m_maxFacesPerShape = 64;
		config.m_maxBroadphasePairs = std::max(16384,
				config.m_maxConvexBodies * 64);
		config.m_maxContactCapacity = config.m_maxBroadphasePairs;
		config.m_compoundPairCapacity = std::max(131072,
				config.m_maxConvexBodies * 128);
		config.m_maxCompoundChildShapes = 8192;
		bullet_body_capacity = config.m_maxConvexBodies;

		bullet_narrow_phase = new b3GpuNarrowPhase(context, device, queue, config);
		bullet_broadphase = new b3GpuSapBroadphase(context, device, queue);
		bullet_dbvt = new b3DynamicBvhBroadphase(config.m_maxConvexBodies);
		bullet_pipeline = new b3GpuRigidBodyPipeline(context, device, queue,
				bullet_narrow_phase, bullet_broadphase, bullet_dbvt, config);
		const btVector3& gravity = world->getGravity();
		const float gravity_values[4] = {gravity.x(), gravity.y(), gravity.z(), 0.f};
		bullet_pipeline->setGravity(gravity_values);

		for (int i = 0; i < body_count; ++i) {
			const char* failure_reason = nullptr;
			if (!registerBulletBody(world, heightmap, i, failure_reason)) {
				cacheBulletFailure(world, heightmap, failure_reason);
				destroyBulletPipeline();
				return false;
			}
		}
		bullet_pipeline->writeAllInstancesToGpu();
		bullet_narrow_phase->writeAllBodiesToGpu();
		bullet_broadphase->writeAabbsToGpu();
		bullet_heightmap = heightmap;
		return true;
#endif
	}

	bool stepBulletPipeline(btDiscreteDynamicsWorld* world,
			const droidgfxsim::HeightmapTerrain* heightmap, float dt,
			int body_threshold) {
		if (!prepareBulletPipeline(world, heightmap, body_threshold)) return false;
		const int max_ccd_substeps = 64;
		int substep_count = 1;
		const btScalar gravity_magnitude = world->getGravity().length();
		for (btRigidBody* body : bullet_bodies) {
			if (body->getInvMass() <= 0.f) continue;
			const btScalar ccd_threshold = body->getCcdMotionThreshold();
			if (ccd_threshold <= 0.f) continue;
			const btScalar predicted_motion =
					(body->getLinearVelocity().length() +
							gravity_magnitude * dt) * dt;
			if (predicted_motion <= ccd_threshold * btScalar(4.0)) continue;
			if (predicted_motion > ccd_threshold * max_ccd_substeps) {
				cacheBulletFailure(world, heightmap,
						"CCD motion exceeds the GPU substep limit", true);
				return false;
			}
			substep_count = std::max(substep_count,
					static_cast<int>(std::ceil(static_cast<double>(
							predicted_motion / ccd_threshold))));
		}
		for (size_t i = 0; i < bullet_bodies.size(); ++i) {
			btRigidBody* body = bullet_bodies[i];
			const btTransform& transform = body->getWorldTransform();
			const btVector3& origin = transform.getOrigin();
			const btQuaternion& rotation = transform.getRotation();
			float position[4] = {origin.x(), origin.y(), origin.z(), 0.f};
			float orientation[4] = {rotation.x(), rotation.y(),
					rotation.z(), rotation.w()};
			const btVector3 linear = body->getLinearVelocity() *
					std::pow(1.f - body->getLinearDamping(), dt);
			const btVector3 angular = body->getAngularVelocity() *
					std::pow(1.f - body->getAngularDamping(), dt);
			float linear_velocity[4] = {linear.x(), linear.y(), linear.z(), 0.f};
			float angular_velocity[4] = {angular.x(), angular.y(), angular.z(), 0.f};
			const int index = bullet_body_indices[i];
			b3RigidBodyData& gpu_body = const_cast<b3RigidBodyData&>(
					bullet_narrow_phase->getBodiesCpu()[index]);
			gpu_body.m_frictionCoeff = body->getFriction();
			gpu_body.m_restituitionCoeff = body->getRestitution();
			bullet_narrow_phase->setObjectTransformCpu(
					position, orientation, index);
			bullet_narrow_phase->setObjectVelocityCpu(linear_velocity,
					angular_velocity, index);
		}
		const btVector3& gravity = world->getGravity();
		const float gravity_values[4] = {
				gravity.x(), gravity.y(), gravity.z(), 0.f};
		bullet_pipeline->setGravity(gravity_values);
#ifdef DROIDGFXSIM_HAS_PATCHED_BULLET3_OPENCL
		bullet_narrow_phase->writeBodyStateToGpu(false);
#else
		bullet_narrow_phase->writeAllBodiesToGpu();
#endif
		substep_count = std::min(substep_count, 2);
		const float substep_dt = dt / substep_count;
		for (int step = 0; step < substep_count; ++step) {
			bullet_pipeline->stepSimulation(substep_dt);
		}
#ifdef DROIDGFXSIM_HAS_PATCHED_BULLET3_OPENCL
		if (!bullet_narrow_phase->readbackAllBodiesToCpu()) {
			cacheBulletFailure(world, heightmap,
					"OpenCL failed while stepping the Bullet GPU pipeline", true);
			return false;
		}
#else
		bullet_narrow_phase->readbackAllBodiesToCpu();
#endif
		const b3RigidBodyData* bodies = bullet_narrow_phase->getBodiesCpu();
		btScalar terrain_friction = btScalar(0.55);
		btScalar terrain_restitution = btScalar(0.20);
		for (int i = 0; i < world->getNumCollisionObjects(); ++i) {
			btRigidBody* terrain_body = btRigidBody::upcast(
					world->getCollisionObjectArray()[i]);
			if (terrain_body && terrain_body->getCollisionShape() &&
					terrain_body->getCollisionShape()->getShapeType() ==
							TERRAIN_SHAPE_PROXYTYPE) {
				terrain_friction = terrain_body->getFriction();
				terrain_restitution = terrain_body->getRestitution();
				break;
			}
		}
		for (size_t i = 0; i < bullet_bodies.size(); ++i) {
			const int index = bullet_body_indices[i];
			const b3RigidBodyData& gpu_body = bodies[index];
			btTransform transform;
			transform.setOrigin(btVector3(gpu_body.m_pos.x, gpu_body.m_pos.y,
					gpu_body.m_pos.z));
			transform.setRotation(btQuaternion(gpu_body.m_quat.x,
					gpu_body.m_quat.y, gpu_body.m_quat.z, gpu_body.m_quat.w));
			btRigidBody* body = bullet_bodies[i];
			btVector3 linear_velocity(gpu_body.m_linVel.x,
					gpu_body.m_linVel.y, gpu_body.m_linVel.z);
			btVector3 angular_velocity(gpu_body.m_angVel.x,
					gpu_body.m_angVel.y, gpu_body.m_angVel.z);
			if (heightmap && body->getInvMass() > 0.f &&
					!(body->getCollisionFlags() &
							btCollisionObject::CF_NO_CONTACT_RESPONSE)) {
				btCollisionShape* collision_shape = body->getCollisionShape();
				if (collision_shape->getShapeType() == SPHERE_SHAPE_PROXYTYPE &&
						transform.getOrigin().y() -
								static_cast<btSphereShape*>(collision_shape)
										->getRadius() <
								heightmap->getMaxHeight()) {
					const btScalar radius =
							static_cast<btSphereShape*>(collision_shape)->getRadius();
					const btVector3 center = transform.getOrigin();
					btVector3 normal = sampleTerrainNormal(
							heightmap,
							static_cast<float>(center.x()),
							static_cast<float>(center.z()));
					const btVector3 contact_ws = center - normal * radius;
					const float ground_y = heightmap->getHeightAt(
							static_cast<float>(contact_ws.x()),
							static_cast<float>(contact_ws.z()));
					const float center_ground_y = heightmap->getHeightAt(
							static_cast<float>(center.x()),
							static_cast<float>(center.z()));
					const btScalar slope_penetration =
							(btScalar(ground_y) - contact_ws.y()) * normal.y();
					const btScalar center_penetration =
							(btScalar(center_ground_y) - (center.y() - radius)) *
							normal.y();
					const btScalar penetration = btMax(
							slope_penetration, center_penetration);
					if (penetration > btScalar(0)) {
						normal = sampleTerrainNormal(
								heightmap,
								static_cast<float>(contact_ws.x()),
								static_cast<float>(contact_ws.z()));
						transform.getOrigin() += normal * penetration;

						const btVector3 contact_offset = -normal * radius;
						const btScalar inverse_mass = body->getInvMass();
						const btScalar inverse_inertia =
								body->getInvInertiaDiagLocal().x();
						const btScalar normal_velocity =
								linear_velocity.dot(normal);
						const btScalar normal_mass =
								inverse_mass + inverse_inertia *
										(contact_offset.cross(normal)).length2();
						btScalar normal_impulse = btScalar(0);
						if (normal_velocity < btScalar(0) &&
								normal_mass > SIMD_EPSILON) {
							normal_impulse = -(btScalar(1) +
									body->getRestitution() *
									terrain_restitution) * normal_velocity /
									normal_mass;
							linear_velocity += normal * (normal_impulse *
									inverse_mass);
						}

						const btVector3 contact_velocity = linear_velocity +
								angular_velocity.cross(contact_offset);
						const btVector3 tangent_velocity = contact_velocity -
								normal * contact_velocity.dot(normal);
						const btScalar tangent_speed = tangent_velocity.length();
						if (tangent_speed > SIMD_EPSILON) {
							const btVector3 tangent_direction =
									tangent_velocity / tangent_speed;
							const btScalar tangent_mass = inverse_mass +
									inverse_inertia *
											(contact_offset.cross(
													tangent_direction).length2());
							if (tangent_mass > SIMD_EPSILON) {
								// The GPU readback already includes gravity support;
								// estimate its impulse to bound corrective friction.
								const btScalar support_impulse = btMax(btScalar(0),
										-world->getGravity().dot(normal) *
												(btScalar(dt) / normal_mass));
								const btScalar friction = btMax(btScalar(0),
										btMin(btScalar(10), body->getFriction() *
												terrain_friction));
								const btScalar impulse_magnitude = btMin(
										tangent_speed / tangent_mass,
										friction * btMax(normal_impulse,
												support_impulse));
								const btVector3 friction_impulse =
										-tangent_direction * impulse_magnitude;
								linear_velocity += friction_impulse * inverse_mass;
								angular_velocity += contact_offset.cross(
										friction_impulse) * inverse_inertia;
							}
						}
						const btScalar rolling_friction = std::clamp(
								body->getRollingFriction(), btScalar(0),
								btScalar(0.95));
						if (rolling_friction > btScalar(0)) {
							angular_velocity *=
									(btScalar(1) - rolling_friction);
						}
					}
				} else if (collision_shape->getShapeType() !=
						SPHERE_SHAPE_PROXYTYPE) {
					btVector3 aabb_min, aabb_max;
					body->getCollisionShape()->getAabb(transform, aabb_min, aabb_max);
					if (aabb_min.y() < heightmap->getMaxHeight()) {
						const btVector3 center = transform.getOrigin();
						btVector3 normal = sampleTerrainNormal(
								heightmap,
								static_cast<float>(center.x()),
								static_cast<float>(center.z()));
						const btVector3 contact_ws = findShapeSupportWorld(
								collision_shape, transform, -normal,
								btVector3(center.x(), aabb_min.y(), center.z()));
						normal = sampleTerrainNormal(
								heightmap,
								static_cast<float>(contact_ws.x()),
								static_cast<float>(contact_ws.z()));
						const btVector3 refined_contact_ws =
								findShapeSupportWorld(
										collision_shape, transform, -normal,
										contact_ws);
						const float ground_y = heightmap->getHeightAt(
								static_cast<float>(refined_contact_ws.x()),
								static_cast<float>(refined_contact_ws.z()));
						const btScalar penetration =
								(btScalar(ground_y) - refined_contact_ws.y()) *
								normal.y();
						if (penetration > btScalar(0) &&
								normal.y() > SIMD_EPSILON) {
							transform.getOrigin() += normal * penetration;

							const btVector3 contact_offset =
									refined_contact_ws - center;
							const btMatrix3x3 basis = transform.getBasis();
							const btMatrix3x3 inverse_basis = basis.transpose();
							const btVector3 inverse_inertia_local =
									body->getInvInertiaDiagLocal();
							auto apply_inverse_inertia =
									[&](const btVector3& torque) {
										const btVector3 local_torque =
												inverse_basis * torque;
										return basis * btVector3(
												local_torque.x() *
														inverse_inertia_local.x(),
												local_torque.y() *
														inverse_inertia_local.y(),
												local_torque.z() *
														inverse_inertia_local.z());
									};
							const btScalar inverse_mass = body->getInvMass();
							const btScalar normal_mass = inverse_mass +
									normal.dot(apply_inverse_inertia(
											contact_offset.cross(normal))
											.cross(contact_offset));
							const btScalar normal_velocity =
									(linear_velocity +
											angular_velocity.cross(
													contact_offset)).dot(normal);
							btScalar normal_impulse = btScalar(0);
							if (normal_velocity < btScalar(0) &&
									normal_mass > SIMD_EPSILON) {
								normal_impulse = -(btScalar(1) +
										body->getRestitution() *
												terrain_restitution) *
										normal_velocity / normal_mass;
								const btVector3 impulse = normal *
										normal_impulse;
								linear_velocity += impulse * inverse_mass;
								angular_velocity += apply_inverse_inertia(
										contact_offset.cross(impulse));
							}

							const btVector3 contact_velocity =
									linear_velocity +
									angular_velocity.cross(contact_offset);
							const btVector3 tangent_velocity =
									contact_velocity - normal *
											contact_velocity.dot(normal);
							const btScalar tangent_speed =
									tangent_velocity.length();
							if (tangent_speed > SIMD_EPSILON &&
									normal_mass > SIMD_EPSILON) {
								const btVector3 tangent_direction =
										tangent_velocity / tangent_speed;
								const btScalar tangent_mass = inverse_mass +
										tangent_direction.dot(
												apply_inverse_inertia(
														contact_offset.cross(
																tangent_direction))
														.cross(contact_offset));
								if (tangent_mass > SIMD_EPSILON) {
									const btScalar support_impulse = btMax(
											btScalar(0),
											-world->getGravity().dot(normal) *
													btScalar(dt) / normal_mass);
									const btScalar friction = btMax(btScalar(0),
											btMin(btScalar(10),
													body->getFriction() *
															terrain_friction));
									const btScalar impulse_magnitude = btMin(
											tangent_speed / tangent_mass,
											friction * btMax(normal_impulse,
													support_impulse));
									const btVector3 friction_impulse =
											-tangent_direction *
													impulse_magnitude;
									linear_velocity += friction_impulse *
											inverse_mass;
									angular_velocity +=
											apply_inverse_inertia(
													contact_offset.cross(
															friction_impulse));
								}
							}
							const btScalar rolling_friction = std::clamp(
									body->getRollingFriction(), btScalar(0),
									btScalar(0.95));
							if (rolling_friction > btScalar(0)) {
								angular_velocity *=
										(btScalar(1) - rolling_friction);
							}
						}
					}
				}
			}
			if (body->getInvMass() > 0.f && !body->isActive()) {
				const btTransform& prev_transform = body->getWorldTransform();
				const btQuaternion prev_rotation = prev_transform.getRotation();
				const btQuaternion next_rotation = transform.getRotation();
				const btScalar rotation_delta = btMin(
						(next_rotation - prev_rotation).length2(),
						(next_rotation + prev_rotation).length2());
				const bool moved =
						(transform.getOrigin() - prev_transform.getOrigin())
								.length2() > btScalar(1e-8) ||
						rotation_delta > btScalar(1e-8);
				const bool has_velocity =
						linear_velocity.length2() > btScalar(1e-8) ||
						angular_velocity.length2() > btScalar(1e-8);
				if (moved || has_velocity) {
					body->activate(true);
				}
			}
			body->setWorldTransform(transform);
			if (body->getMotionState())
				body->getMotionState()->setWorldTransform(transform);
			body->setLinearVelocity(linear_velocity);
			body->setAngularVelocity(angular_velocity);
			world->updateSingleAabb(body);
		}
		return true;
	}

	bool supportsWorld(btDiscreteDynamicsWorld* world,
			const droidgfxsim::HeightmapTerrain* terrain,
			btRigidBody*& body, GpuPrimitiveBody& gpu_body,
			int body_threshold) const {
		if (!world || world->getNumConstraints() != 0 ||
				world->getNumCollisionObjects() >= body_threshold)
			return false;
		const btVector3& world_gravity = world->getGravity();
		if (world_gravity.x() != 0.0f || world_gravity.z() != 0.0f) return false;

		body = nullptr;
		int dynamic_body_count = 0;
		int terrain_body_count = 0;
		for (int i = 0; i < world->getNumCollisionObjects(); ++i) {
			btRigidBody* candidate =
					btRigidBody::upcast(world->getCollisionObjectArray()[i]);
			if (!candidate ||
					unsupportedBulletBodyReason(candidate, world_gravity) !=
							nullptr)
				return false;
			if (candidate->getInvMass() > 0.0f) {
				body = candidate;
				++dynamic_body_count;
			} else if (terrain &&
					candidate->getCollisionShape() &&
					candidate->getCollisionShape()->getShapeType() ==
							TERRAIN_SHAPE_PROXYTYPE) {
				++terrain_body_count;
			} else {
				return false;
			}
		}
		if (dynamic_body_count != 1 ||
				(terrain && terrain_body_count != 1) ||
				(!terrain && terrain_body_count != 0)) return false;
		if (!body || body->getInvMass() <= 0.0f || body->isKinematicObject() ||
				!body->getMotionState() || !body->isActive()) return false;

		const btVector3& linear_factor = body->getLinearFactor();
		if (linear_factor.x() != 1.0f || linear_factor.y() != 1.0f ||
				linear_factor.z() != 1.0f ||
				body->getLinearVelocity().x() != 0.0f ||
				body->getLinearVelocity().z() != 0.0f ||
				body->getAngularVelocity().length2() != 0.0f ||
				body->getTotalForce().length2() != 0.0f ||
				body->getTotalTorque().length2() != 0.0f) {
			return false;
		}

		btCollisionShape* shape = body->getCollisionShape();
		if (!shape) return false;
		btVector3 dimensions(0, 0, 0);
		cl_int shape_type = -1;
		switch (shape->getShapeType()) {
			case SPHERE_SHAPE_PROXYTYPE:
				shape_type = 0;
				dimensions.setX(static_cast<btSphereShape*>(shape)->getRadius());
				break;
			case BOX_SHAPE_PROXYTYPE: {
				shape_type = 1;
				btVector3 half_extents =
						static_cast<btBoxShape*>(shape)->getHalfExtentsWithMargin();
				dimensions = half_extents;
				break;
			}
			case CYLINDER_SHAPE_PROXYTYPE: {
				btCylinderShape* cylinder = static_cast<btCylinderShape*>(shape);
				if (cylinder->getUpAxis() != 1) return false;
				shape_type = 2;
				dimensions.setX(cylinder->getHalfExtentsWithoutMargin().x());
				dimensions.setY(cylinder->getHalfExtentsWithoutMargin().y());
				dimensions.setZ(cylinder->getMargin());
				break;
			}
			case CAPSULE_SHAPE_PROXYTYPE: {
				btCapsuleShape* capsule = static_cast<btCapsuleShape*>(shape);
				if (capsule->getUpAxis() != 1) return false;
				shape_type = 3;
				dimensions.setX(capsule->getRadius());
				dimensions.setY(capsule->getHalfHeight());
				break;
			}
			default:
				return false;
		}

		const btTransform& transform = body->getWorldTransform();
		const btVector3& origin = transform.getOrigin();
		const btVector3& velocity = body->getLinearVelocity();
		const btQuaternion& rotation = transform.getRotation();
		gpu_body.position = {origin.x(), origin.y(), origin.z(), 1.0f};
		gpu_body.velocity = {velocity.x(), velocity.y(), velocity.z(), 0.0f};
		gpu_body.rotation = {rotation.x(), rotation.y(), rotation.z(), rotation.w()};
		gpu_body.dimensions = {dimensions.x(), dimensions.y(), dimensions.z(), 0.0f};
		gpu_body.shape_type = shape_type;
		gpu_body.inv_mass = body->getInvMass();
		gpu_body.restitution = body->getRestitution();
		gpu_body.linear_damping = body->getLinearDamping();
		return true;
	}

	bool step(btDiscreteDynamicsWorld* world,
			const droidgfxsim::HeightmapTerrain* terrain, float dt,
			int body_threshold) {
		btRigidBody* body = nullptr;
		GpuPrimitiveBody input_body;
		if (!step_kernel ||
				!supportsWorld(world, terrain, body, input_body, body_threshold)) return false;
		host_bodies.assign(1, input_body);

		cl_int error = clEnqueueWriteBuffer(queue, input_buffer, CL_TRUE, 0,
				sizeof(GpuPrimitiveBody), host_bodies.data(), 0, nullptr, nullptr);
		if (error != CL_SUCCESS) return false;
		btVector3 world_gravity = world->getGravity();
		cl_float4 gravity;
		gravity.s[0] = world_gravity.x();
		gravity.s[1] = world_gravity.y();
		gravity.s[2] = world_gravity.z();
		gravity.s[3] = 0.0f;
		error = clSetKernelArg(step_kernel, 0, sizeof(cl_mem), &input_buffer);
		error |= clSetKernelArg(step_kernel, 1, sizeof(cl_mem), &output_buffer);
		error |= clSetKernelArg(step_kernel, 2, sizeof(float), &dt);
		error |= clSetKernelArg(step_kernel, 3, sizeof(gravity), &gravity);
		float ground_y = 0.0f;
		if (terrain) {
			const float next_x = input_body.position.s[0] +
					input_body.velocity.s[0] * dt;
			const float next_z = input_body.position.s[2] +
					input_body.velocity.s[2] * dt;
			const float footprint = std::sqrt(
					input_body.dimensions.s[0] * input_body.dimensions.s[0] +
					input_body.dimensions.s[1] * input_body.dimensions.s[1] +
					input_body.dimensions.s[2] * input_body.dimensions.s[2]);
			ground_y = terrain->getHeightAt(next_x, next_z);
			for (int sample = 0; sample < 8; ++sample) {
				const float angle = static_cast<float>(sample) * 0.7853981634f;
				const float x = next_x + std::cos(angle) * footprint;
				const float z = next_z + std::sin(angle) * footprint;
				ground_y = std::max(ground_y, terrain->getHeightAt(x, z));
			}
		}
		error |= clSetKernelArg(step_kernel, 4, sizeof(float), &ground_y);
		if (error != CL_SUCCESS) return false;
		size_t global = 1;
		if (clEnqueueNDRangeKernel(queue, step_kernel, 1, nullptr,
				&global, nullptr, 0, nullptr, nullptr) != CL_SUCCESS) return false;
		if (clEnqueueReadBuffer(queue, output_buffer, CL_TRUE, 0,
				sizeof(GpuPrimitiveBody), host_bodies.data(),
				0, nullptr, nullptr) != CL_SUCCESS) return false;

		btTransform transform = body->getWorldTransform();
		transform.setOrigin(btVector3(host_bodies[0].position.s[0],
				host_bodies[0].position.s[1], host_bodies[0].position.s[2]));
		if (body->getMotionState()) body->getMotionState()->setWorldTransform(transform);
		body->setWorldTransform(transform);
		body->setLinearVelocity(btVector3(host_bodies[0].velocity.s[0],
				host_bodies[0].velocity.s[1], host_bodies[0].velocity.s[2]));
		return true;
	}
};
#else
struct GpuPhysicsBackend {};
#endif

Simulation::Simulation()
		: selected_backend(PhysicsBackend::CPU),
		  gpu_available(false),
		  gpu_body_threshold(kGpuPhysicsConservativeBodyFallbackThreshold),
		  gpu_backend(nullptr),
		  terrain(nullptr),
		  dynamics_world(nullptr) {
	collision_configuration = new btDefaultCollisionConfiguration();
	assert(collision_configuration);
	dispatcher = new btCollisionDispatcher(collision_configuration);
	assert(dispatcher);
	overlapping_pair_cache = new btDbvtBroadphase();
	assert(overlapping_pair_cache);
	solver = new btSequentialImpulseConstraintSolver;
	assert(solver);
	dynamics_world = new btDiscreteDynamicsWorld(dispatcher,
			overlapping_pair_cache, solver, collision_configuration);
	assert(dynamics_world);
	dynamics_world->setGravity(btVector3(0, -10, 0));

#ifdef DROIDGFXSIM_HAS_BULLET3_OPENCL
	try {
		gpu_backend = new (std::nothrow) GpuPhysicsBackend();
		gpu_available = gpu_backend && gpu_backend->initialize();
	} catch (...) {
		gpu_available = false;
	}
	if (!gpu_available) {
		delete gpu_backend;
		gpu_backend = nullptr;
	}
#endif
}

Simulation::~Simulation() {
	// Free all allocated PhysicsNode instances (fixes memory leak)
	for (PhysicsNode* p : allocated_physics_nodes) {
		delete p;
	}
	allocated_physics_nodes.clear();
	collision_node_index.clear();

	rigid_bodies.clear();
	box_shapes.clear();
	sphere_shapes.clear();
	cylinder_shapes.clear();
	convex_hull_shapes.clear();
	compound_shapes.clear();

	if (dynamics_world) {
		for (int i = dynamics_world->getNumConstraints() - 1; i >= 0; i--) {
			btTypedConstraint* constraint = dynamics_world->getConstraint(i);
			dynamics_world->removeConstraint(constraint);
			delete constraint;
		}
		for (int i = dynamics_world->getNumCollisionObjects() - 1; i >= 0; i--) {
			btCollisionObject* obj = dynamics_world->getCollisionObjectArray()[i];
			btRigidBody* body = btRigidBody::upcast(obj);
			if (body && body->getMotionState()) {
				delete body->getMotionState();
			}
			dynamics_world->removeCollisionObject(obj);
			delete obj;
		}
	}

	// Delete collision shapes
	for (int j = 0; j < collision_shapes.size(); j++) {
		btCollisionShape* shape = collision_shapes[j];
		collision_shapes[j] = 0;
		delete shape;
	}
	collision_shapes.clear();

	delete dynamics_world;
	dynamics_world = nullptr;
	delete gpu_backend;
	gpu_backend = nullptr;
	gpu_available = false;
	delete solver;
	solver = nullptr;
	delete overlapping_pair_cache;
	overlapping_pair_cache = nullptr;
	delete dispatcher;
	dispatcher = nullptr;
	delete collision_configuration;
	collision_configuration = nullptr;

	// HeightmapTerrain owns height_data referenced by btHeightfieldTerrainShape; release only after shapes and world are destroyed
	terrain.reset();
}

void Simulation::parseXMLNode(rapidxml::xml_node<>* my_xml_node, scenegraph::Node* scenegraph_root) {
	for (rapidxml::xml_node<>* node = my_xml_node; node; node = node->next_sibling()) {
		char* c_name = node->name();
		if (!c_name || strlen(c_name) == 0) continue;
		std::string name(c_name);
		if (0 == std::string("Terrain").compare(name)) {
			std::string terrain_name("Arena_Terrain");
			std::string heightmap("terrain_heightmap.png");
			int width = 121;
			int length = 121;
			float scale_x = 0.75f;
			float scale_z = 0.75f;
			float min_height = -1.5f;
			float max_height = 24.0f;
			for (rapidxml::xml_attribute<>* attr = node->first_attribute();
					attr; attr = attr->next_attribute()) {
				std::string aname(attr->name() ? attr->name() : "");
				if (aname == "name" && attr->value()) terrain_name = attr->value();
				else if (aname == "heightmap" && attr->value()) heightmap = attr->value();
				else if (aname == "width" && attr->value()) width = atoi(attr->value());
				else if (aname == "length" && attr->value()) length = atoi(attr->value());
				else if (aname == "scale_x" && attr->value()) scale_x = static_cast<float>(atof(attr->value()));
				else if (aname == "scale_z" && attr->value()) scale_z = static_cast<float>(atof(attr->value()));
				else if (aname == "min_height" && attr->value()) min_height = static_cast<float>(atof(attr->value()));
				else if (aname == "max_height" && attr->value()) max_height = static_cast<float>(atof(attr->value()));
			}
			if (rigid_bodies.find(terrain_name) == rigid_bodies.end()) {
				TransformNode* trans_node = scenegraph_root
					? scenegraph::find_transform_node(terrain_name, scenegraph_root)
					: nullptr;
				if (trans_node) {
					auto hf = std::make_unique<droidgfxsim::HeightmapTerrain>();
#if !defined(__ANDROID__)
					AssetManager mgr;
					hf->loadFromPNG(heightmap, &mgr, width, length, scale_x, scale_z, min_height, max_height);
#else
					hf->generateProcedural(width, length, scale_x, scale_z, min_height, max_height);
#endif
					addTerrainNode(trans_node, std::move(hf));
				}
			}
		} else if (0 == std::string("PhysicsNode").compare(name)) {
			float mass = 0.f;
			float offset_x = 0.f;
			float offset_y = 0.f;
			float offset_z = 0.f;
			float width = 0.f;
			float height = 0.f;
			float length = 0.f;
			float radius = 0.f;
			std::string object_name("");
			for (rapidxml::xml_attribute<> *attr = node->first_attribute();
					attr; attr = attr->next_attribute()) {
				if (0 == std::string("mass").compare(attr->name())) {
					mass = (float) atof(attr->value());
				} else if (0 == std::string("name").compare(attr->name())) {
					object_name = std::string(attr->value());
				}
			}
			for (rapidxml::xml_node<>* child = node->first_node(); child;
					child = child->next_sibling()) {
				if (0 == std::string("CollisionShape").compare(child->name())) {
					std::string shape_type = child->value() ? child->value() : "";
					size_t first = shape_type.find_first_not_of(" \t\r\n");
					size_t last = shape_type.find_last_not_of(" \t\r\n");
					if (first != std::string::npos && last != std::string::npos) {
						shape_type = shape_type.substr(first, last - first + 1);
					}

					if (0 == std::string("Box").compare(shape_type)) {
						for (rapidxml::xml_attribute<> *col_attr =
								child->first_attribute(); col_attr; col_attr =
								col_attr->next_attribute()) {
							if (0 == std::string("width").compare(col_attr->name())) {
								width = (float) atof(col_attr->value());
							} else if (0 == std::string("height").compare(col_attr->name())) {
								height = (float) atof(col_attr->value());
							} else if (0 == std::string("length").compare(col_attr->name())) {
								length = (float) atof(col_attr->value());
							} else if (0 == std::string("offset_x").compare(col_attr->name())) {
								offset_x = (float) atof(col_attr->value());
							} else if (0 == std::string("offset_y").compare(col_attr->name())) {
								offset_y = (float) atof(col_attr->value());
							} else if (0 == std::string("offset_z").compare(col_attr->name())) {
								offset_z = (float) atof(col_attr->value());
							}
						}
						TransformNode* trans_node = scenegraph::find_transform_node(object_name, scenegraph_root);
						if (trans_node) {
							addPhysicsBoxNode(trans_node, mass, width, height,
									length, offset_x, offset_y, offset_z);
							break;
						} else {
							LOGI("%s was referenced in configuration, but not loaded", object_name.c_str());
						}
					} else if (0 == std::string("Sphere").compare(shape_type)) {
						for (rapidxml::xml_attribute<> *col_attr =
								child->first_attribute(); col_attr; col_attr =
								col_attr->next_attribute()) {
							if (0 == std::string("radius").compare(col_attr->name())) {
								radius = (float) atof(col_attr->value());
							} else if (0 == std::string("offset_x").compare(col_attr->name())) {
								offset_x = (float) atof(col_attr->value());
							} else if (0 == std::string("offset_y").compare(col_attr->name())) {
								offset_y = (float) atof(col_attr->value());
							} else if (0 == std::string("offset_z").compare(col_attr->name())) {
								offset_z = (float) atof(col_attr->value());
							}
						}
						TransformNode* trans_node = scenegraph::find_transform_node(object_name, scenegraph_root);
						if (trans_node) {
							addPhysicsSphereNode(trans_node, mass, radius, offset_x, offset_y, offset_z);
							break;
						} else {
							LOGI("%s was referenced in configuration, but not loaded", object_name.c_str());
						}
					} else if (0 == std::string("Cylinder").compare(shape_type)) {
						for (rapidxml::xml_attribute<> *col_attr =
								child->first_attribute(); col_attr; col_attr =
								col_attr->next_attribute()) {
							if (0 == std::string("radius").compare(col_attr->name())) {
								radius = (float) atof(col_attr->value());
							} else if (0 == std::string("height").compare(col_attr->name())) {
								height = (float) atof(col_attr->value());
							} else if (0 == std::string("offset_x").compare(col_attr->name())) {
								offset_x = (float) atof(col_attr->value());
							} else if (0 == std::string("offset_y").compare(col_attr->name())) {
								offset_y = (float) atof(col_attr->value());
							} else if (0 == std::string("offset_z").compare(col_attr->name())) {
								offset_z = (float) atof(col_attr->value());
							}
						}
						TransformNode* trans_node = scenegraph::find_transform_node(object_name, scenegraph_root);
						if (trans_node) {
							addPhysicsCylinderNode(trans_node, mass, radius, height, offset_x, offset_y, offset_z);
							break;
						} else {
							LOGI("%s was referenced in configuration, but not loaded", object_name.c_str());
						}
					} else if (0 == std::string("ConvexHull").compare(shape_type)) {
						TransformNode* trans_node = scenegraph::find_transform_node(object_name, scenegraph_root);
						if (trans_node) {
							addPhysicsConvexHullNode(trans_node, mass);
							break;
						} else {
							LOGI("%s was referenced in configuration, but not loaded", object_name.c_str());
						}
					} else if (0 == std::string("CompoundTorus").compare(shape_type)) {
						float major_radius = 0.72f;
						float minor_radius = 0.24f;
						int segments = 8;
						int axis = 0;
						for (rapidxml::xml_attribute<>* col_attr =
								child->first_attribute(); col_attr; col_attr =
								col_attr->next_attribute()) {
							std::string aname(col_attr->name() ? col_attr->name() : "");
							if (aname == "major_radius" && col_attr->value()) {
								major_radius = static_cast<float>(atof(col_attr->value()));
							} else if (aname == "minor_radius" && col_attr->value()) {
								minor_radius = static_cast<float>(atof(col_attr->value()));
							} else if (aname == "segments" && col_attr->value()) {
								segments = atoi(col_attr->value());
							} else if (aname == "axis" && col_attr->value()) {
								if (col_attr->value()[0] == 'y' || col_attr->value()[0] == 'Y') axis = 1;
								else if (col_attr->value()[0] == 'z' || col_attr->value()[0] == 'Z') axis = 2;
								else axis = 0;
							}
						}
						TransformNode* trans_node = scenegraph::find_transform_node(object_name, scenegraph_root);
						if (trans_node) {
							btCompoundShape* compound = createTorusCompoundShape(major_radius, minor_radius, segments, axis);
							addPhysicsCompoundNode(trans_node, compound, mass);
							break;
						} else {
							LOGI("%s was referenced in configuration, but not loaded", object_name.c_str());
						}
					} else {
						LOGI("WARNING, only Box, Sphere, Cylinder, ConvexHull, and CompoundTorus collision shapes are implemented %s.", shape_type.c_str());
					}
				}
			}
		}

		if (node->first_node()) {
			parseXMLNode(node->first_node(), scenegraph_root);
		}
	}
}

void Simulation::addPhysicsNode(TransformNode* trans_node,
		btCollisionShape* collision_shape, float mass, float offset_x,
		float offset_y, float offset_z) {
	assert(collision_shape);
	assert(trans_node);
	collision_shapes.push_back(collision_shape);

	btTransform start_transform;
	start_transform.setIdentity();

	bool is_dynamic = (mass != 0.f);

	btVector3 local_inertia(0, 0, 0);
	if (is_dynamic) {
		collision_shape->calculateLocalInertia(mass, local_inertia);
	}

	glm::vec4 translation = trans_node->matrix
			* glm::vec4(0.0f, 0.0f, 0.0f, 1.0f);
	start_transform.setOrigin(
			btVector3(translation.x + offset_x, translation.y + offset_y,
					translation.z + offset_z));

	btDefaultMotionState* motion_state = new btDefaultMotionState(start_transform);
	assert(motion_state);
	btRigidBody::btRigidBodyConstructionInfo rb_info(mass, motion_state,
			collision_shape, local_inertia);
	btRigidBody* body = new btRigidBody(rb_info);
	assert(body);
	rigid_bodies.insert(std::make_pair(trans_node->name, body));
	dynamics_world->addRigidBody(body);

	PhysicsNode* physics_node = new PhysicsNode;
	assert(physics_node);
	physics_node->collision_shape = collision_shape;
	physics_node->body = body;
	physics_node->transform_node = trans_node;
	physics_node->mass = btScalar(mass);
	bindPhysicsUserPointer(body, physics_node);
	int index = dynamics_world->getNumCollisionObjects() - 1;
	collision_node_index.insert(std::make_pair(index, physics_node));
	allocated_physics_nodes.push_back(physics_node);
}

void Simulation::addPhysicsNode(TransformNode* trans_node,
		btCollisionShape* collision_shape, float mass) {
	addPhysicsNode(trans_node, collision_shape, mass, 0.f, 0.f, 0.f);
}

void Simulation::addPhysicsBoxNode(TransformNode* trans_node, float mass,
		float width, float height, float length, float offset_x, float offset_y,
		float offset_z) {
	btBoxShape* collision_shape = new btBoxShape(btVector3(width, height, length));
	assert(collision_shape);
	box_shapes.insert(std::make_pair(trans_node->name, collision_shape));
	addPhysicsNode(trans_node, collision_shape, mass, offset_x, offset_y, offset_z);
	auto it = rigid_bodies.find(trans_node->name);
	if (it != rigid_bodies.end() && it->second) {
		if (trans_node->name == "Arena_Floor" || trans_node->name.find("Ramp") != std::string::npos || trans_node->name.find("Platform") != std::string::npos) {
			it->second->setRestitution(0.20f);
			it->second->setFriction(0.50f);
		} else {
			it->second->setRestitution(0.18f);
			it->second->setFriction(0.55f);
			it->second->setDamping(0.20f, 0.20f);
		}
		if (mass > 0.0f) {
			float min_dim = std::min({width, height, length});
			it->second->setCcdMotionThreshold(0.1f);
			it->second->setCcdSweptSphereRadius(min_dim * 0.5f);
		}
	}
}

void Simulation::addPhysicsBoxNode(TransformNode* trans_node, float mass,
		float width, float height, float length) {
	addPhysicsBoxNode(trans_node, mass, width, height, length, 0.f, 0.f, 0.f);
}

void Simulation::addPhysicsSphereNode(TransformNode* trans_node, float mass,
		float radius, float offset_x, float offset_y, float offset_z) {
	btSphereShape* collision_shape = new btSphereShape(radius);
	assert(collision_shape);
	sphere_shapes.insert(std::make_pair(trans_node->name, collision_shape));
	addPhysicsNode(trans_node, collision_shape, mass, offset_x, offset_y, offset_z);
	auto it = rigid_bodies.find(trans_node->name);
	if (it != rigid_bodies.end() && it->second) {
		it->second->setRestitution(0.28f);
		it->second->setRollingFriction(0.08f);
		it->second->setSpinningFriction(0.05f);
		it->second->setFriction(0.45f);
		it->second->setDamping(0.12f, 0.12f);
		if (mass > 0.0f) {
			it->second->setCcdMotionThreshold(radius * 0.5f);
			it->second->setCcdSweptSphereRadius(radius * 0.8f);
		}
	}
}

void Simulation::addPhysicsCylinderNode(TransformNode* trans_node, float mass,
		float radius, float height, float offset_x, float offset_y, float offset_z) {
	btCylinderShape* collision_shape = new btCylinderShape(btVector3(radius, height * 0.5f, radius));
	assert(collision_shape);
	cylinder_shapes.insert(std::make_pair(trans_node->name, collision_shape));
	addPhysicsNode(trans_node, collision_shape, mass, offset_x, offset_y, offset_z);
	auto it = rigid_bodies.find(trans_node->name);
	if (it != rigid_bodies.end() && it->second) {
		it->second->setRestitution(0.22f);
		it->second->setFriction(0.45f);
		it->second->setDamping(0.15f, 0.15f);
		if (mass > 0.0f) {
			float min_dim = std::min(radius, height * 0.5f);
			it->second->setCcdMotionThreshold(0.1f);
			it->second->setCcdSweptSphereRadius(min_dim * 0.5f);
		}
	}
}

void populateConvexHullShapeFromNode(scenegraph::Node* root, btConvexHullShape* convex_hull, glm::mat4 currentMatrix) {
	if (root == nullptr) return;
	if (root->type == scenegraph::NodeType::Geometry) {
		scenegraph::GeometryNode* geometry_node = (scenegraph::GeometryNode*) root;
		for (GLuint i : geometry_node->index_data) {
			if (i < geometry_node->vertex_data.size()) {
				const scenegraph::Vertex& v = geometry_node->vertex_data[i];
				// Column-vector multiplication: currentMatrix * v
				glm::vec4 v_trans = currentMatrix * glm::vec4(v.position[0], v.position[1], v.position[2], 1.0f);
				convex_hull->addPoint(btVector3(v_trans.x, v_trans.y, v_trans.z));
			}
		}
	} else if (root->type == scenegraph::NodeType::Transform) {
		scenegraph::TransformNode* transform_node = (scenegraph::TransformNode*) root;
		currentMatrix = currentMatrix * transform_node->matrix;
	}
	for (scenegraph::Node* child : root->children) {
		populateConvexHullShapeFromNode(child, convex_hull, currentMatrix);
	}
}

void Simulation::addPhysicsConvexHullNode(TransformNode* trans_node, float mass) {
	btConvexHullShape* convex_hull_shape = new btConvexHullShape();
	assert(convex_hull_shape);
	convex_hull_shapes.insert(std::make_pair(trans_node->name, convex_hull_shape));
	glm::mat4 identity(1.f);
	for (scenegraph::Node* child : trans_node->children) {
		populateConvexHullShapeFromNode(child, convex_hull_shape, identity);
	}
	// populateConvexHullShapeFromNode adds one point per index (three per triangle, so every vertex
	// several times over): 2400 points for the rook, 1728 for the torus. Bullet's GJK support function
	// is a linear scan over all hull points and runs for every terrain triangle and every contact pair
	// each substep, so those raw point clouds made CPU physics the dominant per-frame cost on the web.
	// Reduce the cloud to its exact convex hull vertices (same collision shape, far fewer points).
	const int raw_points = convex_hull_shape->getNumPoints();
	convex_hull_shape->optimizeConvexHull();
	convex_hull_shape->recalcLocalAabb();
	LOGI("ConvexHull %s: %d input points -> %d hull vertices", trans_node->name.c_str(),
			raw_points, convex_hull_shape->getNumPoints());
	if (mass > 0.0f) {
		convex_hull_shape->setMargin(0.01f);
	}
	addPhysicsNode(trans_node, convex_hull_shape, mass);
	auto it = rigid_bodies.find(trans_node->name);
	if (it != rigid_bodies.end() && it->second) {
		it->second->setRestitution(0.20f);
		it->second->setFriction(0.50f);
		if (mass > 0.0f) {
			it->second->setDamping(0.12f, 0.12f);
			it->second->setCcdMotionThreshold(0.1f);
			it->second->setCcdSweptSphereRadius(0.2f);
		}
	}
}

btCompoundShape* Simulation::createTorusCompoundShape(float major_radius, float minor_radius, int segments, int axis) {
	btCompoundShape* compound = new btCompoundShape();
	assert(compound);
	btSphereShape* sphere = new btSphereShape(minor_radius);
	assert(sphere);
	collision_shapes.push_back(sphere);

	const int count = (segments > 0) ? segments : 8;
	const float two_pi = 6.28318530717958647692f;
	for (int i = 0; i < count; ++i) {
		float theta = two_pi * static_cast<float>(i) / static_cast<float>(count);
		float c = std::cos(theta) * major_radius;
		float s = std::sin(theta) * major_radius;
		btTransform local_tf;
		local_tf.setIdentity();
		if (axis == 0) {
			// Upright wheel in Y-Z plane (axle along X)
			local_tf.setOrigin(btVector3(0.0f, c, s));
		} else if (axis == 1) {
			// Flat ring in X-Z plane (axle along Y)
			local_tf.setOrigin(btVector3(c, 0.0f, s));
		} else {
			// Upright wheel in X-Y plane (axle along Z)
			local_tf.setOrigin(btVector3(c, s, 0.0f));
		}
		compound->addChildShape(local_tf, sphere);
	}
	return compound;
}

void Simulation::addPhysicsCompoundNode(TransformNode* trans_node, btCompoundShape* compound_shape, float mass) {
	assert(trans_node);
	assert(compound_shape);
	compound_shapes.insert(std::make_pair(trans_node->name, compound_shape));
	addPhysicsNode(trans_node, compound_shape, mass);
	auto it = rigid_bodies.find(trans_node->name);
	if (it != rigid_bodies.end() && it->second) {
		it->second->setRestitution(0.24f);
		it->second->setFriction(0.52f);
		it->second->setRollingFriction(0.04f);
		if (mass > 0.0f) {
			it->second->setDamping(0.10f, 0.10f);
			it->second->setCcdMotionThreshold(0.15f);
			it->second->setCcdSweptSphereRadius(0.20f);
		}
	}
}

btRigidBody* Simulation::addTerrainNode(TransformNode* trans_node, std::unique_ptr<droidgfxsim::HeightmapTerrain> heightfield) {
	if (!trans_node || !heightfield || !dynamics_world) {
		return nullptr;
	}
	this->terrain = std::move(heightfield);
	btHeightfieldTerrainShape* shape = this->terrain->createCollisionShape();
	if (!shape) {
		return nullptr;
	}
	collision_shapes.push_back(shape);

	btTransform start_transform;
	start_transform.setIdentity();
	const float origin_y = 0.5f * (this->terrain->getMinHeight() + this->terrain->getMaxHeight());
	start_transform.setOrigin(btVector3(0.0f, btScalar(origin_y), 0.0f));

	btDefaultMotionState* motion_state = new btDefaultMotionState(start_transform);
	assert(motion_state);
	btRigidBody::btRigidBodyConstructionInfo rb_info(0.0f, motion_state, shape, btVector3(0.0f, 0.0f, 0.0f));
	rb_info.m_restitution = 0.20f;
	rb_info.m_friction = 0.55f;

	btRigidBody* body = new btRigidBody(rb_info);
	assert(body);
	rigid_bodies.insert(std::make_pair(trans_node->name, body));
	dynamics_world->addRigidBody(body);

	PhysicsNode* physics_node = new PhysicsNode;
	assert(physics_node);
	physics_node->collision_shape = shape;
	physics_node->body = body;
	physics_node->transform_node = trans_node;
	physics_node->mass = btScalar(0.0f);
	bindPhysicsUserPointer(body, physics_node);
	int index = dynamics_world->getNumCollisionObjects() - 1;
	collision_node_index.insert(std::make_pair(index, physics_node));
	allocated_physics_nodes.push_back(physics_node);

	return body;
}

float Simulation::getTerrainHeightAt(float x, float z) const {
	if (terrain) {
		return terrain->getHeightAt(x, z);
	}
	return 0.0f;
}

void Simulation::setBackend(PhysicsBackend backend) noexcept {
	const PhysicsBackend next_backend = backend == PhysicsBackend::GPU &&
			!gpu_available ? PhysicsBackend::CPU : backend;
#ifdef DROIDGFXSIM_HAS_BULLET3_OPENCL
	if (selected_backend != next_backend && gpu_backend) {
		gpu_backend->destroyBulletPipeline();
		gpu_backend->clearBulletFailure();
	}
#endif
	selected_backend = next_backend;
}

PhysicsBackend Simulation::getBackend() const noexcept {
	return selected_backend;
}

bool Simulation::isGpuAvailable() const noexcept {
	return gpu_available;
}

void Simulation::setPhysicsBackend(bool use_gpu) noexcept {
	setBackend(use_gpu ? PhysicsBackend::GPU : PhysicsBackend::CPU);
}

bool Simulation::isGPUPhysicsAvailable() const noexcept {
	return isGpuAvailable();
}

bool Simulation::isGPUPhysicsActive() const noexcept {
	if (selected_backend != PhysicsBackend::GPU || !gpu_available ||
			!gpu_backend) return false;
#ifdef DROIDGFXSIM_HAS_BULLET3_OPENCL
	if (!gpu_backend->step_kernel) return false;
	if (dynamics_world &&
			dynamics_world->getNumCollisionObjects() >= gpu_body_threshold)
		return false;
	if (gpu_backend->matchesBulletWorld(dynamics_world, terrain.get()))
		return true;
	btRigidBody* body = nullptr;
	GpuPrimitiveBody gpu_body;
	return gpu_backend->supportsWorld(dynamics_world, terrain.get(), body, gpu_body, gpu_body_threshold);
#else
	return false;
#endif
}

void Simulation::setGpuBodyThreshold(int threshold) noexcept {
	const int clamped = std::max(1, threshold);
	if (gpu_body_threshold != clamped) {
		gpu_body_threshold = clamped;
#ifdef DROIDGFXSIM_HAS_BULLET3_OPENCL
		if (gpu_backend) {
			gpu_backend->clearBulletFailure();
		}
#endif
	}
}

int Simulation::getGpuBodyThreshold() const noexcept {
	return gpu_body_threshold;
}

void Simulation::step() {
#ifdef DROIDGFXSIM_HAS_BULLET3_OPENCL
	if (selected_backend == PhysicsBackend::GPU && gpu_available &&
			gpu_backend && gpu_backend->step_kernel) {
		if (gpu_backend->stepBulletPipeline(dynamics_world, terrain.get(),
					1.f / 60.f, gpu_body_threshold)) return;
		gpu_backend->destroyBulletPipeline();
		if (gpu_backend->step(dynamics_world, terrain.get(), 1.f / 60.f, gpu_body_threshold)) return;
	}
#endif
	if (dynamics_world) {
		dynamics_world->stepSimulation(1.f / 60.f, 10, 1.f / 120.f);
	}
}

void Simulation::applyForce(const std::string& rigid_body_name, const btVector3& force, const btVector3& rel_pos) {
	std::map<std::string, btRigidBody*>::iterator itr = rigid_bodies.find(rigid_body_name);
	if (itr != rigid_bodies.end()) {
		itr->second->applyForce(force, rel_pos);
	} else {
		LOGI("Unable to find rigid body called %s, cannot apply force", rigid_body_name.c_str());
	}
}
