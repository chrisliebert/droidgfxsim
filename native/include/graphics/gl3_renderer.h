// Copyright (C) 2017-2026 Chris Liebert

#ifndef _GL3_RENDERER_H_
#define _GL3_RENDERER_H_

#include "graphics/renderer_interface.h"
#include "graphics/scene_graph.h"
#include "graphics/Frustum.h"
#include <map>
#include <string>

using namespace scenegraph;

class GL3SceneGraphRenderer : public IRenderer {
protected:
	GLuint shader_program;
	GLuint uniform_transform_buffer_id, binding_point_index, transform_block_id;
	GLint uniform_transform_buffer_block_size;
	std::map<GeometryNode*, GLuint> vaos;
	std::map<GeometryNode*, GLuint> vbos;
	std::map<GeometryNode*, GLuint> ibos;
	std::map<std::string, GLuint> texture_ids;
	GLint matrix_uniform_location;
	GLint normal_matrix_uniform_location;
	GLint light_pos_uniform_location;
	GLint diffuse_texture_uniform_location;
	GLuint default_texture_id;
	Frustum frustum;
	glm::mat4 current_model_matrix;
	glm::mat4 frame_modelview;
	RenderStats render_stats;

	void uploadModelUniforms(const glm::mat4& model);
	bool isSphereVisible(const GeometryNode* geometry_node) const;
	void walk_init_buffers(Node* node);
	void walk_render(Node* node);
	void walk_render(Node* node, const glm::mat4& parent_model);
public:
	GL3SceneGraphRenderer(std::map<std::string, Image*>& texture_names);
	virtual ~GL3SceneGraphRenderer() override;
	virtual void render(Node* node, Camera* camera) override;
	virtual RenderStats getRenderStats() const override;
};

#endif // _GL3_RENDERER_H_
