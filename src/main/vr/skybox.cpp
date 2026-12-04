/***************************************************************************
    VR skybox image loading. See skybox.hpp.
***************************************************************************/

#include "vr/skybox.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>

#include "stb_image.h"   // implementation in cabinet.cpp

#define TINYEXR_IMPLEMENTATION
#define TINYEXR_USE_MINIZ 1
#define TINYEXR_USE_THREAD 0
#define TINYEXR_USE_OPENMP 0
#include "tinyexr.h"

namespace skybox
{
namespace
{
    std::string lower(std::string s)
    {
        for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    }

    std::string extension(const std::string& name)
    {
        const size_t dot = name.find_last_of('.');
        return dot == std::string::npos ? "" : lower(name.substr(dot));
    }

    bool read_file(const std::string& path, std::vector<uint8_t>& out)
    {
        FILE* f = std::fopen(path.c_str(), "rb");
        if (!f) return false;
        std::fseek(f, 0, SEEK_END);
        const long n = std::ftell(f);
        std::fseek(f, 0, SEEK_SET);
        if (n <= 0) { std::fclose(f); return false; }
        out.resize(static_cast<size_t>(n));
        const bool ok = std::fread(out.data(), 1, out.size(), f) == out.size();
        std::fclose(f);
        return ok;
    }

    // HDR to display: filmic curve (ACES fit), then gamma encode.
    uint8_t tone(float v)
    {
        if (!(v > 0.0f)) return 0;
        const float x = v * 0.8f;
        const float t = (x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f);
        const float g = std::pow(std::clamp(t, 0.0f, 1.0f), 1.0f / 2.2f);
        return static_cast<uint8_t>(std::lround(g * 255.0f));
    }

    // Box-filter shrink of RGBA8 to fit max_width.
    void shrink(Image& img, int max_width)
    {
        if (img.w <= max_width) return;
        const int tw = max_width, th = std::max(1, static_cast<int>(static_cast<long long>(img.h) * max_width / img.w));
        std::vector<uint8_t> out(static_cast<size_t>(tw) * th * 4);
        for (int y = 0; y < th; ++y)
        {
            const int y0 = static_cast<int>(static_cast<long long>(y) * img.h / th);
            const int y1 = std::max(y0 + 1, static_cast<int>(static_cast<long long>(y + 1) * img.h / th));
            for (int x = 0; x < tw; ++x)
            {
                const int x0 = static_cast<int>(static_cast<long long>(x) * img.w / tw);
                const int x1 = std::max(x0 + 1, static_cast<int>(static_cast<long long>(x + 1) * img.w / tw));
                unsigned sum[4] = { 0, 0, 0, 0 };
                for (int yy = y0; yy < y1; ++yy)
                    for (int xx = x0; xx < x1; ++xx)
                        for (int k = 0; k < 4; ++k) sum[k] += img.rgba[(static_cast<size_t>(yy) * img.w + xx) * 4 + k];
                const unsigned n = static_cast<unsigned>((y1 - y0) * (x1 - x0));
                for (int k = 0; k < 4; ++k) out[(static_cast<size_t>(y) * tw + x) * 4 + k] = static_cast<uint8_t>(sum[k] / n);
            }
        }
        img.w = tw;
        img.h = th;
        img.rgba.swap(out);
    }
}

std::string find_source(const std::string& folder)
{
    namespace fs = std::filesystem;
    std::vector<std::string> names;
    std::error_code ec;
    for (fs::directory_iterator it(folder.empty() ? "." : folder, ec), end; !ec && it != end; it.increment(ec))
        if (it->is_regular_file(ec)) names.push_back(it->path().filename().string());
    std::sort(names.begin(), names.end());
    const std::string pre = folder.empty() ? "" : folder + "/";
    for (const char* want : { "skybox.exr", "skybox.hdr", "skybox.jpg", "skybox.jpeg", "skybox.png" })
        for (const std::string& n : names)
            if (lower(n) == want) return pre + n;
    for (const std::string& n : names)
    {
        const std::string e = extension(n);
        if (e == ".exr" || e == ".hdr") return pre + n;
    }
    return "";
}

bool load(const std::string& path, int max_width, Image& out, std::string& error)
{
    std::vector<uint8_t> file;
    if (!read_file(path, file))
    {
        error = "cannot read " + path;
        return false;
    }
    const std::string ext = extension(path);
    out = Image{};

    if (ext == ".exr")
    {
        float* rgba = nullptr;
        const char* err = nullptr;
        int w = 0, h = 0;
        if (LoadEXRFromMemory(&rgba, &w, &h, file.data(), file.size(), &err) != TINYEXR_SUCCESS)
        {
            error = std::string("EXR: ") + (err ? err : "unreadable");
            if (err) FreeEXRErrorMessage(err);
            return false;
        }
        out.w = w;
        out.h = h;
        out.rgba.resize(static_cast<size_t>(w) * h * 4);
        for (size_t i = 0; i < static_cast<size_t>(w) * h; ++i)
        {
            for (int k = 0; k < 3; ++k) out.rgba[i * 4 + k] = tone(rgba[i * 4 + k]);
            out.rgba[i * 4 + 3] = 255;
        }
        std::free(rgba);
    }
    else if (ext == ".hdr")
    {
        int w = 0, h = 0, n = 0;
        float* px = stbi_loadf_from_memory(file.data(), static_cast<int>(file.size()), &w, &h, &n, 3);
        if (!px)
        {
            error = "HDR: unreadable";
            return false;
        }
        out.w = w;
        out.h = h;
        out.rgba.resize(static_cast<size_t>(w) * h * 4);
        for (size_t i = 0; i < static_cast<size_t>(w) * h; ++i)
        {
            for (int k = 0; k < 3; ++k) out.rgba[i * 4 + k] = tone(px[i * 3 + k]);
            out.rgba[i * 4 + 3] = 255;
        }
        stbi_image_free(px);
    }
    else
    {
        int w = 0, h = 0, n = 0;
        stbi_uc* px = stbi_load_from_memory(file.data(), static_cast<int>(file.size()), &w, &h, &n, 4);
        if (!px)
        {
            error = "image unreadable";
            return false;
        }
        out.w = w;
        out.h = h;
        out.rgba.assign(px, px + static_cast<size_t>(w) * h * 4);
        stbi_image_free(px);
    }
    shrink(out, max_width);
    return out.w > 0 && out.h > 0;
}
}
