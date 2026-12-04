/***************************************************************************
    VR arcade cabinet model: Collada import and cache. See cabinet.hpp.
***************************************************************************/

#include "vr/cabinet.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <filesystem>
#include <set>

#include <tinyxml2.h>
#include "miniz.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_HDR   // skybox panoramas (skybox.cpp)
#define STBI_NO_STDIO
#include "stb_image.h"

namespace cabinet
{
namespace
{
    using tinyxml2::XMLElement;

    const char CACHE_MAGIC[8] = { 'C', 'B', 'C', 'A', 'B', 'I', 'N', '2' };

    // --------------------------------------------------------------------
    // Small helpers
    // --------------------------------------------------------------------
    std::string lower(std::string s)
    {
        for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    }

    bool ends_with(const std::string& s, const char* suffix)
    {
        const size_t n = std::strlen(suffix);
        return s.size() >= n && lower(s.substr(s.size() - n)) == suffix;
    }

    std::string dir_of(const std::string& p)
    {
        const size_t i = p.find_last_of("/\\");
        return i == std::string::npos ? std::string() : p.substr(0, i + 1);
    }

    std::string base_of(const std::string& p)
    {
        const size_t i = p.find_last_of("/\\");
        return i == std::string::npos ? p : p.substr(i + 1);
    }

    std::string url_decode(const std::string& s)
    {
        std::string out;
        for (size_t i = 0; i < s.size(); ++i)
        {
            if (s[i] == '%' && i + 2 < s.size() && std::isxdigit(static_cast<unsigned char>(s[i + 1])) &&
                std::isxdigit(static_cast<unsigned char>(s[i + 2])))
            {
                out += static_cast<char>(std::strtol(s.substr(i + 1, 2).c_str(), nullptr, 16));
                i += 2;
            }
            else out += s[i];
        }
        if (out.rfind("file://", 0) == 0) out = out.substr(7);
        if (out.rfind("./", 0) == 0) out = out.substr(2);
        return out;
    }

    // Collapse "a/b/../c" and backslashes.
    std::string normalise(const std::string& p)
    {
        std::vector<std::string> parts;
        std::string cur;
        auto flush = [&]()
        {
            if (cur == "..") { if (!parts.empty()) parts.pop_back(); }
            else if (!cur.empty() && cur != ".") parts.push_back(cur);
            cur.clear();
        };
        for (char c : p)
        {
            if (c == '/' || c == '\\') flush();
            else cur += c;
        }
        flush();
        std::string out;
        for (size_t i = 0; i < parts.size(); ++i) out += (i ? "/" : "") + parts[i];
        return out;
    }

    bool read_file(const std::string& path, std::vector<uint8_t>& out)
    {
        FILE* f = std::fopen(path.c_str(), "rb");
        if (!f) return false;
        std::fseek(f, 0, SEEK_END);
        const long n = std::ftell(f);
        std::fseek(f, 0, SEEK_SET);
        if (n < 0) { std::fclose(f); return false; }
        out.resize(static_cast<size_t>(n));
        const bool ok = n == 0 || std::fread(out.data(), 1, out.size(), f) == out.size();
        std::fclose(f);
        return ok;
    }

    void parse_floats(const char* s, std::vector<float>& out)
    {
        out.clear();
        if (!s) return;
        char* end = nullptr;
        while (*s)
        {
            while (*s && std::isspace(static_cast<unsigned char>(*s))) ++s;
            if (!*s) break;
            const float v = std::strtof(s, &end);
            if (end == s) { ++s; continue; }
            out.push_back(v);
            s = end;
        }
    }

    void parse_ints(const char* s, std::vector<int>& out)
    {
        out.clear();
        if (!s) return;
        char* end = nullptr;
        while (*s)
        {
            while (*s && std::isspace(static_cast<unsigned char>(*s))) ++s;
            if (!*s) break;
            const long v = std::strtol(s, &end, 10);
            if (end == s) { ++s; continue; }
            out.push_back(static_cast<int>(v));
            s = end;
        }
    }

    template <typename F>
    void for_children(const XMLElement* e, const char* name, F f)
    {
        if (!e) return;
        for (const XMLElement* c = e->FirstChildElement(name); c; c = c->NextSiblingElement(name)) f(c);
    }

    const XMLElement* child(const XMLElement* e, const char* name)
    {
        return e ? e->FirstChildElement(name) : nullptr;
    }

    const XMLElement* path(const XMLElement* e, std::initializer_list<const char*> names)
    {
        for (const char* n : names) e = child(e, n);
        return e;
    }

    // Depth-first search for the first descendant with this name.
    const XMLElement* find_desc(const XMLElement* e, const char* name)
    {
        if (!e) return nullptr;
        for (const XMLElement* c = e->FirstChildElement(); c; c = c->NextSiblingElement())
        {
            if (std::strcmp(c->Name(), name) == 0) return c;
            if (const XMLElement* r = find_desc(c, name)) return r;
        }
        return nullptr;
    }

    template <typename F>
    void for_desc(const XMLElement* e, const char* name, F f)
    {
        if (!e) return;
        for (const XMLElement* c = e->FirstChildElement(); c; c = c->NextSiblingElement())
        {
            if (std::strcmp(c->Name(), name) == 0) f(c);
            for_desc(c, name, f);
        }
    }

    std::string attr(const XMLElement* e, const char* name)
    {
        const char* v = e ? e->Attribute(name) : nullptr;
        return v ? v : "";
    }

    std::string ref(const XMLElement* e, const char* name)
    {
        std::string s = attr(e, name);
        return (!s.empty() && s[0] == '#') ? s.substr(1) : s;
    }

    // --------------------------------------------------------------------
    // Source files: a zip archive or a folder on disk
    // --------------------------------------------------------------------
    struct Source
    {
        bool is_zip = false;
        mz_zip_archive zip{};
        std::string dae_name;   // entry name (zip) or file path (disk)
        std::vector<std::string> entries;

        ~Source() { if (is_zip) mz_zip_reader_end(&zip); }

        bool open(const std::string& file, std::string& error)
        {
            if (ends_with(file, ".zip"))
            {
                if (!mz_zip_reader_init_file(&zip, file.c_str(), 0))
                {
                    error = "cannot open zip";
                    return false;
                }
                is_zip = true;
                const mz_uint n = mz_zip_reader_get_num_files(&zip);
                for (mz_uint i = 0; i < n; ++i)
                {
                    char name[1024];
                    mz_zip_reader_get_filename(&zip, i, name, sizeof(name));
                    entries.push_back(name);
                    if (dae_name.empty() && ends_with(name, ".dae")) dae_name = name;
                }
                if (dae_name.empty())
                {
                    error = "no .dae model in the zip";
                    return false;
                }
                return true;
            }
            dae_name = file;
            return true;
        }

        bool read(const std::string& name, std::vector<uint8_t>& out)
        {
            if (!is_zip) return read_file(name, out);
            const int i = mz_zip_reader_locate_file(&zip, name.c_str(), nullptr, 0);
            if (i < 0) return false;
            size_t size = 0;
            void* p = mz_zip_reader_extract_to_heap(&zip, static_cast<mz_uint>(i), &size, 0);
            if (!p) return false;
            out.assign(static_cast<uint8_t*>(p), static_cast<uint8_t*>(p) + size);
            mz_free(p);
            return true;
        }

        // A texture named in the model, relative to the model file.
        bool read_texture(const std::string& init_from, std::vector<uint8_t>& out)
        {
            const std::string rel = url_decode(init_from);
            const std::string want = is_zip ? normalise(dir_of(dae_name) + rel) : dir_of(dae_name) + rel;
            if (read(want, out)) return true;
            if (!is_zip) return read_file(dir_of(dae_name) + base_of(rel), out);
            // Fall back to any entry with the same file name.
            const std::string b = lower(base_of(rel));
            for (const std::string& e : entries)
                if (lower(base_of(e)) == b && read(e, out)) return true;
            return false;
        }
    };

    // --------------------------------------------------------------------
    // Collada scene
    // --------------------------------------------------------------------
    struct Mat
    {
        std::string name;
        std::string image;      // init_from of the diffuse texture, if any
        float color[4] = { 0.8f, 0.8f, 0.8f, 1.0f };
    };

    struct Prim
    {
        std::string symbol;     // material symbol, bound per instance
        std::vector<float> pos, nrm, uv;   // per corner
    };

    struct Tri
    {
        float p[9], n[9], t[6];
    };

    struct Group
    {
        std::string mat_id;
        uint8_t kind = KIND_NORMAL;
        std::vector<Tri> tris;
    };

    using Mat4 = std::array<double, 16>;   // row-major, column vectors

    Mat4 identity() { return { 1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1 }; }

    Mat4 mul(const Mat4& a, const Mat4& b)
    {
        Mat4 r{};
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j)
            {
                double s = 0;
                for (int k = 0; k < 4; ++k) s += a[i * 4 + k] * b[k * 4 + j];
                r[i * 4 + j] = s;
            }
        return r;
    }

    struct Scene
    {
        std::map<std::string, std::string> images;     // image id -> file
        std::map<std::string, Mat> mats;                // material id -> material
        std::map<std::string, std::vector<Prim>> geoms;
        std::map<std::string, const XMLElement*> lib_nodes;
        double unit = 1.0;
        bool z_up = false;

        // Output, grouped by material and kind
        std::map<std::string, Group> groups;
        // Each triangle's visit chain is not kept; instead each instance is
        // recorded with the ids of the node visits above it.
        struct Inst { std::string mat_id; std::vector<Tri> tris; std::vector<int> chain; bool screen_dup = false; };
        std::vector<Inst> insts;
        int visit_counter = 0;
        int wheel_visit = -1;

        void read_assets(const XMLElement* root)
        {
            if (const XMLElement* u = path(root, { "asset", "unit" }))
                unit = u->DoubleAttribute("meter", 1.0);
            if (const XMLElement* up = path(root, { "asset", "up_axis" }))
                z_up = up->GetText() && std::strstr(up->GetText(), "Z_UP");
        }

        void read_images(const XMLElement* root)
        {
            for_desc(root, "image", [&](const XMLElement* im)
            {
                const XMLElement* f = child(im, "init_from");
                if (f && f->GetText()) images[attr(im, "id")] = f->GetText();
            });
        }

        void read_materials(const XMLElement* root)
        {
            std::map<std::string, Mat> effects;
            for_desc(root, "effect", [&](const XMLElement* e)
            {
                std::map<std::string, std::pair<bool, std::string>> params;   // sid -> (is_image, value)
                for_desc(e, "newparam", [&](const XMLElement* np)
                {
                    if (const XMLElement* s = path(np, { "surface", "init_from" }))
                        params[attr(np, "sid")] = { true, s->GetText() ? s->GetText() : "" };
                    else if (const XMLElement* s2 = path(np, { "sampler2D", "source" }))
                        params[attr(np, "sid")] = { false, s2->GetText() ? s2->GetText() : "" };
                });
                Mat m;
                if (const XMLElement* d = find_desc(e, "diffuse"))
                {
                    if (const XMLElement* t = child(d, "texture"))
                    {
                        std::string s = attr(t, "texture");
                        for (int guard = 0; guard < 4; ++guard)
                        {
                            auto it = params.find(s);
                            if (it == params.end()) break;
                            s = it->second.second;
                            if (it->second.first) break;
                        }
                        auto im = images.find(s);
                        if (im != images.end()) m.image = im->second;
                    }
                    if (const XMLElement* c = child(d, "color"))
                    {
                        std::vector<float> v;
                        parse_floats(c->GetText(), v);
                        for (size_t i = 0; i < 4 && i < v.size(); ++i) m.color[i] = v[i];
                    }
                }
                effects[attr(e, "id")] = m;
            });
            for_desc(root, "material", [&](const XMLElement* m)
            {
                const XMLElement* ie = child(m, "instance_effect");
                Mat mat = effects[ref(ie, "url")];
                mat.name = attr(m, "name");
                mats[attr(m, "id")] = mat;
            });
        }

        void read_geometries(const XMLElement* root)
        {
            std::vector<float> fl;
            std::vector<int> idx;
            for_desc(root, "geometry", [&](const XMLElement* g)
            {
                const XMLElement* mesh = child(g, "mesh");
                if (!mesh) return;
                struct Src { std::vector<float> v; int stride = 1; };
                std::map<std::string, Src> src;
                for_children(mesh, "source", [&](const XMLElement* s)
                {
                    const XMLElement* fa = child(s, "float_array");
                    if (!fa) return;
                    Src out;
                    parse_floats(fa->GetText(), out.v);
                    if (const XMLElement* acc = find_desc(s, "accessor"))
                        out.stride = std::max(1, acc->IntAttribute("stride", 1));
                    src[attr(s, "id")] = std::move(out);
                });
                std::map<std::string, const Src*> vin;   // vertices inputs
                if (const XMLElement* v = child(mesh, "vertices"))
                    for_children(v, "input", [&](const XMLElement* in)
                    {
                        auto it = src.find(ref(in, "source"));
                        if (it != src.end()) vin[attr(in, "semantic")] = &it->second;
                    });

                std::vector<Prim>& prims = geoms[attr(g, "id")];
                for_children(mesh, "triangles", [&](const XMLElement* tri)
                {
                    int stride = 1, o_vtx = -1, o_nrm = -1, o_uv = -1;
                    const Src *s_nrm = nullptr, *s_uv = nullptr;
                    for_children(tri, "input", [&](const XMLElement* in)
                    {
                        const int o = in->IntAttribute("offset", 0);
                        stride = std::max(stride, o + 1);
                        const std::string sem = attr(in, "semantic");
                        auto it = src.find(ref(in, "source"));
                        if (sem == "VERTEX") o_vtx = o;
                        else if (sem == "NORMAL" && it != src.end()) { o_nrm = o; s_nrm = &it->second; }
                        else if (sem == "TEXCOORD" && it != src.end() && in->IntAttribute("set", 0) == 0 && o_uv < 0)
                        { o_uv = o; s_uv = &it->second; }
                    });
                    const XMLElement* p = child(tri, "p");
                    if (o_vtx < 0 || !p || !vin.count("POSITION")) return;
                    parse_ints(p->GetText(), idx);
                    const Src* s_pos = vin["POSITION"];
                    if (!s_nrm && vin.count("NORMAL")) { s_nrm = vin["NORMAL"]; o_nrm = o_vtx; }

                    Prim pr;
                    pr.symbol = attr(tri, "material");
                    const size_t corners = (idx.size() / stride) / 3 * 3;
                    pr.pos.reserve(corners * 3);
                    for (size_t c = 0; c < corners; ++c)
                    {
                        const int* row = &idx[c * stride];
                        auto get = [](const Src* s, int i, int n, std::vector<float>& out)
                        {
                            const size_t at = static_cast<size_t>(i) * s->stride;
                            for (int k = 0; k < n; ++k)
                                out.push_back(at + k < s->v.size() ? s->v[at + k] : 0.0f);
                        };
                        get(s_pos, row[o_vtx], 3, pr.pos);
                        if (s_nrm) get(s_nrm, row[o_nrm], 3, pr.nrm);
                        if (s_uv) get(s_uv, row[o_uv], 2, pr.uv);
                    }
                    if (!pr.pos.empty()) prims.push_back(std::move(pr));
                });
            });
        }

        void read_library_nodes(const XMLElement* root)
        {
            for_desc(root, "library_nodes", [&](const XMLElement* ln)
            {
                for_children(ln, "node", [&](const XMLElement* n) { lib_nodes[attr(n, "id")] = n; });
            });
        }

        void walk(const XMLElement* node, Mat4 M, std::vector<int> chain, int depth)
        {
            if (depth > 64) return;
            if (const XMLElement* m = child(node, "matrix"))
            {
                std::vector<float> v;
                parse_floats(m->GetText(), v);
                if (v.size() == 16)
                {
                    Mat4 L;
                    for (int i = 0; i < 16; ++i) L[i] = v[i];
                    M = mul(M, L);
                }
            }
            const int visit = visit_counter++;
            chain.push_back(visit);

            // Normal transform: inverse transpose of the upper 3x3.
            const double a = M[0], b = M[1], c = M[2], d = M[4], e = M[5], f = M[6], g = M[8], h = M[9], i = M[10];
            const double det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
            double N[9] = { e * i - f * h, -(d * i - f * g), d * h - e * g,
                            -(b * i - c * h), a * i - c * g, -(a * h - b * g),
                            b * f - c * e, -(a * f - c * d), a * e - b * d };   // cofactor = det * inverse transpose

            const size_t first_inst = insts.size();
            int node_tris = 0;
            bool node_has_screen = false;
            for_children(node, "instance_geometry", [&](const XMLElement* ig)
            {
                std::map<std::string, std::string> bind;
                for_desc(ig, "instance_material", [&](const XMLElement* im) { bind[attr(im, "symbol")] = ref(im, "target"); });
                auto git = geoms.find(ref(ig, "url"));
                if (git == geoms.end()) return;
                for (const Prim& pr : git->second)
                {
                    Inst inst;
                    inst.mat_id = bind.count(pr.symbol) ? bind[pr.symbol] : pr.symbol;
                    inst.chain = chain;
                    const auto mit = mats.find(inst.mat_id);
                    const std::string mname = mit != mats.end() ? mit->second.name : "";
                    if (mname == "Pegasus" && wheel_visit < 0 && chain.size() >= 2)
                        wheel_visit = chain[chain.size() - 2];
                    if (mname == "SS_OutRun") node_has_screen = true;

                    const size_t ntri = pr.pos.size() / 9;
                    node_tris += static_cast<int>(ntri);
                    inst.tris.resize(ntri);
                    for (size_t t = 0; t < ntri; ++t)
                    {
                        Tri& T = inst.tris[t];
                        for (int k = 0; k < 3; ++k)
                        {
                            const float* p = &pr.pos[(t * 3 + k) * 3];
                            for (int r = 0; r < 3; ++r)
                                T.p[k * 3 + r] = static_cast<float>(M[r * 4] * p[0] + M[r * 4 + 1] * p[1] + M[r * 4 + 2] * p[2] + M[r * 4 + 3]);
                            if (pr.nrm.size() >= (t * 3 + k + 1) * 3)
                            {
                                const float* n = &pr.nrm[(t * 3 + k) * 3];
                                double o[3];
                                for (int r = 0; r < 3; ++r) o[r] = N[r * 3] * n[0] + N[r * 3 + 1] * n[1] + N[r * 3 + 2] * n[2];
                                const double l = std::sqrt(o[0] * o[0] + o[1] * o[1] + o[2] * o[2]);
                                const double s = (l > 1e-12 ? 1.0 / l : 0.0) * (det < 0 ? -1.0 : 1.0);
                                for (int r = 0; r < 3; ++r) T.n[k * 3 + r] = static_cast<float>(o[r] * s);
                            }
                            else for (int r = 0; r < 3; ++r) T.n[k * 3 + r] = 0.0f;
                            if (pr.uv.size() >= (t * 3 + k + 1) * 2)
                            {
                                T.t[k * 2] = pr.uv[(t * 3 + k) * 2];
                                T.t[k * 2 + 1] = pr.uv[(t * 3 + k) * 2 + 1];
                            }
                            else T.t[k * 2] = T.t[k * 2 + 1] = 0.0f;
                        }
                        if (det < 0)   // mirrored instance: keep counter-clockwise winding
                        {
                            std::swap_ranges(T.p + 3, T.p + 6, T.p + 6);
                            std::swap_ranges(T.n + 3, T.n + 6, T.n + 6);
                            std::swap_ranges(T.t + 2, T.t + 4, T.t + 4);
                        }
                    }
                    insts.push_back(std::move(inst));
                }
            });
            // A tiny flat copy of the screen picture in front of the real
            // monitor: drop it so the monitor is visible.
            if (node_has_screen && node_tris <= 4)
                for (size_t k = first_inst; k < insts.size(); ++k) insts[k].screen_dup = true;

            for_children(node, "instance_node", [&](const XMLElement* in)
            {
                auto it = lib_nodes.find(ref(in, "url"));
                if (it != lib_nodes.end()) walk(it->second, M, chain, depth + 1);
            });
            for_children(node, "node", [&](const XMLElement* c) { walk(c, M, chain, depth + 1); });
        }
    };

    // --------------------------------------------------------------------
    // Textures
    // --------------------------------------------------------------------
    bool decode_texture(const std::vector<uint8_t>& file, int max_side, Texture& out)
    {
        int w = 0, h = 0, n = 0;
        stbi_uc* px = stbi_load_from_memory(file.data(), static_cast<int>(file.size()), &w, &h, &n, 4);
        if (!px) return false;
        int tw = w, th = h;
        if (std::max(w, h) > max_side)
        {
            const double s = static_cast<double>(max_side) / std::max(w, h);
            tw = std::max(1, static_cast<int>(std::lround(w * s)));
            th = std::max(1, static_cast<int>(std::lround(h * s)));
        }
        out.w = tw;
        out.h = th;
        out.rgba.resize(static_cast<size_t>(tw) * th * 4);
        out.has_alpha = false;
        for (int y = 0; y < th; ++y)
        {
            const int y0 = static_cast<int>(static_cast<long long>(y) * h / th);
            const int y1 = std::max(y0 + 1, static_cast<int>(static_cast<long long>(y + 1) * h / th));
            for (int x = 0; x < tw; ++x)
            {
                const int x0 = static_cast<int>(static_cast<long long>(x) * w / tw);
                const int x1 = std::max(x0 + 1, static_cast<int>(static_cast<long long>(x + 1) * w / tw));
                unsigned sum[4] = { 0, 0, 0, 0 };
                for (int yy = y0; yy < y1; ++yy)
                    for (int xx = x0; xx < x1; ++xx)
                    {
                        const stbi_uc* s = px + (static_cast<size_t>(yy) * w + xx) * 4;
                        for (int k = 0; k < 4; ++k) sum[k] += s[k];
                    }
                const unsigned cnt = static_cast<unsigned>((y1 - y0) * (x1 - x0));
                // GL textures start at the bottom row: store upside down.
                uint8_t* d = &out.rgba[(static_cast<size_t>(th - 1 - y) * tw + x) * 4];
                for (int k = 0; k < 4; ++k) d[k] = static_cast<uint8_t>(sum[k] / cnt);
                if (d[3] < 250) out.has_alpha = true;
            }
        }
        stbi_image_free(px);
        return true;
    }

    // Smallest-variance direction of a point set (normal of a flat part).
    void plane_normal(const std::vector<double>& pts, const double c[3], double out[3])
    {
        double A[3][3] = {};
        for (size_t i = 0; i + 2 < pts.size(); i += 3)
        {
            const double d[3] = { pts[i] - c[0], pts[i + 1] - c[1], pts[i + 2] - c[2] };
            for (int r = 0; r < 3; ++r)
                for (int s = 0; s < 3; ++s) A[r][s] += d[r] * d[s];
        }
        // Jacobi eigenvalue iteration
        double V[3][3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
        for (int sweep = 0; sweep < 50; ++sweep)
        {
            for (int p = 0; p < 2; ++p)
                for (int q = p + 1; q < 3; ++q)
                {
                    if (std::fabs(A[p][q]) < 1e-15) continue;
                    const double th = (A[q][q] - A[p][p]) / (2 * A[p][q]);
                    const double t = (th >= 0 ? 1 : -1) / (std::fabs(th) + std::sqrt(th * th + 1));
                    const double cs = 1 / std::sqrt(t * t + 1), sn = t * cs;
                    for (int k = 0; k < 3; ++k)
                    {
                        const double akp = A[k][p], akq = A[k][q];
                        A[k][p] = cs * akp - sn * akq;
                        A[k][q] = sn * akp + cs * akq;
                    }
                    for (int k = 0; k < 3; ++k)
                    {
                        const double apk = A[p][k], aqk = A[q][k];
                        A[p][k] = cs * apk - sn * aqk;
                        A[q][k] = sn * apk + cs * aqk;
                    }
                    for (int k = 0; k < 3; ++k)
                    {
                        const double vkp = V[k][p], vkq = V[k][q];
                        V[k][p] = cs * vkp - sn * vkq;
                        V[k][q] = sn * vkp + cs * vkq;
                    }
                }
        }
        int m = 0;
        for (int k = 1; k < 3; ++k) if (A[k][k] < A[m][m]) m = k;
        for (int r = 0; r < 3; ++r) out[r] = V[r][m];
    }

    template <typename T> void put(FILE* f, const T& v) { std::fwrite(&v, sizeof(T), 1, f); }
    template <typename T> bool get(FILE* f, T& v) { return std::fread(&v, sizeof(T), 1, f) == 1; }

    bool file_stamp(const std::string& p, uint64_t& size, int64_t& mtime)
    {
        std::error_code ec;
        const auto s = std::filesystem::file_size(p, ec);
        if (ec) return false;
        const auto t = std::filesystem::last_write_time(p, ec);
        if (ec) return false;
        size = static_cast<uint64_t>(s);
        mtime = static_cast<int64_t>(t.time_since_epoch().count());
        return true;
    }

    std::vector<std::string> list_dir(const std::string& folder)
    {
        std::vector<std::string> names;
        std::error_code ec;
        for (std::filesystem::directory_iterator it(folder.empty() ? "." : folder, ec), end; !ec && it != end; it.increment(ec))
            names.push_back(it->path().filename().string());
        std::sort(names.begin(), names.end());
        return names;
    }
} // namespace

// ------------------------------------------------------------------------
// Public
// ------------------------------------------------------------------------
std::string find_source(const std::string& folder)
{
    const std::vector<std::string> names = list_dir(folder);
    const std::string pre = folder.empty() ? "" : folder + "/";
    for (const std::string& n : names)
    {
        if (!ends_with(n, ".zip")) continue;
        mz_zip_archive z{};
        if (!mz_zip_reader_init_file(&z, (pre + n).c_str(), 0)) continue;
        bool has_dae = false;
        for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&z) && !has_dae; ++i)
        {
            char name[1024];
            mz_zip_reader_get_filename(&z, i, name, sizeof(name));
            has_dae = ends_with(name, ".dae");
        }
        mz_zip_reader_end(&z);
        if (has_dae) return pre + n;
    }
    for (const std::string& n : names)
        if (ends_with(n, ".dae")) return pre + n;
    for (const std::string& n : list_dir(pre + "cabinet"))
        if (ends_with(n, ".dae")) return pre + "cabinet/" + n;
    return "";
}

bool import(const std::string& source_file, const std::string& cache_path, int max_tex, std::string& error)
{
    Source src;
    if (!src.open(source_file, error)) return false;

    std::vector<uint8_t> xml;
    if (!src.read(src.dae_name, xml) || xml.empty())
    {
        error = "cannot read " + src.dae_name;
        return false;
    }

    Scene sc;
    {
        auto doc = std::make_unique<tinyxml2::XMLDocument>();
        if (doc->Parse(reinterpret_cast<const char*>(xml.data()), xml.size()) != tinyxml2::XML_SUCCESS)
        {
            error = "model file is not valid XML";
            return false;
        }
        xml.clear();
        xml.shrink_to_fit();
        const XMLElement* root = doc->RootElement();
        sc.read_assets(root);
        sc.read_images(root);
        sc.read_materials(root);
        sc.read_geometries(root);
        sc.read_library_nodes(root);
        const XMLElement* vs = path(root, { "library_visual_scenes", "visual_scene" });
        if (!vs)
        {
            error = "no scene in the model";
            return false;
        }
        for_children(vs, "node", [&](const XMLElement* n) { sc.walk(n, identity(), {}, 0); });
        sc.geoms.clear();
    }

    // Unit and axis conversion: metres, Y up.
    const float unit = static_cast<float>(sc.unit);
    auto conv = [&](float* v, bool scale)
    {
        const float s = scale ? unit : 1.0f;
        const float x = v[0] * s, y = v[1] * s, z = v[2] * s;
        if (sc.z_up) { v[0] = x; v[1] = z; v[2] = -y; }
        else { v[0] = x; v[1] = y; v[2] = z; }
    };

    Model model;
    std::map<std::string, Group> groups;
    double wsum[3] = { 0, 0, 0 };
    std::vector<double> wheel_pts;
    float bmin[3] = { 1e9f, 1e9f, 1e9f }, bmax[3] = { -1e9f, -1e9f, -1e9f };
    float uv_min[2] = { 1e9f, 1e9f }, uv_max[2] = { -1e9f, -1e9f };

    for (Scene::Inst& in : sc.insts)
    {
        if (in.screen_dup) continue;
        const auto mit = sc.mats.find(in.mat_id);
        const std::string mname = mit != sc.mats.end() ? mit->second.name : "";
        uint8_t kind = KIND_NORMAL;
        if (mname == "SS_OutRun") kind = KIND_SCREEN;
        else if (sc.wheel_visit >= 0 && std::find(in.chain.begin(), in.chain.end(), sc.wheel_visit) != in.chain.end())
            kind = KIND_WHEEL;
        Group& g = groups[in.mat_id + "#" + std::to_string(kind)];
        g.mat_id = in.mat_id;
        g.kind = kind;
        for (Tri& t : in.tris)
        {
            for (int k = 0; k < 3; ++k)
            {
                conv(&t.p[k * 3], true);
                conv(&t.n[k * 3], false);
                for (int r = 0; r < 3; ++r)
                {
                    bmin[r] = std::min(bmin[r], t.p[k * 3 + r]);
                    bmax[r] = std::max(bmax[r], t.p[k * 3 + r]);
                }
                if (kind == KIND_WHEEL)
                    for (int r = 0; r < 3; ++r) { wsum[r] += t.p[k * 3 + r]; wheel_pts.push_back(t.p[k * 3 + r]); }
                if (kind == KIND_SCREEN)
                    for (int r = 0; r < 2; ++r)
                    {
                        uv_min[r] = std::min(uv_min[r], t.t[k * 2 + r]);
                        uv_max[r] = std::max(uv_max[r], t.t[k * 2 + r]);
                    }
            }
            // Missing normals: use the face normal.
            if (t.n[0] == 0 && t.n[1] == 0 && t.n[2] == 0)
            {
                const float e1[3] = { t.p[3] - t.p[0], t.p[4] - t.p[1], t.p[5] - t.p[2] };
                const float e2[3] = { t.p[6] - t.p[0], t.p[7] - t.p[1], t.p[8] - t.p[2] };
                float n[3] = { e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0] };
                const float l = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                if (l > 0) for (float& v : n) v /= l;
                for (int k = 0; k < 3; ++k) std::memcpy(&t.n[k * 3], n, sizeof(n));
            }
            g.tris.push_back(t);
        }
        in.tris.clear();
        in.tris.shrink_to_fit();
    }
    if (groups.empty())
    {
        error = "the model has no triangles";
        return false;
    }

    // Steering wheel axis, and the driver's eye point.
    double eye[3];
    if (!wheel_pts.empty())
    {
        const double n = static_cast<double>(wheel_pts.size() / 3);
        const double c[3] = { wsum[0] / n, wsum[1] / n, wsum[2] / n };
        double ax[3];
        plane_normal(wheel_pts, c, ax);
        if (ax[2] < 0) for (double& v : ax) v = -v;   // towards the driver (+Z)
        model.has_wheel = true;
        for (int r = 0; r < 3; ++r) { model.wheel_centre[r] = static_cast<float>(c[r]); model.wheel_axis[r] = static_cast<float>(ax[r]); }
        eye[0] = c[0];
        eye[1] = c[1] + 0.23;
        eye[2] = c[2] + 0.45;
    }
    else
    {
        eye[0] = (bmin[0] + bmax[0]) * 0.5;
        eye[1] = bmin[1] + 1.15;
        eye[2] = (bmin[2] + bmax[2]) * 0.5 + 0.3;
    }
    for (int r = 0; r < 3; ++r) model.wheel_centre[r] -= static_cast<float>(eye[r]);

    if (uv_max[0] > uv_min[0] && uv_max[1] > uv_min[1])
    {
        model.has_screen = true;
        model.screen_uv[0] = uv_min[0];
        model.screen_uv[1] = uv_min[1];
        model.screen_uv[2] = uv_max[0];
        model.screen_uv[3] = uv_max[1];
    }

    // Textures, then the batches (opaque first, transparent last).
    std::map<std::string, int> tex_index;
    std::vector<std::pair<int, Batch>> ordered;
    for (auto& [key, g] : groups)
    {
        const auto mit = sc.mats.find(g.mat_id);
        const Mat mat = mit != sc.mats.end() ? mit->second : Mat{};
        Batch b;
        std::memcpy(b.color, mat.color, sizeof(b.color));
        b.kind = g.kind;
        if (!mat.image.empty() && g.kind != KIND_SCREEN)
        {
            auto ti = tex_index.find(mat.image);
            if (ti == tex_index.end())
            {
                std::vector<uint8_t> file;
                Texture t;
                int idx = -1;
                if (src.read_texture(mat.image, file) && decode_texture(file, max_tex, t))
                {
                    idx = static_cast<int>(model.textures.size());
                    model.textures.push_back(std::move(t));
                }
                ti = tex_index.emplace(mat.image, idx).first;
            }
            b.tex = ti->second;
            if (b.tex >= 0) { b.color[0] = b.color[1] = b.color[2] = 1.0f; b.color[3] = 1.0f; }
        }
        if (b.tex >= 0 && model.textures[b.tex].has_alpha) b.blend = 1;
        if (b.tex < 0 && b.color[3] < 0.999f)
        {
            b.blend = 1;
            b.color[3] = std::max(b.color[3], 0.06f);   // clear parts: a faint glass tint
        }
        if (g.kind == KIND_SCREEN) { b.blend = 0; b.color[3] = 1.0f; }

        b.first = static_cast<uint32_t>(model.verts.size() / 8);
        b.count = static_cast<uint32_t>(g.tris.size() * 3);
        for (const Tri& t : g.tris)
            for (int k = 0; k < 3; ++k)
            {
                for (int r = 0; r < 3; ++r) model.verts.push_back(static_cast<float>(t.p[k * 3 + r] - eye[r]));
                for (int r = 0; r < 3; ++r) model.verts.push_back(t.n[k * 3 + r]);
                model.verts.push_back(t.t[k * 2]);
                model.verts.push_back(t.t[k * 2 + 1]);
            }
        g.tris.clear();
        g.tris.shrink_to_fit();
        ordered.push_back({ b.blend, b });
    }
    std::stable_sort(ordered.begin(), ordered.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (auto& o : ordered) model.batches.push_back(o.second);

    // Write the cache.
    uint64_t size = 0;
    int64_t mtime = 0;
    file_stamp(source_file, size, mtime);
    const std::string tmp = cache_path + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f)
    {
        error = "cannot write " + cache_path;
        return false;
    }
    std::fwrite(CACHE_MAGIC, 1, sizeof(CACHE_MAGIC), f);
    put(f, size);
    put(f, mtime);
    std::fwrite(model.wheel_centre, sizeof(float), 3, f);
    std::fwrite(model.wheel_axis, sizeof(float), 3, f);
    std::fwrite(model.screen_uv, sizeof(float), 4, f);
    put(f, static_cast<uint8_t>(model.has_wheel));
    put(f, static_cast<uint8_t>(model.has_screen));
    put(f, static_cast<uint32_t>(model.textures.size()));
    for (const Texture& t : model.textures)
    {
        put(f, static_cast<int32_t>(t.w));
        put(f, static_cast<int32_t>(t.h));
        put(f, static_cast<uint8_t>(t.has_alpha));
        std::fwrite(t.rgba.data(), 1, t.rgba.size(), f);
    }
    put(f, static_cast<uint32_t>(model.verts.size()));
    std::fwrite(model.verts.data(), sizeof(float), model.verts.size(), f);
    put(f, static_cast<uint32_t>(model.batches.size()));
    for (const Batch& b : model.batches)
    {
        put(f, b.first);
        put(f, b.count);
        put(f, b.tex);
        std::fwrite(b.color, sizeof(float), 4, f);
        put(f, b.blend);
        put(f, b.kind);
    }
    const bool ok = std::fclose(f) == 0;
    if (!ok || std::rename(tmp.c_str(), cache_path.c_str()) != 0)
    {
        std::remove(tmp.c_str());
        error = "cannot write " + cache_path;
        return false;
    }
    return true;
}

bool cache_current(const std::string& source, const std::string& cache_path)
{
    uint64_t size = 0, csize = 0;
    int64_t mtime = 0, cmtime = 0;
    if (!file_stamp(source, size, mtime)) return false;
    FILE* f = std::fopen(cache_path.c_str(), "rb");
    if (!f) return false;
    char magic[8];
    const bool ok = std::fread(magic, 1, 8, f) == 8 && std::memcmp(magic, CACHE_MAGIC, 8) == 0 &&
                    get(f, csize) && get(f, cmtime);
    std::fclose(f);
    return ok && csize == size && cmtime == mtime;
}

bool load_cache(const std::string& cache_path, Model& m)
{
    FILE* f = std::fopen(cache_path.c_str(), "rb");
    if (!f) return false;
    bool ok = true;
    char magic[8];
    uint64_t size;
    int64_t mtime;
    uint8_t hw = 0, hs = 0;
    uint32_t n = 0;
    ok = std::fread(magic, 1, 8, f) == 8 && std::memcmp(magic, CACHE_MAGIC, 8) == 0 && get(f, size) && get(f, mtime) &&
         std::fread(m.wheel_centre, sizeof(float), 3, f) == 3 && std::fread(m.wheel_axis, sizeof(float), 3, f) == 3 &&
         std::fread(m.screen_uv, sizeof(float), 4, f) == 4 && get(f, hw) && get(f, hs) && get(f, n) && n < 4096;
    m.has_wheel = hw != 0;
    m.has_screen = hs != 0;
    for (uint32_t i = 0; ok && i < n; ++i)
    {
        Texture t;
        int32_t w = 0, h = 0;
        uint8_t a = 0;
        ok = get(f, w) && get(f, h) && get(f, a) && w > 0 && h > 0 && w <= 16384 && h <= 16384;
        if (!ok) break;
        t.w = w;
        t.h = h;
        t.has_alpha = a != 0;
        t.rgba.resize(static_cast<size_t>(w) * h * 4);
        ok = std::fread(t.rgba.data(), 1, t.rgba.size(), f) == t.rgba.size();
        m.textures.push_back(std::move(t));
    }
    if (ok && (ok = get(f, n) && n < (1u << 30)))
    {
        m.verts.resize(n);
        ok = std::fread(m.verts.data(), sizeof(float), n, f) == n;
    }
    if (ok && (ok = get(f, n) && n < 65536))
        for (uint32_t i = 0; ok && i < n; ++i)
        {
            Batch b;
            ok = get(f, b.first) && get(f, b.count) && get(f, b.tex) &&
                 std::fread(b.color, sizeof(float), 4, f) == 4 && get(f, b.blend) && get(f, b.kind) &&
                 static_cast<uint64_t>(b.first) + b.count <= m.verts.size() / 8 &&
                 b.tex < static_cast<int32_t>(m.textures.size());
            m.batches.push_back(b);
        }
    std::fclose(f);
    return ok;
}
} // namespace cabinet
