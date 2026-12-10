// exports.cpp — wasm-side implementations of the mcl_* exports the host
// calls through WAMR. Wraps desktop_entry.cpp's mcl_desktop_* trampolines
// so the host doesn't need to know about the "desktop_" name (kept for
// source-shared compatibility with the static-link path).
//
// Input state (encoder/button) is normally pull-model: GUI_hardware.poll()
// asks the host via host_input_* so modal loops can receive events while
// wasm is already executing. mcl_input_set_* remains as a compatibility
// export for non-modal hosts.
//
// Single-threaded — see ABI.md.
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

// ABI version. Bump major when removing/renaming/changing signatures.
static constexpr uint16_t MCL_ABI_MAJOR = 1;
static constexpr uint16_t MCL_ABI_MINOR = 13;

static uint32_t s_timer1_remainder_us = 0;
static uint32_t s_timer2_remainder_us = 0;
#ifdef MCL_WASM_GUI_TRACE
static uint32_t s_gui_trace_frame = 0;
#endif
static constexpr uint32_t kMaxHostMidiPumpBytesPerPort = 4096;
static constexpr uint8_t kHostMidiParseChunkBytes = 64;
static constexpr uint8_t kMidiSysexStart = 0xF0;
static constexpr uint8_t kMidiSysexEnd = 0xF7;
static constexpr uint8_t kMaxSysexIngressTraceLines = 32;
static uint8_t s_sysex_ingress_trace_lines = 0;
static constexpr uint16_t kDebugMenuSnapshotMaxBytes = 255;
static char s_debug_menu_snapshot[kDebugMenuSnapshotMaxBytes + 1];
static uint16_t s_debug_menu_snapshot_len = 0;
static ResourceManager s_debug_saved_resources;
static Oled s_debug_saved_oled;
static MCLEncoder s_debug_menu_value_encoder(0, 17, ENCODER_RES_SYS);
static MCLEncoder s_debug_menu_entry_encoder(0, 17, ENCODER_RES_SYS);
static MenuPage<mcl_config_page_N> s_debug_mcl_config_page(
    &s_debug_menu_value_encoder, &s_debug_menu_entry_encoder);
static SystemMenuPage s_debug_system_page(&s_debug_menu_value_encoder,
                                          &s_debug_menu_entry_encoder);

#ifdef MCL_MACOS_TIMESTAMPED_MIDI
extern "C" int32_t host_midi_in_timestamp();
#endif
struct PendingHostMidiByte {
#ifdef MCL_MACOS_TIMESTAMPED_MIDI
    int32_t stamp = -1;
#endif
    bool valid = false;
    uint8_t value = 0;
};

static PendingHostMidiByte s_host_midi_pending[3];
#ifdef MCL_MACOS_TIMESTAMPED_MIDI
static void run_sequencer_tick_for_audio();
static uint32_t pump_sequencer_midi_output_for_audio();
static uint32_t recovered_interp_ticks = 0;
#endif

static MidiUartClass* uart_for_port(int32_t port) {
    switch (port) {
    case MCL_MIDI_UART:  return &MidiUart;
    case MCL_MIDI_UART2: return &MidiUart2;
    case MCL_MIDI_USB:   return (MidiUartClass*)&MidiUartUSB;
    default:             return nullptr;
    }
}

static int32_t port_for_uart(MidiUartClass* uart) {
    if (uart == &MidiUart) return MCL_MIDI_UART;
    if (uart == &MidiUart2) return MCL_MIDI_UART2;
    if (uart == (MidiUartClass*)&MidiUartUSB) return MCL_MIDI_USB;
    return -1;
}

static void debug_menu_copy_snapshot(const char* text) {
    s_debug_menu_snapshot_len = 0;
    s_debug_menu_snapshot[0] = '\0';
    if (!text)
        return;
    while (*text && s_debug_menu_snapshot_len < kDebugMenuSnapshotMaxBytes) {
        s_debug_menu_snapshot[s_debug_menu_snapshot_len++] = *text++;
    }
    s_debug_menu_snapshot[s_debug_menu_snapshot_len] = '\0';
}

static void debug_menu_snapshot_begin() {
    // Render with private menu/page instances. Saving the resource manager and
    // OLED by value keeps this diagnostic from disturbing the live page stack,
    // shared menu encoders, resource bindings, or framebuffer.
    s_debug_saved_resources = R;
    s_debug_saved_oled = oled_display;
    R.Clear();
    R.use_menu_options();
    R.use_menu_layouts();
}

static uint16_t debug_menu_snapshot_end() {
    debug_menu_copy_snapshot(oled_display.debugCaptureTextEnd());
    oled_display = s_debug_saved_oled;
    R = s_debug_saved_resources;
    return s_debug_menu_snapshot_len;
}

static uint16_t debug_menu_build_mcl_config_snapshot() {
    debug_menu_snapshot_begin();
    memset(s_debug_mcl_config_page.menu.disabled_entry_mask, 0,
           sizeof(s_debug_mcl_config_page.menu.disabled_entry_mask));
    s_debug_mcl_config_page.set_layout(R.menu_layouts->mclconfig_menu_layout);
    s_debug_mcl_config_page.select_item(0);
    oled_display.debugCaptureTextBegin();
    s_debug_mcl_config_page.display();
    return debug_menu_snapshot_end();
}

static uint16_t debug_menu_build_system_snapshot() {
    debug_menu_snapshot_begin();
    memset(s_debug_system_page.menu.disabled_entry_mask, 0,
           sizeof(s_debug_system_page.menu.disabled_entry_mask));
    s_debug_system_page.set_layout(R.menu_layouts->system_menu_layout);
    s_debug_system_page.prepare_menu_entries();
    s_debug_system_page.select_item(0);
    oled_display.debugCaptureTextBegin();
    s_debug_system_page.display();
    return debug_menu_snapshot_end();
}

static uint16_t debug_menu_build_system_no_devices_snapshot() {
    debug_menu_snapshot_begin();
    memset(s_debug_system_page.menu.disabled_entry_mask, 0,
           sizeof(s_debug_system_page.menu.disabled_entry_mask));
    s_debug_system_page.set_layout(R.menu_layouts->system_menu_layout);
    // These are the two optional driver-configuration rows. Model the
    // no-device menu locally instead of detaching live MIDI ports.
    s_debug_system_page.menu.enable_entry(2, false);
    s_debug_system_page.menu.enable_entry(3, false);
    // The old live-page path selected 5 and then SystemMenuPage::init()
    // clamped it back to the first enabled row.  This private page deliberately
    // skips init(), so apply the same clamped result explicitly.
    s_debug_system_page.select_item(0);
    oled_display.debugCaptureTextBegin();
    s_debug_system_page.display();
    return debug_menu_snapshot_end();
}

static uint32_t debug_menu_snapshot_chunk(uint16_t offset) {
    uint32_t out = 0;
    for (uint8_t i = 0; i < 4; ++i) {
        const uint16_t pos = offset + i;
        const uint8_t c = pos < s_debug_menu_snapshot_len
            ? (uint8_t)s_debug_menu_snapshot[pos]
            : 0;
        out |= ((uint32_t)c) << (8u * i);
    }
    return out;
}

// Preserve a popped byte across backpressure in both pump paths.
__attribute__((visibility("hidden")))
void mcl_wasm_pump_host_midi_input(uint32_t max_bytes_per_port) {
    for (int32_t port = MCL_MIDI_UART; port <= MCL_MIDI_USB; ++port) {
        PendingHostMidiByte& pending =
            s_host_midi_pending[port - MCL_MIDI_UART];
        uint32_t count = 0;
        while (count < max_bytes_per_port) {
            if (!pending.valid) {
                int32_t byte_val = host_midi_in_pop(port);
                if (byte_val < 0)
                    break;
                pending.value = (uint8_t)byte_val;
#ifdef MCL_MACOS_TIMESTAMPED_MIDI
                pending.stamp = host_midi_in_timestamp();
#endif
                pending.valid = true;
            }

            auto push = [&]() {
#ifdef MCL_MACOS_TIMESTAMPED_MIDI
                // An incoming clock replaces interp_budget. Complete the old
                // pulse's remaining subdivisions first, otherwise a late
                // service slice permanently loses musical ticks.
                const bool clock_pulse = pending.value == 0xF8 &&
                    uart_for_port(port) == MidiClock.uart_clock_recv;
                if (clock_pulse && MidiClock.state == MidiClockClass::STARTED &&
                    !MidiClock.inCallback) {
                    while (MidiClock.interp_budget > 0) {
                        MidiClock.increment192Counter();
                        MidiClock.interp_budget--;
                        recovered_interp_ticks++;
                        run_sequencer_tick_for_audio();
                    }
                }
                MidiClock.host_clock_stamp = pending.stamp;
#endif
                const int32_t accepted = mcl_midi_in_push(port, pending.value);
#ifdef MCL_MACOS_TIMESTAMPED_MIDI
                MidiClock.host_clock_stamp = -1;
                if (clock_pulse && accepted) pump_sequencer_midi_output_for_audio();
#endif
                return accepted;
            };
            if (!push()) {
                handleIncomingMidi();
                if (!push())
                    break;
            }
            pending.valid = false;
            ++count;
            if ((count % kHostMidiParseChunkBytes) == 0)
                handleIncomingMidi();
        }
    }
}

static void pump_host_midi_input_for_audio() {
    mcl_wasm_pump_host_midi_input(kMaxHostMidiPumpBytesPerPort);
}

static uint32_t drain_uart_output_for_audio(MidiUartClass* uart, int32_t port) {
    if (!uart || port < 0)
        return 0;

    static bool in_sysex[3] = {};
    bool& port_in_sysex = in_sysex[port - MCL_MIDI_UART];
    uint32_t total = 0;
    while (total < kMaxHostMidiPumpBytesPerPort) {
        uint8_t byte_val = 0;
        size_t n = uart->desktop_egress(&byte_val, 1);
        if (!n)
            break;
        host_midi_out_push(port, byte_val);
        ++total;
        if (byte_val == kMidiSysexStart) {
            port_in_sysex = true;
        } else if (byte_val == kMidiSysexEnd && port_in_sysex) {
            port_in_sysex = false;
            break;
        }
    }
    return total;
}

static uint32_t pump_host_midi_output_for_audio() {
    uint32_t total = 0;
    for (int32_t port = MCL_MIDI_UART; port <= MCL_MIDI_USB; ++port) {
        total += drain_uart_output_for_audio(uart_for_port(port), port);
    }
    return total;
}

static uint32_t mount_and_drain_seq_buffer_for_audio(MidiUartClass* output,
                                                     int32_t port,
                                                     MidiUartClass& seq_uart) {
    if (!output || port < 0 || !seq_uart.txRb || seq_uart.txRb->isEmpty())
        return 0;

    uint32_t total = 0;
    if (output->txRb_sidechannel && output->txRb_sidechannel != seq_uart.txRb) {
        total += drain_uart_output_for_audio(output, port);
        if (output->txRb_sidechannel && output->txRb_sidechannel != seq_uart.txRb)
            return total;
    }

    output->txRb_sidechannel = seq_uart.txRb;
    total += drain_uart_output_for_audio(output, port);
    return total;
}

static uint32_t pump_sequencer_midi_output_for_audio() {
    uint32_t total = 0;

    MidiUartClass* primary = mcl_seq.primary_output;
    int32_t primary_port = port_for_uart(primary);
    total += mount_and_drain_seq_buffer_for_audio(primary, primary_port, seq_tx1);
    total += mount_and_drain_seq_buffer_for_audio(primary, primary_port, seq_tx2);

    MidiUartClass* secondary = mcl_seq.secondary_output;
    int32_t secondary_port = port_for_uart(secondary);
    if (secondary != primary || secondary_port != primary_port) {
        total += mount_and_drain_seq_buffer_for_audio(secondary, secondary_port, seq_tx3);
        total += mount_and_drain_seq_buffer_for_audio(secondary, secondary_port, seq_tx4);
    }

    return total;
}

static void run_sequencer_tick_for_audio() {
    MidiClock.inCallback = true;
    uint8_t midi_lock_tmp = MidiUartParent::handle_midi_lock;
    MidiUartParent::handle_midi_lock = 1;
    mcl_seq.seq();
    MidiUartParent::handle_midi_lock = midi_lock_tmp;
    MidiClock.inCallback = false;

    // Hardware UART drains the sequencer side-channel buffers concurrently.
    // Wasm has no UART ISR, so flush after each sequencer tick before the
    // next tick can rotate or clear those ping-pong buffers.
    pump_host_midi_output_for_audio();
    pump_sequencer_midi_output_for_audio();
}

static void trace_sysex_ingress_state(const char* phase,
                                      int32_t port,
                                      MidiUartClass* uart) {
#ifdef DEBUGMODE
    if (s_sysex_ingress_trace_lines >= kMaxSysexIngressTraceLines || uart == nullptr ||
        uart->midi == nullptr || uart->midi->midiSysex == nullptr) {
        return;
    }

    MidiSysexClass* sysex = uart->midi->midiSysex;
    const uint8_t rd = sysex->msg_rd;
    const uint8_t wr = sysex->msg_wr;
    const uint8_t state = sysex->ledger[rd].state;
    const uint16_t len = sysex->ledger[rd].recordLen;
    const uint8_t avail = sysex->avail() ? 1 : 0;
    uint8_t head[8] = {};
    if (len > 0) {
        SysexView view(sysex, rd);
        const uint8_t n = (len < sizeof(head)) ? (uint8_t)len : (uint8_t)sizeof(head);
        for (uint8_t i = 0; i < n; ++i)
            head[i] = view.getByte(i);
    }

    const uint8_t cb0_received =
        (MDSysexListener.onMessageCallbacks.size > 0 &&
         MDSysexListener.onMessageCallbacks.callbacks[0].obj != nullptr &&
         MDSysexListener.onMessageCallbacks.callbacks[0].obj->received) ? 1 : 0;
    const uintptr_t cb0_ptr =
        (MDSysexListener.onMessageCallbacks.size > 0)
            ? (uintptr_t)MDSysexListener.onMessageCallbacks.callbacks[0].obj
            : 0;

    char line[320];
    snprintf(line, sizeof(line),
             "[mcl-wasm-sysex] %s port=%ld live=%u rd=%u wr=%u avail=%u "
             "state=%u len=%u head=%02x %02x %02x %02x %02x %02x %02x %02x "
             "md_msg=%u md_rd=%u cb=%u cb0=%lx cb0_recv=%u scb=%u md_conn=%u\n",
             phase,
             (long)port,
             (unsigned)uart->live_state,
             (unsigned)rd,
             (unsigned)wr,
             (unsigned)avail,
             (unsigned)state,
             (unsigned)len,
             head[0], head[1], head[2], head[3],
             head[4], head[5], head[6], head[7],
             (unsigned)MDSysexListener.msgType,
             (unsigned)MDSysexListener.msg_rd,
             (unsigned)MDSysexListener.onMessageCallbacks.size,
             (unsigned long)cb0_ptr,
             (unsigned)cb0_received,
             (unsigned)MDSysexListener.onStatusResponseCallbacks.size,
             (unsigned)(MD.connected ? 1 : 0));
    host_log(line);
    ++s_sysex_ingress_trace_lines;
#else
    (void)phase;
    (void)port;
    (void)uart;
#endif
}

#ifdef MCL_WASM_GUI_TRACE
static void trace_gui_stage(uint32_t frame, const char* phase) {
    char line[96];
    snprintf(line, sizeof(line), "[mcl-gui-trace] frame=%lu %s\n",
             (unsigned long)frame, phase);
    host_log(line);
}
#endif

// ---- Lifecycle -----------------------------------------------------------

extern "C" void mcl_setup(void) {
    s_timer1_remainder_us = 0;
    s_timer2_remainder_us = 0;
#ifdef MCL_MACOS_TIMESTAMPED_MIDI
    recovered_interp_ticks = 0;
#endif
    mcl_desktop_setup();
}

// Audio-thread entry. Catches up MCL's timer-ISR equivalents for the
// elapsed period, then dispatches the softirq-equivalent work
// (sequencer step firing + incoming MIDI handling). Replicates the
// rp2040/irqs.cpp:timer1_handler + timer2_handler + softirq1 + softirq2
// behaviour without an actual ISR.
extern "C" void mcl_tick_audio(uint32_t elapsed_us) {
#ifdef MCL_WASM_DISABLE_SOFTWARE_IRQ
    (void)elapsed_us;
    return;
#else
    if (!mcl_desktop_is_setup_done()) return;
    if (elapsed_us == 0) return;

    // timer2 work (5 kHz on hardware → one tick per 200 µs).
    constexpr uint32_t kTimer2PeriodUs = 200;
    uint64_t fast_total_us = (uint64_t)elapsed_us + s_timer2_remainder_us;
    uint32_t fast_ticks = (uint32_t)(fast_total_us / kTimer2PeriodUs);
    s_timer2_remainder_us = (uint32_t)(fast_total_us % kTimer2PeriodUs);
    while (fast_ticks--) {
        g_clock_fast++;

        // handleInternalTimerTick is PLATFORM_TBD-only on hardware (master
        // clock generation). Skipped here — desktop/wasm follow external
        // clock or run unsynchronised.

        MidiClock.div192th_countdown++;
        if (MidiClock.state == MidiClockClass::STARTED &&
            MidiClock.div192_time > 0 &&
            MidiClock.div192th_countdown >= MidiClock.div192_time &&
            MidiClock.interp_budget > 0) {
            MidiClock.increment192Counter();
            MidiClock.div192th_countdown = 0;
            MidiClock.interp_budget--;
            run_sequencer_tick_for_audio();
        }
    }

    // timer1 work (1 kHz on hardware → one tick per 1000 µs).
    constexpr uint32_t kTimer1PeriodUs = 1000;
    uint64_t ms_total_us = (uint64_t)elapsed_us + s_timer1_remainder_us;
    uint32_t ms_ticks = (uint32_t)(ms_total_us / kTimer1PeriodUs);
    s_timer1_remainder_us = (uint32_t)(ms_total_us % kTimer1PeriodUs);
    while (ms_ticks--) {
        g_clock_ms++;
        g_clock_ticks++;
        if (g_clock_ticks == 60000) {
            g_clock_ticks = 0;
            g_clock_minutes++;
        }
        MidiUart.tickActiveSense();
        MidiUart2.tickActiveSense();
        MidiUartUSB.tickActiveSense();
    }

    // softirq2 — consume host MIDI after advancing the logical timer clocks.
    // MCL derives external tempo from read_clock()/g_clock_fast when 0xF8 is
    // handled, so draining MIDI before this catch-up timestamps clock pulses
    // against stale time and makes the displayed BPM jump high.
    pump_host_midi_input_for_audio();
    handleIncomingMidi();
    pump_host_midi_output_for_audio();
#endif
}

// GUI-rate entry. The first GUI tick enters the Arduino setup() body; later
// ticks run loop(). MCL::loop() itself polls input on wasm so nested modal
// loops receive button/encoder events too.
extern "C" void mcl_tick_gui(void) {
#ifdef MCL_WASM_GUI_TRACE
    const uint32_t gui_frame = s_gui_trace_frame++;
    const bool trace_gui_tick = (gui_frame < 180u) || ((gui_frame % 60u) == 0u);
#endif
    if (!mcl_desktop_is_setup_done()) {
#ifdef MCL_WASM_GUI_TRACE
        if (trace_gui_tick) trace_gui_stage(gui_frame, "setup before desktop");
#endif
        mcl_desktop_tick();
#ifdef MCL_WASM_GUI_TRACE
        if (trace_gui_tick) trace_gui_stage(gui_frame, "setup after desktop");
#endif
#ifdef DEBUGMODE
#ifdef MCL_WASM_GUI_TRACE
        if (trace_gui_tick) trace_gui_stage(gui_frame, "setup before debug-flush");
#endif
        mcl_debug::flush();
#ifdef MCL_WASM_GUI_TRACE
        if (trace_gui_tick) trace_gui_stage(gui_frame, "setup after debug-flush");
#endif
#endif
        return;
    }
#ifdef MCL_WASM_GUI_TRACE
    if (trace_gui_tick) trace_gui_stage(gui_frame, "loop before desktop");
#endif
    mcl_desktop_tick();
#ifdef MCL_WASM_GUI_TRACE
    if (trace_gui_tick) trace_gui_stage(gui_frame, "loop after desktop");
#endif
#ifdef DEBUGMODE
#ifdef MCL_WASM_GUI_TRACE
    if (trace_gui_tick) trace_gui_stage(gui_frame, "loop before debug-flush");
#endif
    mcl_debug::flush();
#ifdef MCL_WASM_GUI_TRACE
    if (trace_gui_tick) trace_gui_stage(gui_frame, "loop after debug-flush");
#endif
#endif
}

#ifdef MCL_MACOS_TIMESTAMPED_MIDI
extern "C" __attribute__((used,visibility("default"))) uint32_t mcl_debug_recovered_ticks(void) {
    return recovered_interp_ticks;
}
#endif

// ---- Framebuffer ---------------------------------------------------------
//
// The Oled placeholder in oled.h holds an internal 128×64×1bpp buffer.
// On wasm we expose its offset; the host's wasm_runtime_addr_app_to_native()
// turns that into a real pointer it can read pixels from.

extern "C" uint32_t mcl_framebuffer_offset(void) {
    return (uint32_t)(uintptr_t)oled_display.getBuffer();
}
extern "C" uint32_t mcl_framebuffer_stride(void) { return OLED_WIDTH / 8; }
extern "C" uint32_t mcl_framebuffer_width (void) { return OLED_WIDTH;     }
extern "C" uint32_t mcl_framebuffer_height(void) { return OLED_HEIGHT;    }

// ---- Panel LEDs ----------------------------------------------------------
//
// Like the OLED framebuffer, desktop/WASM LED hardware retains a stable BSS
// buffer. The host snapshots the 0xRRGGBB values after each GUI tick so its
// message thread never reads mutable wasm memory directly.

extern "C" uint32_t mcl_panel_leds_offset(void) {
    return (uint32_t)(uintptr_t)GUI_hardware.led.panelLedColors();
}
extern "C" uint32_t mcl_panel_led_count(void) {
    return LEDHardware::PANEL_LED_COUNT;
}

// Packed active-page encoder values, one byte per physical encoder. 0xff
// means the active page has no encoder in that slot. Values deliberately use
// the same 0..127 domain passed to MCLGUI::draw_encoder().
extern "C" uint32_t mcl_panel_encoder_values(void) {
    LightPage* page = GUI.encoderPage();
    uint32_t packed = 0;
    for (uint8_t i = 0; i < GUI_NUM_ENCODERS; ++i) {
        uint32_t value = 0xffu;
        if (page && page->encoders[i]) {
            int current = page->encoders[i]->cur;
            current = current < 0 ? 0 : (current > 127 ? 127 : current);
            value = (uint32_t)current;
        }
        packed |= value << (i * 8u);
    }
    return packed;
}

// Dedicated performance controls for desktop control surfaces.
extern "C" uint32_t mcl_perf_values(void) {
    uint32_t packed = 0;
    for (uint8_t i=0;i<4;i++) {
        auto* e=perf_page.perf_encoders[i];
        int v=e?e->cur:255;
        packed |= (uint32_t)(v<0?0:v>127?(e?127:255):v) << (8*i);
    }
    return packed;
}
extern "C" uint32_t mcl_perf_name_offset(int32_t idx) {
    if(idx<0 || idx>=4 || !perf_page.perf_encoders[idx]) return 0;
    return (uint32_t)(uintptr_t)perf_page.perf_encoders[idx]->name;
}
extern "C" void mcl_perf_delta(int32_t idx,int32_t delta) {
    if(idx<0 || idx>=4 || !perf_page.perf_encoders[idx]) return;
    auto* e=perf_page.perf_encoders[idx];
    if(delta>127)delta=127;
    if(delta<-127)delta=-127;
    int v=e->cur+delta;
    v=v<0?0:v>127?127:v;
    if(v==e->cur)return;
    e->cur=v;
    e->old=v;
    perf_page.send_perf_encoder(idx);
    if(mcl.currentPage()==PERF_PAGE_0)perf_page.config_encoders();
}
extern "C" void mcl_perf_open(void) {
    if(mcl.currentPage()!=PERF_PAGE_0)mcl.setPage(PERF_PAGE_0);
}

// Independent mixer bank; never initialize or switch the active GUI page.
extern "C" uint32_t mcl_surface_mixer_track(int32_t track) {
    MixerTarget target;
    target.bind(DeviceIdx::Primary);
    if(target.is_null() && MD.connected)target.bind(&MD,DeviceIdx::Primary);
    if(track<0 || track>=target.track_count())return 0xffff;
    MidiDeviceMixerParam info;
    auto* seq=target.seq_track(track);
    uint32_t value=target.param(track,target.default_param(),&info)?target.param_value_7bit(info):255;
    return value | ((uint32_t)(seq ? (seq->mute_state != SEQ_MUTE_OFF ? 1 : 0) : 255)<<8);
}
extern "C" void mcl_surface_mixer_delta(int32_t track,int32_t delta) {
    MixerTarget target;
    target.bind(DeviceIdx::Primary);
    if(target.is_null() && MD.connected)target.bind(&MD,DeviceIdx::Primary);
    if(track<0 || track>=target.track_count() || delta < -127 || delta > 127)return;
    MidiDeviceMixerParam info;
    auto param=target.default_param();
    if(target.param(track,param,&info)) {
        target.set_param(track,param,target.clamp_param_value(info,info.value+delta),true);
        mixer_page.redraw_mask |= (uint16_t)(1u<<track);
    }
}
extern "C" void mcl_surface_mixer_mute(int32_t track) {
    MixerTarget target;
    target.bind(DeviceIdx::Primary);
    if(target.is_null() && MD.connected)target.bind(&MD,DeviceIdx::Primary);
    if(track<0 || track>=target.track_count())return;
    auto* seq=target.seq_track(track);
    if(!seq)return;
    bool mute=seq->mute_state==SEQ_MUTE_OFF;
    if(target.set_seq_mute_state(track,mute))target.mute_track(track,mute);
    mixer_page.redraw_mutes=true;
}

// Dedicated offscreen OLED objects use exactly the same rasterizer as MCL.
static Oled surface_oled;
static Oled surface_labels;
static ResourceManager surface_saved_resources;
static Oled surface_saved_display;
extern "C" void mcl_surface_fx_delta(int32_t idx,int32_t delta) {
    if(idx<0 || idx>=16 || delta < -127 || delta > 127)return;
    (idx<8 ? fx_page_b : fx_page_a).surface_delta(idx%8,delta);
}
extern "C" uint32_t mcl_surface_render(int32_t mode,int32_t bank) {
    if(mode<0 || mode>3 || bank<0 || bank>(mode>=2?1:3))return 0;
    auto& d=surface_oled;
    d.clearDisplay();d.setFont();d.setTextSize(1);d.setTextWrap(false);d.setTextColor(WHITE);
    if(mode==1)mixer_page.draw_surface(d,bank);
    else {
        surface_saved_resources=R;
        R.Clear();
        R.use_icons_knob();
        if(mode==0)mixer_page.draw_surface_perf(d);
        else {
            R.use_icons_page();
            R.use_machine_param_names();
            surface_saved_display=oled_display;
            oled_display=d;
            (mode==2?fx_page_b:fx_page_a).draw_surface(bank);
            d=oled_display;
            oled_display=surface_saved_display;
        }
        R=surface_saved_resources;
    }
    d.setFont();d.setTextColor(WHITE);
    d.setCursor(3,48);d.print("PERF");
    d.setCursor(34,48);d.print("MIX");
    d.setCursor(65,48);d.print("REVRB");
    d.setCursor(97,48);d.print("DELAY");
    d.drawFastHLine(mode*32,57,30,WHITE);
    return (uint32_t)(uintptr_t)d.getBuffer();
}
extern "C" uint32_t mcl_surface_right_labels(void) {
    auto& d=surface_labels;
    d.clearDisplay();d.setFont();d.setTextSize(1);d.setTextWrap(false);d.setTextColor(WHITE);
    d.setCursor(4,1);d.print("SAVE");
    d.setCursor(36,1);d.print("PAGE");
    d.setCursor(68,1);d.print("MENU");
    d.setCursor(100,1);d.print("LOAD");
    d.setCursor(10,11);d.print("NO");
    d.setCursor(65,11);d.print("SHIFT");
    d.setCursor(103,11);d.print("YES");
    return (uint32_t)(uintptr_t)d.getBuffer();
}

// ---- MIDI bridge ---------------------------------------------------------

extern "C" int32_t mcl_midi_in_push(int32_t port, uint8_t byte_val) {
    auto* u = uart_for_port(port);
    if (!u) return 0;
    return u->desktop_ingress(&byte_val, 1) == 1 ? 1 : 0;
}

extern "C" int32_t mcl_midi_out_pop(int32_t port) {
    auto* u = uart_for_port(port);
    if (!u) return -1;
    uint8_t b;
    size_t n = u->desktop_egress(&b, 1);
    return n ? (int32_t)b : -1;
}

extern "C" void mcl_set_transport_position(uint32_t tick96) {
    MidiClock.set_transport_position(tick96);
    mcl_seq.set_transport_position(tick96);
}

// ---- Input -------------------------------------------------------------
//
// Compatibility push-model exports. The SPS host uses the host_input_*
// imports instead; these remain useful for small harnesses that only call
// mcl_tick_gui() after setting input.

extern "C" void mcl_input_set_button_mask(uint32_t mask) {
    mcl_desktop_button_mask = (uint64_t)mask;
}

extern "C" void mcl_input_set_button_mask64(uint32_t mask_lo, uint32_t mask_hi) {
    mcl_desktop_button_mask = ((uint64_t)mask_hi << 32) | (uint64_t)mask_lo;
}

extern "C" void mcl_input_add_encoder_delta(int32_t idx, int8_t delta) {
    if (idx < 0 || idx >= GUI_NUM_ENCODERS) return;
    int new_val = (int)Encoders.encoders[idx].normal + (int)delta;
    if (new_val > 127)  new_val = 127;
    if (new_val < -128) new_val = -128;
    Encoders.encoders[idx].normal = (int8_t)new_val;
}

extern "C" void mcl_input_set_encoder_button(int32_t idx, uint8_t pressed) {
    if (idx < 0 || idx >= GUI_NUM_ENCODERS) return;
    Encoders.encoders[idx].button = pressed ? 1 : 0;
}

extern "C" void mcl_input_set_key_state(int32_t key, uint8_t pressed) {
    if (key < 0 || key >= 64) return;
    key_interface.key_event((uint8_t)key, pressed == 0);
}

// ---- Version stamp -------------------------------------------------------

extern "C" uint32_t mcl_abi_version(void) {
    return ((uint32_t)MCL_ABI_MAJOR << 16) | MCL_ABI_MINOR;
}

extern "C" uint32_t mcl_debug_tempo_x100(void) {
    float bpm = MidiClock.get_tempo();
    if (bpm < 0.0f || bpm > 2000.0f)
        return 0;
    return (uint32_t)(bpm * 100.0f + 0.5f);
}

extern "C" uint32_t mcl_debug_state(void) {
    if (!mcl_desktop_is_setup_done())
        return 0;

    PageIndex page = mcl.currentPage();
    uint32_t state = (uint32_t)((page < NUM_PAGES) ? page : NULL_PAGE);
    state |= ((uint32_t)(grid_page.getRow() & 0xffu)) << 8;
    if (grid_page.cur_grid) state |= (1u << 16);
    if (grid_page.show_slot_menu) state |= (1u << 17);
    if (key_interface.state) state |= (1u << 18);
    if (note_interface.note_proceed) state |= (1u << 19);
    if (MD.connected) state |= (1u << 20);

    MidiDevice *primary = device_manager.primary_device();
    MidiDevice *secondary = device_manager.secondary_device();
    if (primary != nullptr && primary->connected) state |= (1u << 21);
    if (secondary != nullptr && secondary->connected) state |= (1u << 22);
    state |= (1u << 23);
    if (note_interface.notes_on) state |= (1u << 24);
    if (note_interface.notes_off) state |= (1u << 25);
    if (GridIOPage::track_select) state |= (1u << 26);
    if (GridIOPage::show_offset) state |= (1u << 27);
    if (GridIOPage::show_track_type) state |= (1u << 28);
#ifdef PLATFORM_TBD
    // Bit 29: Load/Save armed on the Grid page (was the TBD Load/Save overlay).
    if (grid_page.io_armed()) state |= (1u << 29);
    if (device_manager.is_ui_active()) state |= (1u << 30);
    if (device_manager.is_ui_collapsed()) state |= (1u << 31);
#endif
    return state;
}

extern "C" uint32_t mcl_debug_value(int32_t id) {
    if (!mcl_desktop_is_setup_done())
        return 0;

    switch (id) {
    case 1:
        return GridIOPage::track_select;
    case 2:
        return note_interface.notes_on;
    case 3:
        return note_interface.notes_off;
    case 4:
        return mcl_debug_state();
    case 5:
        return mcl_cfg.track_type_select;
    case 300:
        return MidiClock.div16th_counter;
    case 301:
        return MidiClock.div96th_counter;
    case 302:
        return MidiClock.div192th_counter;
    case 303:
        return (uint32_t)MidiClock.state |
               ((uint32_t)MidiClock.mod6_counter << 8) |
               ((uint32_t)MidiClock.mod12_counter << 16) |
               ((uint32_t)MidiClock.clock_interpolation << 24);
    case 200:
        return debug_menu_build_mcl_config_snapshot();
    case 265:
        return debug_menu_build_system_snapshot();
    case 266:
        return debug_menu_build_system_no_devices_snapshot();
    default:
        if (id >= 201 && id <= 264) {
            if (s_debug_menu_snapshot_len == 0)
                debug_menu_build_mcl_config_snapshot();
            return debug_menu_snapshot_chunk((uint16_t)(id - 201) * 4u);
        }
        return 0;
    }
}

// Monome MVP: host calls only between firmware entries, never from host_yield.
// Grid X is exposed only when the primary device is a connected Machinedrum.
static bool monome_ready() {
    return mcl_desktop_is_setup_done() && proj.project_loaded &&
           MD.connected && device_manager.primary_device() == &MD;
}
static uint16_t monome_row_mask(uint8_t row) {
    GridRowHeader h;
    if (!proj.read_grid_row_header(&h, row, 0) || !h.active) return 0;
    uint16_t mask = 0;
    for (uint8_t c = 0; c < 16; ++c) {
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
extern "C" uint32_t mcl_monome_action(int32_t row, uint32_t mask, int32_t save) {
    if (!monome_ready() || row < 0 || row >= GRID_LENGTH || !mask ||
        (mask & 0xffff0000u) || (save != 0 && save != 1)) return 0;
    if (!save) mask &= monome_row_mask(uint8_t(row));
    if (!mask) return 0;
    uint8_t selected[NUM_SLOTS] = {};
    for (uint8_t c = 0; c < 16; ++c) selected[c] = (mask >> c) & 1;
    if (!save) return grid_task.load_queue.put(mcl_cfg.load_mode, uint8_t(row), selected);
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
};
static MonomeHarmonyTrack monome_harmony[16] = {};
static void monome_reset_harmony() { memset(monome_harmony, 0, sizeof(monome_harmony)); }
// Native sequence loads (including same-slot reloads) discard the old identity.
void mcl_monome_sequence_loaded(SeqTrack *track) {
    for (uint8_t i = 0; i < 16; ++i) {
        if (track == static_cast<SeqTrack *>(&mcl_seq.md_tracks[i])
#if !defined(__AVR__)
            || track == static_cast<SeqTrack *>(&mcl_seq.spsx_tracks[i])
#endif
        ) monome_harmony[i].valid = false;
    }
}
static bool monome_enabled = false, monome_tonal_mode = false;
static uint64_t monome_consumed_keys = 0;
static bool monome_quantize_pending = false;

static const char *const monome_scale_names[] = {"CHROMATIC","MAJOR","DORIAN","PHRYGIAN","LYDIAN","MIXOLYDIAN","MINOR","LOCRIAN","HARM MIN","MELOD MIN","MAJ PENT","MIN PENT","SUS PENT","IN SEN","BLUES","MAJ BEBOP","DOM BEBOP","MIN BEBOP","MAJ TRIAD","MIN TRIAD","MAJ7","DOM7","MIN7","MAJ9"};
extern "C" uint32_t mcl_monome_enable(uint32_t enabled) {
    monome_enabled = enabled != 0;
    monome_quantize_pending = false;
    monome_reset_harmony();
    monome_tonal_mode = false;
    monome_consumed_keys = 0;
    return 1;
}
static void monome_tonal_popup(const char *label, const char *value) {
    char message[32];
    snprintf(message, sizeof(message), "%s: %s", label, value);
    MD.popup_text(message, 1);
}
static bool monome_scroll_pitch(int direction);
uint8_t mcl_monome_held_step() {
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
bool mcl_monome_tonal_key(uint8_t key, bool release) {
    if (!monome_enabled || key >= 64) return false;
    const uint64_t bit = uint64_t(1) << key;
    if (release && (monome_consumed_keys & bit)) {
        monome_consumed_keys &= ~bit;
        return true;
    }
    const bool eligible = monome_ready() && mcl.currentPage() == SEQ_STEP_PAGE &&
        !SeqPage::recording && SeqPage::active_device_is_md();
    if (!eligible && !monome_tonal_mode) return false;
    if (release) return false;
    if (monome_consumed_keys & bit) return true;
    if (monome_held) return false; // Native held-step controls take precedence.
    if (monome_tonal_mode && key == MDX_KEY_NO) {
        monome_tonal_mode = false;
        monome_consumed_keys |= bit;
        MD.popup_text(uint8_t(255), 2);
        return true;
    }
    if (!eligible) return false;
    if (!monome_tonal_mode && key == MDX_KEY_SCALE && key_interface.is_key_down(MDX_KEY_YES) &&
        !key_interface.is_key_down(MDX_KEY_FUNC) &&
        !key_interface.is_key_down(MDX_KEY_PATSONG) &&
        !note_interface.notes_on && !monome_held) {
        if (monome_consumed_keys & bit) return true;
        monome_consumed_keys |= bit | (uint64_t(1) << MDX_KEY_YES);
        monome_tonal_mode = true;
        monome_tonal_popup("SCALE", monome_scale_names[monome_scale]);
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
            !SeqPage::microtiming_overlay_active() &&
            monome_scroll_pitch(key == MDX_KEY_UP ? 1 : -1)) {
            monome_consumed_keys |= bit | (uint64_t(1) << MDX_KEY_YES);
            return true;
        }
        return false;
    }
    if (key_interface.is_key_down(MDX_KEY_FUNC) || key_interface.is_key_down(MDX_KEY_PATSONG))
        return false;
    if (monome_held || note_interface.notes_on) return false;
    static const char *const roots[] = {"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};
    char value[8];
    switch (key) {
    case MDX_KEY_LEFT: --monome_root_offset; monome_root = (monome_root + 11) % 12; monome_quantize_pending = true; monome_tonal_popup("KEY", roots[monome_root]); break;
    case MDX_KEY_RIGHT: ++monome_root_offset; monome_root = (monome_root + 1) % 12; monome_quantize_pending = true; monome_tonal_popup("KEY", roots[monome_root]); break;
    case MDX_KEY_UP: if (monome_octave < 8) { ++monome_octave; monome_quantize_pending = true; } snprintf(value,sizeof(value),"%+d",monome_octave); monome_tonal_popup("OCT",value); break;
    case MDX_KEY_DOWN: if (monome_octave > -8) { --monome_octave; monome_quantize_pending = true; } snprintf(value,sizeof(value),"%+d",monome_octave); monome_tonal_popup("OCT",value); break;
    case MDX_KEY_SCALE: monome_scale = (monome_scale + 1) % 24; monome_quantize_pending = true; monome_tonal_popup("SCALE",monome_scale_names[monome_scale]); break;
    default: return false;
    }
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
void mcl_monome_step_edited() {
    const auto step = mcl_monome_held_step();
    if (step == 255) return;
    monome_delete_on_release = 0;
    monome_dirty(monome_focus);
}
static void monome_release() {
    const bool was_held = monome_held != 0;
    if (was_held && mcl.currentPage() == SEQ_STEP_PAGE && SeqPage::active_device_is_md() &&
        MD.connected) seq_step_page.monome_end_hold();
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
    const scale_t *scale = scales[monome_applied_scale];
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
    const auto *scale = scales[monome_applied_scale];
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
    const auto *scale = scales[monome_applied_scale];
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
    if (!monome_quantize_pending) return 0;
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
        for (uint8_t step = 0; step < 64; ++step) {
            if (step >= tr.length()) { h.steps[step].valid = false; continue; }
            auto &entry = monome_observe(track, step, tr);
            if (!entry.valid) continue;
            const auto pitch = monome_exact_pitch(tr, monome_degree_note(entry.degree, scale, base));
            if (pitch == 255) { ++missed; continue; }
            if (pitch == entry.pitch) continue;
            if (!tr.set_track_locks(step, param, pitch)) { ++missed; continue; }
            entry.pitch = pitch;
            dirty = true; ++changed;
        }
        if (dirty) monome_dirty(track);
    }
    monome_applied_root = monome_root_offset;
    monome_applied_scale = monome_scale;
    monome_applied_octave = monome_octave;
    if (missed) {
        char msg[32];
        snprintf(msg, sizeof(msg), "TONAL: %u SKIPPED", unsigned(missed));
        MD.popup_text(msg, monome_tonal_mode ? 1 : 0);
    }
    return changed;
}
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
    const scale_t *scale = scales[monome_scale];
    if (!scale || !scale->size) return 255;
    const auto &h = monome_harmony_for(MD.currentTrack, tr);
    const int note = monome_degree_note(degree + h.view_degree, scale,
        monome_base(h, monome_root_offset, monome_octave));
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
        if (tonal) {
            monome_harmony[track].steps[step].valid = false;
            monome_observe(track, uint8_t(step), tr);
        }
        monome_dirty(track);
    }
    monome_focus = track; monome_model = MD.kit.models[track];
    monome_held |= bit;
    monome_pressed_at[step] = read_clock_ms();
    uint8_t params[SPS_PARAMS_PER_TRACK];
    memset(params, 255, sizeof(params));
    seq_step_page.monome_begin_hold(uint8_t(step));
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
    const auto *scale = scales[monome_applied_scale];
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
bool mcl_monome_capture_cc(uint8_t channel, uint8_t cc, uint8_t value) {
    if (!monome_held || !monome_seq_ready() || mcl_monome_held_step() == 255) return false;
    uint8_t track = 255, param = 255;
    if (!seq_step_tracks_parse_kit_cc(channel, cc, &track, &param) ||
        track != monome_focus) return false;
    auto tr = seq_step_track_for(track);
    if (param >= tr.lock_param_count()) return false;
    const bool snap = tr.uses_note_pitch() && param == tr.pitch_lock_param_id();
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
        if (snap) seq_step_page.monome_sync_pitch(pitch);
    }
    return true;
}

// Follow MCL's actual MD step-record state, not the physical REC key edge.
extern "C" uint32_t mcl_monome_step_record(void) {
    const bool active = monome_ready() && mcl.currentPage() == SEQ_STEP_PAGE && !SeqPage::recording;
    return active;
}

// Called once after the hosted GUI loop has stopped, while MIDI is still open.
extern "C" void mcl_desktop_shutdown_devices(void) {
    if (!mcl_desktop_is_setup_done()) return;
    monome_release();
    if (!MD.connected) return;
    if (MD.encoder_interface) MD.deactivate_encoder_interface();
    MD.set_rec_mode(0);
    MD.deactivate_key_interface();
    MD.set_key_repeat(0);
    MD.deactivate_enhanced_gui();
    MD.deactivate_enhanced_midi();
}

extern "C" uint32_t mcl_monome_grid_state(void) {
    if (!monome_ready()) return 0xffffffffu;
    const auto page = mcl.currentPage();
    const uint8_t mode = page == GRID_SAVE_PAGE ? 2 : page == GRID_LOAD_PAGE ? 1 : 0;
    const uint8_t col = grid_page.cur_grid == 0 ? grid_page.getCol() : 255;
    return uint32_t(grid_page.getRow()) | (uint32_t(col) << 8) |
           (uint32_t(mode) << 16) | (uint32_t(grid_save_page.monome_confirm_row) << 24);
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
        return grid_save_page.monome_save_slot(row, mask);
    if (mode != 2 && page != GRID_SAVE_PAGE && page != SEQ_STEP_PAGE) {
        if (monome_row_mask(uint8_t(row)) & mask) return mcl_monome_action(row, mask, 0);
        if (mode == 0 && (mask & (mask-1)) == 0) {
            uint8_t track = 0;
            while (!(mask & (1u << track))) ++track;
            return monome_new_clip(track, row);
        }
    }
    return 0;
}

extern "C" uint32_t mcl_monome_seq_page(void) { return SeqPage::page_select; }
