#include "physics/simulation.h"
#include "physics/terrain.h"

#include <chrono>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

class BenchmarkSimulation : public Simulation {
public:
	using Simulation::addPhysicsBoxNode;
};

struct BenchmarkResult {
	double milliseconds_per_step;
	bool gpu_active;
};

BenchmarkResult runBenchmark(int body_count, bool use_gpu,
		int measured_steps) {
	std::vector<scenegraph::TransformNode> body_nodes(body_count);
	scenegraph::TransformNode terrain_node;
	terrain_node.name = "BenchmarkTerrain";

	BenchmarkSimulation simulation;
	simulation.setPhysicsBackend(use_gpu);

	auto heightmap = std::make_unique<droidgfxsim::HeightmapTerrain>();
	heightmap->generateProcedural(61, 61, 0.75f, 0.75f, -1.5f, 6.0f);
	if (!simulation.addTerrainNode(&terrain_node, std::move(heightmap)))
		throw std::runtime_error("Failed to create benchmark terrain");

	for (int i = 0; i < body_count; ++i) {
		scenegraph::TransformNode& node = body_nodes[i];
		node.name = "BenchmarkBody" + std::to_string(i);
		const int column = i % 10;
		const int row = (i / 10) % 10;
		const int level = i / 100;
		const float x = (column - 4.5f) * 0.85f;
		const float z = (row - 4.5f) * 0.85f;
		node.matrix = glm::translate(glm::mat4(1.0f),
				glm::vec3(x, 9.0f + level * 0.8f, z));
		if (i % 2 == 0)
			simulation.addPhysicsSphereNode(&node, 1.0f, 0.35f);
		else
			simulation.addPhysicsBoxNode(&node, 1.0f, 0.35f, 0.35f, 0.35f);
	}

	constexpr int warmup_steps = 30;
	for (int i = 0; i < warmup_steps; ++i)
		simulation.step();

	const bool gpu_active = simulation.isGPUPhysicsActive();

	const auto start = std::chrono::steady_clock::now();
	for (int i = 0; i < measured_steps; ++i)
		simulation.step();
	const auto elapsed = std::chrono::steady_clock::now() - start;
	const double milliseconds =
			std::chrono::duration<double, std::milli>(elapsed).count();
	return {milliseconds / measured_steps, gpu_active};
}

int main(int argc, char** argv) {
	try {
		std::cout << std::fixed << std::setprecision(3);
		std::vector<int> body_counts = {64, 500};
		int measured_steps = 60;
		if (argc > 1)
			body_counts = {std::stoi(argv[1])};
		if (argc > 2)
			measured_steps = std::stoi(argv[2]);
		if (measured_steps < 1)
			throw std::invalid_argument("Step count must be positive");
		for (int body_count : body_counts) {
			if (body_count < 1)
				throw std::invalid_argument("Body count must be positive");
			const BenchmarkResult cpu = runBenchmark(body_count, false,
					measured_steps);
			std::cout << "bodies=" << body_count
					<< " backend=CPU ms_per_step="
					<< cpu.milliseconds_per_step << std::endl;
			const BenchmarkResult gpu = runBenchmark(body_count, true,
					measured_steps);
			if (!gpu.gpu_active) {
				std::cout << "bodies=" << body_count
						<< " backend=GPU_FALLBACK_CPU ms_per_step="
						<< gpu.milliseconds_per_step
						<< " GPU_active=" << std::boolalpha
						<< gpu.gpu_active << std::endl;
			} else {
				std::cout << "bodies=" << body_count
						<< " backend=GPU ms_per_step="
						<< gpu.milliseconds_per_step
						<< " GPU_active=" << std::boolalpha << gpu.gpu_active
						<< " speedup=" << cpu.milliseconds_per_step /
								gpu.milliseconds_per_step << "x" << std::endl;
			}
		}
	} catch (const std::exception& error) {
		std::cerr << "Physics benchmark failed: " << error.what() << '\n';
		return 1;
	}
	return 0;
}
