// Optional Monome controller adapter. Keep controller policy out of MCL core.
#include "wasm_exports.h"
#include "host_controller_hooks.h"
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
    uint8_t selected[NUM_SLOTS] = {};
    for (uint8_t c = 0; c < 16; ++c) selected[c] = (mask >> c) & 1;
#if MCL_FEATURE_GRID_SAVE_QUEUE
    return grid_task.save_queue.put(uint8_t(row), selected, SAVE_SEQ);
#else
    return 0;
#endif
}

// Monome sequencer edits use the same track backend as the MD step editor.
// One focused MD track; held steps are independent of the MD trig interface.
static uint64_t monome_held = 0;
static uint64_t monome_delete_on_release = 0;
static uint32_t monome_pressed_at[64] = {};
static uint8_t monome_focus = 255;
static uint32_t monome_model = 0;
static bool monome_editor = false;
static uint8_t monome_root = 0, monome_scale = 1;
static int monome_octave = 0, monome_root_offset = 0;
static int monome_applied_root = 0, monome_applied_octave = 0;
static uint8_t monome_applied_scale = 1;
// Runtime degree identity, independent of the currently rendered pitch lock.
struct MonomeDegree { int16_t degree; uint8_t pitch; bool valid; };
struct MonomeHarmonyTrack {
    MonomeDegree steps[64];
    int base_octave;
    int view_degree;
    uint32_t model;
    bool valid;
    bool follow_initialized;
    uint64_t follow_trigs;
    uint8_t follow_locks[64];
};
static MonomeHarmonyTrack monome_harmony[16] = {};
static uint8_t monome_follow_focus = 255;
static void monome_reset_harmony() {
    memset(monome_harmony, 0, sizeof(monome_harmony));
    monome_follow_focus = 255;
}
// Native sequence loads (including same-slot reloads) discard the old identity.
static void monome_on_sequence_loaded(SeqTrack *track) {
    for (uint8_t i = 0; i < 16; ++i) {
        if (track == static_cast<SeqTrack *>(&mcl_seq.md_tracks[i])
#if !defined(__AVR__)
            || track == static_cast<SeqTrack *>(&mcl_seq.spsx_tracks[i])
#endif
        ) monome_harmony[i].valid = false;
    }
}
static bool monome_enabled = false, monome_tonal_mode = false;
static bool monome_scale_on = false;
// Key and mode are the two editable fields in the tonal popup.
static uint8_t monome_tonal_field = 0;
static uint8_t monome_confirm_row = 255;
static uint16_t monome_confirm_mask = 0;
static bool monome_confirm_yes = false, monome_confirm_no = false;
static bool monome_save_slot(uint8_t row, uint16_t mask, bool confirmed);
static void monome_service_save() {
    if (mcl.currentPage() != GRID_SAVE_PAGE) {
        monome_confirm_row = 255; monome_confirm_mask = 0;
    } else if (monome_confirm_no) {
        monome_confirm_row = 255; monome_confirm_mask = 0;
        mcl.setPage(GRID_PAGE);
    } else if (monome_confirm_yes && monome_confirm_row != 255) {
        if (monome_save_slot(monome_confirm_row, monome_confirm_mask, true)) {
            monome_confirm_row = 255; monome_confirm_mask = 0;
        }
    }
    monome_confirm_yes = monome_confirm_no = false;
}
static uint64_t monome_consumed_keys = 0;
static bool monome_quantize_pending = false;

static const char *const monome_scale_names[] = {"CHROMATIC","MAJOR","DORIAN","PHRYGIAN","LYDIAN","MIXOLYDIAN","MINOR","LOCRIAN","HARM MIN","MELOD MIN","MAJ PENT","MIN PENT","SUS PENT","IN SEN","BLUES","MAJ BEBOP","DOM BEBOP","MIN BEBOP","MAJ TRIAD","MIN TRIAD","MAJ7","DOM7","MIN7","MAJ9"};
static bool monome_on_key(uint8_t, bool);
static bool monome_on_cc(uint8_t, uint8_t, uint8_t);
static uint8_t monome_selected_step();
static void monome_on_step_edited();
static void monome_release();

extern "C" uint32_t mcl_monome_enable(uint32_t enabled) {
    if (monome_enabled) monome_release();
    monome_enabled = enabled != 0;
    auto &hooks = host_controller_hooks();
    hooks = {};
    if (monome_enabled) {
        hooks.key = monome_on_key;
        hooks.cc = monome_on_cc;
        hooks.sequence_loaded = monome_on_sequence_loaded;
        hooks.held_step = monome_selected_step;
        hooks.step_edited = monome_on_step_edited;
        hooks.release = monome_release;
    }
    monome_quantize_pending = false;
    monome_reset_harmony();
    monome_tonal_mode = false;
    monome_tonal_field = 0;
    monome_scale_on = false;
    monome_consumed_keys = 0;
    monome_confirm_row = 255; monome_confirm_mask = 0;
    monome_confirm_yes = monome_confirm_no = false;
    return 1;
}
// The existing MD text popup is not a generic menu renderer. Use only
// ordinary text until MD firmware exposes a dedicated tonal menu command.
static void monome_tonal_popup() {
    static const char *const roots[] = {"C","C SHARP","D","D SHARP","E","F","F SHARP","G","G SHARP","A","A SHARP","B"};
    char message[24];
    if (monome_tonal_field == 0 && !monome_scale_on)
        snprintf(message, sizeof(message), "KEY %s OFF", roots[monome_root]);
    else if (monome_tonal_field == 1 && !monome_scale_on)
        snprintf(message, sizeof(message), "%s OFF", monome_scale_names[monome_scale]);
    else if (monome_tonal_field == 0)
        snprintf(message, sizeof(message), "KEY %s", roots[monome_root]);
    else
        snprintf(message, sizeof(message), "MODE %s", monome_scale_names[monome_scale]);
    MD.popup_text(message, 1);
}
static void monome_close_tonal() {
    if (!monome_tonal_mode) return;
    monome_tonal_mode = false;
    MD.popup_text(uint8_t(255), 2);
}
static bool monome_scroll_pitch(int direction);
static bool monome_snap_pitch(uint8_t, SeqStepTrackRef &, uint8_t, uint8_t &, int16_t &);
static void monome_follow_native_edits();
static void monome_follow_degree(MonomeHarmonyTrack &h, int degree) {
    if (degree < h.view_degree) h.view_degree = degree;
    else if (degree >= h.view_degree + 8) h.view_degree = degree - 7;
}
static uint8_t monome_selected_step() {
    if (!monome_enabled || !monome_held || monome_focus >= 16 ||
        mcl.currentPage() != SEQ_STEP_PAGE || SeqPage::recording ||
        !SeqPage::active_device_is_md() || MD.currentTrack != monome_focus ||
        seq_primary_track_index() != monome_focus ||
        MD.kit.models[monome_focus] != monome_model) return 255;
    for (uint8_t step = 0; step < 64; ++step)
        if (monome_held & (uint64_t(1) << step)) return step;
    return 255;
}

// Invoked at the physical MD key boundary, before SCALE/fill processing.
static bool monome_on_key(uint8_t key, bool release) {
    if (!monome_enabled || key >= 64) return false;
    const uint64_t bit = uint64_t(1) << key;
    if (release && (monome_consumed_keys & bit)) {
        monome_consumed_keys &= ~bit;
        return true;
    }
    if (mcl.currentPage() == GRID_SAVE_PAGE && monome_confirm_row != 255 &&
        (key == MDX_KEY_YES || key == MDX_KEY_NO)) {
        if (!release && !(monome_consumed_keys & bit)) {
            monome_consumed_keys |= bit;
            if (key == MDX_KEY_YES) monome_confirm_yes = true;
            else monome_confirm_no = true;
        }
        return true;
    }
    const bool eligible = monome_ready() && mcl.currentPage() == SEQ_STEP_PAGE &&
        !SeqPage::recording && SeqPage::active_device_is_md();
    if (!eligible && !monome_tonal_mode) return false;
    // Reserve unheld YES before native row-load processing sees its press.
    if (eligible && key == MDX_KEY_YES && !release && !monome_held &&
        !note_interface.notes_on && !SeqPage::show_seq_menu &&
        !key_interface.is_key_down(MDX_KEY_FUNC)) {
        monome_consumed_keys |= bit;
        return true;
    }
    if (release) return false;
    if (monome_consumed_keys & bit) return true;
    if (monome_held) return false; // Native held-step controls take precedence.
    if (!eligible) {
        monome_close_tonal();
        return false;
    }
    if (key == MDX_KEY_SCALE && key_interface.is_key_down(MDX_KEY_YES) &&
        !key_interface.is_key_down(MDX_KEY_FUNC) &&
        !key_interface.is_key_down(MDX_KEY_PATSONG) &&
        !note_interface.notes_on && !monome_held) {
        if (monome_consumed_keys & bit) return true;
        monome_consumed_keys |= bit | (uint64_t(1) << MDX_KEY_YES);
        if (!monome_tonal_mode) {
            monome_tonal_mode = true;
            monome_tonal_field = 0;
            monome_tonal_popup();
        }
        return true;
    }
    if (monome_consumed_keys & bit) return true;
    if (!monome_tonal_mode) {
        if ((key == MDX_KEY_UP || key == MDX_KEY_DOWN) &&
            !key_interface.is_key_down(MDX_KEY_FUNC) &&
            !key_interface.is_key_down(MDX_KEY_PATSONG) &&
            !key_interface.is_key_down(MDX_KEY_SCALE) &&
            key_interface.is_key_down(MDX_KEY_YES) &&
            !key_interface.is_key_down(MDX_KEY_NO) &&
            !key_interface.is_key_down(MDX_KEY_BANKGROUP) &&
            !key_interface.is_key_down(MDX_KEY_GLOBAL) &&
            !note_interface.notes_on && !monome_held &&
            !SeqPage::show_seq_menu && SeqPage::mask_type == MASK_PATTERN &&
            monome_scroll_pitch(key == MDX_KEY_UP ? 1 : -1)) {
            monome_consumed_keys |= bit | (uint64_t(1) << MDX_KEY_YES);
            return true;
        }
        return false;
    }
    if (key_interface.is_key_down(MDX_KEY_FUNC) || key_interface.is_key_down(MDX_KEY_PATSONG))
        return false;
    if (monome_held || note_interface.notes_on) return false;
    switch (key) {
    case MDX_KEY_NO:
        monome_close_tonal();
        monome_consumed_keys |= bit;
        return true;
    case MDX_KEY_LEFT:
        if (monome_scale_on) {
            monome_scale_on = false;
            monome_reset_harmony();
        }
        monome_quantize_pending = false;
        break;
    case MDX_KEY_RIGHT:
        if (!monome_scale_on) {
            monome_scale_on = true;
            monome_reset_harmony();
            monome_quantize_pending = true;
        }
        break;
    case MDX_KEY_UP:
    case MDX_KEY_DOWN: {
        const int delta = key == MDX_KEY_UP ? 1 : -1;
        if (monome_tonal_field == 0) {
            monome_root_offset += delta;
            monome_root = (monome_root + 12 + delta) % 12;
        } else {
            monome_scale = (monome_scale + 24 + delta) % 24;
        }
        monome_quantize_pending = monome_scale_on;
        break;
    }
    case MDX_KEY_SCALE:
        monome_tonal_field ^= 1;
        break;
    default: return false;
    }
    monome_tonal_popup();
    monome_consumed_keys |= bit;
    return true;
}
static void monome_dirty(uint8_t track) {
#if MCL_FEATURE_HOST_ARRANGER
    mcl_arrangement.markRuntimePrivateSourceEdited(track);
#else
    (void)track;
#endif
}
static void monome_on_step_edited() {
    const auto step = monome_selected_step();
    if (step == 255) return;
    monome_delete_on_release = 0;
    monome_dirty(monome_focus);
}
// All held-step setup and cleanup is controller-side; the native editor
// only needs to query the optional selection and report successful edits.
static void monome_sync_pitch(uint8_t pitch) {
    const auto note = seq_step_active_track().note_from_pitch_lock(pitch);
    seq_param4.cur = note == 255 ? 0 : note;
    seq_param4.old = seq_param4.cur;
}
static void monome_begin_hold(uint8_t step) {
    if (SeqPage::page_select != step / 16) {
        SeqPage::page_select = step / 16;
        seq_step_page.check_and_set_page_select();
    }
    SeqPage::step_select = step % 16;
    auto tr = seq_step_active_track();
    seq_step_page.update_params_queue = false;
    seq_step_page.show_pitch = tr.uses_step_pitch();
    seq_param1.cur = tr.knob_conditional_from_step(
        tr.conditional_id(step), tr.conditional_plock(step));
    seq_param1.old = seq_param1.cur;
    seq_param2.cur = tr.timing_encoder_for_step(step);
    seq_param2.old = seq_param2.cur;
    seq_param2.min = tr.timing_encoder_min();
    seq_param2.max = tr.timing_encoder_max();
    if (tr.uses_note_pitch()) {
        auto pitch = tr.get_track_lock_implicit(step, tr.pitch_lock_param_id());
        if (pitch > 127) pitch = tr.default_pitch_lock();
        monome_sync_pitch(pitch);
    }
    seq_step_page.resetEncoderFocus();
}
static void monome_end_hold() {
    seq_step_page.disable_microtiming_overlay();
    seq_step_page.show_pitch = false;
    seq_step_page.reset_on_release = false;
    seq_step_page.config_encoders();
    seq_step_page.init_encoders_used_clock();
}
static void monome_release() {
    const bool was_held = monome_held != 0;
    if (was_held && mcl.currentPage() == SEQ_STEP_PAGE && SeqPage::active_device_is_md() &&
        MD.connected) monome_end_hold();
    if (monome_focus < 16 && MD.connected && device_manager.primary_device() == &MD &&
        monome_focus < 16) {
        auto tr = seq_step_track_for(monome_focus);
        if (monome_editor) tr.end_param_editor();
        tr.set_live_param_update(true);
    }
    monome_held = monome_delete_on_release = 0;
    monome_editor = false;
    monome_focus = 255;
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
// A degree is an ordinal relative to the track's eight-row pitch window.
// Floor division allows notes below the window; short scales continue into
// the following octave without collapsing different row identities.
static int monome_degree_note(int degree, const scale_t *scale, int base) {
    int oct = degree / int(scale->size), index = degree % int(scale->size);
    if (index < 0) { index += scale->size; --oct; }
    return base + oct * 12 + scale->pitches[index];
}
static uint8_t monome_exact_pitch(SeqStepTrackRef &tr, int note) {
    if (note < 0 || note > 127) return 255;
    const auto pitch = tr.pitch_lock_from_note(note);
    return pitch <= 127 && tr.note_from_pitch_lock(pitch) == note ? pitch : 255;
}
static MonomeHarmonyTrack &monome_harmony_for(uint8_t track, SeqStepTrackRef &tr) {
    auto &h = monome_harmony[track];
    if (h.valid && h.model == MD.kit.models[track]) return h;
    memset(&h, 0, sizeof(h));
    h.valid = true; h.model = MD.kit.models[track];
    const scale_t *scale = scales[monome_scale_on ? monome_applied_scale : 0];
    int best_count = -1, best_dist = 10000;
    for (int oct = -12; oct <= 22; ++oct) {
        const int base = monome_applied_root + 12 * (oct + monome_applied_octave);
        int count = 0;
        for (int d = 0; d < 8; ++d)
            if (monome_exact_pitch(tr, monome_degree_note(d, scale, base)) != 255) ++count;
        const int dist = oct < 0 ? -oct : oct;
        if (count > best_count || (count == best_count && dist < best_dist)) {
            h.base_octave = oct; best_count = count; best_dist = dist;
        }
    }
    // Start near the machine's current pitch, not the bottom of its range.
    uint8_t pitch = tr.default_pitch_lock(), snapped = 255;
    int16_t degree = 0;
    if (pitch <= 127 && monome_snap_pitch(track, tr, pitch, snapped, degree))
        h.view_degree = degree - 3;
    return h;
}
static int monome_base(const MonomeHarmonyTrack &h, int root, int octave) {
    return root + 12 * (h.base_octave + octave);
}
static bool monome_scroll_pitch(int direction) {
    if (!monome_seq_ready()) return false;
    auto tr = seq_step_track_for(MD.currentTrack);
    if (!tr.uses_note_pitch()) return false;
    auto &h = monome_harmony_for(MD.currentTrack, tr);
    const auto *scale = scales[monome_scale_on ? monome_applied_scale : 0];
    const int base = monome_base(h, monome_applied_root, monome_applied_octave);
    const int next = h.view_degree + direction;
    if (next < -512 || next > 512) return true;
    // Keep at least one playable row in the viewport.
    for (int d = 0; d < 8; ++d) {
        if (monome_exact_pitch(tr, monome_degree_note(next + d, scale, base)) != 255) {
            h.view_degree = next;
            break;
        }
    }
    return true;
}
static uint8_t monome_step_pitch(SeqStepTrackRef &tr, uint8_t step, uint8_t param) {
    auto p = tr.get_track_lock_implicit(step, param);
    return p <= 127 ? p : tr.default_pitch_lock();
}
static MonomeDegree &monome_observe(uint8_t track, uint8_t step, SeqStepTrackRef &tr) {
    auto &h = monome_harmony_for(track, tr);
    auto &entry = h.steps[step];
    const auto param = tr.pitch_lock_param_id();
    if (!tr.get_step(step, MASK_PATTERN) || param >= tr.lock_param_count()) {
        entry.valid = false; return entry;
    }
    const auto pitch = monome_step_pitch(tr, step, param);
    if (pitch > 127) { entry.valid = false; return entry; }
    if (entry.valid && entry.pitch == pitch) return entry;
    const int note = tr.note_from_pitch_lock(pitch);
    if (note > 127) { entry.valid = false; return entry; }
    const auto *scale = scales[monome_scale_on ? monome_applied_scale : 0];
    const int base = monome_base(h, monome_applied_root, monome_applied_octave);
    int best = 0, distance = 100000;
    // Prefer exact notes in the visible window, then nearest old-scale degree.
    for (int d = -512; d <= 512; ++d) {
        const int n = monome_degree_note(d, scale, base);
        const int diff = n > note ? n - note : note - n;
        if (diff < distance || (diff == distance && d >= 0 && d < 8 && (best < 0 || best >= 8))) {
            distance = diff; best = d;
        }
    }
    entry = {int16_t(best), pitch, true};
    return entry;
}
// Apply only between runtime ticks. Pitch locks remain the native playback
// source; stable degree identity survives multiple harmony changes.
extern "C" uint32_t mcl_monome_quantize_pending(void) {
    monome_service_save();
    if (!monome_quantize_pending || !monome_scale_on) return 0;
    monome_quantize_pending = false;
    if (!monome_ready() || !seq_step_tracks_available()) {
        monome_root_offset = monome_applied_root;
        monome_root = uint8_t((monome_applied_root % 12 + 12) % 12);
        monome_scale = monome_applied_scale; monome_octave = monome_applied_octave;
        return 0;
    }
    grid_task.service_host_arranger_load_before_edit();
    const auto *scale = scales[monome_scale];
    uint32_t changed = 0, missed = 0;
    for (uint8_t track = 0; track < 16; ++track) {
        auto tr = seq_step_track_for(track);
        if (!tr.uses_note_pitch()) { monome_harmony[track].valid = false; continue; }
        auto &h = monome_harmony_for(track, tr);
        const auto param = tr.pitch_lock_param_id();
        if (param >= tr.lock_param_count()) continue;
        const int base = monome_base(h, monome_root_offset, monome_octave);
        bool dirty = false;
        // Precompute nearest playable target for each raw pitch once per track.
        uint8_t targets[128];
        int16_t degrees[128];
        memset(targets, 255, sizeof(targets));
        for (int d = -512; d <= 512; ++d) {
            const auto candidate = monome_exact_pitch(tr, monome_degree_note(d, scale, base));
            if (candidate == 255) continue;
            for (int p = 0; p < 128; ++p) {
                int distance = int(candidate) - p;
                if (distance < 0) distance = -distance;
                int previous = int(targets[p]) - p;
                if (previous < 0) previous = -previous;
                if (targets[p] == 255 || distance < previous) {
                    targets[p] = candidate;
                    degrees[p] = int16_t(d);
                }
            }
        }
        for (uint8_t step = 0; step < 64; ++step) {
            if (step >= tr.length()) { h.steps[step].valid = false; continue; }
            auto &entry = monome_observe(track, step, tr);
            if (!entry.valid) continue;
            const auto pitch = targets[entry.pitch];
            if (pitch == 255) { ++missed; continue; }
            if (pitch == entry.pitch) { entry.degree = degrees[entry.pitch]; continue; }
            if (!tr.set_track_locks(step, param, pitch)) { ++missed; continue; }
            entry.degree = degrees[entry.pitch];
            entry.pitch = pitch;
            dirty = true; ++changed;
        }
        if (dirty) monome_dirty(track);
        // Global harmony edits are not native note-entry events.
        h.follow_initialized = false;
    }
    monome_applied_root = monome_root_offset;
    monome_applied_scale = monome_scale;
    monome_applied_octave = monome_octave;
    if (missed && !monome_tonal_mode) {
        char msg[32];
        snprintf(msg, sizeof(msg), "TONAL: %u SKIPPED", unsigned(missed));
        MD.popup_text(msg, monome_tonal_mode ? 1 : 0);
    }
    return changed;
}
extern "C" uint32_t mcl_monome_seq_focus(void) {
    if (!monome_seq_ready()) return 0xffffffffu;
    monome_follow_native_edits();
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
    uint32_t row = 0;
    if (tr.uses_note_pitch()) {
        auto &entry = monome_observe(MD.currentTrack, uint8_t(step), tr);
        const int relative = entry.degree - monome_harmony[MD.currentTrack].view_degree;
        if (entry.valid) row = relative < 0 ? 9 : relative >= 8 ? 10 : relative + 1;
    }
    return uint32_t(tr.get_step(step, MASK_PATTERN)) |
           (uint32_t((monome_held >> step) & 1u) << 1) | (note << 8) | (row << 16);
}
// The pitch backend takes machine-relative notes, not absolute MIDI notes.
// Choose the nearest octave with a complete playable scale when possible.
extern "C" uint32_t mcl_monome_seq_note(int32_t degree) {
    if (!monome_seq_ready() || degree < 0 || degree >= 8) return 255;
    auto tr = seq_step_track_for(MD.currentTrack);
    if (!tr.uses_note_pitch()) return 255;
    const scale_t *scale = scales[monome_scale_on ? monome_applied_scale : 0];
    if (!scale || !scale->size) return 255;
    const auto &h = monome_harmony_for(MD.currentTrack, tr);
    const int note = monome_degree_note(degree + h.view_degree, scale,
        monome_base(h, monome_applied_root, monome_applied_octave));
    return monome_exact_pitch(tr, note) == 255 ? 255 : note;
}
// Host-only development entry, not a Monome control assignment.
extern "C" uint32_t mcl_monome_tonal(int32_t root, int32_t scale, int32_t octave) {
    if (root < 0 || root > 11 || scale < 0 || scale >= 24 || octave < -8 || octave > 8) return 0;
    monome_release();
    monome_root_offset += root - int(monome_root);
    monome_root = root; monome_scale = scale; monome_octave = octave;
    monome_quantize_pending = true;
    return 1;
}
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
            tr.clear_step(step); monome_harmony[track].steps[step].valid = false; monome_dirty(track);
        }
        // Release while the hold is still visible to native popup cleanup.
        monome_release();
        return 1;
    }
    if (monome_tonal_mode || monome_held || note_interface.notes_on || SeqPage::show_seq_menu ||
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
        if (tonal) {
            monome_harmony[track].steps[step].valid = false;
            monome_observe(track, uint8_t(step), tr);
        }
        monome_dirty(track);
    }
    if (tonal) {
        auto &h = monome_harmony_for(track, tr);
        if (h.follow_initialized) {
            uint8_t locks[SPS_PARAMS_PER_TRACK];
            memset(locks, 255, sizeof(locks));
            tr.get_step_locks(step, locks, false);
            h.follow_locks[step] = locks[param];
            h.follow_trigs |= bit;
        }
    }
    monome_focus = track; monome_model = MD.kit.models[track];
    monome_held |= bit;
    monome_pressed_at[step] = read_clock_ms();
    uint8_t params[SPS_PARAMS_PER_TRACK];
    memset(params, 255, sizeof(params));
    monome_begin_hold(uint8_t(step));
    tr.get_step_locks(step, params, true);
    tr.set_live_param_update(false);
    monome_editor = tr.begin_param_editor(params, sizeof(params));
    return 1;
}
// Called before ordinary kit/mixer CC handling; held-step edits must not
// mutate the underlying kit. Only the matching focused MD track is consumed.
// The incoming encoder value is in the machine's native parameter domain.
// Compare against exact playable scale pitches in that same domain, avoiding
// the upward bias and invalid sentinel of note_from_pitch_lock(raw).
static bool monome_snap_pitch(uint8_t track, SeqStepTrackRef &tr, uint8_t raw,
                              uint8_t &pitch, int16_t &degree) {
    auto &h = monome_harmony_for(track, tr);
    const auto *scale = scales[monome_scale_on ? monome_applied_scale : 0];
    if (!scale || !scale->size) return false;
    const int base = monome_base(h, monome_applied_root, monome_applied_octave);
    const int relative = -base;
    int first_oct = relative / 12;
    if (relative % 12 < 0) --first_oct;
    int best_distance = 128, best_note = 128;
    for (int oct = first_oct; oct <= first_oct + 11; ++oct) {
        for (int i = 0; i < scale->size; ++i) {
            const int d = oct * scale->size + i;
            const int note = monome_degree_note(d, scale, base);
            const uint8_t candidate = monome_exact_pitch(tr, note);
            if (candidate == 255) continue;
            const int delta = int(candidate) - int(raw);
            const int distance = delta < 0 ? -delta : delta;
            if (distance < best_distance || (distance == best_distance && note < best_note)) {
                best_distance = distance; best_note = note;
                pitch = candidate; degree = int16_t(d);
            }
        }
    }
    return best_distance < 128;
}
// Observe only stored trig/explicit pitch-lock changes in the focused native
// step editor. Base kit changes, playback and loaded sequences are not edits.
static void monome_follow_native_edits() {
    if (!monome_enabled || mcl.currentPage() != SEQ_STEP_PAGE ||
        SeqPage::recording || !SeqPage::active_device_is_md() ||
        seq_primary_track_index() != MD.currentTrack) {
        monome_follow_focus = 255;
        return;
    }
    const uint8_t track = MD.currentTrack;
    auto tr = seq_step_track_for(track);
    if (!tr.uses_note_pitch()) { monome_follow_focus = 255; return; }
    const auto param = tr.pitch_lock_param_id();
    if (param >= tr.lock_param_count() || param >= SPS_PARAMS_PER_TRACK) return;
    auto &h = monome_harmony_for(track, tr);
    const bool baseline = !h.follow_initialized || monome_follow_focus != track;
    monome_follow_focus = track;
    uint64_t trigs = 0;
    bool dirty = false;
    for (uint8_t step = 0; step < 64; ++step) {
        const uint64_t bit = uint64_t(1) << step;
        uint8_t raw = 255;
        if (step < tr.length() && tr.get_step(step, MASK_PATTERN)) {
            trigs |= bit;
            uint8_t locks[SPS_PARAMS_PER_TRACK];
            memset(locks, 255, sizeof(locks));
            tr.get_step_locks(step, locks, false);
            raw = locks[param];
            const bool edited = !(h.follow_trigs & bit) || raw != h.follow_locks[step];
            // Monome entry already uses the scale. Do not follow its own
            // held steps or rewrite previously observed degree identities.
            if (!baseline && edited && !monome_held && monome_scale_on) {
                uint8_t pitch = 255;
                int16_t degree = 0;
                const uint8_t source = raw <= 127 ? raw : tr.default_pitch_lock();
                if (source <= 127 && monome_snap_pitch(track, tr, source, pitch, degree)) {
                    // Materialize a pitch lock for a newly entered trig even
                    // if its base pitch already matches the scale.
                    if (raw != pitch && tr.set_track_locks(step, param, pitch)) {
                        raw = pitch;
                        dirty = true;
                    }
                    if (raw == pitch) {
                        h.steps[step] = {degree, pitch, true};
                        monome_follow_degree(h, degree);
                    }
                }
            }
        }
        h.follow_locks[step] = raw;
    }
    h.follow_trigs = trigs;
    h.follow_initialized = true;
    if (dirty) monome_dirty(track);
}
static bool monome_on_cc(uint8_t channel, uint8_t cc, uint8_t value) {
    if (!monome_held || !monome_seq_ready() || monome_selected_step() == 255) return false;
    uint8_t track = 255, param = 255;
    if (!seq_step_tracks_parse_kit_cc(channel, cc, &track, &param) ||
        track != monome_focus) return false;
    auto tr = seq_step_track_for(track);
    if (param >= tr.lock_param_count()) return false;
    const bool snap = monome_scale_on && tr.uses_note_pitch() && param == tr.pitch_lock_param_id();
    uint8_t pitch = value;
    int16_t degree = 0;
    // Match native step editing: a knob movement must not be interpreted
    // as a subsequent encoder-button release that removes the new lock.
    uint8_t key = 0;
    if (tr.key_for_param(param, &key)) key_interface.ignoreNextEvent(key);
    monome_delete_on_release = 0;
    if (snap && !monome_snap_pitch(track, tr, value, pitch, degree)) {
        // Consume an unrepresentable pitch edit rather than changing the kit.
        return true;
    }
    bool dirty = false;
    for (uint8_t step = 0; step < tr.length() && step < 64; ++step) {
        const uint64_t bit = uint64_t(1) << step;
        if (!(monome_held & bit)) continue;
        monome_delete_on_release &= ~bit;
        if (tr.set_track_locks(step, param, pitch)) {
            if (snap) monome_harmony[track].steps[step] = {degree, pitch, true};
            dirty = true;
        } else {
            char msg[] = "LOCK PARAMS FULL";
            MD.popup_text(msg, 0);
        }
    }
    if (dirty) {
        monome_dirty(track);
        if (snap) monome_sync_pitch(pitch);
    }
    return true;
}

// Follow MCL's actual MD step-record state, not the physical REC key edge.
static void monome_close_tonal();
extern "C" uint32_t mcl_monome_step_record(void) {
    const bool active = monome_ready() && mcl.currentPage() == SEQ_STEP_PAGE && !SeqPage::recording;
    if (!active) {
        monome_follow_focus = 255;
        monome_close_tonal();
    }
    return active;
}

extern "C" uint32_t mcl_monome_grid_state(void) {
    if (!monome_ready()) return 0xffffffffu;
    const auto page = mcl.currentPage();
    const uint8_t mode = page == GRID_SAVE_PAGE ? 2 : page == GRID_LOAD_PAGE ? 1 : 0;
    const uint8_t col = grid_page.cur_grid == 0 ? grid_page.getCol() : 255;
    return uint32_t(grid_page.getRow()) | (uint32_t(col) << 8) |
           (uint32_t(mode) << 16) | (uint32_t(monome_confirm_row) << 24);
}
// Empty-slot selection prepares a live track without entering record or saving the destination.
static void monome_notice(const char *message) {
    char text[32] = {};
    strncpy(text, message, sizeof(text)-1);
    MD.popup_text(text, false);
}
static bool monome_save_live(uint8_t track, uint8_t row) {
    uint8_t selected[NUM_SLOTS] = {};
    selected[track] = 1;
    return mcl_actions.save_tracks(row, selected, SAVE_SEQ);
}
static bool monome_new_clip(uint8_t track, uint8_t row) {
    if (mcl.currentPage() != GRID_PAGE || grid_page.cur_grid != 0 ||
        grid_page.show_slot_menu || grid_page.bank_popup ||
        !grid_task.load_queue.is_empty() || !seq_step_tracks_available()) return false;
    GridRowHeader h;
    if (!proj.read_grid_row_header(&h, row, 0)) return false;
    if (h.track_type[track] != EMPTY_TRACK_TYPE &&
        h.track_type[track] != MD_TRACK_TYPE &&
        h.track_type[track] != MDSPSX_TRACK_TYPE) return false;
    const auto previous = grid_page.active_slots[track];
    if (previous == SLOT_PENDING || previous == SLOT_OFFSET_LOAD ||
        mcl_actions.deferred_rows[track] < GRID_LENGTH) {
        monome_notice("CLIP QUEUED");
        return false;
    }
    auto tr = seq_step_track_for(track);
    uint64_t trigs = 0, locks = 0;
    tr.get_mask(&trigs, MASK_PATTERN);
    tr.get_mask(&locks, MASK_LOCKS_ON_STEP);
    if (trigs || locks) {
        // Preserve the currently associated clip. Unassociated work must
        // first be saved explicitly: never discard it on an empty-slot tap.
        if (previous >= GRID_LENGTH || previous == row) {
            monome_notice("SAVE TRACK FIRST");
            return false;
        }
        if (!monome_save_live(track, previous)) {
            monome_notice("SAVE FAILED");
            return false;
        }
    }
    uint8_t selected[NUM_SLOTS] = {};
    selected[track] = 1;
    mcl_actions.clear_tracks(selected);
    grid_page.playing_slots[track] = SLOT_DISABLED;
    grid_page.jump_to_row(row);
    param1.cur = param1.old = track;
    grid_page.cur_col = track < MAX_VISIBLE_COLS ? track : MAX_VISIBLE_COLS-1;
    MD.currentTrack = track;
    last_primary_track = track;
    MD.mixer()->select_track(DeviceContext::for_device(&MD, DeviceIdx::Primary), track);
    // REC and SAVE remain explicit native MD operations.
    return true;
}
extern "C" uint32_t mcl_monome_grid_press(int32_t row, uint32_t mask, int32_t mode) {
    if (!monome_ready() || row < 0 || row >= GRID_LENGTH || !mask ||
        (mask & 0xffff0000u)) return 0;
    const auto page = mcl.currentPage();
    if (mode == 2 && page == GRID_SAVE_PAGE)
        return monome_save_slot(row, mask, false);
    if (mode != 2 && page != GRID_SAVE_PAGE && page != SEQ_STEP_PAGE) {
        const uint16_t occupied = monome_row_mask(uint8_t(row), uint16_t(mask));
        if (occupied) return monome_queue_load(uint8_t(row), occupied);
        if (mode == 0 && (mask & (mask-1)) == 0) {
            uint8_t track = 0;
            while (!(mask & (1u << track))) ++track;
            return monome_new_clip(track, row);
        }
    }
    return 0;
}

extern "C" uint32_t mcl_monome_seq_page(void) { return SeqPage::page_select; }

static bool monome_save_slot(uint8_t row, uint16_t mask, bool confirmed) {
#if MCL_FEATURE_GRID_SAVE_QUEUE
  if (mcl.currentPage() != GRID_SAVE_PAGE || !proj.project_loaded ||
      !MD.connected || device_manager.primary_device() != &MD ||
      row >= GRID_LENGTH || !mask) return false;
  GridRowHeader header;
  if (!proj.read_grid_row_header(&header, row, 0)) return false;
  bool occupied = false;
  for (uint8_t i = 0; i < 16; ++i)
    if ((mask & (1u << i)) && header.track_type[i] != EMPTY_TRACK_TYPE)
      occupied = true;
  if (occupied && !confirmed) {
    monome_confirm_row = row;
    monome_confirm_mask = mask;
    char prompt[] = "OVERWRITE? YES";
    MD.popup_text(prompt, true);
    return true;
  }
  uint8_t selected[NUM_SLOTS] = {};
  for (uint8_t i = 0; i < 16; ++i) selected[i] = (mask >> i) & 1;
  if (!grid_task.save_queue.put(row, selected, SAVE_SEQ)) return false;
  grid_page.jump_to_row(row);
  mcl.setPage(GRID_PAGE);
  return true;
#else
  return false;
#endif
}
