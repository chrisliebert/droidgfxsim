// Copyright (C) 2017-2026 Chris Liebert

#include "graphics/gl_code.h"
#include "graphics/scene_graph.h"
#include "graphics/gl3_renderer.h"
#include "graphics/shader_manager.h"
#include "graphics/camera.h"
#include <memory>
#include <string>

#include <algorithm>
#include <glm/gtc/matrix_inverse.hpp>

namespace {

const glm::vec3 kLightWorld(22.0f, 44.0f, 28.0f);

} // namespace

void GL3SceneGraphRenderer::uploadModelUniforms(const glm::mat4& model) {
	current_model_matrix = model;
	if (matrix_uniform_location >= 0) {
		glUniformMatrix4fv(matrix_uniform_location, 1, GL_FALSE, glm::value_ptr(model));
	}
	if (normal_matrix_uniform_location >= 0) {
		glm::mat3 linear(frame_modelview * model);
		glm::mat3 normal_matrix(1.0f);
		if (std::abs(glm::determinant(linear)) > 1.0e-8f) {
			normal_matrix = glm::inverseTranspose(linear);
		}
		glUniformMatrix3fv(normal_matrix_uniform_location, 1, GL_FALSE, glm::value_ptr(normal_matrix));
	}
}

bool GL3SceneGraphRenderer::isSphereVisible(const GeometryNode* geometry_node) const {
	if (geometry_node->radius == 0.0f) {
		return true;
	}
	const glm::mat4& model = current_model_matrix;
	glm::vec3 world_center = glm::vec3(model * glm::vec4(
			geometry_node->center[0],
			geometry_node->center[1],
			geometry_node->center[2],
			1.0f));
	float max_axis = std::max(glm::length(glm::vec3(model[0])),
			std::max(glm::length(glm::vec3(model[1])), glm::length(glm::vec3(model[2]))));
	return frustum.isSphereInside(world_center, geometry_node->radius * max_axis);
}

void GL3SceneGraphRenderer::walk_init_buffers(Node* node) {
	if (node == nullptr) { return; }
	if (node->type == NodeType::Geometry) {
		GeometryNode* geometry_node = (GeometryNode*) node;
		assert(geometry_node);
		if (vaos.find(geometry_node) == vaos.end()) {
			GLuint vao = 0, vbo = 0, ibo = 0;
			glGenVertexArrays(1, &vao);
			glBindVertexArray(vao);

			glGenBuffers(1, &vbo);
			glBindBuffer(GL_ARRAY_BUFFER, vbo);
			glBufferData(GL_ARRAY_BUFFER,
					sizeof(Vertex) * geometry_node->vertex_data.size(),
					geometry_node->vertex_data.data(), GL_STATIC_DRAW);

			glGenBuffers(1, &ibo);
			glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibo);
			glBufferData(GL_ELEMENT_ARRAY_BUFFER,
					sizeof(GLuint) * geometry_node->index_data.size(),
					geometry_node->index_data.data(), GL_STATIC_DRAW);

			// Attribute 0: position
			glEnableVertexAttribArray(0);
			glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex),
					BUFFER_OFFSET(offsetof(Vertex, position)));

			// Attribute 1: normal
			glEnableVertexAttribArray(1);
			glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex),
					BUFFER_OFFSET(offsetof(Vertex, normal)));

			// Attribute 2: texcoord
			glEnableVertexAttribArray(2);
			glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex),
					BUFFER_OFFSET(offsetof(Vertex, texcoord)));

			glBindVertexArray(0);
			glBindBuffer(GL_ARRAY_BUFFER, 0);
			glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);

			vaos.insert(std::make_pair(geometry_node, vao));
			vbos.insert(std::make_pair(geometry_node, vbo));
			ibos.insert(std::make_pair(geometry_node, ibo));
		}
	}
	for (std::vector<Node*>::iterator it = node->children.begin();
			it != node->children.end(); ++it) {
		Node* child = *it;
		walk_init_buffers(child);
	}
}

void GL3SceneGraphRenderer::walk_render(Node* node) {
	walk_render(node, glm::mat4(1.0f));
}

void GL3SceneGraphRenderer::walk_render(Node* node, const glm::mat4& parent_model) {
	if (node == nullptr) return;
	glm::mat4 current_model = parent_model;
	if (node->type == NodeType::Geometry) {
		GeometryNode* geometry_node = (GeometryNode*) node;
		assert(geometry_node);
		current_model_matrix = current_model;
		if (!isSphereVisible(geometry_node)) {
			++render_stats.culled_nodes;
		} else {
			std::map<GeometryNode*, GLuint>::iterator vao_node = vaos.find(geometry_node);
			if (vao_node != vaos.end()) {
				uploadModelUniforms(current_model);
				GLuint vao = vao_node->second;
				glBindVertexArray(vao);
				glDrawElements(GL_TRIANGLES, (GLsizei)geometry_node->index_data.size(), GL_UNSIGNED_INT, BUFFER_OFFSET(0));
				++render_stats.rendered_nodes;
				++render_stats.draw_calls;
			}
		}
	} else if (node->type == NodeType::Material) {
		MaterialNode* material_node = (MaterialNode*) node;
		assert(material_node);
		GLuint texture_id = default_texture_id;
		if (!material_node->diffuse_texture.empty()) {
			std::map<std::string, GLuint>::iterator texture_id_itr =
					texture_ids.find(material_node->diffuse_texture);
			if (texture_id_itr != texture_ids.end()) {
				texture_id = texture_id_itr->second;
			}
		}
		glActiveTexture(GL_TEXTURE0);
		glBindTexture(GL_TEXTURE_2D, texture_id);
	} else if (node->type == NodeType::Transform) {
		TransformNode* tn = (TransformNode*) node;
		assert(tn);
		current_model = parent_model * tn->matrix;
	}
	for (std::vector<Node*>::iterator it = node->children.begin();
			it != node->children.end(); ++it) {
		Node* child = *it;
		walk_render(child, current_model);
	}
}

GL3SceneGraphRenderer::GL3SceneGraphRenderer(std::map<std::string, Image*>& images) {
	default_texture_id = 0;
	matrix_uniform_location = -1;
	normal_matrix_uniform_location = -1;
	light_pos_uniform_location = -1;
	diffuse_texture_uniform_location = -1;
	current_model_matrix = glm::mat4(1.0f);
	frame_modelview = glm::mat4(1.0f);
	render_stats = {};

	const unsigned char white_pixel[4] = { 255, 255, 255, 255 };
	glGenTextures(1, &default_texture_id);
	glBindTexture(GL_TEXTURE_2D, default_texture_id);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
	glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, white_pixel);
	glBindTexture(GL_TEXTURE_2D, 0);

	for(std::map<std::string, Image*>::iterator it = images.begin(); it != images.end(); ++it) {
		if(texture_ids.find(it->first) == texture_ids.end()) {
			texture_ids.insert(std::make_pair(it->first, it->second->loadTexture()));
			delete it->second;
			it->second = 0;
		}
	}
	images.clear();

	const char* vertex_shader_src =
			"#version 300 es\n"
			"layout(location = 0) in vec3 vPosition;\n"
			"layout(location = 1) in vec3 vNormal;\n"
			"layout(location = 2) in vec2 vTexCoord;\n"
			"layout (std140) uniform TransformBlock {\n"
			"	mat4 projection;\n"
			"	mat4 modelview;\n"
			"};\n"
			"uniform mat4 matrix;\n"
			"uniform mat3 normalMatrix;\n"
			"out highp vec3 fragPos;\n"
			"out highp vec3 normal;\n"
			"out highp vec3 worldPos;\n"
			"out highp vec3 worldNormal;\n"
			"out highp vec2 texcoord;\n"
			"void main() {\n"
			"	highp vec4 wp = matrix * vec4(vPosition, 1.0);\n"
			"	gl_Position = projection * modelview * wp;\n"
			"	fragPos = vec3(modelview * wp);\n"
			"	worldPos = wp.xyz;\n"
			"	normal = normalMatrix * vNormal;\n"
			"	worldNormal = mat3(matrix) * vNormal;\n"
			"	texcoord = vTexCoord;\n"
			"}\n";

	const char* fragment_shader_src =
			"#version 300 es\n"
			"precision mediump float;\n"
			"in highp vec3 fragPos;\n"
			"in highp vec3 normal;\n"
			"in highp vec3 worldPos;\n"
			"in highp vec3 worldNormal;\n"
			"in highp vec2 texcoord;\n"
			"uniform highp vec3 lightPos;\n"
			"out vec4 color;\n"
			"uniform sampler2D diffuseTexture;\n"
			"highp float hash21(highp vec2 p) {\n"
			"	p = fract(p * vec2(123.34, 456.21));\n"
			"	p += dot(p, p + 45.32);\n"
			"	return fract(p.x * p.y);\n"
			"}\n"
			"highp float valueNoise(highp vec2 p) {\n"
			"	highp vec2 i = floor(p);\n"
			"	highp vec2 f = fract(p);\n"
			"	highp vec2 u = f * f * (3.0 - 2.0 * f);\n"
			"	highp float a = hash21(i);\n"
			"	highp float b = hash21(i + vec2(1.0, 0.0));\n"
			"	highp float c = hash21(i + vec2(0.0, 1.0));\n"
			"	highp float d = hash21(i + vec2(1.0, 1.0));\n"
			"	return mix(mix(a, b, u.x), mix(c, d, u.x), u.y);\n"
			"}\n"
			"void main() {\n"
			"	// Hemisphere sky/earth ambient\n"
			"	vec3 wNorm = (dot(worldNormal, worldNormal) > 0.0001)\n"
			"		? normalize(worldNormal) : vec3(0.0, 1.0, 0.0);\n"
			"	vec3 hemiAmbient = mix(vec3(0.32, 0.28, 0.24), vec3(0.58, 0.72, 0.88),\n"
			"		clamp(wNorm.y * 0.5 + 0.5, 0.0, 1.0)) * 0.42;\n"
			"\n"
			"	// Sun key light (diffuse + subtle Blinn-Phong specular)\n"
			"	vec3 lightColor = vec3(1.0, 0.97, 0.91);\n"
			"	vec3 norm = (dot(normal, normal) > 0.0001)\n"
			"		? normalize(normal) : vec3(0.0, 0.0, 1.0);\n"
			"	vec3 lightDir = normalize(lightPos - fragPos);\n"
			"	float diff = max(dot(norm, lightDir), 0.0);\n"
			"	vec3 diffuse = diff * lightColor;\n"
			"\n"
			"	vec3 viewDir = normalize(-fragPos);\n"
			"	vec3 halfwayDir = normalize(lightDir + viewDir);\n"
			"	float spec = pow(max(dot(norm, halfwayDir), 0.0), 32.0);\n"
			"	vec3 specular = 0.18 * spec * lightColor;\n"
			"\n"
			"	vec3 result = hemiAmbient + diffuse + specular;\n"
			"	vec4 texColor = texture(diffuseTexture, texcoord);\n"
			"\n"
			"	// Multi-scale world-space micro-grain modulation faded over distance\n"
			"	float dist = length(fragPos);\n"
			"	float microMod = 1.0;\n"
			"	if (dist < 42.0) {\n"
			"		highp float nCoarse = valueNoise(worldPos.xz * 2.0);\n"
			"		highp float nFine = valueNoise(worldPos.xz * 8.333 + vec2(17.3, 9.1));\n"
			"		float grain = 0.60 * nCoarse + 0.40 * nFine;\n"
			"		float detailFade = 1.0 - smoothstep(10.0, 42.0, dist);\n"
			"		microMod = mix(1.0, 0.90 + 0.20 * grain, detailFade);\n"
			"	}\n"
			"\n"
			"	vec3 litColor = (texColor.rgb * microMod) * result;\n"
			"	float fogFactor = smoothstep(48.0, 120.0, dist);\n"
			"	vec3 fogColor = vec3(0.55, 0.68, 0.82);\n"
			"	color = vec4(mix(litColor, fogColor, fogFactor), texColor.a);\n"
			"}\n";

	shader_program = createProgram(vertex_shader_src, fragment_shader_src);

	// Uniform buffer object
	binding_point_index = 0;
	transform_block_id = GL_INVALID_INDEX;
	uniform_transform_buffer_block_size = 0;
	uniform_transform_buffer_id = 0;
	if (shader_program != 0) {
		transform_block_id = glGetUniformBlockIndex(shader_program,
				"TransformBlock");
		if (transform_block_id != GL_INVALID_INDEX) {
			glUniformBlockBinding(shader_program, transform_block_id,
					binding_point_index);
			glGetActiveUniformBlockiv(shader_program, transform_block_id,
					GL_UNIFORM_BLOCK_DATA_SIZE, &uniform_transform_buffer_block_size);
			if (uniform_transform_buffer_block_size > 0) {
				glGenBuffers(1, &uniform_transform_buffer_id);
				glBindBuffer(GL_UNIFORM_BUFFER, uniform_transform_buffer_id);
				glBufferData(GL_UNIFORM_BUFFER, uniform_transform_buffer_block_size, NULL,
						GL_DYNAMIC_DRAW);
				glBindBuffer(GL_UNIFORM_BUFFER, 0);
				glBindBufferBase(GL_UNIFORM_BUFFER, binding_point_index,
						uniform_transform_buffer_id);
			}
		}

		matrix_uniform_location = glGetUniformLocation(shader_program, "matrix");
		normal_matrix_uniform_location = glGetUniformLocation(shader_program, "normalMatrix");
		light_pos_uniform_location = glGetUniformLocation(shader_program, "lightPos");
		diffuse_texture_uniform_location = glGetUniformLocation(shader_program, "diffuseTexture");
	}
}

GL3SceneGraphRenderer::~GL3SceneGraphRenderer() {
	if(shader_program) {
		glDeleteProgram(shader_program);
		shader_program = 0;
	}
	if(uniform_transform_buffer_id) {
		glBindBuffer(GL_UNIFORM_BUFFER, 0);
		glBindBufferBase(GL_UNIFORM_BUFFER, binding_point_index, 0);
		glDeleteBuffers(1, &uniform_transform_buffer_id);
		uniform_transform_buffer_id = 0;
	}
	for(auto pair : vaos) {
		glDeleteVertexArrays(1, &pair.second);
	}
	vaos.clear();
	for(auto pair : vbos) {
		glDeleteBuffers(1, &pair.second);
	}
	vbos.clear();
	for(auto pair : ibos) {
		glDeleteBuffers(1, &pair.second);
	}
	ibos.clear();
	for(auto pair : texture_ids) {
		glDeleteTextures(1, &pair.second);
	}
	texture_ids.clear();
	if (skybox_texture) {
		glDeleteTextures(1, &skybox_texture);
		skybox_texture = 0;
	}
	if (skybox_vao) {
		glDeleteVertexArrays(1, &skybox_vao);
		skybox_vao = 0;
	}
	if (skybox_vbo) {
		glDeleteBuffers(1, &skybox_vbo);
		skybox_vbo = 0;
	}
	delete skybox_shader_manager; // deletes the skybox program it owns
	skybox_shader_manager = nullptr;
	skybox_program = 0;
	if(default_texture_id) {
		glDeleteTextures(1, &default_texture_id);
		default_texture_id = 0;
	}
	glBindVertexArray(0);
	glBindTexture(GL_TEXTURE_2D, 0);
	glBindBuffer(GL_ARRAY_BUFFER, 0);
	glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
	glUseProgram(0);
}

void GL3SceneGraphRenderer::render(Node* node, Camera* camera) {
	render_stats = {};
	if (nullptr == node || nullptr == camera || shader_program == 0)
		return;
	glUseProgram(shader_program);
	walk_init_buffers(node);
	glClearColor(0.55f, 0.68f, 0.82f, 1.0f);
	glClear(GL_DEPTH_BUFFER_BIT | GL_COLOR_BUFFER_BIT);
	glEnable(GL_DEPTH_TEST);
	glEnable(GL_CULL_FACE);
	glCullFace(GL_BACK);

	frame_modelview = camera->modelview_matrix;
	frustum.update(camera->projection_matrix * frame_modelview);
	if (uniform_transform_buffer_id != 0) {
		glBindBuffer(GL_UNIFORM_BUFFER, uniform_transform_buffer_id);
		GLint projection_offset = 0;
		GLint modelview_offset = sizeof(glm::mat4);
		glBufferSubData(GL_UNIFORM_BUFFER, projection_offset, sizeof(glm::mat4),
				glm::value_ptr(camera->projection_matrix));
		glBufferSubData(GL_UNIFORM_BUFFER, modelview_offset, sizeof(glm::mat4),
				glm::value_ptr(frame_modelview));
		glBindBuffer(GL_UNIFORM_BUFFER, 0);
	}

	uploadModelUniforms(glm::mat4(1.0f));
	if (light_pos_uniform_location >= 0) {
		glm::vec3 light_view = glm::vec3(frame_modelview * glm::vec4(kLightWorld, 1.0f));
		glUniform3fv(light_pos_uniform_location, 1, glm::value_ptr(light_view));
	}

	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_2D, default_texture_id);
	if (diffuse_texture_uniform_location >= 0) {
		glUniform1i(diffuse_texture_uniform_location, 0);
	}

	walk_render(node);

	// Skybox after the opaque geometry, at the far plane (LEQUAL, no depth writes).
	drawSkybox(camera);

	glBindVertexArray(0);
	glBindTexture(GL_TEXTURE_2D, 0);
	glBindBuffer(GL_ARRAY_BUFFER, 0);
	glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
	glUseProgram(0);
}

IRenderer::RenderStats GL3SceneGraphRenderer::getRenderStats() const {
	return render_stats;
}

// ---------------------------------------------------------------------------
// Cubemap skybox (GL3 / GLES3 / WebGL2)
// ---------------------------------------------------------------------------

namespace {

// Unit cube, 36 vertices, positions only. Winding does not matter (face culling is off).
const float kSkyboxCubeVertices[] = {
	-1.f,  1.f, -1.f,  -1.f, -1.f, -1.f,   1.f, -1.f, -1.f,
	 1.f, -1.f, -1.f,   1.f,  1.f, -1.f,  -1.f,  1.f, -1.f,

	-1.f, -1.f,  1.f,  -1.f, -1.f, -1.f,  -1.f,  1.f, -1.f,
	-1.f,  1.f, -1.f,  -1.f,  1.f,  1.f,  -1.f, -1.f,  1.f,

	 1.f, -1.f, -1.f,   1.f, -1.f,  1.f,   1.f,  1.f,  1.f,
	 1.f,  1.f,  1.f,   1.f,  1.f, -1.f,   1.f, -1.f, -1.f,

	-1.f, -1.f,  1.f,  -1.f,  1.f,  1.f,   1.f,  1.f,  1.f,
	 1.f,  1.f,  1.f,   1.f, -1.f,  1.f,  -1.f, -1.f,  1.f,

	-1.f,  1.f, -1.f,   1.f,  1.f, -1.f,   1.f,  1.f,  1.f,
	 1.f,  1.f,  1.f,  -1.f,  1.f,  1.f,  -1.f,  1.f, -1.f,

	-1.f, -1.f, -1.f,  -1.f, -1.f,  1.f,   1.f, -1.f, -1.f,
	 1.f, -1.f, -1.f,  -1.f, -1.f,  1.f,   1.f, -1.f,  1.f
};

const char* kSkyboxFaceNames[6] = { "px", "nx", "py", "ny", "pz", "nz" };
const char* kSkyboxFaceExtensions[3] = { ".jpg", ".png", ".jpeg" };

const char* kFallbackSkyboxVertexShader =
	"#version 300 es\n"
	"layout(location = 0) in vec3 vPosition;\n"
	"uniform mat4 projection;\n"
	"uniform mat4 viewRot;\n"
	"out vec3 texcoord;\n"
	"void main() {\n"
	"    texcoord = vPosition;\n"
	"    vec4 pos = projection * viewRot * vec4(vPosition, 1.0);\n"
	"    gl_Position = pos.xyww;\n"
	"}\n";

const char* kFallbackSkyboxFragmentShader =
	"#version 300 es\n"
	"precision mediump float;\n"
	"in vec3 texcoord;\n"
	"uniform samplerCube skybox;\n"
	"out vec4 color;\n"
	"void main() {\n"
	"    color = vec4(texture(skybox, texcoord).rgb, 1.0);\n"
	"}\n";

} // namespace

void GL3SceneGraphRenderer::setSkyboxDirectory(const std::string& dir) {
	skybox_dir = dir;
}

void GL3SceneGraphRenderer::setSkyboxAssetManager(AssetManager* mgr) {
	skybox_asset_manager = mgr;
}

void GL3SceneGraphRenderer::ensureSkyboxResources() {
	if (skybox_program == 0 && !skybox_program_failed) {
		if (!skybox_shader_manager) {
			skybox_shader_manager = new ShaderManager(skybox_asset_manager);
		}
		skybox_program = skybox_shader_manager->loadProgram(
			"skybox", "shaders/skybox.vert", "shaders/skybox.frag",
			kFallbackSkyboxVertexShader, kFallbackSkyboxFragmentShader);
		if (skybox_program == 0) {
			skybox_program_failed = true;
			LOGE("Skybox: failed to create skybox shader program");
			return;
		}
		skybox_projection_loc = glGetUniformLocation(skybox_program, "projection");
		skybox_viewrot_loc = glGetUniformLocation(skybox_program, "viewRot");
		skybox_sampler_loc = glGetUniformLocation(skybox_program, "skybox");
	}
	if (skybox_vao == 0) {
		glGenVertexArrays(1, &skybox_vao);
		glGenBuffers(1, &skybox_vbo);
		glBindVertexArray(skybox_vao);
		glBindBuffer(GL_ARRAY_BUFFER, skybox_vbo);
		glBufferData(GL_ARRAY_BUFFER, sizeof(kSkyboxCubeVertices), kSkyboxCubeVertices, GL_STATIC_DRAW);
		glEnableVertexAttribArray(0);
		glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), BUFFER_OFFSET(0));
		glBindVertexArray(0);
		glBindBuffer(GL_ARRAY_BUFFER, 0);
	}
}

bool GL3SceneGraphRenderer::loadSkyboxCubemap(const std::string& dir) {
	if (skybox_texture != 0) {
		glDeleteTextures(1, &skybox_texture);
		skybox_texture = 0;
	}
	skybox_loaded_dir = dir;

	AssetManager* mgr = skybox_asset_manager;
#if !defined(__ANDROID__)
	std::unique_ptr<AssetManager> owned;
	if (!mgr) {
		owned.reset(new AssetManager());
		mgr = owned.get();
	}
#endif
	if (!mgr) {
		LOGE("Skybox: no asset manager available to load '%s'", dir.c_str());
		return false;
	}

	GLuint tex = 0;
	glGenTextures(1, &tex);
	glBindTexture(GL_TEXTURE_CUBE_MAP, tex);
	bool ok = true;
	for (int face = 0; face < 6 && ok; ++face) {
		Image* img = nullptr;
		for (const char* ext : kSkyboxFaceExtensions) {
			const std::string path = dir + "/" + kSkyboxFaceNames[face] + ext;
			Image* candidate = new Image(path.c_str(), mgr);
			if (candidate->data != nullptr && candidate->w > 0 && candidate->h > 0) {
				img = candidate;
				break;
			}
			delete candidate;
		}
		if (!img) {
			LOGE("Skybox: missing cubemap face '%s/%s(.jpg|.png)'", dir.c_str(), kSkyboxFaceNames[face]);
			ok = false;
			break;
		}
		GLenum format = GL_RGB;
		if (img->comp == 4) format = GL_RGBA;
		else if (img->comp == 1) format = GL_RED;
		glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, 0, static_cast<GLint>(format),
		             img->w, img->h, 0, format, GL_UNSIGNED_BYTE, img->data);
		delete img;
	}

	if (!ok) {
		glBindTexture(GL_TEXTURE_CUBE_MAP, 0);
		glDeleteTextures(1, &tex);
		return false;
	}

	// No mipmaps; clamp on S, T and R to avoid seams at face edges.
	glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
	glBindTexture(GL_TEXTURE_CUBE_MAP, 0);

	skybox_texture = tex;
	LOGI("Skybox: loaded cubemap from '%s'", dir.c_str());
	return true;
}

void GL3SceneGraphRenderer::drawSkybox(Camera* camera) {
	if (skybox_dir.empty() || camera == nullptr) {
		return;
	}
	// Never draw the sky into an off-screen framebuffer (e.g. a shadow-map depth pass).
	GLint bound_fbo = 0;
	glGetIntegerv(GL_FRAMEBUFFER_BINDING, &bound_fbo);
	if (bound_fbo != 0) {
		return;
	}

	if (skybox_loaded_dir != skybox_dir) {
		loadSkyboxCubemap(skybox_dir);
	}
	if (skybox_texture == 0) {
		return; // faces missing: keep the plain clear colour
	}
	ensureSkyboxResources();
	if (skybox_program == 0 || skybox_vao == 0) {
		return;
	}

	// Save state we change.
	GLint prev_program = 0, prev_vao = 0, prev_depth_func = GL_LESS, prev_active_tex = GL_TEXTURE0;
	glGetIntegerv(GL_CURRENT_PROGRAM, &prev_program);
	glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prev_vao);
	glGetIntegerv(GL_DEPTH_FUNC, &prev_depth_func);
	glGetIntegerv(GL_ACTIVE_TEXTURE, &prev_active_tex);
	GLboolean depth_mask = GL_TRUE;
	glGetBooleanv(GL_DEPTH_WRITEMASK, &depth_mask);
	const GLboolean cull_enabled = glIsEnabled(GL_CULL_FACE);
	const GLboolean depth_enabled = glIsEnabled(GL_DEPTH_TEST);

	glEnable(GL_DEPTH_TEST);
	glDepthFunc(GL_LEQUAL);
	glDepthMask(GL_FALSE);
	if (cull_enabled) glDisable(GL_CULL_FACE);

	// Strip translation: rotation-only view so the sky stays centred on the camera.
	const glm::mat4 view_rot = glm::mat4(glm::mat3(camera->modelview_matrix));

	glUseProgram(skybox_program);
	if (skybox_projection_loc >= 0) {
		glUniformMatrix4fv(skybox_projection_loc, 1, GL_FALSE, glm::value_ptr(camera->projection_matrix));
	}
	if (skybox_viewrot_loc >= 0) {
		glUniformMatrix4fv(skybox_viewrot_loc, 1, GL_FALSE, glm::value_ptr(view_rot));
	}
	glActiveTexture(GL_TEXTURE0);
	glBindTexture(GL_TEXTURE_CUBE_MAP, skybox_texture);
	glBindTexture(GL_TEXTURE_CUBE_MAP, skybox_texture);
	if (skybox_sampler_loc >= 0) {
		glUniform1i(skybox_sampler_loc, 0);
	}

	glBindVertexArray(skybox_vao);
	glDrawArrays(GL_TRIANGLES, 0, 36);
	glBindVertexArray(static_cast<GLuint>(prev_vao));

	glBindTexture(GL_TEXTURE_CUBE_MAP, 0);
	glActiveTexture(static_cast<GLenum>(prev_active_tex));

	// Restore depth state.
	glDepthMask(depth_mask);
	glDepthFunc(static_cast<GLenum>(prev_depth_func));
	if (!depth_enabled) glDisable(GL_DEPTH_TEST);
	if (cull_enabled) glEnable(GL_CULL_FACE);
	glUseProgram(static_cast<GLuint>(prev_program));
}

void GL3SceneGraphRenderer::onSceneReloaded(std::map<std::string, Image*>& images) {
	// The previous scene's nodes were destroyed; drop buffers cached under their (reusable) addresses.
	for (auto& pair : vaos) glDeleteVertexArrays(1, &pair.second);
	vaos.clear();
	for (auto& pair : vbos) glDeleteBuffers(1, &pair.second);
	vbos.clear();
	for (auto& pair : ibos) glDeleteBuffers(1, &pair.second);
	ibos.clear();

	// Upload textures of the new scene that are not on the GPU yet (same ownership rules as the constructor).
	for (auto it = images.begin(); it != images.end(); ++it) {
		if (it->second && texture_ids.find(it->first) == texture_ids.end()) {
			texture_ids.insert(std::make_pair(it->first, it->second->loadTexture()));
		}
		delete it->second;
		it->second = nullptr;
	}
	images.clear();
	glBindVertexArray(0);
}
