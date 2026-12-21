// Host preview (ui_blades): runs the real Blades UI code on a PC and rasterises exactly the triangles
// it would send to Xenos (tools/preview/raster.c: same atlas, same pixel centres, same blending),
// one frame per screen and theme, plus the overlays and mid-transition frames.
//   make preview   ->   $(BUILD)/preview/*.png  (render_preview.py converts the PPMs and builds
//                        side-by-side sheets against ui_concepts/)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "raster.h"
#include "core/cc_pool.h"
#include "storage/movie_player.h"
#include "storage/project.h"
#include "storage/sample_mem.h"
#include "ui/peers_ui.h"
#include "ui/blades.h"
#include "ui/renderer.h"
#include "ui/theme.h"
#include "ui/ui_data.h"

static void on_triangles(const cc_vertex_t *v, uint32_t count, const float clip[4])
{
	raster_triangles(v, count, clip);
}

// --- Fake peer network (preview only) ---------------------------------------------------------------
// peer_stream.c may still be a link stub (or offline on a PC), so the NETWORK PEERS screens render
// from three made-up consoles: two online with libraries, one manual entry still fetching.
static bool g_fake_online = true;
static bool g_fake_share = true, g_fake_cat[CC_SHARE_COUNT] = { true, true, true, false };
static cc_peer_catalog_t g_fake_lib[2];

typedef struct {
	uint8_t cat;
	const char *title, *artist, *ext;
	uint16_t tracks;
	uint32_t secs;
	float mb;
	uint32_t color;
} fake_item_t;

static const fake_item_t k_fake0[] = {
	{ CC_SHARE_MUSIC, "Neon Freeway", "Chrome Kid", ".wav", 12, 2894, 486.0f, 0x7A3A8C },
	{ CC_SHARE_MUSIC, "Blade Runner Dub", "Kid Static", ".wav", 0, 245, 41.2f, 0x2C6A8E },
	{ CC_SHARE_MUSIC, "Dashboard Dreams", "Ice Pixel", ".wav", 0, 211, 35.5f, 0x3E8A4A },
	{ CC_SHARE_VIDEO, "Concert Live 2006", "Chrome Kid", ".vob", 0, 5412, 3820.0f, 0x8A4A2A },
	{ CC_SHARE_SAMPLES, "amen_break_165", "Breaks Vol. 3", ".wav", 0, 6, 1.1f, 0x9A6A2A },
	{ CC_SHARE_SAMPLES, "909_kit_full", "Drum Banks", ".xwb", 0, 0, 4.8f, 0x4A5A9A },
	{ CC_SHARE_SAMPLES, "vox_chops_92bpm", "Vocal Cuts", ".wav", 0, 9, 1.6f, 0x8A2A5A },
	{ CC_SHARE_PROJECTS, "DAFT_PUMP_909", "@FrenchTouch360", ".x360g", 0, 0, 0.05f, 0x5A7A3A },
};
static const fake_item_t k_fake1[] = {
	{ CC_SHARE_MUSIC, "Hyperspace Arcade", "Beatsmith", ".wav", 9, 2210, 372.0f, 0xA05A2A },
	{ CC_SHARE_MUSIC, "Frozen Circuit", "Beatsmith", ".wav", 0, 198, 33.3f, 0x2A7A8A },
	{ CC_SHARE_MUSIC, "Late Night Lobby", "Lo-Fi Lynx", ".wav", 0, 167, 28.1f, 0x6A4A8A },
	{ CC_SHARE_VIDEO, "Skate Tape Vol. 2", "Beatsmith", ".mpg", 0, 1260, 610.0f, 0x3A3A3A },
	{ CC_SHARE_SAMPLES, "sub_drop_long", "Bass FX", ".wav", 0, 4, 0.7f, 0x2A4A6A },
	{ CC_SHARE_SAMPLES, "crowd_cheer_stadium", "Foley Pack", ".wav", 0, 12, 2.2f, 0x6A6A2A },
	{ CC_SHARE_SAMPLES, "rhodes_chords_88", "Keys", ".wav", 0, 22, 3.9f, 0x7A3A3A },
	{ CC_SHARE_PROJECTS, "LOFI_LYNX_TAPE", "@LoFiLynx", ".x360gb", 0, 0, 2.3f, 0x4A6A7A },
};

static void fake_fill(cc_peer_catalog_t *c, const fake_item_t *k, uint32_t n, uint32_t seed)
{
	memset(c, 0, sizeof *c);
	for (uint32_t i = 0; i < n; i++) {
		cc_peer_item_t *it = &c->items[c->count++];
		it->id = seed * 0x9E3779B1u + i;
		it->category = k[i].cat;
		it->track_count = k[i].tracks;
		it->art_seed = seed * 977u + i * 131u + 7u;
		it->art_color = k[i].color;
		it->duration_ms = k[i].tracks ? 0 : k[i].secs * 1000u;
		it->size = (uint64_t)(k[i].mb * 1024.0f * 1024.0f);
		it->rate = 44100;
		snprintf(it->title, sizeof it->title, "%s", k[i].title);
		snprintf(it->artist, sizeof it->artist, "%s", k[i].artist);
		snprintf(it->ext, sizeof it->ext, "%s", k[i].ext);
	}
	c->generation = 1;
}

static void fake_peer(cc_peer_info_t *p, uint32_t slot, const char *handle, const char *ip, uint8_t state, bool manual)
{
	memset(p, 0, sizeof *p);
	p->slot = slot;
	p->state = state;
	p->manual = manual;
	p->port = CC_PEER_PORT;
	p->library_generation = state == CC_PEER_ST_ONLINE ? 1 : 0;
	snprintf(p->handle, sizeof p->handle, "%s", handle);
	snprintf(p->ip_text, sizeof p->ip_text, "%s", ip);
	for (uint32_t c = 0; c < CC_SHARE_COUNT; c++)
		p->counts[c] = state == CC_PEER_ST_ONLINE ? 2 : 0;
}

static void fake_view(cc_peer_view_t *v)
{
	memset(v, 0, sizeof *v);
	v->online = g_fake_online;
	if (!v->online)
		return;
	v->my_ip = (192u << 24) | (168u << 16) | (1u << 8) | 14u;
	snprintf(v->my_ip_text, sizeof v->my_ip_text, "192.168.1.14");
	snprintf(v->my_handle, sizeof v->my_handle, "COLDCHROME");
	fake_peer(&v->peers[0], 0, "CHROMEKID", "192.168.1.20", CC_PEER_ST_ONLINE, false);
	fake_peer(&v->peers[1], 1, "BEATSMITH360", "192.168.1.31", CC_PEER_ST_ONLINE, false);
	fake_peer(&v->peers[2], 2, "xX_D3CK_Xx", "10.0.0.7", CC_PEER_ST_FETCHING, true);
	v->peer_count = 3;
}

static const cc_peer_catalog_t *fake_library(uint32_t slot)
{
	return g_fake_online && slot < 2 ? &g_fake_lib[slot] : NULL;
}

static uint32_t fake_filter(uint32_t slot, cc_share_cat_t cat, uint32_t *idx, uint32_t max)
{
	const cc_peer_catalog_t *c = fake_library(slot);
	uint32_t n = 0;
	for (uint32_t i = 0; c && i < c->count && n < max; i++)
		if (c->items[i].category == cat)
			idx[n++] = i;
	return n;
}

static bool fake_share(void) { return g_fake_share; }
static void fake_set_share(bool on) { g_fake_share = on; }
static bool fake_cat(cc_share_cat_t c) { return g_fake_cat[c % CC_SHARE_COUNT]; }
static void fake_set_cat(cc_share_cat_t c, bool on) { g_fake_cat[c % CC_SHARE_COUNT] = on; }
static bool fake_add(const char *ip) { (void)ip; return true; }
static void fake_refresh(uint32_t s) { (void)s; }
static bool fake_save(uint32_t s, uint32_t id, const char *d) { (void)s; (void)id; (void)d; return true; }
static void fake_save_status(cc_peer_save_status_t *st)
{
	memset(st, 0, sizeof *st);
	st->active = true;
	st->total = 486u * 1024u * 1024u;
	st->copied = st->total * 45u / 100u;
	snprintf(st->dest, sizeof st->dest, "hdd:\\ColdChromeBox360\\Peers\\CHROMEKID\\Neon Freeway");
}
static bool fake_open(uint32_t s, uint32_t id) { (void)s; (void)id; return true; }
static void fake_stop(void) {}
static bool fake_playing(void) { return false; }
static void fake_status(char *out, size_t n) { snprintf(out, n, "STREAMING  Blade Runner Dub  from CHROMEKID  1:12 / 4:05"); }

static const cc_ui_peer_source_t k_fake = {
	.view = fake_view,
	.library = fake_library,
	.library_filter = fake_filter,
	.share_enabled = fake_share,
	.set_share_enabled = fake_set_share,
	.share_category = fake_cat,
	.set_share_category = fake_set_cat,
	.add_manual = fake_add,
	.refresh = fake_refresh,
	.save_local = fake_save,
	.save_status = fake_save_status,
	.open_remote = fake_open,
	.preview_remote = fake_open,
	.play_remote = fake_open,
	.stop_remote = fake_stop,
	.remote_playing = fake_playing,
	.remote_status = fake_status,
};

// A synthetic decoded movie window for the movie sampler shot (needs sample RAM for cc_movie()).
static void fake_movie(void)
{
	static int16_t pcm[2 * 48000 * 4];
	for (uint32_t i = 0; i < 48000 * 4; i++) {
		const float t = (float)i / 48000.0f;
		const float env = 0.5f + 0.5f * sinf(t * 3.1f);
		const int16_t v = (int16_t)(9000.0f * env * sinf(t * 2.0f * 3.14159f * 220.0f));
		pcm[2 * i] = pcm[2 * i + 1] = v;
	}
	cc_movie_t *m = cc_movie();
	cc_movie_set_pcm(m, pcm, 48000 * 4, 2, 48000, "VTS_01_1.VOB - CONCERT LIVE 2006");
	m->pos = 48000.0 * 2.37;
	m->speed = -2.25f;
	m->in = 48000 * 1;
	m->out = 48000 * 3;
	m->in_set = m->out_set = true;
}

typedef struct {
	const char *name;
	cc_view_t view;
	int overlay; // 0 none, 1 quick menu, 2 media vault, 3 RB slide mid-way, 4 LB sweep mid-way,
	             // 5 quick menu popping (35%), 6 vault door mid-swing (35%)
} shot_t;

static const shot_t k_shots[] = {
	{ "01_sequencer", CC_VIEW_SEQUENCER, 0 },
	{ "02_crate_digger", CC_VIEW_CRATE_DIGGER, 0 },
	{ "03_song_player", CC_VIEW_SONG_PLAYER, 0 },
	{ "04_drum_synths", CC_VIEW_DRUM_SYNTHS, 0 },
	{ "05_arranger", CC_VIEW_ARRANGER, 0 },
	{ "06_community_hub", CC_VIEW_COMMUNITY_HUB, 0 },
	{ "08_synth_rack", CC_VIEW_SYNTH_RACK, 0 },
	{ "09_community", CC_VIEW_COMMUNITY, 0 },
	{ "11_quick_menu", CC_VIEW_SEQUENCER, 1 },
	{ "12_media_vault", CC_VIEW_SEQUENCER, 2 },
	{ "motion_rb_slide", CC_VIEW_SEQUENCER, 3 },
	{ "motion_lb_sweep", CC_VIEW_SEQUENCER, 4 },
	{ "motion_qm_pop", CC_VIEW_SEQUENCER, 5 },
	{ "motion_vault_swing", CC_VIEW_SEQUENCER, 6 },
	// NETWORK PEERS and the storage wiring (fake peer network above).
	{ "13_vault_network_peers", CC_VIEW_SEQUENCER, 7 },
	{ "14_crate_network_peers", CC_VIEW_CRATE_DIGGER, 8 },
	{ "15_song_network_peers", CC_VIEW_SONG_PLAYER, 9 },
	{ "16_quick_menu_share", CC_VIEW_SEQUENCER, 10 },
	{ "17_manual_ip_entry", CC_VIEW_SONG_PLAYER, 11 },
	{ "18_vault_peers_offline", CC_VIEW_SEQUENCER, 12 },
	{ "19_arranger_device_picker", CC_VIEW_ARRANGER, 13 },
	{ "20_song_movie_sampler", CC_VIEW_SONG_PLAYER, 14 },
	// Pass 2: the status toast, song settings, the exit question, and a fresh console (overlay >= 20:
	// no demo state, nothing scanned, no disc, no lab sample) with its empty states.
	{ "21_status_toast", CC_VIEW_SEQUENCER, 15 },
	{ "22_status_toast_warning", CC_VIEW_SONG_PLAYER, 16 },
	{ "23_quick_menu_song_settings", CC_VIEW_SEQUENCER, 17 },
	{ "24_exit_dialog", CC_VIEW_SEQUENCER, 18 },
	{ "25_fresh_crate_digger", CC_VIEW_CRATE_DIGGER, 20 },
	{ "26_fresh_song_player", CC_VIEW_SONG_PLAYER, 21 },
	{ "27_fresh_community", CC_VIEW_COMMUNITY, 22 },
	{ "28_fresh_community_hub_lan", CC_VIEW_COMMUNITY_HUB, 23 },
	{ "29_fresh_sequencer", CC_VIEW_SEQUENCER, 24 },
	{ "30_fresh_arranger_mutes", CC_VIEW_ARRANGER, 25 },
};

// A fresh console's screen data: the placeholders with every list empty (what storage reports with
// nothing scanned, no disc in the tray and no rip).
static cc_ui_data_t g_empty;
static const cc_ui_data_t *empty_provider(void)
{
	return &g_empty;
}

int main(int argc, char **argv)
{
	const char *dir = argc > 1 ? argv[1] : ".";
	const char *only = argc > 2 ? argv[2] : NULL;
	cc_r_host_hook.triangles = on_triangles;
	cc_pools_init();
	const bool movie = cc_sample_mem_init(cc_pool_arena(CC_ARENA_SAMPLE));
	fake_fill(&g_fake_lib[0], k_fake0, sizeof k_fake0 / sizeof k_fake0[0], 1);
	fake_fill(&g_fake_lib[1], k_fake1, sizeof k_fake1 / sizeof k_fake1[0], 2);
	static cc_ui_t ui;
	for (int theme = 0; theme < 2; theme++) {
		for (size_t i = 0; i < sizeof k_shots / sizeof k_shots[0]; i++) {
			const shot_t *s = &k_shots[i];
			if (only && !strstr(s->name, only))
				continue;
			cc_theme_init(theme ? CC_THEME_DARK : CC_THEME_LIGHT);
			cc_blades_init(&ui);
			const bool fresh = s->overlay >= 20;
			if (fresh) {
				cc_ui_data_bind(NULL);
				g_empty = *cc_ui_data();
				g_empty.game_count = g_empty.file_count = g_empty.cd_track_count = 0;
				g_empty.rip.progress = 0.0f;
				g_empty.rip.active = false;
				g_empty.vault_count = g_empty.vault_total = 0;
				// The header strings storage reports on a fresh console (no disc, nothing loaded).
				g_empty.drive = "Dvd:\\ [NO DATA DISC - AUDIO CD RIP N/A]";
				g_empty.current = "NO SAMPLE LOADED";
				g_empty.storage = "ALL DRIVES";
				g_empty.samples_loaded = 0;
				cc_ui_data_bind(empty_provider);
			} else {
				cc_ui_data_bind(NULL);
				cc_blades_demo_state(&ui);
			}
			cc_blades_show(&ui, s->view);
			g_fake_online = s->overlay != 12;
			cc_ui_peers_bind(&k_fake);
			switch (s->overlay) {
			case 7:
			case 12:
				cc_ui_data_extraction_reset(true, 0.74f);
				ui.vault_open = true;
				ui.vault_t = 1.0f;
				ui.toast_t = 1.0f;
				ui.vault_net = true;
				ui.vault_cat = 0;
				ui.vault_sel = 0;
				break;
			case 8:
				ui.crate_net = true;
				ui.crate_net_sel = 1;
				break;
			case 9:
				ui.song_net = true;
				ui.song_net_sel = 1;
				break;
			case 10:
				cc_ui_data_extraction_reset(theme != 0, 0.68f);
				ui.qm_open = true;
				ui.qm_t = 1.0f;
				ui.toast_t = 1.0f;
				ui.qm_sel = CC_QM_SHARE;
				ui.qm_scroll = CC_QM_SHARE;
				break;
			case 11:
				ui.song_net = true;
				ui.ip_open = true;
				ui.ip_oct[0] = 192;
				ui.ip_oct[1] = 168;
				ui.ip_oct[2] = 1;
				ui.ip_oct[3] = 20;
				ui.ip_field = 3;
				break;
			case 13:
				ui.pick_open = true;
				ui.pick_action = 0;
				ui.pick_count = 3;
				ui.pick_dev[0] = 0;
				ui.pick_dev[1] = 1;
				ui.pick_dev[2] = (uint8_t)(cc_project_device_count() - 1);
				ui.pick_sel = 0;
				break;
			case 14:
				if (movie)
					fake_movie();
				ui.movie_mode = true;
				break;
			case 1:
				// 10 (light) shows no rip and the history card; 11 (dark) the extraction at 68%.
				cc_ui_data_extraction_reset(theme != 0, 0.68f);
				ui.qm_open = true;
				ui.qm_t = 1.0f;
				ui.toast_t = 1.0f;
				break;
			case 2:
				cc_ui_data_extraction_reset(true, 0.74f);
				ui.vault_open = true;
				ui.vault_t = 1.0f;
				ui.toast_t = 1.0f;
				break;
			case 5:
				cc_ui_data_extraction_reset(true, 0.68f);
				ui.qm_open = true;
				ui.qm_t = 0.35f;
				ui.toast_t = 0.5f;
				break;
			case 6:
				cc_ui_data_extraction_reset(true, 0.74f);
				ui.vault_open = true;
				ui.vault_t = 0.35f;
				break;
			case 3:
				cc_blades_show(&ui, CC_VIEW_SONG_PLAYER);
				ui.prev_view = CC_VIEW_SONG_PLAYER;
				ui.view = CC_VIEW_SEQUENCER;
				ui.transition = CC_TRANS_SLIDE;
				ui.trans_t = CC_BLADE_T_HALF;
				break;
			case 4:
				cc_blades_show(&ui, CC_VIEW_DRUM_SYNTHS);
				ui.prev_view = CC_VIEW_DRUM_SYNTHS;
				ui.view = CC_VIEW_SEQUENCER;
				ui.transition = CC_TRANS_SWEEP;
				ui.trans_t = CC_BLADE_T_HALF;
				break;
			case 15:
				cc_blades_status(&ui, "Saved game:\\Projects\\COLD_CHROME_01.x360g");
				ui.status_t = ui.status_dur * 0.5f;
				break;
			case 16:
				cc_blades_status(&ui, "Nothing to rip: no disc in the tray (Audio CDs need raw drive access, not in this build)");
				ui.status_t = ui.status_dur * 0.5f;
				break;
			case 17:
				ui.qm_open = true;
				ui.qm_t = 1.0f;
				ui.qm_sel = CC_QM_TEMPO;
				ui.qm_scroll = CC_QM_TEMPO - 1;
				break;
			case 18:
				ui.quit_open = true;
				break;
			case 21:
				g_fake_online = false;
				break;
			case 24:
				ui.cursor_idle = 0.0f;
				break;
			case 25:
				ui.arr_focus = 3; // TEMPO / MUTES row
				ui.arr_track = 1;
				ui.song.chain[0].mute_mask = 0x12;
				break;
			default:
				if (!fresh)
					cc_ui_data_extraction_reset(true, 0.68f);
				break;
			}
			if (fresh)
				cc_ui_data_extraction_reset(false, 0.0f);
			else if (s->overlay != 1 && s->overlay != 2 && s->overlay != 7 && s->overlay != 10 && s->overlay != 12)
				cc_ui_data_extraction_reset(true, 0.68f);
			raster_clear(0xFF000000u);
			cc_r_begin_frame(CC_SCREEN_W, CC_SCREEN_H);
			cc_blades_draw(&ui);
			cc_r_end_frame();
			const cc_r_stats_t *st = cc_r_stats();
			char path[512];
			snprintf(path, sizeof path, "%s/%s_%s.ppm", dir, s->name, theme ? "dark" : "light");
			if (raster_write_ppm(path) != 0)
				return 1;
			printf("%s: %u vertices, %u draws%s\n", path, (unsigned)st->vertices, (unsigned)st->draws,
				st->overflows ? " (OVERFLOW)" : "");
		}
	}
	return 0;
}
