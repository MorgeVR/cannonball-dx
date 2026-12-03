/***************************************************************************
    VR arcade cabinet model (no graphics API here).

    The player supplies a cabinet model as a Collada (.dae) export, usually
    the zip downloaded from 3D Warehouse, in the app folder. On first use it
    is converted to a compact cache file (triangles grouped by material,
    textures decoded and resized) which later starts load quickly.

    Recognised parts (tuned for the "OutRun Deluxe Type" 3D Warehouse model,
    with fallbacks for other models):
      - Monitor: triangles using a material named "SS_OutRun" (the game is
        drawn there). Tiny duplicate screen planes are dropped.
      - Steering wheel: the group holding the material "Pegasus" (hub badge)
        and its parent group; turned about its own axis with the steering.
      - Driver's eye point: in front of and above the wheel.

    Units: metres, Y up, player facing -Z; the cache is shifted so the
    default eye point is the origin.
***************************************************************************/

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace cabinet
{
    enum Kind : uint8_t { KIND_NORMAL = 0, KIND_SCREEN = 1, KIND_WHEEL = 2 };

    struct Texture
    {
        int w = 0, h = 0;
        bool has_alpha = false;
        std::vector<uint8_t> rgba;
    };

    struct Batch
    {
        uint32_t first = 0;   // first vertex
        uint32_t count = 0;   // vertex count (triangles * 3)
        int32_t tex = -1;     // index into textures, -1 = plain colour
        float color[4] = { 1, 1, 1, 1 };
        uint8_t blend = 0;    // drawn transparent, after the opaque batches
        uint8_t kind = KIND_NORMAL;
    };

    struct Model
    {
        // Interleaved vertices: position xyz, normal xyz, uv (8 floats).
        std::vector<float> verts;
        std::vector<Batch> batches;
        std::vector<Texture> textures;
        float wheel_centre[3] = { 0, 0, 0 };
        float wheel_axis[3] = { 0, 0, 1 };   // unit, pointing at the driver
        bool has_wheel = false;
        bool has_screen = false;
        float screen_uv[4] = { 0, 0, 1, 1 }; // u0, v0, u1, v1 of the monitor picture
    };

    // Find a cabinet model in the folder: any .zip holding a .dae file, or a
    // .dae file in the folder itself or in folder/cabinet/. Empty if none.
    std::string find_source(const std::string& folder);

    // Convert source (.zip or .dae) to the cache file. max_tex: largest
    // texture side kept. Returns false (with a message in error) on failure.
    bool import(const std::string& source, const std::string& cache_path,
                int max_tex, std::string& error);

    // True if the cache exists and was made from this source file as it is now.
    bool cache_current(const std::string& source, const std::string& cache_path);

    bool load_cache(const std::string& cache_path, Model& out);
}
