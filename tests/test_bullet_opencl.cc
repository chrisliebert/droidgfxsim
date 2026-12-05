#include <iostream>

#ifndef DROIDGFXSIM_HAS_PATCHED_BULLET3_OPENCL

int main() {
	std::cout << "Patched Bullet3 OpenCL runtime not present (upstream Bullet 3.25 compatibility mode); skipping patched Bullet GPU probe.\n";
	return 77;
}

#else

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4201)
#endif

#include "Bullet3OpenCL/Initialize/b3OpenCLUtils.h"
#include "Bullet3Collision/NarrowPhaseCollision/b3Config.h"
#include "Bullet3Common/b3Vector3.h"
#include "Bullet3OpenCL/BroadphaseCollision/b3GpuSapBroadphase.h"
#include "Bullet3OpenCL/RigidBody/b3GpuNarrowPhase.h"
#include "Bullet3OpenCL/RigidBody/b3GpuRigidBodyPipeline.h"
#include "Bullet3Collision/BroadPhaseCollision/b3DynamicBvhBroadphase.h"

#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <algorithm>
#include <cmath>
#include <vector>

int main() {
	cl_int error = CL_SUCCESS;
	cl_context context = b3OpenCLUtils::createContextFromType(
			CL_DEVICE_TYPE_GPU, &error);
	if (!context || error != CL_SUCCESS ||
			b3OpenCLUtils::getNumDevices(context) < 1) {
		if (context) clReleaseContext(context);
		std::cout << "No OpenCL GPU is available; skipping Bullet GPU probe.\n";
		return 77;
	}

	cl_device_id device = nullptr;
	b3OpenCLDeviceInfo device_info;
	for (int i = 0; i < b3OpenCLUtils::getNumDevices(context); ++i) {
		cl_device_id candidate = b3OpenCLUtils::getDevice(context, i);
		device = candidate;
		b3OpenCLUtils::getDeviceInfo(device, &device_info);
		break;
	}
	if (!device) {
		clReleaseContext(context);
		std::cout << "No OpenCL GPU is available; skipping Bullet GPU probe.\n";
		return 77;
	}

	cl_command_queue queue = clCreateCommandQueue(context, device, 0, &error);
	if (!queue || error != CL_SUCCESS) {
		if (queue) clReleaseCommandQueue(queue);
		clReleaseContext(context);
		std::cerr << "Unable to create the OpenCL GPU command queue: "
				<< error << '\n';
		return 1;
	}

	std::cout << "Compiling Bullet's GPU narrow-phase kernels on "
			<< device_info.m_deviceName << '\n';
	b3Config config;
	config.m_maxConvexBodies = 80;
	config.m_maxConvexShapes = 4;
	config.m_maxBroadphasePairs = 1280;
	config.m_maxContactCapacity = 1280;
	config.m_compoundPairCapacity = 32;
	config.m_maxVerticesPerFace = 16;
	config.m_maxFacesPerShape = 8;
	config.m_maxConvexVertices = 64;
	config.m_maxConvexIndices = 128;
	config.m_maxConvexUniqueEdges = 64;
	config.m_maxCompoundChildShapes = 8;
	config.m_maxTriConvexPairCapacity = 8;

	bool pipeline_passed = true;
	{
		b3GpuNarrowPhase narrow_phase(context, device, queue, config);
		b3GpuSapBroadphase broadphase(context, device, queue);
		b3DynamicBvhBroadphase dbvt(config.m_maxConvexBodies);
		b3GpuRigidBodyPipeline pipeline(context, device, queue, &narrow_phase,
				&broadphase, &dbvt, config);

		const float floor_vertices[] = {
			-1.f, -1.f, -1.f, 1.f, -1.f, -1.f,
			1.f, 1.f, -1.f, -1.f, 1.f, -1.f,
			-1.f, -1.f, 1.f, 1.f, -1.f, 1.f,
			1.f, 1.f, 1.f, -1.f, 1.f, 1.f,
		};
		const float floor_scaling[4] = {5.f, 0.5f, 5.f, 1.f};
		const int floor_shape = narrow_phase.registerConvexHullShape(
				floor_vertices, 3 * sizeof(float), 8, floor_scaling);
		const int sphere_shape = narrow_phase.registerSphereShape(0.5f);
		const float identity[4] = {0.f, 0.f, 0.f, 1.f};
		const float floor_position[4] = {0.f, -0.5f, 0.f, 0.f};
		pipeline.registerPhysicsInstance(0.f, floor_position, identity,
				floor_shape, 0, false);
		std::vector<int> sphere_bodies;
		for (int i = 0; i < 64; ++i) {
			const float position[4] = {
				(static_cast<float>(i % 8) - 3.5f) * 1.05f,
				1.25f,
				(static_cast<float>(i / 8) - 3.5f) * 1.05f,
				0.f,
			};
			sphere_bodies.push_back(pipeline.registerPhysicsInstance(1.f,
					position, identity, sphere_shape, i + 1, false));
		}
		pipeline.writeAllInstancesToGpu();
		narrow_phase.writeAllBodiesToGpu();
		broadphase.writeAabbsToGpu();

		float position[4] = {};
		float orientation[4] = {};
		narrow_phase.readbackAllBodiesToCpu();
		const bool initial_transform_loaded =
				narrow_phase.getObjectTransformFromCpu(position, orientation,
						sphere_bodies[0]) &&
				position[1] > 1.f;
		if (!initial_transform_loaded) {
			std::cerr << "Bullet's GPU pipeline did not upload the "
					<< "dynamic sphere transform; body=" << sphere_bodies[0]
					<< ", y=" << position[1] << '\n';
			pipeline_passed = false;
		}

		for (int step = 0; step < 120; ++step) {
			pipeline.stepSimulation(1.f / 60.f);
		}
		clFinish(queue);
		narrow_phase.readbackAllBodiesToCpu();
		float min_y = 1e30f;
		for (int body : sphere_bodies) {
			if (!narrow_phase.getObjectTransformFromCpu(position, orientation,
						body) ||
					!std::isfinite(position[1])) {
				pipeline_passed = false;
				break;
			}
			min_y = std::min(min_y, position[1]);
		}
		if (!pipeline_passed || pipeline.getNumBodies() != 65 ||
				narrow_phase.getNumContactsGpu() < 1 || min_y < 0.35f) {
			std::cerr << "Bullet's GPU pipeline failed the 64-sphere "
					<< "floor test; min_y=" << min_y << ", contacts="
					<< narrow_phase.getNumContactsGpu() << ", bodies="
					<< pipeline.getNumBodies() << '\n';
			pipeline_passed = false;
		}
	}

	clReleaseCommandQueue(queue);
	clReleaseContext(context);
	return pipeline_passed ? 0 : 1;
}

#endif
