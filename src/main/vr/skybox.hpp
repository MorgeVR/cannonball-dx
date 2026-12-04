/***************************************************************************
    VR skybox: a 360-degree panorama (equirectangular image) shown around
    the player instead of the dark background. Optional (VR settings).

    The player adds the image to the game folder: skybox.jpg / .png / .hdr /
    .exr, or any .hdr or .exr panorama (e.g. from polyhaven.com). HDR images
    are tone mapped to normal brightness when loaded.
***************************************************************************/

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace skybox
{
    struct Image
    {
        int w = 0, h = 0;
        std::vector<uint8_t> rgba;   // R,G,B,A bytes, top row first
    };

    // Panorama in the folder ("" = current folder), or "" if none.
    std::string find_source(const std::string& folder);

    // Decode (and tone map HDR); images wider than max_width are shrunk.
    bool load(const std::string& path, int max_width, Image& out, std::string& error);
}
