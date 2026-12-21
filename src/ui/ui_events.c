// ColdChromeBox360 - background results as status toasts, remote project loads, LAN MIDI (ui_blades).
//
// Long jobs finish on worker threads (the disc ripper, Save to Local HDD from a peer, the offline
// bounce, the storage scan, Crate Digger decodes, peer streams and remote project opens). Each frame
// this compares their state with the last frame's and puts every finish / failure in the status
// toast, so no action ends silently. The first look only records a baseline (nothing at boot).
#include <stdio.h>
#include <string.h>

#include "../sequencer/history.h"
#include "../storage/crate_digger.h"
#include "../storage/disc_ripper.h"
#include "../storage/file_browser.h"
#include "../storage/peer_media.h"
#include "../storage/project.h"
#include "ui_internal.h"

static struct {
	bool primed;
	uint32_t rip_state;
	uint32_t bounce_state;
	bool save_active;
	bool scan_busy;
	char remote_msg[96];
	char crate_msg[96];
} g_ev;

// A copy of a loaded remote project (cc_storage_take_project), applied as Load Project does.
static cc_song_t g_taken;

static void take_project(cc_ui_t *ui)
{
	g_taken.version = ui->song.version;
	if (!cc_storage_take_project(&g_taken))
		return;
	ui_end_edit(ui);
	ui->song = g_taken;
	cc_history_init(); // the old song's history doesn't apply to the loaded one
	ui->arr_block = 0;
	ui->song.current_pattern = (uint8_t)(ui->song.current_pattern % CC_PATTERN_SLOTS);
	ui->seq_page = 0;
	ui_publish(ui);
	char msg[96];
	snprintf(msg, sizeof msg, "Loaded project %s from the network", ui->song.name[0] ? ui->song.name : "(untitled)");
	ui_set_status(ui, msg);
	// Opened from the Producers hub: A auditions it (plays), X remixes it (rerolls the seed).
	const uint8_t after = ui->hub_after_load;
	ui->hub_after_load = 0;
	if (after == 2)
		ui_reroll(ui);
	if (after && !ui->playing)
		ui_play(ui, CC_PLAY_PATTERN, ui->song.current_pattern);
}

static void watch_rip(cc_ui_t *ui)
{
	static cc_rip_status_t st;
	cc_ripper_snapshot(&st);
	if (st.state == g_ev.rip_state)
		return;
	const uint32_t was = g_ev.rip_state;
	g_ev.rip_state = st.state;
	if (!g_ev.primed)
		return;
	char msg[256];
	switch (st.state) {
	case CC_RIP_RUNNING:
		if (was != CC_RIP_PAUSED) {
			snprintf(msg, sizeof msg, "Ripping %s - progress on the extraction toast", st.title[0] ? st.title : "disc");
			ui_set_status(ui, msg);
		} else {
			ui_set_status(ui, "Extraction resumed");
		}
		break;
	case CC_RIP_PAUSED:
		ui_set_status(ui, "Extraction paused");
		break;
	case CC_RIP_DONE: {
		char dest[96];
		cc_vfs_display(st.dest, dest, sizeof dest);
		snprintf(msg, sizeof msg, "Rip finished: %s saved to %s", st.title[0] ? st.title : "disc", dest);
		ui_set_status(ui, msg);
		// The ripped folder shows in the Media Vault / Crate Digger once the index has it.
		(void)cc_browser_scan();
		break;
	}
	case CC_RIP_FAILED:
		snprintf(msg, sizeof msg, "Rip failed: %s", st.message[0] ? st.message : "read error");
		ui_set_status(ui, msg);
		break;
	case CC_RIP_CANCELLED:
		ui_set_status(ui, "Extraction cancelled");
		break;
	default:
		break;
	}
}

static void watch_bounce(cc_ui_t *ui)
{
	const cc_bounce_status_t *b = cc_bounce_status();
	const uint32_t state = __atomic_load_n(&b->state, __ATOMIC_ACQUIRE);
	if (state == g_ev.bounce_state)
		return;
	g_ev.bounce_state = state;
	if (!g_ev.primed)
		return;
	char msg[256], shown[96];
	if (state == CC_BOUNCE_DONE) {
		cc_vfs_display(b->master_path, shown, sizeof shown);
		snprintf(msg, sizeof msg, "Bounce finished: %s (+ 8 stems)", shown[0] ? shown : "master");
		ui_set_status(ui, msg);
	} else if (state == CC_BOUNCE_FAILED) {
		snprintf(msg, sizeof msg, "Bounce failed: %s", b->message[0] ? b->message : "write error");
		ui_set_status(ui, msg);
	} else if (state == CC_BOUNCE_CANCELLED) {
		ui_set_status(ui, "Bounce cancelled");
	}
}

static void watch_peer_save(cc_ui_t *ui)
{
	cc_peer_save_status_t st;
	cc_ui_peers()->save_status(&st);
	if (st.active == g_ev.save_active)
		return;
	g_ev.save_active = st.active;
	if (!g_ev.primed || st.active)
		return;
	char msg[256], shown[96];
	if (st.failed) {
		snprintf(msg, sizeof msg, "Save to Local HDD failed: %s", st.message[0] ? st.message : "connection lost");
	} else if (st.done) {
		cc_vfs_display(st.dest, shown, sizeof shown);
		snprintf(msg, sizeof msg, "Saved to %s", shown[0] ? shown : "Local HDD");
	} else {
		snprintf(msg, sizeof msg, "Save to Local HDD stopped");
	}
	ui_set_status(ui, msg);
}

static void watch_scan(cc_ui_t *ui)
{
	const bool busy = cc_browser_busy();
	if (busy == g_ev.scan_busy)
		return;
	g_ev.scan_busy = busy;
	if (!g_ev.primed || busy)
		return;
	const cc_crate_index_t *ix = cc_browser_index();
	const cc_scan_progress_t *p = cc_browser_progress();
	char msg[128];
	if (p && p->cancelled)
		snprintf(msg, sizeof msg, "Storage scan cancelled");
	else
		snprintf(msg, sizeof msg, "Storage scan finished: %u items in %u folders", (unsigned)(ix ? ix->count : 0),
			(unsigned)(p ? p->dirs : 0));
	ui_set_status(ui, msg);
}

static void watch_text(cc_ui_t *ui, const char *now, char *last, size_t n)
{
	if (!now)
		now = "";
	if (strncmp(now, last, n - 1) == 0)
		return;
	snprintf(last, n, "%s", now);
	if (g_ev.primed && now[0])
		ui_set_status(ui, now);
}

void ui_events_update(cc_ui_t *ui)
{
	take_project(ui);
	watch_rip(ui);
	watch_bounce(ui);
	watch_peer_save(ui);
	watch_scan(ui);
	watch_text(ui, cc_storage_remote_message(), g_ev.remote_msg, sizeof g_ev.remote_msg);
	watch_text(ui, cc_crate_status(), g_ev.crate_msg, sizeof g_ev.crate_msg);
	g_ev.primed = true;
}

// --- PermaLAN MIDI over UDP ---------------------------------------------------------------------------------

void cc_blades_midi(cc_ui_t *ui, const cc_midi_msg_t *msgs, uint32_t count, const cc_midi_clock_t *clock)
{
	char msg[96];
	for (uint32_t i = 0; i < count; i++) {
		const cc_midi_msg_t *m = &msgs[i];
		switch (m->status) {
		case 0xFA: // Start
		case 0xFB: // Continue
			if (!ui->playing) {
				if (ui->view == CC_VIEW_ARRANGER)
					ui_play(ui, CC_PLAY_SONG, ui->arr_block);
				else
					ui_play(ui, CC_PLAY_PATTERN, ui->song.current_pattern);
			}
			ui_set_status(ui, m->status == 0xFA ? "MIDI Start from the LAN" : "MIDI Continue from the LAN");
			break;
		case 0xFC: // Stop
			if (ui->playing)
				ui_stop(ui);
			ui_set_status(ui, "MIDI Stop from the LAN");
			break;
		default: {
			const uint8_t kind = m->status & 0xF0u;
			if (kind == 0x90 && m->data2 > 0) {
				// Notes play on the cursor's track (the one being edited), at the note's pitch.
				cc_audio_audition((uint8_t)(ui->cursor_track % CC_TRACKS), m->data1 & 0x7Fu, m->data2 & 0x7Fu);
			}
			break;
		}
		}
	}
	// A running external clock sets the tempo (live sync: no history entry; publish rate-limited).
	if (clock && clock->running && clock->bpm >= 40.0f && clock->bpm <= 300.0f) {
		const float bpm = (float)(int)(clock->bpm * 10.0f + 0.5f) / 10.0f;
		const float diff = bpm - ui->song.bpm;
		if (diff > 0.25f || diff < -0.25f) {
			const bool first = ui->song.bpm < 1.0f || diff > 5.0f || diff < -5.0f;
			ui->song.bpm = bpm;
			ui_mark_dirty(ui);
			if (first) {
				snprintf(msg, sizeof msg, "MIDI clock: %.1f BPM from the LAN", (double)bpm);
				ui_set_status(ui, msg);
			}
		}
	}
}
