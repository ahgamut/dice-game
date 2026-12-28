#pragma once

#include <string>

#include "dice/gfx/gl.h"
#include "dice/gfx/mesh_data.h"
#include "dice/gfx/label_atlas.h"

namespace dice::gfx {

// Compiles and links a program from GLSL bodies. The right #version line
// (330 core on desktop, 300 es on the web) is prepended, so shaders must stay
// within the common subset. Returns 0 and fills `log` on failure.
GLuint buildProgram(const char* vertexBody, const char* fragmentBody, std::string& log);

// Mesh uploaded to the GPU, laid out as gfx::Vertex (locations 0..3).
class GlMesh {
public:
    GlMesh() = default;
    GlMesh(const GlMesh&) = delete;
    GlMesh& operator=(const GlMesh&) = delete;
    ~GlMesh() { destroy(); }

    void upload(const MeshData& data);
    void draw() const;
    void destroy();

private:
    GLuint vao_ = 0, vbo_ = 0, ibo_ = 0;
    GLsizei count_ = 0;
};

// Single-channel (R8) texture with mipmaps.
GLuint uploadR8Texture(const Image& image);

// Depth-only render target for shadow mapping: a DEPTH_COMPONENT24 texture
// set up for hardware depth comparison (sample it with sampler2DShadow;
// LINEAR filtering gives 2x2 PCF per tap). Valid in GL 3.3 and GLES 3.0.
class ShadowMap {
public:
    ShadowMap() = default;
    ShadowMap(const ShadowMap&) = delete;
    ShadowMap& operator=(const ShadowMap&) = delete;
    ~ShadowMap() { destroy(); }

    // Returns false and fills `error` if the framebuffer is incomplete.
    bool create(int size, std::string& error);
    void destroy();

    // Binds the framebuffer and viewport and clears depth. The caller
    // restores its own framebuffer and viewport afterwards.
    void beginPass() const;

    GLuint texture() const { return texture_; }
    int size() const { return size_; }

private:
    GLuint fbo_ = 0, texture_ = 0;
    int size_ = 0;
};

} // namespace dice::gfx
