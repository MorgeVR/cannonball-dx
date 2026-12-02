/***************************************************************************
    VR steering wheel from tracked controllers (pure maths, no OpenXR).

    Two-handed: squeeze both grips and turn your hands like a steering wheel.
    The wheel angle follows the rotation of the line between your hands.

    One-handed: squeeze one grip and twist your wrist (roll the controller),
    like holding the rim of a wheel with one hand.

    Grabbing is relative: whatever the hands' position when a grip is
    squeezed, the wheel keeps its current angle and then follows the change.
    Switching between one and two hands, or between hands, re-grabs without
    a jump. Released, the wheel returns to centre. With no grip held, the
    thumbstick steers instead.

    Angle convention: degrees, positive = wheel turned anticlockwise (left)
    as seen by the driver. steering() is positive to the RIGHT, as the
    game's analog axis expects.
***************************************************************************/

#pragma once

#include <algorithm>
#include <cmath>

namespace vr
{
    struct Vec3 { float x = 0, y = 0, z = 0; };
    struct Quat { float x = 0, y = 0, z = 0, w = 1; };

    inline Vec3 operator-(const Vec3& a, const Vec3& b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }

    // Rotate v by unit quaternion q.
    inline Vec3 rotate(const Quat& q, const Vec3& v)
    {
        // t = 2 * cross(q.xyz, v); v' = v + w*t + cross(q.xyz, t)
        const float tx = 2.0f * (q.y * v.z - q.z * v.y);
        const float ty = 2.0f * (q.z * v.x - q.x * v.z);
        const float tz = 2.0f * (q.x * v.y - q.y * v.x);
        return { v.x + q.w * tx + (q.y * tz - q.z * ty),
                 v.y + q.w * ty + (q.z * tx - q.x * tz),
                 v.z + q.w * tz + (q.x * ty - q.y * tx) };
    }

    struct HandInput
    {
        bool tracked = false;   // pose valid this frame
        bool grip    = false;   // grip (squeeze) held
        Vec3 pos;               // grip pose position (metres, world space)
        Quat ori;               // grip pose orientation
    };

    struct WheelSettings
    {
        float lock_two_hand  = 90.0f;   // wheel degrees for full lock, two hands
        float lock_one_hand  = 70.0f;   // wrist degrees for full lock, one hand
        float return_speed   = 540.0f;  // degrees/second back to centre when released
        float stick_deadzone = 0.15f;   // thumbstick steering dead zone
        float max_angle      = 450.0f;  // hard limit on wheel rotation either way
    };

    class Wheel
    {
    public:
        enum Mode { NONE = 0, ONE_LEFT = 1, ONE_RIGHT = 2, TWO_HANDS = 3, STICK = 4 };

        WheelSettings settings;

        // Advance by dt seconds. stick_x: -1..1 thumbstick (right positive).
        void update(const HandInput& left, const HandInput& right, float stick_x, float dt)
        {
            const bool l = left.grip && left.tracked;
            const bool r = right.grip && right.tracked;
            const Mode wanted = (l && r) ? TWO_HANDS : l ? ONE_LEFT : r ? ONE_RIGHT : NONE;

            // A gripping hand that lost tracking: hold the wheel where it is.
            const bool held_untracked = (left.grip && !left.tracked) || (right.grip && !right.tracked);

            if (wanted == NONE)
            {
                if (held_untracked)
                {
                    mode_ = NONE;           // re-grab cleanly when tracking returns
                    return;
                }

                mode_ = NONE;
                const float dz = settings.stick_deadzone;
                if (std::fabs(stick_x) > dz)
                {
                    // Thumbstick: rescale past the dead zone to -1..1.
                    const float s = (std::fabs(stick_x) - dz) / (1.0f - dz);
                    stick_steer_ = std::copysign(std::min(s, 1.0f), stick_x);
                    angle_ = -stick_steer_ * settings.lock_two_hand;   // keeps a drawn wheel in step
                    mode_ = STICK;
                    lock_ = settings.lock_two_hand;
                    prev_mode_scale_ = lock_;
                    return;
                }

                // Released: spring back to centre.
                const float step = settings.return_speed * dt;
                if (std::fabs(angle_) <= step) angle_ = 0.0f;
                else angle_ -= std::copysign(step, angle_);
                return;
            }

            const Vec3 bar = bar_vector(wanted, left, right);
            if (wanted != mode_)
            {
                // (Re)grab: keep the current wheel angle, track changes from here.
                mode_ = wanted;
                ref_h_ = horizontal_reference(bar);
                last_raw_ = bar_angle(bar, ref_h_);
                lock_ = (wanted == TWO_HANDS) ? settings.lock_two_hand : settings.lock_one_hand;
                // Convert the current angle into this mode's scale so steering is continuous.
                const float prev_lock = (prev_mode_scale_ > 0.0f) ? prev_mode_scale_ : lock_;
                angle_ = angle_ * (lock_ / prev_lock);
                prev_mode_scale_ = lock_;
                return;
            }

            const float raw = bar_angle(bar, ref_h_);
            angle_ += wrap180(raw - last_raw_);
            last_raw_ = raw;
            angle_ = std::clamp(angle_, -settings.max_angle, settings.max_angle);
        }

        // Steering output, -1 (full left) .. +1 (full right).
        float steering() const
        {
            if (mode_ == STICK) return stick_steer_;
            const float lock = (lock_ > 0.0f) ? lock_ : settings.lock_two_hand;
            return std::clamp(-angle_ / lock, -1.0f, 1.0f);
        }

        // Game analog value: 0x40 (left) .. 0x80 (centre) .. 0xC0 (right).
        int steering_axis() const
        {
            return 0x80 + static_cast<int>(std::lround(steering() * 0x40));
        }

        float angle() const { return angle_; }   // wheel angle, degrees (+ = left)
        Mode  mode()  const { return mode_; }

        void reset() { *this = Wheel{ settings }; }

        Wheel() = default;
        explicit Wheel(const WheelSettings& s) : settings(s) {}

    private:
        Mode  mode_ = NONE;
        float angle_ = 0.0f;
        float last_raw_ = 0.0f;
        float lock_ = 0.0f;
        float prev_mode_scale_ = 0.0f;
        float stick_steer_ = 0.0f;
        Vec3  ref_h_{ 1.0f, 0.0f, 0.0f };

        // The "bar" whose rotation is the wheel's: the line from the left hand
        // to the right hand, or one controller's own right-hand axis.
        static Vec3 bar_vector(Mode m, const HandInput& left, const HandInput& right)
        {
            if (m == TWO_HANDS) return right.pos - left.pos;
            const HandInput& h = (m == ONE_LEFT) ? left : right;
            return rotate(h.ori, Vec3{ 1.0f, 0.0f, 0.0f });
        }

        // Horizontal direction the bar pointed when grabbed. Signed angles are
        // measured against it, so a full turn past vertical keeps its sign.
        static Vec3 horizontal_reference(const Vec3& bar)
        {
            const float len = std::sqrt(bar.x * bar.x + bar.z * bar.z);
            if (len < 1e-4f) return { 1.0f, 0.0f, 0.0f };
            return { bar.x / len, 0.0f, bar.z / len };
        }

        // Rotation of the bar in the vertical plane through ref_h: 0 = level,
        // +90 = right end straight up (wheel turned left).
        static float bar_angle(const Vec3& bar, const Vec3& ref_h)
        {
            const float along = bar.x * ref_h.x + bar.z * ref_h.z;
            return std::atan2(bar.y, along) * (180.0f / 3.14159265358979f);
        }

        static float wrap180(float a)
        {
            while (a > 180.0f)  a -= 360.0f;
            while (a < -180.0f) a += 360.0f;
            return a;
        }
    };

    // Trigger (0..1) to the game's pedal value (0..255), with a small dead zone.
    inline int pedal_axis(float trigger, float deadzone = 0.05f)
    {
        if (trigger <= deadzone) return 0;
        const float t = std::min(1.0f, (trigger - deadzone) / (1.0f - deadzone));
        return static_cast<int>(std::lround(t * 255.0f));
    }
}
