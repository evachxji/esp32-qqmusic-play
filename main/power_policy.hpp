#pragma once
#include <cstdint>

// Monotonic milliseconds; an initial held power key belongs to boot, not a click.
class PowerPolicy {
public:
    enum class Action { none, button, idle, shutdown };
    void woke(int64_t now) {
        last_activity = now;
        wait_release = true;
        candidate = pressed = false;
        shutdown_fired = false;
    }
    Action sample(int64_t now, bool down, bool other_input) {
        if (down || other_input) last_activity = now;
        if (wait_release) {
            if (!down) {
                wait_release = false;
                ignore_until = now + 300;
                last_activity = now;
            }
            return Action::none;
        }
        if (now < ignore_until) {
            if (down) wait_release = true;
            return Action::none;
        }
        if (down != candidate) {
            candidate = down;
            edge = now;
        }
        if (candidate != pressed && now - edge >= 25) {
            pressed = candidate;
            if (pressed) press_start = edge;
            else {
                last_activity = now;
                bool short_click = !shutdown_fired && (edge - press_start < 1500);
                shutdown_fired = false;
                if (short_click) return Action::button;
            }
        }
        if (pressed && !shutdown_fired && now - press_start >= 3000) {
            shutdown_fired = true;
            return Action::shutdown;
        }
        return now - last_activity >= 120000 ? Action::idle : Action::none;
    }
private:
    bool wait_release = true, candidate = false, pressed = false, shutdown_fired = false;
    int64_t last_activity = 0, ignore_until = 0, edge = 0, press_start = 0;
};
