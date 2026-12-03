/***************************************************************************
    VR arcade cabinet scene: loads the cabinet model (see cabinet.hpp) in
    the background and draws it with OpenGL ES 3 for one eye at a time,
    with the game image on the cabinet's monitor and the cabinet's steering
    wheel turned by the player's steering.

    Matrices are column-major float[16] (OpenGL convention).
***************************************************************************/

#pragma once

#include <string>

namespace vr
{
namespace scene
{
    enum Status { NONE = 0, LOADING = 1, READY = 2, FAILED = 3 };

    // Look for a cabinet model in the app folder and, if there is one, load
    // it in the background (converting it on first use).
    void start_loading();

    Status status();
    const std::string& message();   // why loading failed, for the menu

    // Upload the loaded model to the GPU (call with the GL context current;
    // cheap once done). Returns true when the scene can be drawn.
    bool ready_to_draw();

    struct DrawParams
    {
        float view_proj[16];   // projection * view (eye)
        float model[16];       // cabinet placement in the tracking space
        unsigned game_tex;     // GL texture holding the game frame
        float eye_rect[4];     // this eye's part of the game texture: u, v, width, height
        float crop;            // horizontal fraction of the eye's image to show (4:3 from widescreen)
        float wheel_degrees;   // cabinet wheel rotation, + = anticlockwise (left)
    };

    // Draw the cabinet into the currently bound framebuffer (depth buffer
    // attached), already cleared. Saves and restores the GL state it uses.
    void draw(const DrawParams& p);

    void destroy_gl();
}
}
