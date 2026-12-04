/***************************************************************************
    VR arcade cabinet scene. See vr_scene.hpp.
***************************************************************************/

#ifdef CB_OPENXR

#include "vr/vr_scene.hpp"
#include "vr/cabinet.hpp"
#include "vr/skybox.hpp"

#include <SDL.h>
#include <GLES3/gl3.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#ifndef GL_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_TEXTURE_MAX_ANISOTROPY_EXT 0x84FE
#endif

namespace vr
{
namespace scene
{
namespace
{
    const char* CACHE_FILE = "cabinet.cache";
    const int MAX_TEXTURE = 1024;

    std::atomic<int> g_status{ NONE };
    std::mutex g_lock;
    std::unique_ptr<cabinet::Model> g_model;   // loaded, waiting for upload
    std::string g_message;

    // GPU side
    struct GpuBatch
    {
        GLint first = 0;
        GLsizei count = 0;
        GLuint tex = 0;
        float color[4] = { 1, 1, 1, 1 };
        bool blend = false;    // see-through: drawn last, far to near
        bool cutout = false;   // textured decal with transparent parts: drawn
                               // with the solid parts, edges by alpha-to-coverage
        uint8_t kind = 0;
        float centre[3] = { 0, 0, 0 };
    };
    bool g_uploaded = false;
    GLuint g_vbo = 0, g_vao = 0, g_prog = 0;
    std::vector<GLuint> g_textures;
    std::vector<GpuBatch> g_batches;
    float g_wheel_centre[3] = { 0, 0, 0 }, g_wheel_axis[3] = { 0, 0, 1 };
    float g_screen_uv[4] = { 0, 0, 1, 1 };
    GLint u_view_proj = -1, u_model = -1, u_mode = -1, u_color = -1, u_tex = -1,
          u_screen = -1, u_eye = -1, u_crop = -1, u_eye_pos = -1, u_room = -1,
          u_floor_centre = -1, u_background = -1, u_alpha_cut = -1;
    GLint g_floor_first = -1;            // floor quad, after the model's vertices
    float g_floor_centre[3] = { 0, 0, 0 };

    const char* VS = R"(#version 300 es
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec3 a_nrm;
layout(location = 2) in vec2 a_uv;
uniform mat4 u_view_proj;
uniform mat4 u_model;
out vec3 v_nrm;
out vec2 v_uv;
out vec3 v_world;
void main()
{
    v_nrm = mat3(u_model) * a_nrm;
    v_uv = a_uv;
    vec4 w = u_model * vec4(a_pos, 1.0);
    v_world = w.xyz;
    gl_Position = u_view_proj * w;
}
)";

    const char* FS = R"(#version 300 es
precision mediump float;
in vec3 v_nrm;
in vec2 v_uv;
in vec3 v_world;
uniform int u_mode;          // 0 colour, 1 texture, 2 game screen, 3 floor
uniform vec3 u_eye_pos;
uniform float u_room;        // room light 0..1
uniform vec3 u_floor_centre;
uniform vec3 u_background;
uniform float u_alpha_cut;
uniform vec4 u_color;
uniform sampler2D u_tex;
uniform vec4 u_screen;       // monitor picture's uv rectangle in the model
uniform vec4 u_eye;          // this eye's part of the game image
uniform float u_crop;
out vec4 o_color;
void main()
{
    if (u_mode == 2)
    {
        vec2 s = clamp((v_uv - u_screen.xy) / (u_screen.zw - u_screen.xy), 0.0, 1.0);
        s.x = 0.5 + (s.x - 0.5) * u_crop;
        o_color = vec4(texture(u_tex, u_eye.xy + s * u_eye.zw).rgb, 1.0);
        return;
    }
    if (u_mode == 3)
    {
        // Floor: a soft pool of light under the cabinet fading into the room.
        float r = length(v_world.xz - u_floor_centre.xz);
        float pool = 1.0 - smoothstep(0.4, 3.2, r);
        vec3 floor_col = vec3(0.10, 0.10, 0.12) * (0.4 + 1.2 * u_room);
        o_color = vec4(mix(u_background, floor_col, pool), 1.0);
        return;
    }
    vec4 base = u_color;
    if (u_mode == 1) base *= texture(u_tex, v_uv);
    if (base.a < u_alpha_cut) discard;
    vec3 n = normalize(v_nrm);
    vec3 v = normalize(u_eye_pos - v_world);
    if (dot(n, v) < 0.0) n = -n;
    vec3 l1 = normalize(vec3(0.25, 0.85, 0.55));   // key: above, behind the player
    vec3 l2 = normalize(vec3(-0.6, 0.25, 0.4));    // fill: left
    vec3 l3 = normalize(vec3(0.7, 0.35, -0.6));    // rim: right, from the front
    float light = (0.22 + 0.22 * u_room)
                + (0.40 + 0.20 * u_room) * max(dot(n, l1), 0.0)
                + 0.20 * max(dot(n, l2), 0.0)
                + 0.15 * u_room * max(dot(n, l3), 0.0)
                + 0.10 * max(dot(n, vec3(0.0, 0.0, 1.0)), 0.0);
    // Glossy highlights, so black plastic still shows its shape.
    float spec = pow(max(dot(n, normalize(l1 + v)), 0.0), 32.0) * 0.30
               + pow(max(dot(n, normalize(l2 + v)), 0.0), 24.0) * 0.12
               + pow(max(dot(n, normalize(l3 + v)), 0.0), 24.0) * 0.18 * u_room;
    vec3 rgb = base.rgb * min(light, 1.2) + vec3(spec * (0.5 + 0.5 * u_room))
             + vec3(0.012, 0.012, 0.016) * u_room;   // a little bounce light
    o_color = vec4(rgb, base.a);
}
)";

    // A GL extension is offered by the current context.
    bool has_gl_ext(const char* name)
    {
        GLint n = 0;
        glGetIntegerv(GL_NUM_EXTENSIONS, &n);
        for (GLint i = 0; i < n; ++i)
        {
            const char* e = reinterpret_cast<const char*>(glGetStringi(GL_EXTENSIONS, static_cast<GLuint>(i)));
            if (e && std::strcmp(e, name) == 0) return true;
        }
        return false;
    }

    GLuint compile(GLenum type, const char* src)
    {
        GLuint s = glCreateShader(type);
        glShaderSource(s, 1, &src, nullptr);
        glCompileShader(s);
        GLint ok = 0;
        glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
        if (!ok)
        {
            char log[1024];
            glGetShaderInfoLog(s, sizeof(log), nullptr, log);
            SDL_Log("VR cabinet: shader error: %s", log);
            glDeleteShader(s);
            return 0;
        }
        return s;
    }

    bool build_program()
    {
        GLuint vs = compile(GL_VERTEX_SHADER, VS), fs = compile(GL_FRAGMENT_SHADER, FS);
        if (!vs || !fs) return false;
        g_prog = glCreateProgram();
        glAttachShader(g_prog, vs);
        glAttachShader(g_prog, fs);
        glLinkProgram(g_prog);
        glDeleteShader(vs);
        glDeleteShader(fs);
        GLint ok = 0;
        glGetProgramiv(g_prog, GL_LINK_STATUS, &ok);
        if (!ok)
        {
            SDL_Log("VR cabinet: shader link failed");
            glDeleteProgram(g_prog);
            g_prog = 0;
            return false;
        }
        u_view_proj = glGetUniformLocation(g_prog, "u_view_proj");
        u_model = glGetUniformLocation(g_prog, "u_model");
        u_mode = glGetUniformLocation(g_prog, "u_mode");
        u_color = glGetUniformLocation(g_prog, "u_color");
        u_tex = glGetUniformLocation(g_prog, "u_tex");
        u_screen = glGetUniformLocation(g_prog, "u_screen");
        u_eye = glGetUniformLocation(g_prog, "u_eye");
        u_crop = glGetUniformLocation(g_prog, "u_crop");
        u_eye_pos = glGetUniformLocation(g_prog, "u_eye_pos");
        u_room = glGetUniformLocation(g_prog, "u_room");
        u_floor_centre = glGetUniformLocation(g_prog, "u_floor_centre");
        u_background = glGetUniformLocation(g_prog, "u_background");
        u_alpha_cut = glGetUniformLocation(g_prog, "u_alpha_cut");
        return true;
    }

    void loader()
    {
        const std::string source = cabinet::find_source("");
        if (source.empty())
        {
            std::lock_guard<std::mutex> l(g_lock);
            g_message = "NO CABINET MODEL FOUND";
            g_status = NONE;
            return;
        }
        SDL_Log("VR cabinet: model %s", source.c_str());
        std::string error;
        if (!cabinet::cache_current(source, CACHE_FILE))
        {
            const Uint64 t0 = SDL_GetTicks64();
            if (!cabinet::import(source, CACHE_FILE, MAX_TEXTURE, error))
            {
                SDL_Log("VR cabinet: import failed: %s", error.c_str());
                std::lock_guard<std::mutex> l(g_lock);
                g_message = "CABINET IMPORT FAILED";
                g_status = FAILED;
                return;
            }
            SDL_Log("VR cabinet: converted in %.1f s", (SDL_GetTicks64() - t0) / 1000.0);
        }
        auto m = std::make_unique<cabinet::Model>();
        if (!cabinet::load_cache(CACHE_FILE, *m))
        {
            std::remove(CACHE_FILE);   // re-import next time
            std::lock_guard<std::mutex> l(g_lock);
            g_message = "CABINET CACHE DAMAGED";
            g_status = FAILED;
            return;
        }
        SDL_Log("VR cabinet: %zu triangles, %zu textures, wheel %s, screen %s", m->verts.size() / 24,
                m->textures.size(), m->has_wheel ? "yes" : "no", m->has_screen ? "yes" : "no");
        std::lock_guard<std::mutex> l(g_lock);
        g_model = std::move(m);
        g_status = READY;
    }

    bool upload()
    {
        std::unique_ptr<cabinet::Model> m;
        {
            std::lock_guard<std::mutex> l(g_lock);
            m = std::move(g_model);
        }
        if (!m) return false;
        if (!build_program()) return false;

        GLint prev_tex = 0, prev_buf = 0, prev_vao = 0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &prev_tex);
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prev_buf);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prev_vao);

        const bool aniso = has_gl_ext("GL_EXT_texture_filter_anisotropic");
        g_textures.assign(m->textures.size(), 0);
        if (!g_textures.empty()) glGenTextures(static_cast<GLsizei>(g_textures.size()), g_textures.data());
        for (size_t i = 0; i < m->textures.size(); ++i)
        {
            const cabinet::Texture& t = m->textures[i];
            glBindTexture(GL_TEXTURE_2D, g_textures[i]);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, t.w, t.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, t.rgba.data());
            glGenerateMipmap(GL_TEXTURE_2D);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
            if (aniso) glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, 4.0f);
        }

        // Floor: a large square under the cabinet, just below its lowest point.
        {
            float lo[3] = { 1e9f, 1e9f, 1e9f }, hi[3] = { -1e9f, -1e9f, -1e9f };
            for (size_t i = 0; i + 7 < m->verts.size(); i += 8)
                for (int k = 0; k < 3; ++k)
                {
                    lo[k] = std::min(lo[k], m->verts[i + k]);
                    hi[k] = std::max(hi[k], m->verts[i + k]);
                }
            const float y = lo[1] - 0.002f, cx = (lo[0] + hi[0]) * 0.5f, cz = (lo[2] + hi[2]) * 0.5f, e = 8.0f;
            g_floor_centre[0] = cx; g_floor_centre[1] = y; g_floor_centre[2] = cz;
            const float quad[6][2] = { { -e, e }, { e, e }, { e, -e }, { -e, e }, { e, -e }, { -e, -e } };
            g_floor_first = static_cast<GLint>(m->verts.size() / 8);
            for (const auto& q : quad)
            {
                const float v[8] = { cx + q[0], y, cz + q[1], 0, 1, 0, 0, 0 };
                m->verts.insert(m->verts.end(), v, v + 8);
            }
        }

        glGenVertexArrays(1, &g_vao);
        glBindVertexArray(g_vao);
        glGenBuffers(1, &g_vbo);
        glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(m->verts.size() * sizeof(float)), m->verts.data(), GL_STATIC_DRAW);
        const GLsizei stride = 8 * sizeof(float);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(0));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(3 * sizeof(float)));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(6 * sizeof(float)));
        glBindVertexArray(static_cast<GLuint>(prev_vao));
        glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(prev_buf));
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(prev_tex));

        g_batches.clear();
        for (const cabinet::Batch& b : m->batches)
        {
            GpuBatch g;
            g.first = static_cast<GLint>(b.first);
            g.count = static_cast<GLsizei>(b.count);
            g.tex = b.tex >= 0 ? g_textures[b.tex] : 0;
            for (int k = 0; k < 4; ++k) g.color[k] = b.color[k];
            g.cutout = b.blend != 0 && b.tex >= 0;
            g.blend = b.blend != 0 && !g.cutout;
            g.kind = b.kind;
            double c[3] = { 0, 0, 0 };
            for (uint32_t v = 0; v < b.count; ++v)
                for (int k = 0; k < 3; ++k) c[k] += m->verts[(b.first + v) * 8 + k];
            for (int k = 0; k < 3; ++k) g.centre[k] = b.count ? static_cast<float>(c[k] / b.count) : 0.0f;
            g_batches.push_back(g);
        }
        for (int k = 0; k < 3; ++k) { g_wheel_centre[k] = m->wheel_centre[k]; g_wheel_axis[k] = m->wheel_axis[k]; }
        for (int k = 0; k < 4; ++k) g_screen_uv[k] = m->screen_uv[k];
        g_uploaded = true;
        SDL_Log("VR cabinet: uploaded to GPU");
        return true;
    }

    // Column-major 4x4 helpers
    void mat_mul(const float* a, const float* b, float* out)
    {
        float r[16];
        for (int c = 0; c < 4; ++c)
            for (int row = 0; row < 4; ++row)
            {
                float s = 0;
                for (int k = 0; k < 4; ++k) s += a[k * 4 + row] * b[c * 4 + k];
                r[c * 4 + row] = s;
            }
        std::memcpy(out, r, sizeof(r));
    }

    // Rotation by angle (radians) about an axis through a point.
    void rotation_about(const float* axis, const float* point, float angle, float* out)
    {
        const float x = axis[0], y = axis[1], z = axis[2];
        const float c = std::cos(angle), s = std::sin(angle), t = 1 - c;
        const float R[9] = { t * x * x + c, t * x * y + s * z, t * x * z - s * y,     // column 0
                             t * x * y - s * z, t * y * y + c, t * y * z + s * x,     // column 1
                             t * x * z + s * y, t * y * z - s * x, t * z * z + c };   // column 2
        for (int col = 0; col < 3; ++col)
        {
            for (int row = 0; row < 3; ++row) out[col * 4 + row] = R[col * 3 + row];
            out[col * 4 + 3] = 0;
        }
        // translation = p - R p
        for (int row = 0; row < 3; ++row)
            out[12 + row] = point[row] - (R[row] * point[0] + R[3 + row] * point[1] + R[6 + row] * point[2]);
        out[15] = 1;
    }
    // --- Skybox ----------------------------------------------------------
    std::atomic<int> g_sky_status{ NONE };
    std::unique_ptr<skybox::Image> g_sky_image;   // loaded, waiting for upload
    GLuint g_sky_tex = 0, g_sky_prog = 0, g_sky_vao = 0;
    GLint us_inv = -1, us_yaw = -1, us_bright = -1, us_tex = -1;

    const char* SKY_VS = R"(#version 300 es
out vec2 v_ndc;
void main()
{
    // One triangle covering the screen.
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2)) * 2.0 - 1.0;
    v_ndc = p;
    gl_Position = vec4(p, 1.0, 1.0);
}
)";

    const char* SKY_FS = R"(#version 300 es
precision highp float;
in vec2 v_ndc;
uniform mat4 u_inv;
uniform vec2 u_yaw;          // cos, sin
uniform float u_bright;
uniform sampler2D u_tex;
out vec4 o_color;
void main()
{
    vec4 far = u_inv * vec4(v_ndc, 1.0, 1.0);
    vec3 d = normalize(far.xyz / far.w);
    d = vec3(u_yaw.x * d.x - u_yaw.y * d.z, d.y, u_yaw.y * d.x + u_yaw.x * d.z);
    const float PI = 3.14159265;
    // Equirectangular: -Z (straight ahead) is the middle of the image.
    vec2 uv = vec2(0.5 + atan(d.x, -d.z) / (2.0 * PI), 0.5 - asin(clamp(d.y, -1.0, 1.0)) / PI);
    o_color = vec4(textureLod(u_tex, uv, 0.0).rgb * u_bright, 1.0);
}
)";

    void sky_loader()
    {
        const std::string source = skybox::find_source("");
        if (source.empty())
        {
            g_sky_status = NONE;
            return;
        }
        SDL_Log("VR skybox: %s", source.c_str());
        auto img = std::make_unique<skybox::Image>();
        std::string error;
#ifdef __ANDROID__
        const int max_width = 4096;   // Quest: memory while decoding
#else
        const int max_width = 8192;   // PC
#endif
        if (!skybox::load(source, max_width, *img, error))
        {
            SDL_Log("VR skybox: %s", error.c_str());
            g_sky_status = FAILED;
            return;
        }
        SDL_Log("VR skybox: %dx%d", img->w, img->h);
        std::lock_guard<std::mutex> l(g_lock);
        g_sky_image = std::move(img);
        g_sky_status = READY;
    }

    bool sky_upload()
    {
        std::unique_ptr<skybox::Image> img;
        {
            std::lock_guard<std::mutex> l(g_lock);
            img = std::move(g_sky_image);
        }
        if (!img) return g_sky_tex != 0;
        GLuint vs = compile(GL_VERTEX_SHADER, SKY_VS), fs = compile(GL_FRAGMENT_SHADER, SKY_FS);
        if (!vs || !fs) return false;
        g_sky_prog = glCreateProgram();
        glAttachShader(g_sky_prog, vs);
        glAttachShader(g_sky_prog, fs);
        glLinkProgram(g_sky_prog);
        glDeleteShader(vs);
        glDeleteShader(fs);
        GLint ok = 0;
        glGetProgramiv(g_sky_prog, GL_LINK_STATUS, &ok);
        if (!ok) { glDeleteProgram(g_sky_prog); g_sky_prog = 0; return false; }
        us_inv = glGetUniformLocation(g_sky_prog, "u_inv");
        us_yaw = glGetUniformLocation(g_sky_prog, "u_yaw");
        us_bright = glGetUniformLocation(g_sky_prog, "u_bright");
        us_tex = glGetUniformLocation(g_sky_prog, "u_tex");
        glGenVertexArrays(1, &g_sky_vao);

        GLint prev = 0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &prev);
        glGenTextures(1, &g_sky_tex);
        glBindTexture(GL_TEXTURE_2D, g_sky_tex);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, img->w, img->h, 0, GL_RGBA, GL_UNSIGNED_BYTE, img->rgba.data());
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(prev));
        SDL_Log("VR skybox: uploaded");
        return true;
    }
}   // namespace

void start_sky_loading()
{
    int expected = NONE;
    if (!g_sky_status.compare_exchange_strong(expected, LOADING)) return;
    std::thread(sky_loader).detach();
}

Status sky_status() { return static_cast<Status>(g_sky_status.load()); }

bool sky_ready_to_draw()
{
    if (g_sky_tex) return true;
    if (g_sky_status != READY) return false;
    if (!sky_upload())
    {
        g_sky_status = FAILED;
        return false;
    }
    return true;
}

void draw_sky(const float inv_view_proj[16], float yaw_degrees, float brightness)
{
    if (!g_sky_tex || !g_sky_prog) return;
    GLint prev_prog = 0, prev_vao = 0, prev_active = 0, prev_tex0 = 0;
    GLboolean depth = glIsEnabled(GL_DEPTH_TEST), cull = glIsEnabled(GL_CULL_FACE), blend = glIsEnabled(GL_BLEND);
    GLboolean depth_mask = GL_TRUE;
    glGetIntegerv(GL_CURRENT_PROGRAM, &prev_prog);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prev_vao);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &prev_active);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &prev_tex0);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &depth_mask);

    glUseProgram(g_sky_prog);
    glBindVertexArray(g_sky_vao);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    glDepthMask(GL_FALSE);
    glUniformMatrix4fv(us_inv, 1, GL_FALSE, inv_view_proj);
    const float a = yaw_degrees * 3.14159265f / 180.0f;
    glUniform2f(us_yaw, std::cos(a), std::sin(a));
    glUniform1f(us_bright, brightness);
    glUniform1i(us_tex, 0);
    glBindTexture(GL_TEXTURE_2D, g_sky_tex);
    glDrawArrays(GL_TRIANGLES, 0, 3);

    glDepthMask(depth_mask);
    if (depth) glEnable(GL_DEPTH_TEST);
    if (cull) glEnable(GL_CULL_FACE);
    if (blend) glEnable(GL_BLEND);
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(prev_tex0));
    glActiveTexture(static_cast<GLenum>(prev_active));
    glBindVertexArray(static_cast<GLuint>(prev_vao));
    glUseProgram(static_cast<GLuint>(prev_prog));
}

void start_loading()
{
    int expected = NONE;
    if (!g_status.compare_exchange_strong(expected, LOADING)) return;
    std::thread(loader).detach();
}

Status status() { return static_cast<Status>(g_status.load()); }

const std::string& message()
{
    std::lock_guard<std::mutex> l(g_lock);
    return g_message;
}

bool ready_to_draw()
{
    if (g_uploaded) return true;
    if (g_status != READY) return false;
    if (!upload())
    {
        g_status = FAILED;
        std::lock_guard<std::mutex> l(g_lock);
        g_message = "CABINET GRAPHICS FAILED";
        return false;
    }
    return true;
}

void draw(const DrawParams& p)
{
    if (!g_uploaded) return;

    // Save the state the game's renderer relies on.
    GLint prev_prog = 0, prev_vao = 0, prev_buf = 0, prev_active = 0, prev_tex0 = 0;
    GLboolean depth = glIsEnabled(GL_DEPTH_TEST), cull = glIsEnabled(GL_CULL_FACE), blend = glIsEnabled(GL_BLEND);
    GLboolean depth_mask = GL_TRUE;
    GLint bsrc_rgb = 0, bdst_rgb = 0, bsrc_a = 0, bdst_a = 0;
    glGetIntegerv(GL_CURRENT_PROGRAM, &prev_prog);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prev_vao);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prev_buf);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &prev_active);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &prev_tex0);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &depth_mask);
    glGetIntegerv(GL_BLEND_SRC_RGB, &bsrc_rgb);
    glGetIntegerv(GL_BLEND_DST_RGB, &bdst_rgb);
    glGetIntegerv(GL_BLEND_SRC_ALPHA, &bsrc_a);
    glGetIntegerv(GL_BLEND_DST_ALPHA, &bdst_a);

    glUseProgram(g_prog);
    glBindVertexArray(g_vao);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    glFrontFace(p.flip_y ? GL_CW : GL_CCW);
    glUniformMatrix4fv(u_view_proj, 1, GL_FALSE, p.view_proj);
    glUniform1i(u_tex, 0);
    glUniform4fv(u_screen, 1, g_screen_uv);
    glUniform4fv(u_eye, 1, p.eye_rect);
    glUniform1f(u_crop, p.crop);
    glUniform3fv(u_eye_pos, 1, p.eye_pos);
    glUniform1f(u_room, p.room_light);
    float bg[3];
    background(p.room_light, bg);
    glUniform3fv(u_background, 1, bg);
    const float floor_world[3] = { g_floor_centre[0] + p.model[12], g_floor_centre[1] + p.model[13],
                                   g_floor_centre[2] + p.model[14] };
    glUniform3fv(u_floor_centre, 1, floor_world);

    float wheel_local[16], wheel_model[16];
    rotation_about(g_wheel_axis, g_wheel_centre, p.wheel_degrees * 3.14159265f / 180.0f, wheel_local);
    mat_mul(p.model, wheel_local, wheel_model);

    // Floor first (opaque, under everything).
    if (g_floor_first >= 0 && p.floor)
    {
        glUniformMatrix4fv(u_model, 1, GL_FALSE, p.model);
        glUniform1i(u_mode, 3);
        glDrawArrays(GL_TRIANGLES, g_floor_first, 6);
    }

    // See-through parts, far to near from this eye, so stacked layers (glass,
    // tinted acrylic) cover each other in the right order.
    std::vector<std::pair<float, const GpuBatch*>> clear;
    for (const GpuBatch& b : g_batches)
        if (b.blend)
        {
            float d2 = 0;
            for (int k = 0; k < 3; ++k)
            {
                const float d = b.centre[k] + p.model[12 + k] - p.eye_pos[k];
                d2 += d * d;
            }
            clear.push_back({ d2, &b });
        }
    std::sort(clear.begin(), clear.end(), [](const auto& x, const auto& y) { return x.first > y.first; });

    int last_model = -1;
    for (int pass = 0; pass < 3; ++pass)
    {
        // 0: solid, 1: decals with cut-outs, 2: see-through
        if (pass == 2)
        {
            glUniform1f(u_alpha_cut, 0.02f);
            glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
            glEnable(GL_BLEND);
            glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
            glDepthMask(GL_FALSE);
        }
        else
        {
            glUniform1f(u_alpha_cut, 0.02f);
            glDisable(GL_BLEND);
            glDepthMask(GL_TRUE);
            if (pass == 1) glEnable(GL_SAMPLE_ALPHA_TO_COVERAGE);
            glUniform1f(u_alpha_cut, pass == 1 ? 0.3f : 0.02f);
        }
        std::vector<const GpuBatch*> list;
        if (pass == 2) for (const auto& c : clear) list.push_back(c.second);
        else
            for (const GpuBatch& b : g_batches)
                if (!b.blend && b.cutout == (pass == 1)) list.push_back(&b);
        for (const GpuBatch* bp : list)
        {
            const GpuBatch& b = *bp;
            const int which = b.kind == cabinet::KIND_WHEEL ? 1 : 0;
            if (which != last_model)
            {
                glUniformMatrix4fv(u_model, 1, GL_FALSE, which ? wheel_model : p.model);
                last_model = which;
            }
            if (b.kind == cabinet::KIND_SCREEN)
            {
                glUniform1i(u_mode, 2);
                glBindTexture(GL_TEXTURE_2D, p.game_tex);
            }
            else
            {
                glUniform1i(u_mode, b.tex ? 1 : 0);
                glUniform4fv(u_color, 1, b.color);
                if (b.tex) glBindTexture(GL_TEXTURE_2D, b.tex);
            }
            glDrawArrays(GL_TRIANGLES, b.first, b.count);
        }
    }

    // Restore.
    glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE);
    glFrontFace(GL_CCW);
    glDepthMask(depth_mask);
    if (depth) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
    if (cull) glEnable(GL_CULL_FACE); else glDisable(GL_CULL_FACE);
    if (blend) glEnable(GL_BLEND); else glDisable(GL_BLEND);
    glBlendFuncSeparate(bsrc_rgb, bdst_rgb, bsrc_a, bdst_a);
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(prev_tex0));
    glActiveTexture(static_cast<GLenum>(prev_active));
    glBindVertexArray(static_cast<GLuint>(prev_vao));
    glBindBuffer(GL_ARRAY_BUFFER, static_cast<GLuint>(prev_buf));
    glUseProgram(static_cast<GLuint>(prev_prog));
}

void background(float room_light, float rgb[3])
{
    rgb[0] = 0.010f + 0.050f * room_light;
    rgb[1] = 0.010f + 0.052f * room_light;
    rgb[2] = 0.015f + 0.065f * room_light;
}

void destroy_gl()
{
    if (g_sky_tex) glDeleteTextures(1, &g_sky_tex);
    if (g_sky_prog) glDeleteProgram(g_sky_prog);
    if (g_sky_vao) glDeleteVertexArrays(1, &g_sky_vao);
    g_sky_tex = g_sky_prog = g_sky_vao = 0;
    if (!g_uploaded) return;
    if (!g_textures.empty()) glDeleteTextures(static_cast<GLsizei>(g_textures.size()), g_textures.data());
    g_textures.clear();
    if (g_vbo) glDeleteBuffers(1, &g_vbo);
    if (g_vao) glDeleteVertexArrays(1, &g_vao);
    if (g_prog) glDeleteProgram(g_prog);
    g_vbo = g_vao = g_prog = 0;
    g_batches.clear();
    g_uploaded = false;
}
}   // namespace scene
}   // namespace vr

#endif // CB_OPENXR
