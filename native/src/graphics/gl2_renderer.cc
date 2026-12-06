// Copyright (C) 2017-2026 Chris Liebert

#include "graphics/gl_code.h"
#include "graphics/scene_graph.h"
#include "graphics/gl2_renderer.h"

#include <algorithm>
#include <glm/gtc/matrix_inverse.hpp>

namespace {

const glm::vec3 kLightWorld(22.0f, 44.0f, 28.0f);

} // namespace

void GL2SceneGraphRenderer::uploadModelUniforms(const glm::mat4& model) {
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

bool GL2SceneGraphRenderer::isSphereVisible(const GeometryNode* geometry_node) const {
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

void GL2SceneGraphRenderer::walk_init_buffers(Node* node) {
	if(node == 0) return;
	if(node->type == NodeType::Geometry) {
		GeometryNode* geometry_node = (GeometryNode*) node;
		assert(geometry_node);
		if(vbos.find(geometry_node) == vbos.end()) {
			GLuint vbo;
			glGenBuffers(1, &vbo);
			glBindBuffer(GL_ARRAY_BUFFER, vbo);
			glBufferData(GL_ARRAY_BUFFER, sizeof(Vertex) * geometry_node->vertex_data.size(),
					geometry_node->vertex_data.data(), GL_STATIC_DRAW);
			glBindBuffer(GL_ARRAY_BUFFER, 0);
			vbos.insert(std::make_pair(geometry_node, vbo));

			GLuint ibo;
			glGenBuffers(1, &ibo);
			glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibo);
			glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(GLuint) * geometry_node->index_data.size(),
					geometry_node->index_data.data(), GL_STATIC_DRAW);
			glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);

			ibos.insert(std::make_pair(geometry_node, ibo));
		}
	}
	for(std::vector<Node*>::iterator it = node->children.begin(); it!=node->children.end(); ++it) {
		Node* child = *it;
		walk_init_buffers(child);
	}
}

void GL2SceneGraphRenderer::walk_render(Node* node) {
	walk_render(node, glm::mat4(1.0f));
}

void GL2SceneGraphRenderer::walk_render(Node* node, const glm::mat4& parent_model) {
	if(node == nullptr) return;
	glm::mat4 current_model = parent_model;
	if(node->type == NodeType::Geometry) {
		GeometryNode* geometry_node = (GeometryNode*) node;
		assert(geometry_node);
		current_model_matrix = current_model;
		if(!isSphereVisible(geometry_node)) {
			++render_stats.culled_nodes;
		} else if(vbos.find(geometry_node) != vbos.end()) {
			uploadModelUniforms(current_model);
			GLuint vbo = vbos[geometry_node];
			GLuint ibo = ibos[geometry_node];
			glBindBuffer(GL_ARRAY_BUFFER, vbo);
			glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibo);
			glEnableVertexAttribArray(0);
			glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), BUFFER_OFFSET(0));
			glEnableVertexAttribArray(1);
			glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex),	BUFFER_OFFSET(3 * sizeof(float)));
			glEnableVertexAttribArray(2);
			glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex),	BUFFER_OFFSET(6 * sizeof(float)));
			glDrawElements(GL_TRIANGLES, (GLsizei)geometry_node->index_data.size(), GL_UNSIGNED_INT, BUFFER_OFFSET(0));
			++render_stats.rendered_nodes;
			++render_stats.draw_calls;
			glDisableVertexAttribArray(2);
			glDisableVertexAttribArray(1);
			glDisableVertexAttribArray(0);
			glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
			glBindBuffer(GL_ARRAY_BUFFER, 0);
		}
	} else if(node->type == NodeType::Material) {
		MaterialNode* material_node = (MaterialNode*) node;
		assert(material_node);
		GLuint texture_id = default_texture_id;
		if(!material_node->diffuse_texture.empty()) {
			std::map<std::string, GLuint>::iterator texture_id_itr = texture_ids.find(material_node->diffuse_texture);
			if(texture_id_itr != texture_ids.end()) {
				texture_id = texture_id_itr->second;
			}
		}
		glActiveTexture(GL_TEXTURE0);
		glBindTexture(GL_TEXTURE_2D, texture_id);
	} else if(node->type == NodeType::Transform) {
		TransformNode* tn = (TransformNode*) node;
		assert(tn);
		current_model = parent_model * tn->matrix;
	}
	for(std::vector<Node*>::iterator it = node->children.begin(); it!=node->children.end(); ++it) {
		Node* child = *it;
		walk_render(child, current_model);
	}
}

GL2SceneGraphRenderer::GL2SceneGraphRenderer(std::map<std::string, Image*>& images) {
	default_texture_id = 0;
	matrix_uniform_location = -1;
	projection_uniform_location = -1;
	modelview_uniform_location = -1;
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
		"#version 100\n"
		"attribute highp vec3 vPosition;\n"
		"attribute highp vec3 vNormal;\n"
		"attribute highp vec2 vTexCoord;\n"
		"uniform highp mat4 projection;\n"
		"uniform highp mat4 modelview;\n"
		"uniform highp mat4 matrix;\n"
		"uniform highp mat3 normalMatrix;\n"
		"varying highp vec3 fragPos;\n"
		"varying highp vec3 normal;\n"
		"varying highp vec3 worldPos;\n"
		"varying highp vec3 worldNormal;\n"
		"varying highp vec2 texcoord;\n"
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
		"#version 100\n"
		"precision mediump float;\n"
		"varying highp vec3 fragPos;\n"
		"varying highp vec3 normal;\n"
		"varying highp vec3 worldPos;\n"
		"varying highp vec3 worldNormal;\n"
		"varying highp vec2 texcoord;\n"
		"uniform highp vec3 lightPos;\n"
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
		"	vec4 texColor = texture2D(diffuseTexture, texcoord);\n"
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
		"	gl_FragColor = vec4(mix(litColor, fogColor, fogFactor),\n"
		"		texColor.a);\n"
		"}\n";

	shader_program = createProgram(vertex_shader_src, fragment_shader_src);
	if (shader_program != 0) {
		matrix_uniform_location = glGetUniformLocation(shader_program, "matrix");
		projection_uniform_location = glGetUniformLocation(shader_program, "projection");
		modelview_uniform_location = glGetUniformLocation(shader_program, "modelview");
		normal_matrix_uniform_location = glGetUniformLocation(shader_program, "normalMatrix");
		light_pos_uniform_location = glGetUniformLocation(shader_program, "lightPos");
		diffuse_texture_uniform_location = glGetUniformLocation(shader_program, "diffuseTexture");
	}
}

GL2SceneGraphRenderer::~GL2SceneGraphRenderer() {
	if(shader_program) {
		glDeleteProgram(shader_program);
		shader_program = 0;
	}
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
	if(default_texture_id) {
		glDeleteTextures(1, &default_texture_id);
		default_texture_id = 0;
	}
	glBindTexture(GL_TEXTURE_2D, 0);
	glBindBuffer(GL_ARRAY_BUFFER, 0);
	glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
	glUseProgram(0);
}

void GL2SceneGraphRenderer::render(Node* node, Camera* camera) {
	render_stats = {};
	if(nullptr == node || nullptr == camera || shader_program == 0) return;
	glUseProgram(shader_program);
	walk_init_buffers(node);
	glClearColor(0.55f, 0.68f, 0.82f, 1.0f);
	glClear(GL_DEPTH_BUFFER_BIT | GL_COLOR_BUFFER_BIT);
	glEnable(GL_DEPTH_TEST);
	glEnable(GL_CULL_FACE);
	glCullFace(GL_BACK);

	frame_modelview = camera->modelview_matrix;
	frustum.update(camera->projection_matrix * frame_modelview);
	if (projection_uniform_location >= 0) {
		glUniformMatrix4fv(projection_uniform_location, 1, GL_FALSE,
				glm::value_ptr(camera->projection_matrix));
	}
	if (modelview_uniform_location >= 0) {
		glUniformMatrix4fv(modelview_uniform_location, 1, GL_FALSE,
				glm::value_ptr(frame_modelview));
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

	glBindTexture(GL_TEXTURE_2D, 0);
	glBindBuffer(GL_ARRAY_BUFFER, 0);
	glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
	glUseProgram(0);
}

IRenderer::RenderStats GL2SceneGraphRenderer::getRenderStats() const {
	return render_stats;
}
