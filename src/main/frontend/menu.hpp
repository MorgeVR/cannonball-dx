/***************************************************************************
    Front End Menu System - CannonBall DX gameplay extensions.

    Keep the current DX menu implementation intact as MenuLegacy and layer the
    Endless and Bug Fixes configuration pages on top. This avoids duplicating
    the large DX frontend while keeping detailed gameplay tuning out of the
    main settings page.
***************************************************************************/

#pragma once

// Pre-include the legacy header dependencies before the temporary class-name
// macro below, so it can only rename the menu class itself.
#include <algorithm>
#include <vector>
#include <string>
#include "stdint.hpp"
#include "main.hpp"
#include "roms.hpp"
#include "frontend/ttrial.hpp"
#include "sdl2/input.hpp"
#include "sdl2/pixel_scaler_state.hpp"
#include "sdl2/gamepad_rumble_state.hpp"
#include "vr/vr.hpp"
#include "sdl2/display_utils.hpp"
#include "engine/audio/osoundint.hpp"
#include "engine/car_palette_state.hpp"
#include "engine/radio_button.hpp"
#include "directx/ffeedback.hpp"

#define Menu MenuLegacy
#include "menu_legacy.hpp.inc"
#undef Menu

// MenuLegacy is never used directly, but its construction vtable still needs
// concrete implementations for the three virtual hooks that the normal
// menu.cpp provides for the final Menu class below.
inline void MenuLegacy::populate_controls()
{
    MenuBase::populate_controls();
}

inline bool MenuLegacy::select_pressed()
{
    return MenuBase::select_pressed();
}

inline void MenuLegacy::redefine_joystick()
{
    MenuBase::redefine_joystick();
}

class Menu : public MenuLegacy
{
public:
    Menu() = default;
    ~Menu() override = default;

    void init(bool init_main_menu = true)
    {
        // Music Select may apply a temporary Ferrari colour for the current
        // run. Entering the frontend (F5 included) always ends that run-scoped
        // override and restores the persistent Attract/default colour chosen by
        // F10 or the Car Setup menu before any frontend save can see it.
        config.engine.car_pal =
            car_palette_state::get_default(config.engine.car_pal);

        // The preserved Ferrari source still branches on engine.fix_bugs for
        // its two slip-detection paths. Keep that legacy runtime bit synced only
        // to the dedicated Wheel Slip option; every other fix is independent.
        config.sync_bugfix_runtime();

        MenuBase::init(init_main_menu);
    }

    void populate()
    {
        MenuLegacy::populate();

        // DX Time Trial records are directly comparable because every run is
        // exactly three laps. Keep that rule fixed in the frontend and remove
        // the old variable-lap option so the menu cannot create incompatible
        // five-lap (or shorter) runs anymore.
        config.ttrial.laps = 3;
        menu_timetrial.erase(
            std::remove(menu_timetrial.begin(), menu_timetrial.end(), ENTRY_LAPS),
            menu_timetrial.end());

        if (config.smartypi.enabled)
            return;

        // Surface the SE playback-device support in the normal Sound menu.
        // AUDIO OUTPUT DEVICE is a visual heading; the selected device lives on
        // the row below it and is the only row that changes while cycling.
        auto has_sound_entry = [&](const char* label)
        {
            return std::find_if(
                menu_sound.begin(),
                menu_sound.end(),
                [&](const std::string& entry)
                {
                    return entry.rfind(label, 0) == 0;
                }) != menu_sound.end();
        };

        if (std::find(menu_sound.begin(), menu_sound.end(), AUDIO_OUTPUT_HEADING) == menu_sound.end())
        {
            auto music_entry = std::find_if(
                menu_sound.begin(),
                menu_sound.end(),
                [](const std::string& entry)
                {
                    return entry.rfind(ENTRY_MUSICTEST, 0) == 0;
                });
            const auto output_pos = music_entry - menu_sound.begin();
            menu_sound.insert(menu_sound.begin() + output_pos, AUDIO_OUTPUT_HEADING);
            menu_sound.insert(menu_sound.begin() + output_pos + 1, audio_output_menu_text());
        }

        if (!has_sound_entry(MENU_SOUNDS_LABEL))
        {
            auto music_entry = std::find_if(
                menu_sound.begin(),
                menu_sound.end(),
                [](const std::string& entry)
                {
                    return entry.rfind(ENTRY_MUSICTEST, 0) == 0;
                });
            menu_sound.insert(music_entry, menu_sounds_menu_text());
        }

        const auto existing_display_device = std::find_if(
            menu_video.begin(), menu_video.end(),
            [](const std::string& entry)
            {
                return entry.rfind(DISPLAY_DEVICE_LABEL, 0) == 0;
            });
        if (existing_display_device == menu_video.end())
        {
            auto insert_pos = std::find_if(
                menu_video.begin(), menu_video.end(),
                [](const std::string& entry)
                {
                    return entry.rfind(ENTRY_FULLSCREEN, 0) == 0;
                });
            if (insert_pos != menu_video.end())
                ++insert_pos;
            else
                insert_pos = std::find_if(
                    menu_video.begin(), menu_video.end(),
                    [](const std::string& entry)
                    {
                        return entry.rfind(ENTRY_WIDESCREEN, 0) == 0;
                    });

            menu_video.insert(insert_pos, display_device_menu_text());
        }

        // Gameplay is the natural home for detailed run rules and compatibility
        // choices. Keep the main page compact and put both pages before Car Setup.
        auto insert_before_handling = [&]()
        {
            return std::find_if(
                menu_engine.begin(),
                menu_engine.end(),
                [](const std::string& entry)
                {
                    return entry.rfind(ENTRY_SUB_HANDLING, 0) == 0;
                });
        };

        add_vr_entry();

        if (std::find(menu_engine.begin(), menu_engine.end(), "ENDLESS SETTINGS") == menu_engine.end())
            menu_engine.insert(insert_before_handling(), "ENDLESS SETTINGS");

        if (std::find(menu_engine.begin(), menu_engine.end(), "BUG FIXES") == menu_engine.end())
            menu_engine.insert(insert_before_handling(), "BUG FIXES");
    }

    // Headset settings page entry, only when running in VR (Quest build).
    // Called again once the headset session exists (after populate).
    void add_vr_entry()
    {
        if (vr::active() &&
            std::find(menu_video.begin(), menu_video.end(), VR_SETTINGS_ENTRY) == menu_video.end())
            menu_video.insert(menu_video.begin(), VR_SETTINGS_ENTRY);
        // The Blargg CRT filter is not offered in VR.
        if (vr::active())
            menu_video.erase(std::remove(menu_video.begin(), menu_video.end(), std::string(ENTRY_BLARGG_FILTER)),
                             menu_video.end());
    }

    // Existing out-of-line DX implementations in menu.cpp remain the final
    // hooks used by the application.
    void tick();
    void handle_escape();

protected:
    std::vector<std::string> menu_endless;
    std::vector<std::string> menu_bugfixes;
    std::vector<std::string> menu_vr;

    static constexpr const char* VR_SETTINGS_ENTRY = "VR SETTINGS";
    // Adjustable rows of the VR page, in order; then RESET and BACK.
    enum VrRow { VR_VIEW, VR_SKY, VR_SKY_YAW, VR_SKY_BRIGHT, VR_ROOM_LIGHT, VR_SEAT_HEIGHT, VR_SEAT_FORWARD, VR_SCREEN_DISTANCE, VR_SCREEN_SIZE,
                 VR_SCREEN_HEIGHT, VR_SWAP_EYES, VR_REFRESH, VR_SHOW_WHEEL, VR_WHEEL_DISTANCE,
                 VR_WHEEL_HEIGHT, VR_WHEEL_SIZE, VR_WHEEL_TILT, VR_TURN_TWO, VR_TURN_ONE, VR_RUMBLE, VR_RUMBLE_ENGINE, VR_ROWS };

    static std::string vr_metres(int cm)
    {
        const int a = cm < 0 ? -cm : cm;
        std::string frac = std::to_string(a % 100);
        if (frac.size() < 2) frac = "0" + frac;
        return std::string(cm < 0 ? "-" : "") + std::to_string(a / 100) + "." + frac + "M";
    }

    static std::string vr_sky_text()
    {
        if (!config.video.vr_sky) return "BACKGROUND DARK";
        const std::string state = vr::sky_state();
        return state.empty() ? "BACKGROUND SKYBOX" : "BACKGROUND SKYBOX - " + state;
    }

    static std::string vr_view_text()
    {
        if (!config.video.vr_view) return "VIEW SCREEN";
        const std::string state = vr::cabinet_state();
        return state.empty() ? "VIEW CABINET" : "VIEW CABINET - " + state;
    }

    std::string vr_row_text(int row) const
    {
        const auto& v = config.video;
        auto on_off = [](int b) { return std::string(b ? "ON" : "OFF"); };
        auto cm = [](int x) { return std::to_string(x) + "CM"; };
        switch (row)
        {
            case VR_VIEW:            return vr_view_text();
            case VR_SKY:             return vr_sky_text();
            case VR_SKY_YAW:         return "SKY ROTATION " + std::to_string(v.vr_sky_yaw) + " DEG";
            case VR_SKY_BRIGHT:      return "SKY BRIGHTNESS " + std::to_string(v.vr_sky_bright) + "%";
            case VR_ROOM_LIGHT:      return "ROOM LIGHT " + std::to_string(v.vr_room_light);
            case VR_SEAT_HEIGHT:     return "SEAT HEIGHT " + cm(v.vr_seat_height);
            case VR_SEAT_FORWARD:    return "SEAT FORWARD " + cm(v.vr_seat_forward);
            case VR_SCREEN_DISTANCE: return "SCREEN DISTANCE " + vr_metres(v.vr_screen_distance);
            case VR_SCREEN_SIZE:     return "SCREEN SIZE " + vr_metres(v.vr_screen_width);
            case VR_SCREEN_HEIGHT:   return "SCREEN HEIGHT " + vr_metres(v.vr_screen_height);
            case VR_SWAP_EYES:       return "SWAP EYES " + on_off(v.vr_swap_eyes);
            case VR_REFRESH:         return "REFRESH RATE " + std::to_string(v.vr_refresh) + "HZ";
            case VR_SHOW_WHEEL:      return "SHOW WHEEL " + on_off(v.vr_wheel_show);
            case VR_WHEEL_DISTANCE:  return "WHEEL DISTANCE " + cm(v.vr_wheel_distance);
            case VR_WHEEL_HEIGHT:    return "WHEEL HEIGHT " + cm(v.vr_wheel_height);
            case VR_WHEEL_SIZE:      return "WHEEL SIZE " + cm(v.vr_wheel_size);
            case VR_WHEEL_TILT:      return "WHEEL TILT " + std::to_string(v.vr_wheel_tilt) + " DEG";
            case VR_TURN_TWO:        return "TURN 2 HANDS " + std::to_string(v.vr_wheel_lock) + " DEG";
            case VR_TURN_ONE:        return "TURN 1 HAND " + std::to_string(v.vr_wheel_lock_one) + " DEG";
            case VR_RUMBLE:
            {
                static const char* names[] = { "OFF", "LOW", "MEDIUM", "HIGH" };
                return std::string("RUMBLE ") + names[std::clamp(v.vr_rumble, 0, 3)];
            }
            case VR_RUMBLE_ENGINE:   return "ENGINE RUMBLE " + on_off(v.vr_rumble_engine);
            default:                 return "";
        }
    }

    // The VR page is split so every page fits on screen (14 rows at most).
    // Each entry is a setting row, or one of these page actions.
    enum VrAction { VR_OPEN_SCREEN = 100, VR_OPEN_WHEEL, VR_RESET, VR_BACK };
    enum VrPage { VR_PAGE_MAIN, VR_PAGE_SCREEN, VR_PAGE_WHEEL };
    int vr_page = VR_PAGE_MAIN;
    std::vector<int> vr_items;   // what each menu_vr line does

    void populate_vr_settings()
    {
        switch (vr_page)
        {
            case VR_PAGE_SCREEN:
                vr_items = { VR_SCREEN_DISTANCE, VR_SCREEN_SIZE, VR_SCREEN_HEIGHT, VR_BACK };
                break;
            case VR_PAGE_WHEEL:
                vr_items = { VR_SHOW_WHEEL, VR_WHEEL_DISTANCE, VR_WHEEL_HEIGHT, VR_WHEEL_SIZE,
                             VR_WHEEL_TILT, VR_TURN_TWO, VR_TURN_ONE, VR_RUMBLE, VR_RUMBLE_ENGINE, VR_BACK };
                break;
            default:
                vr_items = { VR_VIEW, VR_SKY, VR_SKY_YAW, VR_SKY_BRIGHT, VR_ROOM_LIGHT, VR_SEAT_HEIGHT, VR_SEAT_FORWARD,
#ifdef __ANDROID__
                             VR_REFRESH,   // PC headsets: set in the headset's own software
#endif
                             VR_SWAP_EYES,
                             VR_OPEN_SCREEN, VR_OPEN_WHEEL, VR_RESET, VR_BACK };
                break;
        }
        menu_vr.clear();
        for (int item : vr_items)
        {
            switch (item)
            {
                case VR_OPEN_SCREEN: menu_vr.push_back("BIG SCREEN SETTINGS"); break;
                case VR_OPEN_WHEEL:  menu_vr.push_back("WHEEL AND RUMBLE SETTINGS"); break;
                case VR_RESET:       menu_vr.push_back("RESET TO DEFAULTS"); break;
                case VR_BACK:        menu_vr.push_back(ENTRY_BACK); break;
                default:             menu_vr.push_back(vr_row_text(item)); break;
            }
        }
    }

    int vr_item(int line) const
    {
        return line >= 0 && line < static_cast<int>(vr_items.size()) ? vr_items[line] : -1;
    }

    void open_vr_page(int page, int item_for_cursor)
    {
        vr_page = page;
        populate_vr_settings();
        cursor = 0;
        for (int i = 0; i < static_cast<int>(vr_items.size()); ++i)
            if (vr_items[i] == item_for_cursor) cursor = i;
    }

    static void vr_step(int& value, int direction, int step, int lo, int hi)
    {
        value = std::clamp(value + direction * step, lo, hi);
    }

    bool adjust_vr_value(int row, int direction)
    {
        auto& v = config.video;
        switch (row)
        {
            case VR_VIEW:            v.vr_view ^= 1; break;
            case VR_SKY:             v.vr_sky ^= 1; break;
            case VR_SKY_YAW:         v.vr_sky_yaw = ((v.vr_sky_yaw + direction * 15) % 360 + 360) % 360; break;
            case VR_SKY_BRIGHT:      vr_step(v.vr_sky_bright,      direction, 10, 20, 200); break;
            case VR_ROOM_LIGHT:      vr_step(v.vr_room_light,      direction, 1, 0, 4); break;
            case VR_SEAT_HEIGHT:     vr_step(v.vr_seat_height,     direction, 2, -60, 60); break;
            case VR_SEAT_FORWARD:    vr_step(v.vr_seat_forward,    direction, 2, -60, 60); break;
            case VR_SCREEN_DISTANCE: vr_step(v.vr_screen_distance, direction, 25, 100, 1000); break;
            case VR_SCREEN_SIZE:     vr_step(v.vr_screen_width,    direction, 25, 50, 1500); break;
            case VR_SCREEN_HEIGHT:   vr_step(v.vr_screen_height,   direction, 5, -200, 200); break;
            case VR_SWAP_EYES:       v.vr_swap_eyes ^= 1; break;
            case VR_REFRESH:
            {
                static const int rates[] = { 72, 80, 90, 120 };
                int i = 0;
                while (i < 3 && rates[i] < v.vr_refresh) ++i;
                if (rates[i] != v.vr_refresh && direction > 0) --i;   // between rates
                i = (i + direction + 4) % 4;
                v.vr_refresh = rates[i];
                break;
            }
            case VR_SHOW_WHEEL:      v.vr_wheel_show ^= 1; break;
            case VR_WHEEL_DISTANCE:  vr_step(v.vr_wheel_distance, direction, 2, 15, 100); break;
            case VR_WHEEL_HEIGHT:    vr_step(v.vr_wheel_height,   direction, 2, -100, 20); break;
            case VR_WHEEL_SIZE:      vr_step(v.vr_wheel_size,     direction, 2, 20, 60); break;
            case VR_WHEEL_TILT:      vr_step(v.vr_wheel_tilt,     direction, 5, 0, 60); break;
            case VR_TURN_TWO:        vr_step(v.vr_wheel_lock,     direction, 10, 30, 450); break;
            case VR_TURN_ONE:        vr_step(v.vr_wheel_lock_one, direction, 5, 20, 180); break;
            case VR_RUMBLE:          v.vr_rumble = (v.vr_rumble + direction + 4) % 4; break;
            case VR_RUMBLE_ENGINE:   v.vr_rumble_engine ^= 1; break;
            default: return false;
        }
        vr::apply_settings();
        const int keep = cursor;
        populate_vr_settings();
        cursor = keep;
        return true;
    }
    // (adjust_vr_value takes a setting row id, not a menu line)

    void reset_vr_settings()
    {
        auto& v = config.video;
        v.vr_seat_height = 0; v.vr_seat_forward = 0; v.vr_room_light = 2;   // view and background are kept
        v.vr_sky_yaw = 0; v.vr_sky_bright = 100;
        v.vr_screen_distance = 300; v.vr_screen_width = 400; v.vr_screen_height = -15;
        v.vr_swap_eyes = 0; v.vr_refresh = 120;
        v.vr_wheel_show = 1; v.vr_wheel_distance = 42; v.vr_wheel_height = -32;
        v.vr_wheel_size = 36; v.vr_wheel_tilt = 25;
        v.vr_wheel_lock = 90; v.vr_wheel_lock_one = 70;
        v.vr_rumble = 2; v.vr_rumble_engine = 1;
        vr::apply_settings();
    }

    static constexpr const char* AUDIO_OUTPUT_HEADING = "AUDIO OUTPUT DEVICE";
    static constexpr const char* MENU_SOUNDS_LABEL = "MENU SOUNDS ";
    static constexpr const char* DISPLAY_DEVICE_LABEL = "DISPLAY DEVICE ";

    static int audio_device_count()
    {
        if ((SDL_WasInit(SDL_INIT_AUDIO) & SDL_INIT_AUDIO) == 0)
        {
            if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0)
                return 0;
        }

        int count = SDL_GetNumAudioDevices(0);
        if (count < 0)
            count = 0;
        if (count > 32)
            count = 32;
        return count;
    }

    static std::string audio_font_safe(const std::string& input)
    {
        std::string out;
        out.reserve(input.size());

        for (unsigned char c : input)
        {
            char u = static_cast<char>(c);
            if (u >= 'a' && u <= 'z')
                u = static_cast<char>(u - 'a' + 'A');

            if ((u >= 'A' && u <= 'Z') ||
                (u >= '0' && u <= '9') ||
                u == ' ' || u == '-' || u == '.' ||
                u == '%' || u == '!' || u == ',' || u == '/')
            {
                if (u != ' ' || out.empty() || out.back() != ' ')
                    out += u;
            }
        }

        while (!out.empty() && out.front() == ' ') out.erase(out.begin());
        while (!out.empty() && out.back() == ' ') out.pop_back();
        return out.empty() ? std::string("DEVICE") : out;
    }

    static std::string audio_compact_name(const std::string& input)
    {
        std::string value = audio_font_safe(input);

        auto replace_all = [&](const std::string& from, const std::string& to)
        {
            if (from.empty())
                return;

            size_t pos = 0;
            while ((pos = value.find(from, pos)) != std::string::npos)
            {
                value.replace(pos, from.size(), to);
                pos += to.size();
            }
        };

        auto trim = [&]()
        {
            std::string out;
            out.reserve(value.size());
            bool previous_space = false;
            for (char c : value)
            {
                if (c == ' ')
                {
                    if (!previous_space && !out.empty())
                        out += c;
                    previous_space = true;
                }
                else
                {
                    out += c;
                    previous_space = false;
                }
            }
            while (!out.empty() && out.back() == ' ')
                out.pop_back();
            value.swap(out);
        };

        auto strip_suffix = [&](const std::string& suffix)
        {
            if (value.size() > suffix.size() &&
                value.compare(value.size() - suffix.size(), suffix.size(), suffix) == 0)
            {
                value.erase(value.size() - suffix.size());
                trim();
            }
        };

        // SDL/Windows device names often contain driver descriptions that are
        // useful for opening the device but add little value in the menu.
        replace_all("REALTEKR", "REALTEK");
        replace_all("INTELR", "INTEL");
        replace_all("NVIDIA HIGH DEFINITION AUDIO", "");
        replace_all("AMD HIGH DEFINITION AUDIO DEVICE", "");
        replace_all("AMD HIGH DEFINITION AUDIO", "");
        replace_all("HIGH DEFINITION AUDIO DEVICE", "");
        replace_all("HIGH DEFINITION AUDIO", "");
        trim();

        // Keep useful model/transport information, but discard generic tails.
        strip_suffix(" STEREO");
        strip_suffix(" DEVICE");
        strip_suffix(" OUTPUT");

        if (value.size() > 24)
        {
            // If the type prefix is the only thing preventing a useful model
            // name from fitting, prefer the model/manufacturer information.
            static const char* GENERIC_PREFIXES[] =
            {
                "SPEAKERS ",
                "HEADPHONES ",
                "HEADSET "
            };

            for (const char* prefix : GENERIC_PREFIXES)
            {
                const size_t length = std::char_traits<char>::length(prefix);
                if (value.rfind(prefix, 0) == 0 && value.size() > length + 4)
                {
                    value.erase(0, length);
                    break;
                }
            }
        }

        const size_t max_value_length = 24;
        if (value.size() > max_value_length)
            value = value.substr(0, max_value_length - 3) + "...";

        return value.empty() ? std::string("DEVICE") : value;
    }

    static std::string audio_output_menu_text()
    {
        const int count = audio_device_count();
        int device = -1;

        if (!config.sound.playback_device_name.empty())
        {
            for (int i = 0; i < count; ++i)
            {
                const char* name = SDL_GetAudioDeviceName(i, 0);
                if (name && config.sound.playback_device_name == name)
                {
                    device = i;
                    break;
                }
            }
        }

        if (device < 0 &&
            config.sound.playback_device >= 0 &&
            config.sound.playback_device < count)
        {
            device = config.sound.playback_device;
        }

        if (device < 0)
            return "DEFAULT";

        const char* device_name = SDL_GetAudioDeviceName(device, 0);
        return audio_compact_name(
            !config.sound.playback_device_name.empty()
                ? config.sound.playback_device_name
                : (device_name && *device_name
                    ? std::string(device_name)
                    : std::string("DEVICE ") + std::to_string(device + 1)));
    }

    static std::string menu_sounds_menu_text()
    {
        return std::string(MENU_SOUNDS_LABEL) +
            (config.menu_sounds_enabled() ? "ON" : "OFF");
    }

    void cycle_audio_output(int direction)
    {
        const int count = audio_device_count();
        const int slots = count + 1; // DEFAULT + every enumerated device

        int position = 0;
        if (!config.sound.playback_device_name.empty())
        {
            for (int i = 0; i < count; ++i)
            {
                const char* name = SDL_GetAudioDeviceName(i, 0);
                if (name && config.sound.playback_device_name == name)
                {
                    position = i + 1;
                    break;
                }
            }
        }

        if (position == 0 &&
            config.sound.playback_device >= 0 &&
            config.sound.playback_device < count)
        {
            position = config.sound.playback_device + 1;
        }

        position = (position + (direction < 0 ? -1 : 1) + slots) % slots;

        if (position == 0)
        {
            config.sound.playback_device = -1;
            config.sound.playback_device_name.clear();
        }
        else
        {
            config.sound.playback_device = position - 1;
            const char* name = SDL_GetAudioDeviceName(position - 1, 0);
            config.sound.playback_device_name = name ? name : "";
        }

        if (config.sound.enabled)
        {
            cannonball::audio.stop_audio();
            cannonball::audio.start_audio();

            if (!cannonball::audio.sound_enabled &&
                config.sound.playback_device != -1)
            {
                config.sound.playback_device = -1;
                config.sound.playback_device_name.clear();
                cannonball::audio.start_audio();
                display_message("AUDIO DEVICE UNAVAILABLE - USING DEFAULT");
            }
        }
    }

    static std::string display_device_menu_text()
    {
        const int index = display_utils::resolve_preferred(
            config.preferred_display_index(),
            config.preferred_display_name());

        std::string display_name = audio_font_safe(display_utils::name(index));
        constexpr size_t max_name = 18;
        if (display_name.size() > max_name)
            display_name = display_name.substr(0, max_name - 3) + "...";

        std::string text = std::string(DISPLAY_DEVICE_LABEL) +
            std::to_string(index + 1);
        if (!display_name.empty())
            text += " " + display_name;
        return text;
    }

    void cycle_display_device(int direction)
    {
        const int displays = display_utils::count();
        if (displays <= 0)
            return;

        int index = display_utils::resolve_preferred(
            config.preferred_display_index(),
            config.preferred_display_name());
        index = (index + (direction < 0 ? -1 : 1) + displays) % displays;

        config.set_preferred_display(index, display_utils::name(index));
        config.videoRestartRequired = true;
    }

    static const FfbMenuItem* dx_ffb_effect_items(int& count)
    {
        static const FfbMenuItem ITEMS[] =
        {
            { "SAND",                    "sand" },
            { "TYRE SLIP",               "tyre_slip" },
            { "OFFROAD RUMBLE 1W",       "offroad_rumble_one_wheel" },
            { "OFFROAD RUMBLE FULL",     "offroad_rumble_full" },
            { "OFFROAD PULL 1W",         "offroad_pull_one_wheel" },
            { "OFFROAD PULL FULL",       "offroad_pull_full" },
            { "GEAR SHIFT",              "gear_shift" },
            { "MUSIC SELECTOR",          "music_selector" },
            { "TRAFFIC SKID",            "traffic_skid" },
            { "CRASH BUMP",              "crash_bump" },
            { "CRASH SPIN IMPACT",       "crash_spin_impact" },
            { "CRASH SPIN",              "crash_spin" },
            { "CRASH FLIP IMPACT",       "crash_flip_impact" },
            { "CRASH FLIP",              "crash_flip" },
            { "CRASH FLIP LANDING",      "crash_flip_landing" },
            { "START STEERING",          "start_steering" },
            { "START REV SHAKE",         "start_rev_shake" },
            { "ENGINE VIBRATION",        "engine_vibration" },
            { "ENGINE PERIOD",           "engine_period" },
        };

        count = static_cast<int>(sizeof(ITEMS) / sizeof(ITEMS[0]));
        return ITEMS;
    }

    void populate_ffb_effects_dx()
    {
        int item_count = 0;
        const FfbMenuItem* items = dx_ffb_effect_items(item_count);
        const int page_size = 10;
        const int first = ffb_effect_page * page_size;
        const int last = std::min(first + page_size, item_count);

        menu_ffb_effects.clear();
        for (int i = first; i < last; ++i)
        {
            const std::string setting = items[i].setting;

            if (setting == "engine_vibration")
            {
                menu_ffb_effects.push_back(
                    ffb_value_text(
                        items[i].label,
                        config.engine_vibration_strength()));
            }
            else if (setting == "engine_period")
            {
                menu_ffb_effects.push_back(
                    std::string(items[i].label) + " " +
                    std::to_string(config.engine_period_ms()) + " MS");
            }
            else
            {
                menu_ffb_effects.push_back(
                    ffb_value_text(
                        items[i].label,
                        config.ffb_effect_setting(items[i].setting, 0)));
            }
        }

        if (ffb_effect_page == 0)
            menu_ffb_effects.push_back("NEXT PAGE");
        else
            menu_ffb_effects.push_back("PREV PAGE");

        menu_ffb_effects.push_back(ENTRY_BACK);
    }

    void adjust_ffb_effect_dx(int delta)
    {
        int item_count = 0;
        const FfbMenuItem* items = dx_ffb_effect_items(item_count);
        const int page_size = 10;
        const int index = ffb_effect_page * page_size + cursor;
        if (index < 0 || index >= item_count)
            return;

        const std::string setting = items[index].setting;
        if (setting == "engine_vibration")
        {
            config.set_engine_vibration_strength(
                config.engine_vibration_strength() + delta);
        }
        else if (setting == "engine_period")
        {
            // Period is a physical timing value, not a percentage. Five
            // milliseconds per step is useful enough to feel while still giving
            // a broad 20..250 ms range. Larger values mean a slower pulse.
            const int step = delta < 0 ? -5 : 5;
            config.set_engine_period_ms(config.engine_period_ms() + step);
        }
        else
        {
            int value = config.ffb_effect_setting(items[index].setting, 0) + delta;
            value = std::max(0, std::min(100, value));
            config.set_ffb_effect_setting(items[index].setting, value);
        }

        if (!config.save())
            display_message("ERROR SAVING SETTINGS!");
        populate_ffb_effects_dx();
    }

    void tick_ffb_tuning_menu_dx()
    {
        if (input.has_pressed(Input::DOWN))
        {
            osoundint.queue_sound(sound::BEEP1);
            if (++cursor >= static_cast<int16_t>(menu_selected->size()))
                cursor = 0;
            return;
        }

        if (input.has_pressed(Input::UP))
        {
            osoundint.queue_sound(sound::BEEP1);
            if (--cursor < 0)
                cursor = static_cast<int16_t>(menu_selected->size()) - 1;
            return;
        }

        if (menu_selected == &menu_ffb_tuning)
        {
            if (!select_pressed())
                return;

            const std::string option = menu_ffb_tuning[cursor];
            if (option == "MAIN EFFECTS")
            {
                ffb_effect_page = 0;
                populate_ffb_effects_dx();
                set_menu(&menu_ffb_effects);
            }
            else if (option == "SPRING EFFECTS")
            {
                ffb_spring_page = 0;
                populate_ffb_spring();
                set_menu(&menu_ffb_spring);
            }
            else if (option.rfind(ENTRY_BACK, 0) == 0)
            {
                menu_back();
            }

            refresh_menu();
            return;
        }

        int delta = 0;
        if (input.has_pressed(Input::LEFT))
            delta = -1;
        else if (input.has_pressed(Input::RIGHT))
            delta = 1;

        const bool selected = delta == 0 && select_pressed();

        if (menu_selected == &menu_ffb_effects)
        {
            const int page_size = 10;
            int item_count = 0;
            dx_ffb_effect_items(item_count);
            const int visible_items =
                std::min(page_size, item_count - ffb_effect_page * page_size);

            if (cursor < visible_items && (delta != 0 || selected))
            {
                adjust_ffb_effect_dx(delta != 0 ? delta : 5);
                return;
            }

            if (!selected)
                return;

            if (cursor == visible_items)
            {
                ffb_effect_page = ffb_effect_page == 0 ? 1 : 0;
                populate_ffb_effects_dx();
                cursor = 0;
            }
            else
            {
                menu_back();
            }

            refresh_menu();
            return;
        }

        if (menu_selected == &menu_ffb_spring)
        {
            const int page_size = 7;
            const int item_count = 14;
            const int visible_items =
                std::min(page_size, item_count - ffb_spring_page * page_size);

            if (cursor < visible_items && (delta != 0 || selected))
            {
                adjust_ffb_spring(delta != 0 ? delta : 5);
                return;
            }

            if (!selected)
                return;

            if (cursor == visible_items)
            {
                ffb_spring_page = ffb_spring_page == 0 ? 1 : 0;
                populate_ffb_spring();
                cursor = 0;
            }
            else
            {
                menu_back();
            }

            refresh_menu();
        }
    }

    static int adjust_time_value(int value, int direction, int minimum)
    {
        if (direction > 0)
        {
            if (value >= 95)
                return 99;
            value += 5;
            if (value > 99)
                value = 99;
        }
        else
        {
            if (value == 99)
                return 95;
            value -= 5;
            if (value < minimum)
                value = minimum;
        }
        return value;
    }

    static std::string sec_text(const char* label, int value)
    {
        return std::string(label) + " " + std::to_string(value) + " SEC";
    }

    static std::string value_text(const char* label, int value)
    {
        return std::string(label) + " " + std::to_string(value);
    }

    static std::string stages_text(const char* label, int value)
    {
        return std::string(label) + " " + std::to_string(value) + " STAGES";
    }

    static std::string bool_text(const char* label, bool enabled)
    {
        return std::string(label) + (enabled ? " ON" : " OFF");
    }

    void populate_bugfix_settings()
    {
        menu_bugfixes.clear();
        menu_bugfixes.push_back(bool_text("STEERING INPUT GLITCH", config.bugfix_steering_input()));
        menu_bugfixes.push_back(bool_text("CHECKPOINT LAP TIME", config.bugfix_checkpoint_lap_time()));
        menu_bugfixes.push_back(bool_text("ENDING PALETTE", config.bugfix_ending_palette()));
        menu_bugfixes.push_back(bool_text("MUSIC SELECT TILE", config.bugfix_music_select_tile()));
        menu_bugfixes.push_back(bool_text("MENU/MAP ROAD LINE", config.bugfix_menu_map_road_line()));
        menu_bugfixes.push_back(bool_text("CRASH ENGINE SOUND", config.bugfix_crash_engine_sound()));
        menu_bugfixes.push_back(
            std::string("WHEEL SLIP DETECTION ") +
            (config.bugfix_wheel_slip_se() ? "SE" : "ORIGINAL"));
        menu_bugfixes.push_back(bool_text(
            "TRAFFIC BRAKE CHECK",
            config.bugfix_read_setting("traffic_brake_check", true)));
        menu_bugfixes.push_back("RESET TO DEFAULTS");
        menu_bugfixes.push_back(ENTRY_BACK);
    }

    bool set_bugfix_value(int row, bool enabled)
    {
        switch (row)
        {
            case 0: config.set_bugfix_steering_input(enabled); break;
            case 1: config.set_bugfix_checkpoint_lap_time(enabled); break;
            case 2: config.set_bugfix_ending_palette(enabled); break;
            case 3: config.set_bugfix_music_select_tile(enabled); break;
            case 4: config.set_bugfix_menu_map_road_line(enabled); break;
            case 5: config.set_bugfix_crash_engine_sound(enabled); break;
            case 6: config.set_bugfix_wheel_slip_se(enabled); break;
            case 7: config.bugfix_write_setting("traffic_brake_check", enabled); break;
            default: return false;
        }

        const int old_cursor = cursor;
        populate_bugfix_settings();
        cursor = old_cursor;
        return true;
    }

    bool toggle_bugfix_value(int row)
    {
        switch (row)
        {
            case 0: return set_bugfix_value(row, !config.bugfix_steering_input());
            case 1: return set_bugfix_value(row, !config.bugfix_checkpoint_lap_time());
            case 2: return set_bugfix_value(row, !config.bugfix_ending_palette());
            case 3: return set_bugfix_value(row, !config.bugfix_music_select_tile());
            case 4: return set_bugfix_value(row, !config.bugfix_menu_map_road_line());
            case 5: return set_bugfix_value(row, !config.bugfix_crash_engine_sound());
            case 6: return set_bugfix_value(row, !config.bugfix_wheel_slip_se());
            case 7: return set_bugfix_value(
                row,
                !config.bugfix_read_setting("traffic_brake_check", true));
            default: return false;
        }
    }

    void populate_endless_settings()
    {
        menu_endless.clear();
        menu_endless.push_back(
            std::string("FIRST STAGE ") +
            (config.endless_random_start() ? "RANDOM" : "COCONUT"));
        menu_endless.push_back(sec_text("START TIME", config.endless_start_time()));
        menu_endless.push_back(sec_text("CHECKPOINT TIME", config.endless_checkpoint_time()));
        menu_endless.push_back(sec_text("TIME DECREASE", config.endless_time_decrease()));
        menu_endless.push_back(stages_text("DECREASE EVERY", config.endless_time_interval()));
        menu_endless.push_back(sec_text("MIN CHECKPOINT", config.endless_min_checkpoint()));
        menu_endless.push_back(value_text("START TRAFFIC", config.endless_start_traffic()));
        menu_endless.push_back(value_text("TRAFFIC INCREASE", config.endless_traffic_increase()));
        menu_endless.push_back(stages_text("INCREASE EVERY", config.endless_traffic_interval()));
        menu_endless.push_back(value_text("MAX TRAFFIC", config.endless_max_traffic()));
        menu_endless.push_back("RESET TO DEFAULTS");
        menu_endless.push_back(ENTRY_BACK);
    }

    bool adjust_endless_value(int row, int direction)
    {
        if (direction == 0)
            return false;

        switch (row)
        {
            case 0:
                config.set_endless_random_start(!config.endless_random_start());
                break;

            case 1:
                config.set_endless_start_time(
                    adjust_time_value(config.endless_start_time(), direction, 30));
                break;

            case 2:
                config.set_endless_checkpoint_time(
                    adjust_time_value(config.endless_checkpoint_time(), direction, 20));
                break;

            case 3:
            {
                int value = config.endless_time_decrease() + direction;
                if (value < 0) value = 0;
                if (value > 10) value = 10;
                config.set_endless_time_decrease(value);
                break;
            }

            case 4:
            {
                int value = config.endless_time_interval() + direction;
                if (value < 1) value = 1;
                if (value > 10) value = 10;
                config.set_endless_time_interval(value);
                break;
            }

            case 5:
                config.set_endless_min_checkpoint(
                    adjust_time_value(config.endless_min_checkpoint(), direction, 10));
                break;

            case 6:
            {
                int value = config.endless_start_traffic() + direction;
                if (value < 0) value = 0;
                if (value > 8) value = 8;
                config.set_endless_start_traffic(value);
                break;
            }

            case 7:
            {
                int value = config.endless_traffic_increase() + direction;
                if (value < 0) value = 0;
                if (value > 8) value = 8;
                config.set_endless_traffic_increase(value);
                break;
            }

            case 8:
            {
                int value = config.endless_traffic_interval() + direction;
                if (value < 1) value = 1;
                if (value > 10) value = 10;
                config.set_endless_traffic_interval(value);
                break;
            }

            case 9:
            {
                int value = config.endless_max_traffic() + direction;
                if (value < 0) value = 0;
                if (value > 8) value = 8;
                config.set_endless_max_traffic(value);
                break;
            }

            default:
                return false;
        }

        const int old_cursor = cursor;
        populate_endless_settings();
        cursor = old_cursor;
        return true;
    }

    void tick_menu() override
    {
        // F5 may leave the underlying game_state at GS_INGAME while the
        // frontend is already active. Explicitly stop/reset the motor effect on
        // every frontend menu tick so no periodic force can leak into menus.
        if (cannonball::state != cannonball::STATE_GAME)
            radio_button::stop_engine_vibration();

        // Audio output and frontend beeps are DX-facing controls for the SE
        // playback-device support. LEFT/RIGHT changes values directly; Enter
        // advances/toggles like the rest of the legacy settings UI.
        if (!config.smartypi.enabled &&
            menu_selected == &menu_sound &&
            cursor >= 0 &&
            cursor < static_cast<int>(menu_sound.size()))
        {
            const auto heading_it = std::find(
                menu_sound.begin(), menu_sound.end(), AUDIO_OUTPUT_HEADING);
            const int heading_index = heading_it == menu_sound.end()
                ? -1
                : static_cast<int>(heading_it - menu_sound.begin());
            const int output_index = heading_index >= 0 ? heading_index + 1 : -1;

            // AUDIO OUTPUT DEVICE is only a heading. Skip it during navigation.
            if (heading_index >= 0)
            {
                if (cursor == heading_index - 1 && input.has_pressed(Input::DOWN))
                {
                    cursor = static_cast<int16_t>(output_index);
                    osoundint.queue_sound(sound::BEEP1);
                    refresh_menu();
                    return;
                }
                if (cursor == output_index && input.has_pressed(Input::UP))
                {
                    cursor = static_cast<int16_t>(std::max(0, heading_index - 1));
                    osoundint.queue_sound(sound::BEEP1);
                    refresh_menu();
                    return;
                }
                if (cursor == heading_index)
                {
                    if (input.has_pressed(Input::DOWN))
                        cursor = static_cast<int16_t>(output_index);
                    else if (input.has_pressed(Input::UP))
                        cursor = static_cast<int16_t>(std::max(0, heading_index - 1));
                    else
                        return;

                    osoundint.queue_sound(sound::BEEP1);
                    refresh_menu();
                    return;
                }
            }

            const std::string option = menu_sound[cursor];
            const bool output_entry = cursor == output_index;
            const bool menu_sounds_entry = option.rfind(MENU_SOUNDS_LABEL, 0) == 0;

            if (output_entry || menu_sounds_entry)
            {
                int direction = 0;
                if (input.has_pressed(Input::LEFT))
                    direction = -1;
                else if (input.has_pressed(Input::RIGHT))
                    direction = 1;

                const bool selected = direction == 0 && select_pressed();
                if (direction != 0 || selected)
                {
                    if (output_entry)
                    {
                        cycle_audio_output(direction != 0 ? direction : 1);
                        menu_sound[cursor] = audio_output_menu_text();
                    }
                    else
                    {
                        const bool enabled = selected
                            ? !config.menu_sounds_enabled()
                            : direction > 0;
                        config.set_menu_sounds_enabled(enabled);
                        menu_sound[cursor] = menu_sounds_menu_text();
                    }

                    if (!config.save())
                        display_message("ERROR SAVING SETTINGS!");

                    // When MENU SOUNDS has just been turned OFF this is
                    // intentionally filtered by OSoundInt. Turning it ON gives
                    // immediate audible confirmation.
                    osoundint.queue_sound(sound::BEEP1);
                    refresh_menu();
                    return;
                }
            }
        }

        // Keep the visible order intuitive without changing the persisted
        // numeric values: 0=4:3, 1=16:9, 4=16:10, 2=21:9, 3=STRETCHED.
        if (!config.smartypi.enabled &&
            menu_selected == &menu_video &&
            cursor >= 0 &&
            cursor < static_cast<int>(menu_video.size()) &&
            menu_video[cursor].rfind(ENTRY_WIDESCREEN, 0) == 0)
        {
            int direction = 0;
            if (input.has_pressed(Input::LEFT))
                direction = -1;
            else if (input.has_pressed(Input::RIGHT))
                direction = 1;

            const bool selected = direction == 0 && select_pressed();
            if (direction != 0 || selected)
            {
                static const int ASPECT_ORDER[5] = { 0, 1, 4, 2, 3 };
                int order_index = 0;
                for (int i = 0; i < 5; ++i)
                {
                    if (ASPECT_ORDER[i] == config.video.widescreen)
                    {
                        order_index = i;
                        break;
                    }
                }

                const int step = direction < 0 ? -1 : 1;
                order_index = (order_index + step + 5) % 5;
                const int next = ASPECT_ORDER[order_index];

                if (next != config.video.widescreen)
                {
                    config.video.widescreen = next;
                    config.videoRestartRequired = true;
                    directional_save_pending = true;
                }

                osoundint.queue_sound(sound::BEEP1);
                refresh_menu();
                return;
            }
        }

        // Once inside the FFB tuning pages, use the DX handler so engine
        // vibration strength and period live beside the existing effect values
        // without adding another option to the main Controls page.
        if (menu_selected == &menu_ffb_tuning ||
            menu_selected == &menu_ffb_effects ||
            menu_selected == &menu_ffb_spring)
        {
            tick_ffb_tuning_menu_dx();
            return;
        }

        // VR settings page (Quest). The wheel stays visible while it is open.
        vr::set_wheel_preview(menu_selected == &menu_vr);
        if (menu_selected == &menu_video &&
            cursor >= 0 && cursor < static_cast<int>(menu_video.size()) &&
            menu_video[cursor] == VR_SETTINGS_ENTRY)
        {
            if (!select_pressed())
            {
                MenuLegacy::tick_menu();
                return;
            }
            vr_page = VR_PAGE_MAIN;
            populate_vr_settings();
            set_menu(&menu_vr);
            refresh_menu();
            return;
        }

        if (menu_selected == &menu_vr)
        {
            for (size_t i = 0; i < vr_items.size() && i < menu_vr.size(); ++i)
            {
                if (vr_items[i] == VR_VIEW) menu_vr[i] = vr_view_text();   // loading state changes
                if (vr_items[i] == VR_SKY) menu_vr[i] = vr_sky_text();
            }
            const int item = vr_item(cursor);
            int direction = 0;
            if (input.has_pressed(Input::RIGHT))
                direction = 1;
            else if (input.has_pressed(Input::LEFT))
                direction = -1;

            if (direction && item >= 0 && item < VR_ROWS && adjust_vr_value(item, direction))
            {
                config.save();
                osoundint.queue_sound(sound::BEEP1);
                return;
            }

            if (!select_pressed())
            {
                MenuBase::tick_menu();
                return;
            }

            osoundint.queue_sound(sound::BEEP1);
            if (item >= 0 && item < VR_ROWS)
            {
                if (adjust_vr_value(item, 1)) config.save();
                return;
            }
            switch (item)
            {
                case VR_OPEN_SCREEN: open_vr_page(VR_PAGE_SCREEN, -1); return;
                case VR_OPEN_WHEEL:  open_vr_page(VR_PAGE_WHEEL, -1); return;
                case VR_RESET:
                    reset_vr_settings();
                    config.save();
                    open_vr_page(VR_PAGE_MAIN, VR_RESET);
                    return;
                case VR_BACK:
                    if (vr_page != VR_PAGE_MAIN)
                    {
                        open_vr_page(VR_PAGE_MAIN, vr_page == VR_PAGE_SCREEN ? VR_OPEN_SCREEN : VR_OPEN_WHEEL);
                        return;
                    }
                    menu_back();
                    refresh_menu();
                    return;
                default:
                    return;
            }
        }

        // Open the two detailed Gameplay pages. All other Gameplay entries are
        // still owned by the existing DX menu implementation.
        if (!config.smartypi.enabled &&
            menu_selected == &menu_engine &&
            cursor >= 0 &&
            cursor < static_cast<int>(menu_engine.size()))
        {
            const std::string option = menu_engine[cursor];
            if (option == "ENDLESS SETTINGS" || option == "BUG FIXES")
            {
                if (!select_pressed())
                {
                    MenuLegacy::tick_menu();
                    return;
                }

                if (option == "ENDLESS SETTINGS")
                {
                    populate_endless_settings();
                    set_menu(&menu_endless);
                }
                else
                {
                    populate_bugfix_settings();
                    set_menu(&menu_bugfixes);
                }

                refresh_menu();
                return;
            }
        }

        if (!config.smartypi.enabled && menu_selected == &menu_bugfixes)
        {
            int direction = 0;
            if (input.has_pressed(Input::RIGHT))
                direction = 1;
            else if (input.has_pressed(Input::LEFT))
                direction = -1;

            if (direction && cursor >= 0 && cursor <= 7)
            {
                if (set_bugfix_value(cursor, direction > 0))
                {
                    config.save();
                    osoundint.queue_sound(sound::BEEP1);
                }
                return;
            }

            if (!select_pressed())
            {
                MenuBase::tick_menu();
                return;
            }

            if (cursor >= 0 && cursor <= 7)
            {
                if (toggle_bugfix_value(cursor))
                {
                    config.save();
                    osoundint.queue_sound(sound::BEEP1);
                }
                return;
            }

            if (cursor == 8)
            {
                config.reset_bugfix_settings();
                config.bugfix_write_setting("traffic_brake_check", true);
                config.save();
                populate_bugfix_settings();
                cursor = 8;
                osoundint.queue_sound(sound::BEEP1);
                return;
            }

            if (cursor == 9)
            {
                menu_back();
                refresh_menu();
                osoundint.queue_sound(sound::BEEP1);
                return;
            }
        }

        if (!config.smartypi.enabled && menu_selected == &menu_endless)
        {
            int direction = 0;
            if (input.has_pressed(Input::RIGHT))
                direction = 1;
            else if (input.has_pressed(Input::LEFT))
                direction = -1;

            if (direction && adjust_endless_value(cursor, direction))
            {
                config.save();
                osoundint.queue_sound(sound::BEEP1);
                return;
            }

            if (!select_pressed())
            {
                MenuBase::tick_menu();
                return;
            }

            if (cursor >= 0 && cursor <= 9)
            {
                if (adjust_endless_value(cursor, 1))
                {
                    config.save();
                    osoundint.queue_sound(sound::BEEP1);
                }
                return;
            }

            if (cursor == 10)
            {
                config.reset_endless_settings();
                config.save();
                populate_endless_settings();
                cursor = 10;
                osoundint.queue_sound(sound::BEEP1);
                return;
            }

            if (cursor == 11)
            {
                menu_back();
                refresh_menu();
                osoundint.queue_sound(sound::BEEP1);
                return;
            }
        }

        MenuLegacy::tick_menu();
    }

    void populate_controls() override;
    bool select_pressed() override;
    void redefine_joystick() override;
};