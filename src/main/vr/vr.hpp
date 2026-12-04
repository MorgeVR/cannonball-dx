/***************************************************************************
    VR headset support (OpenXR, Meta Quest standalone).

    The game keeps rendering exactly as on the desktop: the stereo engine
    packs both eyes into one frame (see stereo.hpp), the GL renderer turns it
    into RGB. In VR that final draw goes into an OpenXR swapchain image, and
    each eye's half is shown to that eye on a large virtual screen (two quad
    layers with per-eye visibility). The headset compositor does the rest.

    Controllers drive the game like a steering wheel (see vr_wheel.hpp).

    Built only when CB_OPENXR is defined (the Android/Quest build). Other
    builds get the inline no-op versions below and never enter VR.
***************************************************************************/

#pragma once

#include <string>
#include <vector>

namespace vr
{
#ifdef CB_OPENXR
    // Start OpenXR on the current thread's GL context (call after video.init
    // and input.init). Returns false if no headset/runtime: stay on desktop.
    bool init();
    void shutdown();

    // Poll runtime events and, when the session is running, wait for and
    // begin the next headset frame. Returns false when no frame should be
    // produced now (session idle, headset off): sleep briefly and call again.
    bool begin_frame();

    // Seconds of real time since the previous frame began (for game pacing).
    double frame_delta();

    // The app has input focus (no system menu over it): run the game.
    bool focused();

    // The runtime asked the app to exit.
    bool exit_requested();

    // Read controllers and feed steering, pedals and buttons to the game.
    void update_controls();

    // Bracket the game's final draw: route it into a headset image.
    bool begin_image(int frame_width, int frame_height);
    void end_image();

    // Submit the frame (the latest game image on the virtual screen).
    void end_frame();

    // Full-screen text message in the headset, for errors before the game
    // can start (e.g. ROMs missing). Runs its own OpenXR session and returns
    // when the user presses a button or leaves the app.
    void show_message(const std::vector<std::string>& lines);

    // A headset session is running (the VR menu page is offered).
    bool active();

    // Apply changed VR settings (wheel lock, refresh rate) at once.
    void apply_settings();

    // Show the steering wheel while the VR settings page is open, so its
    // position can be adjusted by eye. Call every menu frame.
    void set_wheel_preview(bool on);

    // Skybox state for the menu: "" when ready, else "LOADING", "NO IMAGE", "ERROR".
    std::string sky_state();

    // PC: copy the latest game image (left eye) to the desktop window.
    void mirror_to_window();

    // Arcade cabinet model state for the menu: "" when ready to use,
    // otherwise a short reason ("LOADING", "NO MODEL", "ERROR").
    std::string cabinet_state();
#else
    inline bool init() { return false; }
    inline void shutdown() {}
    inline bool begin_frame() { return false; }
    inline double frame_delta() { return 0.0; }
    inline bool focused() { return false; }
    inline bool exit_requested() { return false; }
    inline void update_controls() {}
    inline bool begin_image(int, int) { return false; }
    inline void end_image() {}
    inline void end_frame() {}
    inline void show_message(const std::vector<std::string>&) {}
    inline bool active() { return false; }
    inline void apply_settings() {}
    inline void set_wheel_preview(bool) {}
    inline std::string cabinet_state() { return "NO MODEL"; }
    inline void mirror_to_window() {}
    inline std::string sky_state() { return "NO IMAGE"; }
#endif
}
