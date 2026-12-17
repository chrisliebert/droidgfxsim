// Copyright (C) 2017-2026 Chris Liebert

#ifndef _GL3_RENDERER_H_
#define _GL3_RENDERER_H_

#include "graphics/renderer_interface.h"
#include "graphics/scene_graph.h"
#include "graphics/Frustum.h"
#include "graphics/shadow_map.h"
#include <map>
#include <string>

class AssetManager;
class ShaderManager;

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

	// Cubemap skybox
	AssetManager* skybox_asset_manager = nullptr;
	std::string skybox_dir;          // requested directory (empty = no skybox)
	std::string skybox_loaded_dir;   // directory currently uploaded to skybox_texture
	GLuint skybox_texture = 0;
	GLuint skybox_program = 0;
	GLuint skybox_vao = 0;
	GLuint skybox_vbo = 0;
	GLint skybox_projection_loc = -1;
	GLint skybox_viewrot_loc = -1;
	GLint skybox_sampler_loc = -1;
	bool skybox_program_failed = false;
	ShaderManager* skybox_shader_manager = nullptr;

	// Directional-light shadow mapping (ported from sdlgl3-wavefront's OpenGLBackend): a depth pass
	// from the sun into shadow_map, then 16-tap Poisson PCF in the main pass. Skipped entirely while
	// droidgfxsim::shadowsEnabled() is false.
	ShadowMap shadow_map;
	bool shadow_map_failed = false;
	glm::mat4 light_space_matrix = glm::mat4(1.0f);
	GLint light_space_uniform_location = -1;
	GLint shadow_map_uniform_location = -1;
	GLint shadows_enabled_uniform_location = -1;
	GLint light_dir_world_uniform_location = -1;
	bool renderShadowPass(Node* node, Camera* camera);
	void walk_depth(Node* node, const glm::mat4& parent_model);

	void ensureSkyboxResources();
	bool loadSkyboxCubemap(const std::string& dir);
	void drawSkybox(Camera* camera);

	void uploadModelUniforms(const glm::mat4& model);
	bool isSphereVisible(const GeometryNode* geometry_node) const;
	void walk_init_buffers(Node* node);
	void walk_render(Node* node);
	void walk_render(Node* node, const glm::mat4& parent_model);
public:
	GL3SceneGraphRenderer(std::map<std::string, Image*>& texture_names);
	virtual ~GL3SceneGraphRenderer() override;
	virtual void render(Node* node, Camera* camera) override;
	virtual void setSkyboxDirectory(const std::string& dir) override;
	virtual void setSkyboxAssetManager(AssetManager* mgr) override;
	virtual void onSceneReloaded(std::map<std::string, Image*>& images) override;
	virtual RenderStats getRenderStats() const override;
};

#endif // _GL3_RENDERER_H_
