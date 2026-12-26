#pragma once

#include <string>

#include "dice/gfx/gl.h"
#include "dice/gfx/mesh_data.h"
#include "dice/gfx/pip_atlas.h"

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

} // namespace dice::gfx
