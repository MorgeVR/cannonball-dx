/***************************************************************************
    VR headset support for Meta Quest (OpenXR on Android). See vr.hpp.

    - Session on the game's own EGL context (created by SDL).
    - One swapchain holding the packed stereo frame; two quad layers show
      each eye's half to that eye on a large screen in front of the player.
    - Headset at 120 Hz where available: the 60 fps game then shows each
      frame for exactly two headset frames (no judder).
    - Controllers: two-handed or one-handed steering wheel, triggers as
      pedals, face buttons for gear, start, view and menus.
***************************************************************************/

#ifdef CB_OPENXR

#include <jni.h>
#include <EGL/egl.h>
#include <SDL.h>
#include <SDL_system.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>

#define XR_USE_PLATFORM_ANDROID
#define XR_USE_GRAPHICS_API_OPENGL_ES
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include "vr/vr.hpp"
#include "vr/vr_wheel.hpp"
#include "vr/vr_font.hpp"
#include "vr/vr_scene.hpp"
#include "main.hpp"
#include "frontend/config.hpp"
#include "sdl2/input.hpp"

namespace vr_bridge
{
    void set_render_target(unsigned int fbo, int width, int height);
    void clear_render_target();
}

#ifndef GL_SRGB8_ALPHA8
#define GL_SRGB8_ALPHA8 0x8C43
#endif
#ifndef GL_RGBA8
#define GL_RGBA8 0x8058
#endif
#ifndef GL_FRAMEBUFFER_SRGB_EXT
#define GL_FRAMEBUFFER_SRGB_EXT 0x8DB9
#endif

namespace vr
{
namespace
{
    // ------------------------------------------------------------------------
    // Logging
    // ------------------------------------------------------------------------
    const char* result_name(XrInstance inst, XrResult r)
    {
        static char buf[XR_MAX_RESULT_STRING_SIZE];
        if (inst != XR_NULL_HANDLE && xrResultToString(inst, r, buf) == XR_SUCCESS)
            return buf;
        SDL_snprintf(buf, sizeof(buf), "XrResult %d", static_cast<int>(r));
        return buf;
    }

    // ------------------------------------------------------------------------
    // State
    // ------------------------------------------------------------------------
    struct Hand
    {
        XrPath path = XR_NULL_PATH;
        XrSpace space = XR_NULL_HANDLE;
    };

    struct Context
    {
        // Android
        JavaVM* vm = nullptr;
        jobject activity = nullptr;     // global ref

        // OpenXR core
        XrInstance instance = XR_NULL_HANDLE;
        XrSystemId system = XR_NULL_SYSTEM_ID;
        XrSession session = XR_NULL_HANDLE;
        XrSpace local = XR_NULL_HANDLE;
        XrSessionState state = XR_SESSION_STATE_UNKNOWN;
        bool running = false;
        bool exit_requested = false;
        bool has_refresh_ext = false;

        // Own EGL context (message screen only)
        bool own_egl = false;
        EGLDisplay egl_display = EGL_NO_DISPLAY;
        EGLContext egl_context = EGL_NO_CONTEXT;
        EGLSurface egl_surface = EGL_NO_SURFACE;

        // Swapchain (packed stereo frame)
        XrSwapchain swapchain = XR_NULL_HANDLE;
        int sw_width = 0, sw_height = 0;
        int64_t sw_format = 0;
        std::vector<XrSwapchainImageOpenGLESKHR> images;
        std::vector<GLuint> fbos;
        uint32_t acquired = 0;
        bool image_acquired = false;
        bool image_ready = false;       // a released image exists to show
        bool srgb_write_control = false;
        int frame_w = 0, frame_h = 0;   // game frame the image holds

        // Steering wheel image (static swapchain, loaded once)
        XrSwapchain wheel_swapchain = XR_NULL_HANDLE;
        int wheel_w = 0, wheel_h = 0;
        bool wheel_tried = false;
        bool wheel_preview = false;

        // Cabinet view: one swapchain per eye, rendered by us, shown as a
        // projection layer. The game frame goes into our own texture.
        struct Eye
        {
            XrSwapchain swapchain = XR_NULL_HANDLE;
            std::vector<XrSwapchainImageOpenGLESKHR> images;
            std::vector<GLuint> fbos;
        } eyes[2];
        int eye_w = 0, eye_h = 0;
        int64_t eye_format = 0;
        GLuint eye_depth = 0;
        bool eye_msaa = false;
        bool eyes_failed = false;
        GLuint game_fbo = 0, game_tex = 0;
        int game_w = 0, game_h = 0;
        bool game_in_texture = false;   // this frame's game image went to game_tex

        // Frame timing
        XrFrameState frame_state{ XR_TYPE_FRAME_STATE };
        bool frame_begun = false;
        XrTime last_display_time = 0;
        double delta = 0.0;

        // Input
        XrActionSet action_set = XR_NULL_HANDLE;
        XrAction a_grip_pose = XR_NULL_HANDLE, a_squeeze = XR_NULL_HANDLE,
                 a_trigger = XR_NULL_HANDLE, a_stick = XR_NULL_HANDLE,
                 a_button_a = XR_NULL_HANDLE, a_button_b = XR_NULL_HANDLE,
                 a_button_x = XR_NULL_HANDLE, a_button_y = XR_NULL_HANDLE,
                 a_menu = XR_NULL_HANDLE, a_haptic = XR_NULL_HANDLE;
        Hand hands[2];                  // 0 = left, 1 = right
        Wheel wheel;
        bool key_state[20] = {};        // last state sent per Input::presses
        bool sticks_dir[4] = {};        // menu stick directions, with hysteresis
    };

    Context ctx;
    bool loader_initialised = false;

    // ------------------------------------------------------------------------
    // Helpers
    // ------------------------------------------------------------------------
    bool ok(XrResult r, const char* what)
    {
        if (XR_SUCCEEDED(r)) return true;
        SDL_Log("VR: %s failed: %s", what, result_name(ctx.instance, r));
        return false;
    }

    XrPath path(const char* p)
    {
        XrPath out = XR_NULL_PATH;
        xrStringToPath(ctx.instance, p, &out);
        return out;
    }

    template <typename T>
    bool get_proc(const char* name, T& fn)
    {
        return ok(xrGetInstanceProcAddr(ctx.instance, name, reinterpret_cast<PFN_xrVoidFunction*>(&fn)), name);
    }

    bool android_handles()
    {
        if (ctx.vm && ctx.activity) return true;
        JNIEnv* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
        jobject act = static_cast<jobject>(SDL_AndroidGetActivity());
        if (!env || !act)
        {
            SDL_Log("VR: no JNI environment/activity");
            return false;
        }
        env->GetJavaVM(&ctx.vm);
        ctx.activity = env->NewGlobalRef(act);
        env->DeleteLocalRef(act);
        return ctx.vm && ctx.activity;
    }

    bool init_loader()
    {
        if (loader_initialised) return true;
        PFN_xrInitializeLoaderKHR init_fn = nullptr;
        if (XR_FAILED(xrGetInstanceProcAddr(XR_NULL_HANDLE, "xrInitializeLoaderKHR",
                                            reinterpret_cast<PFN_xrVoidFunction*>(&init_fn))) || !init_fn)
        {
            SDL_Log("VR: xrInitializeLoaderKHR unavailable");
            return false;
        }
        XrLoaderInitInfoAndroidKHR info{ XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR };
        info.applicationVM = ctx.vm;
        info.applicationContext = ctx.activity;
        if (!ok(init_fn(reinterpret_cast<const XrLoaderInitInfoBaseHeaderKHR*>(&info)), "xrInitializeLoaderKHR"))
            return false;
        loader_initialised = true;
        return true;
    }

    bool has_extension(const std::vector<XrExtensionProperties>& exts, const char* name)
    {
        for (const auto& e : exts)
            if (std::strcmp(e.extensionName, name) == 0) return true;
        return false;
    }

    bool create_instance()
    {
        uint32_t count = 0;
        xrEnumerateInstanceExtensionProperties(nullptr, 0, &count, nullptr);
        std::vector<XrExtensionProperties> exts(count, { XR_TYPE_EXTENSION_PROPERTIES });
        xrEnumerateInstanceExtensionProperties(nullptr, count, &count, exts.data());

        std::vector<const char*> enable = { XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME,
                                            XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME };
        for (const char* e : enable)
        {
            if (!has_extension(exts, e))
            {
                SDL_Log("VR: runtime lacks %s", e);
                return false;
            }
        }
        ctx.has_refresh_ext = has_extension(exts, XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME);
        if (ctx.has_refresh_ext) enable.push_back(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME);

        XrInstanceCreateInfoAndroidKHR android{ XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR };
        android.applicationVM = ctx.vm;
        android.applicationActivity = ctx.activity;

        XrInstanceCreateInfo ci{ XR_TYPE_INSTANCE_CREATE_INFO };
        ci.next = &android;
        SDL_strlcpy(ci.applicationInfo.applicationName, "CannonBall DX VR", XR_MAX_APPLICATION_NAME_SIZE);
        ci.applicationInfo.applicationVersion = 1;
        SDL_strlcpy(ci.applicationInfo.engineName, "CannonBall", XR_MAX_ENGINE_NAME_SIZE);
        ci.applicationInfo.engineVersion = 1;
#ifdef XR_API_VERSION_1_0
        ci.applicationInfo.apiVersion = XR_API_VERSION_1_0;      // widest runtime support
#else
        ci.applicationInfo.apiVersion = XR_CURRENT_API_VERSION;
#endif
        ci.enabledExtensionCount = static_cast<uint32_t>(enable.size());
        ci.enabledExtensionNames = enable.data();
        if (!ok(xrCreateInstance(&ci, &ctx.instance), "xrCreateInstance")) return false;

        XrSystemGetInfo si{ XR_TYPE_SYSTEM_GET_INFO };
        si.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
        return ok(xrGetSystem(ctx.instance, &si, &ctx.system), "xrGetSystem");
    }

    bool create_session(EGLDisplay display, EGLContext context)
    {
        PFN_xrGetOpenGLESGraphicsRequirementsKHR get_req = nullptr;
        if (!get_proc("xrGetOpenGLESGraphicsRequirementsKHR", get_req)) return false;
        XrGraphicsRequirementsOpenGLESKHR req{ XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_ES_KHR };
        if (!ok(get_req(ctx.instance, ctx.system, &req), "graphics requirements")) return false;

        EGLint config_id = 0;
        eglQueryContext(display, context, EGL_CONFIG_ID, &config_id);
        const EGLint attrs[] = { EGL_CONFIG_ID, config_id, EGL_NONE };
        EGLConfig config = nullptr;
        EGLint n = 0;
        if (!eglChooseConfig(display, attrs, &config, 1, &n) || n < 1)
        {
            SDL_Log("VR: could not find the GL context's EGL config");
            return false;
        }

        XrGraphicsBindingOpenGLESAndroidKHR binding{ XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR };
        binding.display = display;
        binding.config = config;
        binding.context = context;

        XrSessionCreateInfo sci{ XR_TYPE_SESSION_CREATE_INFO };
        sci.next = &binding;
        sci.systemId = ctx.system;
        if (!ok(xrCreateSession(ctx.instance, &sci, &ctx.session), "xrCreateSession")) return false;

        XrReferenceSpaceCreateInfo rs{ XR_TYPE_REFERENCE_SPACE_CREATE_INFO };
        rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
        rs.poseInReferenceSpace.orientation.w = 1.0f;
        if (!ok(xrCreateReferenceSpace(ctx.session, &rs, &ctx.local), "local space")) return false;

        const char* exts = reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
        ctx.srgb_write_control = exts && std::strstr(exts, "GL_EXT_sRGB_write_control");
        return true;
    }

    void destroy_swapchain()
    {
        if (!ctx.fbos.empty()) glDeleteFramebuffers(static_cast<GLsizei>(ctx.fbos.size()), ctx.fbos.data());
        ctx.fbos.clear();
        ctx.images.clear();
        if (ctx.swapchain != XR_NULL_HANDLE) xrDestroySwapchain(ctx.swapchain);
        ctx.swapchain = XR_NULL_HANDLE;
        ctx.sw_width = ctx.sw_height = 0;
        ctx.image_ready = false;
    }

    // The game's pixels (and the cabinet's textures) are gamma encoded. An
    // sRGB swapchain with sRGB encoding switched off for our writes stores
    // them unchanged, which the compositor then reads correctly. Without
    // write control, a plain RGBA8 swapchain is the closest match.
    int64_t choose_format()
    {
        uint32_t count = 0;
        xrEnumerateSwapchainFormats(ctx.session, 0, &count, nullptr);
        std::vector<int64_t> formats(count);
        xrEnumerateSwapchainFormats(ctx.session, count, &count, formats.data());
        auto offered = [&](int64_t f) { return std::find(formats.begin(), formats.end(), f) != formats.end(); };
        if (ctx.srgb_write_control && offered(GL_SRGB8_ALPHA8)) return GL_SRGB8_ALPHA8;
        if (offered(GL_RGBA8))                                   return GL_RGBA8;
        return formats.empty() ? 0 : formats[0];
    }

    bool create_swapchain(int width, int height)
    {
        destroy_swapchain();

        ctx.sw_format = choose_format();
        if (!ctx.sw_format) return false;

        XrSwapchainCreateInfo sci{ XR_TYPE_SWAPCHAIN_CREATE_INFO };
        sci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
        sci.format = ctx.sw_format;
        sci.sampleCount = 1;
        sci.width = static_cast<uint32_t>(width);
        sci.height = static_cast<uint32_t>(height);
        sci.faceCount = 1;
        sci.arraySize = 1;
        sci.mipCount = 1;
        if (!ok(xrCreateSwapchain(ctx.session, &sci, &ctx.swapchain), "xrCreateSwapchain")) return false;

        uint32_t n = 0;
        xrEnumerateSwapchainImages(ctx.swapchain, 0, &n, nullptr);
        ctx.images.assign(n, { XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR });
        xrEnumerateSwapchainImages(ctx.swapchain, n, &n,
                                   reinterpret_cast<XrSwapchainImageBaseHeader*>(ctx.images.data()));
        ctx.fbos.assign(n, 0);
        glGenFramebuffers(static_cast<GLsizei>(n), ctx.fbos.data());
        for (uint32_t i = 0; i < n; ++i)
        {
            glBindFramebuffer(GL_FRAMEBUFFER, ctx.fbos[i]);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, ctx.images[i].image, 0);
        }
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        ctx.sw_width = width;
        ctx.sw_height = height;
        SDL_Log("VR: swapchain %dx%d, format 0x%llx%s", width, height,
                static_cast<unsigned long long>(ctx.sw_format),
                ctx.sw_format == GL_SRGB8_ALPHA8 ? " (sRGB, write control)" : "");
        return true;
    }

    // ------------------------------------------------------------------------
    // Controller actions
    // ------------------------------------------------------------------------
    XrAction make_action(const char* name, const char* label, XrActionType type, bool per_hand)
    {
        XrActionCreateInfo ai{ XR_TYPE_ACTION_CREATE_INFO };
        SDL_strlcpy(ai.actionName, name, XR_MAX_ACTION_NAME_SIZE);
        SDL_strlcpy(ai.localizedActionName, label, XR_MAX_LOCALIZED_ACTION_NAME_SIZE);
        ai.actionType = type;
        XrPath subpaths[2] = { ctx.hands[0].path, ctx.hands[1].path };
        if (per_hand)
        {
            ai.countSubactionPaths = 2;
            ai.subactionPaths = subpaths;
        }
        XrAction a = XR_NULL_HANDLE;
        ok(xrCreateAction(ctx.action_set, &ai, &a), name);
        return a;
    }

    bool create_actions()
    {
        ctx.hands[0].path = path("/user/hand/left");
        ctx.hands[1].path = path("/user/hand/right");

        XrActionSetCreateInfo asi{ XR_TYPE_ACTION_SET_CREATE_INFO };
        SDL_strlcpy(asi.actionSetName, "driving", XR_MAX_ACTION_SET_NAME_SIZE);
        SDL_strlcpy(asi.localizedActionSetName, "Driving", XR_MAX_LOCALIZED_ACTION_SET_NAME_SIZE);
        if (!ok(xrCreateActionSet(ctx.instance, &asi, &ctx.action_set), "action set")) return false;

        ctx.a_grip_pose = make_action("grip_pose", "Hand pose",          XR_ACTION_TYPE_POSE_INPUT,       true);
        ctx.a_squeeze   = make_action("hold_wheel", "Hold wheel",        XR_ACTION_TYPE_FLOAT_INPUT,      true);
        ctx.a_trigger   = make_action("pedal", "Accelerate / brake",     XR_ACTION_TYPE_FLOAT_INPUT,      true);
        ctx.a_stick     = make_action("stick", "Steer / navigate",       XR_ACTION_TYPE_VECTOR2F_INPUT,   true);
        ctx.a_button_a  = make_action("button_a", "Gear / accept",       XR_ACTION_TYPE_BOOLEAN_INPUT,    false);
        ctx.a_button_b  = make_action("button_b", "View / back",         XR_ACTION_TYPE_BOOLEAN_INPUT,    false);
        ctx.a_button_x  = make_action("button_x", "Gear",                XR_ACTION_TYPE_BOOLEAN_INPUT,    false);
        ctx.a_button_y  = make_action("button_y", "Start",               XR_ACTION_TYPE_BOOLEAN_INPUT,    false);
        ctx.a_menu      = make_action("menu", "Menu",                    XR_ACTION_TYPE_BOOLEAN_INPUT,    false);
        ctx.a_haptic    = make_action("rumble", "Rumble",                XR_ACTION_TYPE_VIBRATION_OUTPUT, true);

        const XrActionSuggestedBinding b[] = {
            { ctx.a_grip_pose, path("/user/hand/left/input/grip/pose") },
            { ctx.a_grip_pose, path("/user/hand/right/input/grip/pose") },
            { ctx.a_squeeze,   path("/user/hand/left/input/squeeze/value") },
            { ctx.a_squeeze,   path("/user/hand/right/input/squeeze/value") },
            { ctx.a_trigger,   path("/user/hand/left/input/trigger/value") },
            { ctx.a_trigger,   path("/user/hand/right/input/trigger/value") },
            { ctx.a_stick,     path("/user/hand/left/input/thumbstick") },
            { ctx.a_stick,     path("/user/hand/right/input/thumbstick") },
            { ctx.a_button_a,  path("/user/hand/right/input/a/click") },
            { ctx.a_button_b,  path("/user/hand/right/input/b/click") },
            { ctx.a_button_x,  path("/user/hand/left/input/x/click") },
            { ctx.a_button_y,  path("/user/hand/left/input/y/click") },
            { ctx.a_menu,      path("/user/hand/left/input/menu/click") },
            { ctx.a_haptic,    path("/user/hand/left/output/haptic") },
            { ctx.a_haptic,    path("/user/hand/right/output/haptic") },
        };
        XrInteractionProfileSuggestedBinding sb{ XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING };
        sb.interactionProfile = path("/interaction_profiles/oculus/touch_controller");
        sb.suggestedBindings = b;
        sb.countSuggestedBindings = sizeof(b) / sizeof(b[0]);
        if (!ok(xrSuggestInteractionProfileBindings(ctx.instance, &sb), "suggest bindings")) return false;

        for (Hand& h : ctx.hands)
        {
            XrActionSpaceCreateInfo si{ XR_TYPE_ACTION_SPACE_CREATE_INFO };
            si.action = ctx.a_grip_pose;
            si.subactionPath = h.path;
            si.poseInActionSpace.orientation.w = 1.0f;
            if (!ok(xrCreateActionSpace(ctx.session, &si, &h.space), "hand space")) return false;
        }

        XrSessionActionSetsAttachInfo at{ XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO };
        at.countActionSets = 1;
        at.actionSets = &ctx.action_set;
        return ok(xrAttachSessionActionSets(ctx.session, &at), "attach actions");
    }

    float get_float(XrAction a, int hand)
    {
        XrActionStateGetInfo gi{ XR_TYPE_ACTION_STATE_GET_INFO };
        gi.action = a;
        gi.subactionPath = hand >= 0 ? ctx.hands[hand].path : XR_NULL_PATH;
        XrActionStateFloat st{ XR_TYPE_ACTION_STATE_FLOAT };
        return XR_SUCCEEDED(xrGetActionStateFloat(ctx.session, &gi, &st)) && st.isActive ? st.currentState : 0.0f;
    }

    XrVector2f get_vec2(XrAction a, int hand)
    {
        XrActionStateGetInfo gi{ XR_TYPE_ACTION_STATE_GET_INFO };
        gi.action = a;
        gi.subactionPath = ctx.hands[hand].path;
        XrActionStateVector2f st{ XR_TYPE_ACTION_STATE_VECTOR2F };
        if (XR_SUCCEEDED(xrGetActionStateVector2f(ctx.session, &gi, &st)) && st.isActive) return st.currentState;
        return { 0.0f, 0.0f };
    }

    bool get_bool(XrAction a)
    {
        XrActionStateGetInfo gi{ XR_TYPE_ACTION_STATE_GET_INFO };
        gi.action = a;
        XrActionStateBoolean st{ XR_TYPE_ACTION_STATE_BOOLEAN };
        return XR_SUCCEEDED(xrGetActionStateBoolean(ctx.session, &gi, &st)) && st.isActive && st.currentState;
    }

    HandInput locate_hand(int hand, float squeeze)
    {
        HandInput h;
        h.grip = squeeze > 0.5f;
        XrSpaceLocation loc{ XR_TYPE_SPACE_LOCATION };
        if (XR_SUCCEEDED(xrLocateSpace(ctx.hands[hand].space, ctx.local, ctx.frame_state.predictedDisplayTime, &loc)))
        {
            const XrSpaceLocationFlags need = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
            h.tracked = (loc.locationFlags & need) == need;
            h.pos = { loc.pose.position.x, loc.pose.position.y, loc.pose.position.z };
            h.ori = { loc.pose.orientation.x, loc.pose.orientation.y, loc.pose.orientation.z, loc.pose.orientation.w };
        }
        return h;
    }

    void set_key(Input::presses p, bool down)
    {
        if (ctx.key_state[p] == down) return;   // only send changes: keyboard/pads still work
        ctx.key_state[p] = down;
        input.set_virtual_key(p, down);
    }

    void release_all_keys()
    {
        for (int p = 0; p < 20; ++p)
            set_key(static_cast<Input::presses>(p), false);
        input.vr_axes = false;
    }

    // ------------------------------------------------------------------------
    // Session events
    // ------------------------------------------------------------------------
    void request_refresh_rate()
    {
        if (!ctx.has_refresh_ext || config.video.vr_refresh <= 0) return;
        PFN_xrEnumerateDisplayRefreshRatesFB enum_fn = nullptr;
        PFN_xrRequestDisplayRefreshRateFB req_fn = nullptr;
        if (!get_proc("xrEnumerateDisplayRefreshRatesFB", enum_fn) ||
            !get_proc("xrRequestDisplayRefreshRateFB", req_fn)) return;

        uint32_t n = 0;
        enum_fn(ctx.session, 0, &n, nullptr);
        std::vector<float> rates(n);
        enum_fn(ctx.session, n, &n, rates.data());
        if (rates.empty()) return;

        // The wanted rate if offered; otherwise the highest rate below it.
        const float want = static_cast<float>(config.video.vr_refresh);
        float pick = 0.0f;
        for (float r : rates)
            if (r <= want + 0.5f && r > pick) pick = r;
        if (pick <= 0.0f) pick = *std::min_element(rates.begin(), rates.end());
        if (ok(req_fn(ctx.session, pick), "request refresh rate"))
            SDL_Log("VR: display refresh %.0f Hz", pick);
    }

    void poll_events()
    {
        XrEventDataBuffer ev{ XR_TYPE_EVENT_DATA_BUFFER };
        while (xrPollEvent(ctx.instance, &ev) == XR_SUCCESS)
        {
            switch (ev.type)
            {
                case XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED:
                {
                    const auto& sc = *reinterpret_cast<XrEventDataSessionStateChanged*>(&ev);
                    ctx.state = sc.state;
                    if (sc.state == XR_SESSION_STATE_READY)
                    {
                        XrSessionBeginInfo bi{ XR_TYPE_SESSION_BEGIN_INFO };
                        bi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                        if (ok(xrBeginSession(ctx.session, &bi), "xrBeginSession"))
                        {
                            ctx.running = true;
                            ctx.last_display_time = 0;
                            request_refresh_rate();
                        }
                    }
                    else if (sc.state == XR_SESSION_STATE_STOPPING)
                    {
                        xrEndSession(ctx.session);
                        ctx.running = false;
                    }
                    else if (sc.state == XR_SESSION_STATE_EXITING || sc.state == XR_SESSION_STATE_LOSS_PENDING)
                    {
                        ctx.running = false;
                        ctx.exit_requested = true;
                    }
                    break;
                }
                case XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING:
                    ctx.running = false;
                    ctx.exit_requested = true;
                    break;
                default:
                    break;   // recentring is handled by the runtime (LOCAL space)
            }
            ev = { XR_TYPE_EVENT_DATA_BUFFER };
        }
    }

    // ------------------------------------------------------------------------
    // Steering wheel
    //
    // A cut-out photo of a wheel (32-bit BMP with alpha) shown as its own
    // layer, tilted like a real wheel and turned by the steering. The player
    // can replace it with "wheel.bmp" in the app folder; otherwise the
    // bundled res/vr_wheel.bmp is used.
    // ------------------------------------------------------------------------
    Quat quat_mul(const Quat& a, const Quat& b)
    {
        return { a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
                 a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
                 a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
                 a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z };
    }

    void load_wheel()
    {
        ctx.wheel_tried = true;
        SDL_Surface* loaded = SDL_LoadBMP("wheel.bmp");
        if (loaded) SDL_Log("VR: using wheel.bmp from the app folder");
        else        loaded = SDL_LoadBMP("res/vr_wheel.bmp");
        if (!loaded)
        {
            SDL_Log("VR: no wheel image (%s)", SDL_GetError());
            return;
        }
        // Bytes R,G,B,A in memory, as GL_RGBA/GL_UNSIGNED_BYTE expects.
        SDL_Surface* img = SDL_ConvertSurfaceFormat(loaded, SDL_PIXELFORMAT_ABGR8888, 0);
        SDL_FreeSurface(loaded);
        if (!img) return;

        const int w = img->w, h = img->h;
        XrSwapchainCreateInfo sci{ XR_TYPE_SWAPCHAIN_CREATE_INFO };
        sci.createFlags = XR_SWAPCHAIN_CREATE_STATIC_IMAGE_BIT;
        sci.usageFlags = XR_SWAPCHAIN_USAGE_SAMPLED_BIT | XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT | XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
        sci.format = ctx.sw_format ? ctx.sw_format : GL_RGBA8;   // same colour handling as the screen
        sci.sampleCount = 1;
        sci.width = static_cast<uint32_t>(w);
        sci.height = static_cast<uint32_t>(h);
        sci.faceCount = 1;
        sci.arraySize = 1;
        sci.mipCount = 1;
        if (!ok(xrCreateSwapchain(ctx.session, &sci, &ctx.wheel_swapchain), "wheel swapchain"))
        {
            SDL_FreeSurface(img);
            return;
        }

        uint32_t n = 0;
        xrEnumerateSwapchainImages(ctx.wheel_swapchain, 0, &n, nullptr);
        std::vector<XrSwapchainImageOpenGLESKHR> imgs(n, { XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR });
        xrEnumerateSwapchainImages(ctx.wheel_swapchain, n, &n,
                                   reinterpret_cast<XrSwapchainImageBaseHeader*>(imgs.data()));

        // GL images start at the bottom row: upload the rows upside down.
        std::vector<uint8_t> rows(static_cast<size_t>(w) * h * 4);
        const uint8_t* src = static_cast<const uint8_t*>(img->pixels);
        for (int y = 0; y < h; ++y)
            std::memcpy(&rows[static_cast<size_t>(h - 1 - y) * w * 4], src + static_cast<size_t>(y) * img->pitch, static_cast<size_t>(w) * 4);
        SDL_FreeSurface(img);

        uint32_t idx = 0;
        XrSwapchainImageAcquireInfo ai{ XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO };
        if (!ok(xrAcquireSwapchainImage(ctx.wheel_swapchain, &ai, &idx), "acquire wheel")) return;
        XrSwapchainImageWaitInfo wi{ XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO };
        wi.timeout = XR_INFINITE_DURATION;
        xrWaitSwapchainImage(ctx.wheel_swapchain, &wi);
        glBindTexture(GL_TEXTURE_2D, imgs[idx].image);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rows.data());
        glBindTexture(GL_TEXTURE_2D, 0);
        XrSwapchainImageReleaseInfo ri{ XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO };
        xrReleaseSwapchainImage(ctx.wheel_swapchain, &ri);
        ctx.wheel_w = w;
        ctx.wheel_h = h;
        SDL_Log("VR: wheel image %dx%d", w, h);
    }

    bool wheel_visible()
    {
        if (ctx.wheel_swapchain == XR_NULL_HANDLE) return false;
        if (cannonball::state == cannonball::STATE_MENU)
            return ctx.wheel_preview;   // the VR settings page is open
        ctx.wheel_preview = false;
        return config.video.vr_wheel_show && cannonball::state == cannonball::STATE_GAME;
    }

    XrCompositionLayerQuad make_wheel_quad()
    {
        // Turn the drawn wheel with the steering: full lock = the two-handed
        // lock angle, whichever way the player steers (hands or stick).
        const float spin = -ctx.wheel.steering() * static_cast<float>(config.video.vr_wheel_lock);
        const float pi = 3.14159265f;
        const float tilt = -static_cast<float>(config.video.vr_wheel_tilt) * pi / 180.0f;   // top away from player
        const float a = spin * pi / 180.0f;
        const Quat q = quat_mul(Quat{ std::sin(tilt / 2), 0.0f, 0.0f, std::cos(tilt / 2) },
                                Quat{ 0.0f, 0.0f, std::sin(a / 2), std::cos(a / 2) });

        const float size = config.video.vr_wheel_size / 100.0f;
        XrCompositionLayerQuad wq{ XR_TYPE_COMPOSITION_LAYER_QUAD };
        wq.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT |
                        XR_COMPOSITION_LAYER_UNPREMULTIPLIED_ALPHA_BIT;
        wq.space = ctx.local;
        wq.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
        wq.subImage.swapchain = ctx.wheel_swapchain;
        wq.subImage.imageRect = { { 0, 0 }, { ctx.wheel_w, ctx.wheel_h } };
        wq.pose.orientation = { q.x, q.y, q.z, q.w };
        wq.pose.position = { 0.0f, config.video.vr_wheel_height / 100.0f, -config.video.vr_wheel_distance / 100.0f };
        wq.size = { size, size * ctx.wheel_h / std::max(1, ctx.wheel_w) };
        return wq;
    }

    // ------------------------------------------------------------------------
    // Cabinet view
    // ------------------------------------------------------------------------
    PFNGLFRAMEBUFFERTEXTURE2DMULTISAMPLEEXTPROC p_fb_tex_ms = nullptr;
    PFNGLRENDERBUFFERSTORAGEMULTISAMPLEEXTPROC p_rb_storage_ms = nullptr;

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

    void destroy_eyes()
    {
        for (auto& e : ctx.eyes)
        {
            if (!e.fbos.empty()) glDeleteFramebuffers(static_cast<GLsizei>(e.fbos.size()), e.fbos.data());
            e.fbos.clear();
            e.images.clear();
            if (e.swapchain != XR_NULL_HANDLE) xrDestroySwapchain(e.swapchain);
            e.swapchain = XR_NULL_HANDLE;
        }
        if (ctx.eye_depth) glDeleteRenderbuffers(1, &ctx.eye_depth);
        ctx.eye_depth = 0;
        ctx.eye_w = ctx.eye_h = 0;
    }

    bool create_eyes()
    {
        destroy_eyes();
        uint32_t n = 0;
        xrEnumerateViewConfigurationViews(ctx.instance, ctx.system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, &n, nullptr);
        std::vector<XrViewConfigurationView> views(n, { XR_TYPE_VIEW_CONFIGURATION_VIEW });
        xrEnumerateViewConfigurationViews(ctx.instance, ctx.system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, n, &n, views.data());
        if (n < 2) return false;
        ctx.eye_w = static_cast<int>(views[0].recommendedImageRectWidth);
        ctx.eye_h = static_cast<int>(views[0].recommendedImageRectHeight);
        ctx.eye_format = choose_format();
        if (!ctx.eye_format || ctx.eye_w <= 0 || ctx.eye_h <= 0) return false;

        // 4x MSAA resolved on tile, if the driver offers it (Quest does).
        if (!p_fb_tex_ms && has_gl_ext("GL_EXT_multisampled_render_to_texture"))
        {
            p_fb_tex_ms = reinterpret_cast<PFNGLFRAMEBUFFERTEXTURE2DMULTISAMPLEEXTPROC>(
                eglGetProcAddress("glFramebufferTexture2DMultisampleEXT"));
            p_rb_storage_ms = reinterpret_cast<PFNGLRENDERBUFFERSTORAGEMULTISAMPLEEXTPROC>(
                eglGetProcAddress("glRenderbufferStorageMultisampleEXT"));
        }
        ctx.eye_msaa = p_fb_tex_ms && p_rb_storage_ms;

        glGenRenderbuffers(1, &ctx.eye_depth);
        glBindRenderbuffer(GL_RENDERBUFFER, ctx.eye_depth);
        if (ctx.eye_msaa) p_rb_storage_ms(GL_RENDERBUFFER, 4, GL_DEPTH_COMPONENT24, ctx.eye_w, ctx.eye_h);
        else glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, ctx.eye_w, ctx.eye_h);
        glBindRenderbuffer(GL_RENDERBUFFER, 0);

        for (auto& e : ctx.eyes)
        {
            XrSwapchainCreateInfo sci{ XR_TYPE_SWAPCHAIN_CREATE_INFO };
            sci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
            sci.format = ctx.eye_format;
            sci.sampleCount = 1;
            sci.width = static_cast<uint32_t>(ctx.eye_w);
            sci.height = static_cast<uint32_t>(ctx.eye_h);
            sci.faceCount = 1;
            sci.arraySize = 1;
            sci.mipCount = 1;
            if (!ok(xrCreateSwapchain(ctx.session, &sci, &e.swapchain), "eye swapchain")) return false;
            uint32_t count = 0;
            xrEnumerateSwapchainImages(e.swapchain, 0, &count, nullptr);
            e.images.assign(count, { XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR });
            xrEnumerateSwapchainImages(e.swapchain, count, &count,
                                       reinterpret_cast<XrSwapchainImageBaseHeader*>(e.images.data()));
            e.fbos.assign(count, 0);
            glGenFramebuffers(static_cast<GLsizei>(count), e.fbos.data());
            for (uint32_t i = 0; i < count; ++i)
            {
                glBindFramebuffer(GL_FRAMEBUFFER, e.fbos[i]);
                if (ctx.eye_msaa)
                    p_fb_tex_ms(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, e.images[i].image, 0, 4);
                else
                    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, e.images[i].image, 0);
                glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, ctx.eye_depth);
                if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
                {
                    SDL_Log("VR: eye framebuffer incomplete");
                    glBindFramebuffer(GL_FRAMEBUFFER, 0);
                    return false;
                }
            }
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
        }
        SDL_Log("VR: eye images %dx%d%s", ctx.eye_w, ctx.eye_h, ctx.eye_msaa ? ", 4x MSAA" : "");
        return true;
    }

    void destroy_game_texture()
    {
        if (ctx.game_fbo) glDeleteFramebuffers(1, &ctx.game_fbo);
        if (ctx.game_tex) glDeleteTextures(1, &ctx.game_tex);
        ctx.game_fbo = ctx.game_tex = 0;
        ctx.game_w = ctx.game_h = 0;
    }

    bool create_game_texture(int w, int h)
    {
        destroy_game_texture();
        GLint prev = 0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &prev);
        glGenTextures(1, &ctx.game_tex);
        glBindTexture(GL_TEXTURE_2D, ctx.game_tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(prev));
        glGenFramebuffers(1, &ctx.game_fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, ctx.game_fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, ctx.game_tex, 0);
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        const bool complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        if (!complete) { destroy_game_texture(); return false; }
        ctx.game_w = w;
        ctx.game_h = h;
        return true;
    }

    // The cabinet view is chosen and the cabinet is loaded and on the GPU.
    bool cabinet_view()
    {
        if (config.video.vr_view != 1 || ctx.eyes_failed) return false;
        return scene::ready_to_draw();
    }

    // Part of the packed stereo image that one eye sees, in texture units
    // (u, v, width, height; GL origin bottom left).
    void eye_rect(int eye, float out[4])
    {
        if (config.video.vr_swap_eyes) eye = 1 - eye;
        out[0] = 0; out[1] = 0; out[2] = 1; out[3] = 1;
        switch (config.video.stereo)
        {
            case 1: out[0] = eye ? 0.5f : 0.0f; out[2] = 0.5f; break;   // side by side
            case 2: out[0] = eye ? 0.0f : 0.5f; out[2] = 0.5f; break;   // cross-eye
            case 3: out[1] = eye ? 0.0f : 0.5f; out[3] = 0.5f; break;   // top and bottom, left on top
            default: break;
        }
    }

    // Column-major projection from an OpenXR field of view.
    void projection(const XrFovf& fov, float nearz, float farz, float* m)
    {
        const float l = std::tan(fov.angleLeft), r = std::tan(fov.angleRight);
        const float u = std::tan(fov.angleUp), d = std::tan(fov.angleDown);
        std::memset(m, 0, 16 * sizeof(float));
        m[0] = 2.0f / (r - l);
        m[5] = 2.0f / (u - d);
        m[8] = (r + l) / (r - l);
        m[9] = (u + d) / (u - d);
        m[10] = -(farz + nearz) / (farz - nearz);
        m[11] = -1.0f;
        m[14] = -2.0f * farz * nearz / (farz - nearz);
    }

    // Column-major view matrix (inverse of the eye pose).
    void view_matrix(const XrPosef& pose, float* m)
    {
        const float x = pose.orientation.x, y = pose.orientation.y, z = pose.orientation.z, w = pose.orientation.w;
        // Rotation matrix of the pose, rows r0..r2.
        const float R[9] = { 1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w),
                             2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w),
                             2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y) };
        const float* t = &pose.position.x;
        // View = transpose(R), translation -transpose(R) t. Column-major: m[col*4+row].
        for (int row = 0; row < 3; ++row)
            for (int col = 0; col < 3; ++col) m[col * 4 + row] = R[col * 3 + row];
        for (int row = 0; row < 3; ++row)
            m[12 + row] = -(R[0 * 3 + row] * t[0] + R[1 * 3 + row] * t[1] + R[2 * 3 + row] * t[2]);
        m[3] = m[7] = m[11] = 0;
        m[15] = 1;
    }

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

    // Render both eyes and submit them as a projection layer.
    bool submit_cabinet()
    {
        if (ctx.eye_w == 0 && !create_eyes())
        {
            SDL_Log("VR: cabinet view unavailable (eye images)");
            destroy_eyes();
            ctx.eyes_failed = true;
            return false;
        }

        XrViewLocateInfo li{ XR_TYPE_VIEW_LOCATE_INFO };
        li.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        li.displayTime = ctx.frame_state.predictedDisplayTime;
        li.space = ctx.local;
        XrViewState vs{ XR_TYPE_VIEW_STATE };
        XrView views[2] = { { XR_TYPE_VIEW }, { XR_TYPE_VIEW } };
        uint32_t nviews = 0;
        if (XR_FAILED(xrLocateViews(ctx.session, &li, &vs, 2, &nviews, views)) || nviews < 2 ||
            !(vs.viewStateFlags & XR_VIEW_STATE_POSITION_VALID_BIT) ||
            !(vs.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT))
            return false;

        // Cabinet placement: its eye point is the tracking origin (where the
        // head was when the view was last recentred), moved by the seat settings.
        float model[16] = { 1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1 };
        model[13] = -config.video.vr_seat_height / 100.0f;
        model[14] = config.video.vr_seat_forward / 100.0f;

        const float crop = ctx.frame_w > 320 && config.video.widescreen ? 320.0f / ctx.frame_w : 1.0f;
        const float room = std::clamp(config.video.vr_room_light, 0, 4) / 4.0f;
        XrCompositionLayerProjectionView pv[2];
        for (int eye = 0; eye < 2; ++eye)
        {
            auto& e = ctx.eyes[eye];
            uint32_t idx = 0;
            XrSwapchainImageAcquireInfo ai{ XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO };
            if (!ok(xrAcquireSwapchainImage(e.swapchain, &ai, &idx), "acquire eye")) return false;
            XrSwapchainImageWaitInfo wi{ XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO };
            wi.timeout = XR_INFINITE_DURATION;
            xrWaitSwapchainImage(e.swapchain, &wi);

            glBindFramebuffer(GL_FRAMEBUFFER, e.fbos[idx]);
            if (ctx.eye_format == GL_SRGB8_ALPHA8) glDisable(GL_FRAMEBUFFER_SRGB_EXT);
            glViewport(0, 0, ctx.eye_w, ctx.eye_h);
            glDisable(GL_SCISSOR_TEST);
            float bg[3];
            scene::background(room, bg);
            glClearColor(bg[0], bg[1], bg[2], 1.0f);
            glClearDepthf(1.0f);
            glDepthMask(GL_TRUE);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

            scene::DrawParams dp;
            float proj[16], view[16];
            projection(views[eye].fov, 0.03f, 50.0f, proj);
            view_matrix(views[eye].pose, view);
            mat_mul(proj, view, dp.view_proj);
            std::memcpy(dp.model, model, sizeof(model));
            dp.game_tex = ctx.game_tex;
            eye_rect(eye, dp.eye_rect);
            dp.crop = crop;
            dp.wheel_degrees = -ctx.wheel.steering() * static_cast<float>(config.video.vr_wheel_lock);
            dp.eye_pos[0] = views[eye].pose.position.x;
            dp.eye_pos[1] = views[eye].pose.position.y;
            dp.eye_pos[2] = views[eye].pose.position.z;
            dp.room_light = room;
            scene::draw(dp);

            // Depth is not needed after the frame: let the tiler skip storing it.
            const GLenum discard = GL_DEPTH_ATTACHMENT;
            glInvalidateFramebuffer(GL_FRAMEBUFFER, 1, &discard);
            glBindFramebuffer(GL_FRAMEBUFFER, 0);

            XrSwapchainImageReleaseInfo ri{ XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO };
            xrReleaseSwapchainImage(e.swapchain, &ri);

            pv[eye] = { XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW };
            pv[eye].pose = views[eye].pose;
            pv[eye].fov = views[eye].fov;
            pv[eye].subImage.swapchain = e.swapchain;
            pv[eye].subImage.imageRect = { { 0, 0 }, { ctx.eye_w, ctx.eye_h } };
            pv[eye].subImage.imageArrayIndex = 0;
        }

        XrCompositionLayerProjection layer{ XR_TYPE_COMPOSITION_LAYER_PROJECTION };
        layer.space = ctx.local;
        layer.viewCount = 2;
        layer.views = pv;
        const XrCompositionLayerBaseHeader* layers[1] = { reinterpret_cast<const XrCompositionLayerBaseHeader*>(&layer) };
        XrFrameEndInfo fe{ XR_TYPE_FRAME_END_INFO };
        fe.displayTime = ctx.frame_state.predictedDisplayTime;
        fe.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
        fe.layerCount = 1;
        fe.layers = layers;
        ok(xrEndFrame(ctx.session, &fe), "xrEndFrame");
        ctx.frame_begun = false;
        return true;
    }

    // ------------------------------------------------------------------------
    // Virtual screen layers
    // ------------------------------------------------------------------------
    XrCompositionLayerQuad make_quad(XrEyeVisibility eye, const XrRect2Di& rect, float aspect)
    {
        const float width = config.video.vr_screen_width / 100.0f;
        XrCompositionLayerQuad q{ XR_TYPE_COMPOSITION_LAYER_QUAD };
        q.space = ctx.local;
        q.eyeVisibility = eye;
        q.subImage.swapchain = ctx.swapchain;
        q.subImage.imageRect = rect;
        q.subImage.imageArrayIndex = 0;
        q.pose.orientation.w = 1.0f;
        q.pose.position = { 0.0f, config.video.vr_screen_height / 100.0f, -config.video.vr_screen_distance / 100.0f };
        q.size = { width, width / std::max(aspect, 0.1f) };
        return q;
    }

    // Build this frame's layers from the packed stereo frame (GL origin: bottom-left).
    int build_layers(XrCompositionLayerQuad out[2])
    {
        const int W = ctx.sw_width, H = ctx.sw_height;
        // Shape of one eye's image = shape of the game frame (both packings keep it).
        float aspect = ctx.frame_h > 0 ? static_cast<float>(ctx.frame_w) / ctx.frame_h : 16.0f / 9.0f;
        if (config.video.widescreen == 3) aspect = 16.0f / 9.0f;   // "stretched" fills a 16:9 screen

        XrRect2Di left{}, right{};
        switch (config.video.stereo)
        {
            case 1:   // half side-by-side, left eye on the left
            case 2:   // cross-eye: right eye on the left
            {
                const int half = W / 2;
                XrRect2Di a{ { 0, 0 }, { half, H } }, b{ { half, 0 }, { W - half, H } };
                left  = (config.video.stereo == 1) ? a : b;
                right = (config.video.stereo == 1) ? b : a;
                break;
            }
            case 3:   // half top-and-bottom, left eye on top
            {
                const int top = (H / 2);          // rows of the upper half (stereo::compose: H/2)
                left  = { { 0, H - top }, { W, top } };
                right = { { 0, 0 },       { W, H - top } };
                break;
            }
            default:  // 2D: the same full image to both eyes
                out[0] = make_quad(XR_EYE_VISIBILITY_BOTH, { { 0, 0 }, { W, H } }, aspect);
                return 1;
        }
        if (config.video.vr_swap_eyes) std::swap(left, right);
        out[0] = make_quad(XR_EYE_VISIBILITY_LEFT, left, aspect);
        out[1] = make_quad(XR_EYE_VISIBILITY_RIGHT, right, aspect);
        return 2;
    }

    void submit(int layer_count, const XrCompositionLayerQuad* quads)
    {
        const XrCompositionLayerBaseHeader* layers[3];
        for (int i = 0; i < layer_count && i < 3; ++i)
            layers[i] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&quads[i]);
        XrFrameEndInfo fe{ XR_TYPE_FRAME_END_INFO };
        fe.displayTime = ctx.frame_state.predictedDisplayTime;
        fe.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
        fe.layerCount = static_cast<uint32_t>(layer_count);
        fe.layers = layer_count ? layers : nullptr;
        ok(xrEndFrame(ctx.session, &fe), "xrEndFrame");
        ctx.frame_begun = false;
    }

    bool wait_and_begin()
    {
        XrFrameWaitInfo wi{ XR_TYPE_FRAME_WAIT_INFO };
        ctx.frame_state = { XR_TYPE_FRAME_STATE };
        if (!ok(xrWaitFrame(ctx.session, &wi, &ctx.frame_state), "xrWaitFrame")) return false;
        XrFrameBeginInfo bi{ XR_TYPE_FRAME_BEGIN_INFO };
        if (!ok(xrBeginFrame(ctx.session, &bi), "xrBeginFrame")) return false;
        ctx.frame_begun = true;

        const XrTime t = ctx.frame_state.predictedDisplayTime;
        ctx.delta = ctx.last_display_time ? (t - ctx.last_display_time) * 1e-9
                                          : ctx.frame_state.predictedDisplayPeriod * 1e-9;
        ctx.last_display_time = t;
        return true;
    }

    void destroy_all()
    {
        if (ctx.image_acquired)
        {
            XrSwapchainImageReleaseInfo ri{ XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO };
            xrReleaseSwapchainImage(ctx.swapchain, &ri);
            ctx.image_acquired = false;
        }
        destroy_swapchain();
        destroy_eyes();
        destroy_game_texture();
        scene::destroy_gl();
        if (ctx.wheel_swapchain != XR_NULL_HANDLE) xrDestroySwapchain(ctx.wheel_swapchain);
        ctx.wheel_swapchain = XR_NULL_HANDLE;
        for (Hand& h : ctx.hands)
        {
            if (h.space != XR_NULL_HANDLE) xrDestroySpace(h.space);
            h.space = XR_NULL_HANDLE;
        }
        if (ctx.action_set != XR_NULL_HANDLE) xrDestroyActionSet(ctx.action_set);
        if (ctx.local != XR_NULL_HANDLE) xrDestroySpace(ctx.local);
        if (ctx.session != XR_NULL_HANDLE) xrDestroySession(ctx.session);
        if (ctx.instance != XR_NULL_HANDLE) xrDestroyInstance(ctx.instance);
        JavaVM* vm = ctx.vm;
        jobject act = ctx.activity;
        ctx = Context{};
        ctx.vm = vm;            // JNI handles stay valid for the process
        ctx.activity = act;
    }

    // ------------------------------------------------------------------------
    // Message screen: own EGL context, text drawn on the CPU into the image
    // ------------------------------------------------------------------------
    bool create_own_egl()
    {
        ctx.egl_display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
        if (!eglInitialize(ctx.egl_display, nullptr, nullptr)) return false;
        const EGLint cfg_attrs[] = { EGL_RENDERABLE_TYPE, 0x40 /* EGL_OPENGL_ES3_BIT */,
                                     EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
                                     EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE };
        EGLConfig cfg = nullptr;
        EGLint n = 0;
        if (!eglChooseConfig(ctx.egl_display, cfg_attrs, &cfg, 1, &n) || n < 1) return false;
        const EGLint ctx_attrs[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
        ctx.egl_context = eglCreateContext(ctx.egl_display, cfg, EGL_NO_CONTEXT, ctx_attrs);
        const EGLint pb_attrs[] = { EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE };
        ctx.egl_surface = eglCreatePbufferSurface(ctx.egl_display, cfg, pb_attrs);
        if (ctx.egl_context == EGL_NO_CONTEXT || ctx.egl_surface == EGL_NO_SURFACE) return false;
        ctx.own_egl = eglMakeCurrent(ctx.egl_display, ctx.egl_surface, ctx.egl_surface, ctx.egl_context);
        return ctx.own_egl;
    }

    void destroy_own_egl()
    {
        if (ctx.egl_display == EGL_NO_DISPLAY) return;
        eglMakeCurrent(ctx.egl_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (ctx.egl_surface != EGL_NO_SURFACE) eglDestroySurface(ctx.egl_display, ctx.egl_surface);
        if (ctx.egl_context != EGL_NO_CONTEXT) eglDestroyContext(ctx.egl_display, ctx.egl_context);
        ctx.egl_display = EGL_NO_DISPLAY;
        ctx.own_egl = false;
    }

    // Draw lines of text (capitals, 5x7 font) centred into an RGBA image,
    // bottom row first (GL order).
    std::vector<uint8_t> render_text(const std::vector<std::string>& lines, int W, int H, int scale)
    {
        std::vector<uint8_t> px(static_cast<size_t>(W) * H * 4);
        for (size_t i = 0; i < px.size(); i += 4) { px[i] = 8; px[i + 1] = 16; px[i + 2] = 40; px[i + 3] = 255; }
        const int line_h = (font::H + 4) * scale;
        const int top = (H - static_cast<int>(lines.size()) * line_h) / 2;
        for (size_t l = 0; l < lines.size(); ++l)
        {
            const std::string& s = lines[l];
            const int text_w = static_cast<int>(s.size()) * (font::W + 1) * scale;
            const int x0 = std::max(0, (W - text_w) / 2);
            const int y0 = top + static_cast<int>(l) * line_h;
            const bool heading = (l == 0);
            for (size_t c = 0; c < s.size(); ++c)
            {
                const uint8_t* rows = font::rows(s[c]);
                if (!rows) continue;
                for (int ry = 0; ry < font::H; ++ry)
                    for (int rx = 0; rx < font::W; ++rx)
                    {
                        if (!((rows[ry] >> (font::W - 1 - rx)) & 1)) continue;
                        for (int sy = 0; sy < scale; ++sy)
                            for (int sx = 0; sx < scale; ++sx)
                            {
                                const int x = x0 + (static_cast<int>(c) * (font::W + 1) + rx) * scale + sx;
                                const int y = y0 + ry * scale + sy;
                                if (x < 0 || x >= W || y < 0 || y >= H) continue;
                                uint8_t* p = &px[(static_cast<size_t>(H - 1 - y) * W + x) * 4];
                                p[0] = heading ? 255 : 230;
                                p[1] = heading ? 200 : 230;
                                p[2] = heading ? 40 : 230;
                            }
                    }
            }
        }
        return px;
    }
}   // namespace

// ============================================================================
// Public interface
// ============================================================================

bool init()
{
    if (!android_handles() || !init_loader() || !create_instance())
    {
        destroy_all();
        return false;
    }
    if (!create_session(eglGetCurrentDisplay(), eglGetCurrentContext()) || !create_actions())
    {
        destroy_all();
        return false;
    }

    WheelSettings ws;
    ws.lock_two_hand = static_cast<float>(config.video.vr_wheel_lock);
    ws.lock_one_hand = static_cast<float>(config.video.vr_wheel_lock_one);
    ctx.wheel = Wheel(ws);
    scene::start_loading();   // cabinet model, if the player has added one
    SDL_Log("VR: OpenXR session created");
    return true;
}

void shutdown()
{
    release_all_keys();
    if (ctx.session != XR_NULL_HANDLE && ctx.running)
    {
        xrRequestExitSession(ctx.session);
    }
    destroy_all();
}

bool begin_frame()
{
    if (ctx.instance == XR_NULL_HANDLE) return false;
    poll_events();
    if (!ctx.running) return false;
    return wait_and_begin();
}

double frame_delta() { return std::clamp(ctx.delta, 0.0, 0.25); }

bool focused() { return ctx.running && ctx.state == XR_SESSION_STATE_FOCUSED; }

bool active() { return ctx.session != XR_NULL_HANDLE; }

void apply_settings()
{
    ctx.wheel.settings.lock_two_hand = static_cast<float>(config.video.vr_wheel_lock);
    ctx.wheel.settings.lock_one_hand = static_cast<float>(config.video.vr_wheel_lock_one);
    if (ctx.running) request_refresh_rate();
}

void set_wheel_preview(bool on) { ctx.wheel_preview = on; }

std::string cabinet_state()
{
    switch (scene::status())
    {
        case scene::READY:   return ctx.eyes_failed ? "ERROR" : "";
        case scene::LOADING: return "LOADING";
        case scene::FAILED:  return "ERROR";
        default:             return "NO MODEL";
    }
}

bool exit_requested() { return ctx.exit_requested; }

void update_controls()
{
    if (!focused())
    {
        release_all_keys();
        return;
    }

    XrActiveActionSet active{ ctx.action_set, XR_NULL_PATH };
    XrActionsSyncInfo si{ XR_TYPE_ACTIONS_SYNC_INFO };
    si.countActiveActionSets = 1;
    si.activeActionSets = &active;
    if (XR_FAILED(xrSyncActions(ctx.session, &si))) return;

    // --- Steering wheel and pedals ------------------------------------------
    const HandInput left  = locate_hand(0, get_float(ctx.a_squeeze, 0));
    const HandInput right = locate_hand(1, get_float(ctx.a_squeeze, 1));
    const XrVector2f lstick = get_vec2(ctx.a_stick, 0);
    const XrVector2f rstick = get_vec2(ctx.a_stick, 1);

    const bool in_game = cannonball::state == cannonball::STATE_GAME;
    ctx.wheel.update(left, right, in_game ? lstick.x : 0.0f, static_cast<float>(frame_delta()));

    input.vr_axes = true;
    input.a_wheel = ctx.wheel.steering_axis();
    input.wheel   = input.a_wheel;
    input.a_accel = pedal_axis(get_float(ctx.a_trigger, 1));
    input.a_brake = pedal_axis(get_float(ctx.a_trigger, 0));

    // --- Buttons ---------------------------------------------------------------
    const bool a = get_bool(ctx.a_button_a), b = get_bool(ctx.a_button_b);
    const bool x = get_bool(ctx.a_button_x), y = get_bool(ctx.a_button_y);

    // Gear: X = low/toggle; A = high in two-button mode, otherwise also toggle.
    const bool separate = config.controls.gear == config.controls.GEAR_SEPARATE;
    set_key(Input::GEAR1, x || (!separate && a));
    set_key(Input::GEAR2, separate && a);
    set_key(Input::ACCEPT, a);
    set_key(Input::BACK, b);
    set_key(Input::VIEWPOINT, b && in_game);
    set_key(Input::START, y);
    set_key(Input::MENU, get_bool(ctx.a_menu));

    // Menus: either thumbstick moves the cursor (with hysteresis).
    const float sx = std::fabs(lstick.x) > std::fabs(rstick.x) ? lstick.x : rstick.x;
    const float sy = std::fabs(lstick.y) > std::fabs(rstick.y) ? lstick.y : rstick.y;
    auto dir = [](bool& state, float v) { state = state ? (v > 0.35f) : (v > 0.65f); return state; };
    const bool nav = !in_game;
    set_key(Input::LEFT,  dir(ctx.sticks_dir[0], -sx) && nav);
    set_key(Input::RIGHT, dir(ctx.sticks_dir[1],  sx) && nav);
    set_key(Input::UP,    dir(ctx.sticks_dir[2],  sy) && nav);
    set_key(Input::DOWN,  dir(ctx.sticks_dir[3], -sy) && nav);
}

bool begin_image(int frame_width, int frame_height)
{
    if (!ctx.frame_begun || frame_width <= 0 || frame_height <= 0) return false;

    if (cabinet_view())
    {
        // Game frame into our own texture, drawn on the cabinet's monitor.
        int w = frame_width * 2, h = frame_height * 2;
        if (w > 4096 || h > 4096) { w = frame_width; h = frame_height; }
        if ((w != ctx.game_w || h != ctx.game_h) && !create_game_texture(w, h)) return false;
        ctx.frame_w = frame_width;
        ctx.frame_h = frame_height;
        glBindFramebuffer(GL_FRAMEBUFFER, ctx.game_fbo);
        vr_bridge::set_render_target(ctx.game_fbo, ctx.game_w, ctx.game_h);
        ctx.game_in_texture = true;
        return true;
    }

    // Twice the game frame's resolution, so the compositor's filtering on
    // the large screen stays crisp. Recreated only if the frame size changes.
    int w = frame_width * 2, h = frame_height * 2;
    if (w > 4096 || h > 4096) { w = frame_width; h = frame_height; }
    if (w != ctx.sw_width || h != ctx.sw_height)
        if (!create_swapchain(w, h)) return false;
    ctx.frame_w = frame_width;
    ctx.frame_h = frame_height;

    XrSwapchainImageAcquireInfo ai{ XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO };
    if (!ok(xrAcquireSwapchainImage(ctx.swapchain, &ai, &ctx.acquired), "acquire image")) return false;
    XrSwapchainImageWaitInfo wi{ XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO };
    wi.timeout = XR_INFINITE_DURATION;
    if (!ok(xrWaitSwapchainImage(ctx.swapchain, &wi), "wait image"))
    {
        XrSwapchainImageReleaseInfo ri{ XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO };
        xrReleaseSwapchainImage(ctx.swapchain, &ri);
        return false;
    }
    ctx.image_acquired = true;

    glBindFramebuffer(GL_FRAMEBUFFER, ctx.fbos[ctx.acquired]);
    if (ctx.sw_format == GL_SRGB8_ALPHA8) glDisable(GL_FRAMEBUFFER_SRGB_EXT);
    vr_bridge::set_render_target(ctx.fbos[ctx.acquired], ctx.sw_width, ctx.sw_height);
    return true;
}

void end_image()
{
    vr_bridge::clear_render_target();
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (ctx.game_in_texture) { ctx.game_in_texture = false; return; }
    if (!ctx.image_acquired) return;
    XrSwapchainImageReleaseInfo ri{ XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO };
    ok(xrReleaseSwapchainImage(ctx.swapchain, &ri), "release image");
    ctx.image_acquired = false;
    ctx.image_ready = true;
}

void end_frame()
{
    if (!ctx.frame_begun) return;
    if (ctx.frame_state.shouldRender && cabinet_view() && ctx.game_tex && submit_cabinet())
        return;
    if (!ctx.wheel_tried && ctx.swapchain != XR_NULL_HANDLE)
        load_wheel();   // after the screen swapchain, so it can match its colour format

    XrCompositionLayerQuad quads[3];
    int n = 0;
    if (ctx.frame_state.shouldRender && ctx.image_ready && ctx.swapchain != XR_NULL_HANDLE)
        n = build_layers(quads);
    if (ctx.frame_state.shouldRender && wheel_visible())
        quads[n++] = make_wheel_quad();   // drawn after (in front of) the screen
    submit(n, quads);
}

void show_message(const std::vector<std::string>& lines)
{
    if (!android_handles() || !init_loader() || !create_instance() || !create_own_egl() ||
        !create_session(ctx.egl_display, ctx.egl_context) || !create_actions())
    {
        SDL_Log("VR: cannot show message in the headset");
        destroy_all();
        destroy_own_egl();
        return;
    }

    const int W = 1280, H = 720;
    const std::vector<uint8_t> pixels = render_text(lines, W, H, 3);
    bool drawn = false, was_pressed = true;   // ignore a button held at launch

    while (!ctx.exit_requested)
    {
        poll_events();
        if (!ctx.running)
        {
            SDL_Delay(20);
            continue;
        }
        if (!wait_and_begin()) break;

        if (!drawn && create_swapchain(W, H))
        {
            XrSwapchainImageAcquireInfo ai{ XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO };
            uint32_t idx = 0;
            if (XR_SUCCEEDED(xrAcquireSwapchainImage(ctx.swapchain, &ai, &idx)))
            {
                XrSwapchainImageWaitInfo wi{ XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO };
                wi.timeout = XR_INFINITE_DURATION;
                xrWaitSwapchainImage(ctx.swapchain, &wi);
                glBindTexture(GL_TEXTURE_2D, ctx.images[idx].image);
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
                glBindTexture(GL_TEXTURE_2D, 0);
                glFinish();
                XrSwapchainImageReleaseInfo ri{ XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO };
                xrReleaseSwapchainImage(ctx.swapchain, &ri);
                drawn = true;
                ctx.image_ready = true;
            }
        }

        XrCompositionLayerQuad quad[3];
        int n = 0;
        if (ctx.frame_state.shouldRender && ctx.image_ready)
        {
            ctx.frame_w = W;
            ctx.frame_h = H;
            quad[0] = make_quad(XR_EYE_VISIBILITY_BOTH, { { 0, 0 }, { W, H } }, static_cast<float>(W) / H);
            quad[0].size = { 2.4f, 2.4f * H / W };
            quad[0].pose.position = { 0.0f, 0.0f, -2.0f };
            n = 1;
        }
        submit(n, quad);

        // Any face button closes the message.
        if (ctx.state == XR_SESSION_STATE_FOCUSED)
        {
            XrActiveActionSet active{ ctx.action_set, XR_NULL_PATH };
            XrActionsSyncInfo si{ XR_TYPE_ACTIONS_SYNC_INFO };
            si.countActiveActionSets = 1;
            si.activeActionSets = &active;
            if (XR_SUCCEEDED(xrSyncActions(ctx.session, &si)))
            {
                const bool pressed = get_bool(ctx.a_button_a) || get_bool(ctx.a_button_b) ||
                                     get_bool(ctx.a_button_x) || get_bool(ctx.a_button_y);
                if (pressed && !was_pressed) break;
                was_pressed = pressed;
            }
        }
    }

    if (ctx.running) xrRequestExitSession(ctx.session);
    destroy_all();
    destroy_own_egl();
}

}   // namespace vr

#endif // CB_OPENXR
