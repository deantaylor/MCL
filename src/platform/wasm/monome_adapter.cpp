// Optional Monome controller adapter. Keep controller policy out of MCL core.
#include "wasm_exports.h"
#include "host_imports.h"   // mcl_midi_port_t
#include "desktop_entry.h"

#include "oled.h"
#include "MidiUart.h"
#include "MidiSysex.h"
#include "GUI_hardware.h"
#include "MidiClock.h"
#include "MCL.h"
#include "Arrangement/MCLArrangement.h"
#include "Sequencer/MCLSeq.h"
#include "GUI/Pages/Grid/GridPages.h"
#include "GUI/Pages/CommonPages.h"
#include "Drivers/DeviceCapabilities.h"
#include "Sequencer/SeqTrack.h"
#include "GUI/Pages/Grid/GridIOPage.h"
#include "KeyInterface.h"
#include "NoteInterface.h"
#include "Devices/DeviceManager.h"
#include "MCLSysConfig.h"
#include "Project.h"
#include "GridTrack.h"
#include "Grid/GridTask.h"
#include "Grid/MCLActions.h"
#include "GUI/Pages/Sequencer/SeqPages.h"
#include "Sequencer/SeqStepTrackRef.h"
#include "Sequencer/SeqDefines.h"
#include "Drivers/MD/GridTracks/MDTrack.h"
#include "Drivers/MD/GridTracks/SPSXTrack.h"
#include "EmptyTrack.h"
#include "GUI/MCLMenus.h"
#include "ResourceManager.h"
#include "MD.h"
#include "Drivers/MD/UI/MDPages.h"
#include "MDSysex.h"
#include "platform.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

// MCL globals provided by global.cpp / GUI_hardware.cpp.
extern Oled             oled_display;
extern MidiUartClass    MidiUart;
extern MidiUartClass    MidiUart2;
extern MidiUartUSBClass MidiUartUSB;
extern MidiUartClass    seq_tx1;
extern MidiUartClass    seq_tx2;
extern MidiUartClass    seq_tx3;
extern MidiUartClass    seq_tx4;
extern EncodersClass    Encoders;
extern ButtonsClass     Buttons;
extern uint64_t         mcl_desktop_button_mask;
extern MidiClockClass   MidiClock;
extern MCLSeq           mcl_seq;
extern MCL              mcl;
extern void handleIncomingMidi();

extern volatile uint16_t g_clock_ms;
extern volatile uint16_t g_clock_fast;
extern volatile uint16_t g_clock_ticks;
extern volatile uint16_t g_clock_minutes;

// Monome MVP: host calls only between firmware entries, never from host_yield.
// Grid X is exposed only when the primary device is a connected Machinedrum.
static bool monome_ready() {
    return mcl_desktop_is_setup_done() && proj.project_loaded &&
           MD.connected && device_manager.primary_device() == &MD;
}
static uint16_t monome_row_mask(uint8_t row, uint16_t wanted = 0xffffu) {
    GridRowHeader h;
    if (!proj.read_grid_row_header(&h, row, 0) || !h.active) return 0;
    uint16_t mask = 0;
    for (uint8_t c = 0; c < 16; ++c) {
        if (!(wanted & (1u << c))) continue;
        if (h.track_type[c] != MD_TRACK_TYPE && h.track_type[c] != MDSPSX_TRACK_TYPE)
            continue;
        EmptyTrack scratch;
        auto *track = scratch.load_from_grid(c, row);
        if (!track) continue;
        bool events = false;
        if (auto *md = track->as<MDTrack>()) {
            for (uint8_t i = 0; i < 64; ++i)
                if (md->seq_data.steps[i].trig || md->seq_data.steps[i].locks) { events = true; break; }
        } else if (auto *sps = track->as<SPSXTrack>()) {
            if (sps->has_spsx_seq()) {
                const auto &data = sps->seq_storage.seq_data.spsx;
                events = data.trig_mask != 0;
                if (!events) for (uint8_t i = 0; i < 64; ++i)
                    if (data.steps[i].locks) { events = true; break; }
            } else {
                for (uint8_t i = 0; i < 64; ++i)
                    if (sps->seq_storage.seq_data.legacy.steps[i].trig || sps->seq_storage.seq_data.legacy.steps[i].locks) { events = true; break; }
            }
        }
        if (events) mask |= uint16_t(1u << c);
    }
    return mask;
}
extern "C" uint32_t mcl_monome_row(int32_t row) {
    if (!monome_ready() || row < 0 || row >= GRID_LENGTH) return 0;
    return monome_row_mask(uint8_t(row));
}
// Bounded display-only occupancy query: at most one stored clip per call.
extern "C" uint32_t mcl_monome_cell(int32_t row, int32_t track) {
    if (!monome_ready() || row < 0 || row >= GRID_LENGTH || track < 0 || track >= 16) return 0;
    return monome_row_mask(uint8_t(row), uint16_t(1u << track)) != 0;
}
extern "C" uint32_t mcl_monome_track(int32_t track) {
    if (!monome_ready() || track < 0 || track >= 16) return 0xffffffffu;
    const auto active = grid_page.active_slots[track];
    const auto playing = active == SLOT_PENDING ? grid_page.playing_slots[track] : active;
    const auto pending = active == SLOT_PENDING ? mcl_actions.links[track].row : 255;
    return uint32_t(playing) | (uint32_t(pending) << 8) |
           (uint32_t(mcl_actions.deferred_rows[track]) << 16);
}
extern "C" uint32_t mcl_monome_queued(int32_t track, int32_t row) {
    if (!monome_ready() || track < 0 || track >= 16 || row < 0 || row >= GRID_LENGTH) return 0;
    auto &chain = mcl_actions.chains[track];
    if (!chain.is_mode_queue()) return 0;
    for (uint8_t n = 0; n < chain.num_of_links; ++n)
        if (chain.rows[n] == row) return 1;
    return 0;
}
extern "C" uint32_t mcl_monome_clock(void) {
    if (!monome_ready() || MidiClock.state != MidiClockClass::STARTED) return 255;
    return MidiClock.div16th_counter % 64;
}
static bool monome_queue_load(uint8_t row, uint16_t mask) {
    if (!mask) return false;
    uint8_t selected[NUM_SLOTS] = {};
    for (uint8_t c = 0; c < 16; ++c) selected[c] = (mask >> c) & 1;
    return grid_task.load_queue.put(mcl_cfg.load_mode, row, selected);
}
extern "C" uint32_t mcl_monome_action(int32_t row, uint32_t mask, int32_t save) {
    if (!monome_ready() || row < 0 || row >= GRID_LENGTH || !mask ||
        (mask & 0xffff0000u) || (save != 0 && save != 1)) return 0;
    if (!save) return monome_queue_load(uint8_t(row), monome_row_mask(uint8_t(row), uint16_t(mask)));
    return 0; // Native save workflow only.
}

// Monome sequencer edits use the same track backend as the MD step editor.
// One focused MD track; held steps are independent of the MD trig interface.
static uint64_t monome_held = 0;
static uint64_t monome_delete_on_release = 0;
static uint32_t monome_pressed_at[64] = {};
static uint8_t monome_focus = 255;
static uint32_t monome_model = 0;
// Stabilization baseline: no core callbacks, encoder interface, kit-update
// ownership, key interception, global sequence rewrites or adapter saves.
static bool monome_enabled = false;
static void monome_dirty(uint8_t track) {
#if MCL_FEATURE_HOST_ARRANGER
    mcl_arrangement.markRuntimePrivateSourceEdited(track);
#else
    (void)track;
#endif
}
static void monome_release() {
    monome_held = monome_delete_on_release = 0;
    monome_focus = 255;
}
extern "C" uint32_t mcl_monome_enable(uint32_t enabled) {
    monome_release();
    monome_enabled = enabled != 0;
    return 1;
}
static bool monome_seq_ready() {
    if (!monome_ready() || MD.currentTrack >= 16 || !seq_step_tracks_available()) {
        monome_release();
        return false;
    }
    if (monome_focus < 16 && (monome_focus != MD.currentTrack ||
        monome_model != MD.kit.models[MD.currentTrack])) monome_release();
    return true;
}
// Fixed C-major display for now. No cached degree state or global requantization.
static constexpr int baseline_notes[8] = {0, 2, 4, 5, 7, 9, 11, 12};
static uint8_t monome_exact_pitch(SeqStepTrackRef &tr, int note) {
    if (note < 0 || note > 127) return 255;
    const auto pitch = tr.pitch_lock_from_note(note);
    return pitch <= 127 && tr.note_from_pitch_lock(pitch) == note ? pitch : 255;
}
static int monome_baseline_base(SeqStepTrackRef &tr) {
    int best = 0, count_best = -1;
    for (int base = 0; base < 128; base += 12) {
        int count = 0;
        for (auto degree : baseline_notes)
            if (monome_exact_pitch(tr, base + degree) != 255) ++count;
        if (count > count_best) { best = base; count_best = count; }
    }
    return best;
}
extern "C" uint32_t mcl_monome_quantize_pending(void) { return 0; }
extern "C" uint32_t mcl_monome_seq_focus(void) {
    if (!monome_seq_ready()) return 0xffffffffu;
    auto tr = seq_step_track_for(MD.currentTrack);
    return uint32_t(MD.currentTrack) | (uint32_t(tr.uses_note_pitch()) << 8) |
           (uint32_t(tr.length()) << 16) | (uint32_t(tr.step_count()) << 24);
}
extern "C" uint32_t mcl_monome_seq_step(int32_t step) {
    if (!monome_seq_ready() || step < 0 || step >= 64) return 0xffffffffu;
    auto tr = seq_step_track_for(MD.currentTrack);
    if (step >= tr.length()) return 0xffffffffu;
    uint32_t note = 255;
    if (tr.uses_note_pitch()) {
        auto p = tr.pitch_lock_param_id();
        if (p < tr.lock_param_count()) {
            auto pitch = tr.get_track_lock_implicit(step, p);
            if (pitch > 127) pitch = tr.default_pitch_lock();
            if (pitch <= 127) note = tr.note_from_pitch_lock(pitch);
        }
    }
    // The host renderer uses the eight displayed notes to locate this pitch.
    const uint32_t row = 0;
    return uint32_t(tr.get_step(step, MASK_PATTERN)) |
           (uint32_t((monome_held >> step) & 1u) << 1) | (note << 8) | (row << 16);
}
// The pitch backend takes machine-relative notes, not absolute MIDI notes.
// Choose the nearest octave with a complete playable scale when possible.
extern "C" uint32_t mcl_monome_seq_note(int32_t degree) {
    if (!monome_seq_ready() || degree < 0 || degree >= 8) return 255;
    auto tr = seq_step_track_for(MD.currentTrack);
    if (!tr.uses_note_pitch()) return 255;
    const int note = monome_baseline_base(tr) + baseline_notes[degree];
    return monome_exact_pitch(tr, note) == 255 ? 255 : note;
}
extern "C" uint32_t mcl_monome_tonal(int32_t, int32_t, int32_t) { return 0; }
extern "C" uint32_t mcl_monome_seq_release(void) {
    monome_release(); return 1;
}
extern "C" uint32_t mcl_monome_seq_key(int32_t track, int32_t step, int32_t note, int32_t down) {
    if (!monome_seq_ready() || track != MD.currentTrack || step < 0 || step >= 64 ||
        (down != 0 && down != 1)) return 0;
    auto tr = seq_step_track_for(track);
    if (step >= tr.length()) { monome_release(); return 0; }
    const uint64_t bit = uint64_t(1) << step;
    if (!down) {
        if (!(monome_held & bit)) return 0;
        if ((monome_delete_on_release & bit) && uint32_t(read_clock_ms() - monome_pressed_at[step]) < 300u) {
            tr.clear_step(step); monome_dirty(track);
        }
        // Release while the hold is still visible to native popup cleanup.
        monome_release();
        return 1;
    }
    if (monome_held || note_interface.notes_on || SeqPage::show_seq_menu ||
        SeqPage::mask_type != MASK_PATTERN || mcl.currentPage() != SEQ_STEP_PAGE ||
        SeqPage::recording || !SeqPage::active_device_is_md() ||
        seq_primary_track_index() != track) return 0;
    const bool tonal = tr.uses_note_pitch();
    uint8_t pitch = 255, param = 255;
    if (tonal) {
        if (note < 0 || note > 127) return 0;
        pitch = tr.pitch_lock_from_note(note);
        param = tr.pitch_lock_param_id();
        if (pitch == 255 || param >= tr.lock_param_count()) return 0;
    } else if (note != -1) return 0;
    grid_task.service_host_arranger_load_before_edit();
    bool existing = tr.get_step(step, MASK_PATTERN);
    bool same = existing && (!tonal || ((mcl_monome_seq_step(step) >> 8) & 255) == uint32_t(note));
    if (same) monome_delete_on_release |= bit;
    else {
        if (tonal && !tr.set_track_locks(step, param, pitch)) return 0;
        tr.set_step(step, MASK_PATTERN, true);
        monome_dirty(track);
    }
    monome_focus = track; monome_model = MD.kit.models[track];
    monome_held |= bit;
    monome_pressed_at[step] = read_clock_ms();
    return 1;
}

// Follow MCL's actual MD step-record state, not the physical REC key edge.
extern "C" uint32_t mcl_monome_step_record(void) {
    const bool active = monome_ready() && mcl.currentPage() == SEQ_STEP_PAGE && !SeqPage::recording;
    return active;
}

extern "C" uint32_t mcl_monome_grid_state(void) {
    if (!monome_ready()) return 0xffffffffu;
    const auto page = mcl.currentPage();
    const uint8_t mode = page == GRID_SAVE_PAGE ? 2 : page == GRID_LOAD_PAGE ? 1 : 0;
    const uint8_t col = grid_page.cur_grid == 0 ? grid_page.getCol() : 255;
    return uint32_t(grid_page.getRow()) | (uint32_t(col) << 8) |
           (uint32_t(mode) << 16) | (uint32_t(255) << 24);
}
// Existing clips can still be queued. Native MD/MCL owns all saving and
// empty-slot creation during stabilization.
extern "C" uint32_t mcl_monome_grid_press(int32_t row, uint32_t mask, int32_t mode) {
    if (!monome_ready() || row < 0 || row >= GRID_LENGTH || !mask ||
        (mask & 0xffff0000u) || mode == 2) return 0;
    const auto page = mcl.currentPage();
    if (page == GRID_SAVE_PAGE || page == SEQ_STEP_PAGE) return 0;
    return monome_queue_load(uint8_t(row), monome_row_mask(uint8_t(row), uint16_t(mask)));
}

extern "C" uint32_t mcl_monome_seq_page(void) { return SeqPage::page_select; }

