// Standalone regression test: core hooks must be harmless without an adapter.
#include "../src/platform/wasm/host_controller_hooks.h"
#include <cassert>
class SeqTrack {};
static int calls;
static bool key(uint8_t k, bool release) { ++calls; return k == 40 && !release; }
static bool cc(uint8_t ch, uint8_t p, uint8_t v) { ++calls; return ch == 1 && p == 2 && v == 3; }
static void load(SeqTrack *t) { assert(t); ++calls; }
static uint8_t held() { ++calls; return 37; }
static void edited() { ++calls; }
static void release() { ++calls; }
int main() {
    SeqTrack track;
    assert(!mcl_host_controller_key(40, false));
    assert(!mcl_host_controller_cc(1, 2, 3));
    assert(mcl_host_controller_held_step() == 255);
    mcl_host_controller_sequence_loaded(&track);
    mcl_host_controller_step_edited();
    mcl_host_controller_release();
    assert(calls == 0);
    host_controller_hooks() = {key, cc, load, held, edited, release};
    assert(mcl_host_controller_key(40, false));
    assert(!mcl_host_controller_key(40, true));
    assert(mcl_host_controller_cc(1, 2, 3));
    assert(!mcl_host_controller_cc(2, 2, 3));
    assert(mcl_host_controller_held_step() == 37);
    mcl_host_controller_sequence_loaded(&track);
    mcl_host_controller_step_edited();
    mcl_host_controller_release();
    assert(calls == 8);
    host_controller_hooks() = {};
    assert(mcl_host_controller_held_step() == 255);
    assert(!mcl_host_controller_key(40, false));
    mcl_host_controller_release();
    assert(calls == 8);
}
