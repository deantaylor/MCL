#pragma once
#include <stdint.h>

// Optional hosted controller integration. Core callers do not depend on
// any particular controller. No registration means native behaviour.
class SeqTrack;
struct HostControllerHooks {
    bool (*key)(uint8_t, bool) = nullptr;
    bool (*cc)(uint8_t, uint8_t, uint8_t) = nullptr;
    void (*sequence_loaded)(SeqTrack *) = nullptr;
    uint8_t (*held_step)() = nullptr;
    void (*step_edited)() = nullptr;
    void (*release)() = nullptr;
};
inline HostControllerHooks &host_controller_hooks() {
    static HostControllerHooks hooks{};
    return hooks;
}
inline bool mcl_host_controller_key(uint8_t key, bool release) {
    auto fn = host_controller_hooks().key;
    return fn && fn(key, release);
}
inline bool mcl_host_controller_cc(uint8_t channel, uint8_t cc, uint8_t value) {
    auto fn = host_controller_hooks().cc;
    return fn && fn(channel, cc, value);
}
inline void mcl_host_controller_sequence_loaded(SeqTrack *track) {
    if (auto fn = host_controller_hooks().sequence_loaded) fn(track);
}
inline uint8_t mcl_host_controller_held_step() {
    auto fn = host_controller_hooks().held_step;
    return fn ? fn() : 255;
}
inline void mcl_host_controller_step_edited() {
    if (auto fn = host_controller_hooks().step_edited) fn();
}
inline void mcl_host_controller_release() {
    if (auto fn = host_controller_hooks().release) fn();
}
