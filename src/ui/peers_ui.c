// ColdChromeBox360 - NETWORK PEERS glue for the blades (ui_blades): the peer data source, the per-frame
// snapshot and per-category item lists, shared drawing for the peer lists' states, the manual IP entry
// dialog (D-pad octet editor; Y opens the console's on-screen keyboard) and the modal chrome.
//
// The lists come from cc_peer_view / cc_peer_library / cc_peer_library_filter (io_net); opening,
// previewing and streaming an item goes through peer_media.h (storage_crate). Everything here is
// fixed-size static state: no heap.
#include <stdio.h>
#include <string.h>

#include "../core/cc_log.h"
#include "../core/cc_platform.h"
#include "../storage/peer_media.h"
#include "../storage/vfs.h"
#include "ui_internal.h"

#if CC_TARGET_XBOX360
#include "xsdk/xam.h"
#endif

// --- Source ----------------------------------------------------------------------------------------------

static void live_set_share_category(cc_share_cat_t cat, bool on)
{
	cc_peer_set_share_category(cat, on);
}

static const cc_ui_peer_source_t k_live = {
	.view = cc_peer_view,
	.library = cc_peer_library,
	.library_filter = cc_peer_library_filter,
	.share_enabled = cc_peer_share_enabled,
	.set_share_enabled = cc_peer_set_share_enabled,
	.share_category = cc_peer_share_category,
	.set_share_category = live_set_share_category,
	.add_manual = cc_peer_add_manual,
	.refresh = cc_peer_refresh,
	.save_local = cc_peer_save_local,
	.save_status = cc_peer_save_status,
	.open_remote = cc_storage_open_remote,
	.preview_remote = cc_storage_preview_remote,
	.play_remote = cc_storage_play_remote,
	.stop_remote = cc_storage_stop_remote,
	.remote_playing = cc_storage_remote_playing,
	.remote_status = cc_storage_remote_status,
};

static const cc_ui_peer_source_t *g_src = &k_live;
static cc_peer_view_t g_view;
static bool g_ticked;
static uint64_t g_key = ~0ull;
static ui_peer_ref_t g_refs[CC_SHARE_COUNT][CC_PEER_MAX * CC_PEER_MAX_ITEMS];
static uint32_t g_ref_count[CC_SHARE_COUNT];

const cc_ui_peer_source_t *cc_ui_peer_live(void)
{
	return &k_live;
}

void cc_ui_peers_bind(const cc_ui_peer_source_t *src)
{
	g_src = src ? src : &k_live;
	g_ticked = false;
	g_key = ~0ull;
}

const cc_ui_peer_source_t *cc_ui_peers(void)
{
	return g_src;
}

void ui_peers_tick(void)
{
	g_src->view(&g_view);
	g_ticked = true;
	if (g_view.peer_count > CC_PEER_MAX)
		g_view.peer_count = CC_PEER_MAX;
	// The lists only change with the peers, their states and their library generations.
	uint64_t key = 1469598103934665603ull ^ g_view.peer_count;
	for (uint32_t i = 0; i < g_view.peer_count; i++) {
		const cc_peer_info_t *p = &g_view.peers[i];
		key = (key ^ ((uint64_t)p->slot << 40 | (uint64_t)p->state << 32 | p->library_generation)) * 1099511628211ull;
	}
	if (key == g_key)
		return;
	g_key = key;
	static uint32_t idx[CC_PEER_MAX_ITEMS];
	for (uint32_t c = 0; c < CC_SHARE_COUNT; c++) {
		uint32_t n = 0;
		for (uint32_t i = 0; i < g_view.peer_count; i++) {
			const cc_peer_info_t *p = &g_view.peers[i];
			if (p->slot >= CC_PEER_MAX || p->state == CC_PEER_ST_UNREACHABLE)
				continue;
			const cc_peer_catalog_t *lib = g_src->library(p->slot);
			if (!lib)
				continue;
			const uint32_t k = g_src->library_filter(p->slot, (cc_share_cat_t)c, idx, CC_PEER_MAX_ITEMS);
			for (uint32_t j = 0; j < k && j < CC_PEER_MAX_ITEMS && n < CC_PEER_MAX * CC_PEER_MAX_ITEMS; j++)
				if (idx[j] < lib->count && idx[j] < CC_PEER_MAX_ITEMS)
					g_refs[c][n++] = (ui_peer_ref_t){ (uint8_t)p->slot, (uint16_t)idx[j] };
		}
		g_ref_count[c] = n;
	}
}

const cc_peer_view_t *ui_peer_view(void)
{
	if (!g_ticked)
		ui_peers_tick();
	return &g_view;
}

const cc_peer_info_t *ui_peer_info(uint32_t slot)
{
	const cc_peer_view_t *v = ui_peer_view();
	for (uint32_t i = 0; i < v->peer_count; i++)
		if (v->peers[i].slot == slot)
			return &v->peers[i];
	return NULL;
}

uint32_t ui_peer_items(cc_share_cat_t cat, const ui_peer_ref_t **out)
{
	ui_peer_view();
	const uint32_t c = (uint32_t)cat < CC_SHARE_COUNT ? (uint32_t)cat : 0;
	*out = g_refs[c];
	return g_ref_count[c];
}

const cc_peer_item_t *ui_peer_item(ui_peer_ref_t r)
{
	const cc_peer_catalog_t *lib = g_src->library(r.slot);
	return lib && r.index < lib->count && r.index < CC_PEER_MAX_ITEMS ? &lib->items[r.index] : NULL;
}

void ui_peers_refresh_all(void)
{
	const cc_peer_view_t *v = ui_peer_view();
	for (uint32_t i = 0; i < v->peer_count; i++)
		g_src->refresh(v->peers[i].slot);
}

static void peer_where_info(const cc_peer_info_t *p, char *out, size_t n)
{
	snprintf(out, n, "%s @ %s", p->handle[0] ? p->handle : "CONSOLE", p->ip_text[0] ? p->ip_text : "?");
}

void ui_peer_where(uint32_t slot, char *out, size_t n)
{
	const cc_peer_info_t *p = ui_peer_info(slot);
	if (p)
		peer_where_info(p, out, n);
	else
		snprintf(out, n, "PEER %u", (unsigned)slot);
}

bool ui_peer_state(cc_share_cat_t cat, char *title, size_t tn, char *sub, size_t sn)
{
	const cc_peer_view_t *v = ui_peer_view();
	const ui_peer_ref_t *refs;
	if (!v->online) {
		snprintf(title, tn, "NETWORK OFFLINE");
		snprintf(sub, sn, "Connect this console to the LAN or Wi-Fi");
		return true;
	}
	if (v->peer_count == 0) {
		snprintf(title, tn, "No consoles found - add by IP");
		snprintf(sub, sn, "They appear by themselves on this LAN, or add one by IP");
		return true;
	}
	if (ui_peer_items(cat, &refs) > 0)
		return false;
	uint32_t reachable = 0;
	for (uint32_t i = 0; i < v->peer_count; i++) {
		const cc_peer_info_t *p = &v->peers[i];
		if (p->state == CC_PEER_ST_SEEN || p->state == CC_PEER_ST_FETCHING) {
			char where[48];
			peer_where_info(p, where, sizeof where);
			snprintf(title, tn, "FETCHING LIBRARY...");
			snprintf(sub, sn, "%s", where);
			return true;
		}
		reachable += p->state == CC_PEER_ST_ONLINE;
	}
	if (!reachable) {
		char where[48];
		peer_where_info(&v->peers[0], where, sizeof where);
		snprintf(title, tn, "CONSOLE UNREACHABLE");
		snprintf(sub, sn, "%s is not answering", where);
		return true;
	}
	snprintf(title, tn, "No shared %s on %u console%s", cc_share_cat_name(cat), (unsigned)reachable,
		reachable == 1 ? "" : "s");
	snprintf(sub, sn, "Turn on Share My Library on LAN on that console");
	return true;
}

void ui_peer_item_detail(const cc_peer_item_t *it, char *out, size_t n)
{
	char ext[8];
	size_t k = 0;
	for (const char *e = it->ext; *e && k + 1 < sizeof ext; e++)
		ext[k++] = (char)(*e >= 'a' && *e <= 'z' ? *e - 32 : *e);
	ext[k] = 0;
	int w = snprintf(out, n, "%s", ext[0] == '.' ? ext + 1 : ext);
	if (w < 0 || (size_t)w >= n)
		return;
	if (it->track_count)
		w += snprintf(out + w, n - (size_t)w, "%s%u TRACKS", w ? "  \xE2\x80\xA2  " : "", (unsigned)it->track_count);
	if ((size_t)w < n && it->duration_ms) {
		const unsigned s = (unsigned)(it->duration_ms / 1000u);
		w += snprintf(out + w, n - (size_t)w, "%s%u:%02u", w ? "  \xE2\x80\xA2  " : "", s / 60u, s % 60u);
	}
	if ((size_t)w < n && it->size)
		w += snprintf(out + w, n - (size_t)w, "%s%.1f MB", w ? "  \xE2\x80\xA2  " : "", (double)it->size / (1024.0 * 1024.0));
	(void)w;
}

float ui_peer_activity(char *out, size_t n)
{
	cc_peer_save_status_t st;
	g_src->save_status(&st);
	const char *base = st.dest;
	for (const char *p = st.dest; *p; p++)
		if (*p == '\\' || *p == '/')
			base = p + 1;
	if (st.active) {
		const float f = st.total ? (float)((double)st.copied / (double)st.total) : 0.0f;
		snprintf(out, n, "SAVING %s TO LOCAL HDD (%u%%)", base[0] ? base : "ITEM", (unsigned)(f * 100.0f + 0.5f));
		return f;
	}
	if (g_src->remote_playing()) {
		g_src->remote_status(out, n);
		return -1.0f;
	}
	if (st.failed) {
		snprintf(out, n, "SAVE FAILED: %s", st.message[0] ? st.message : "copy did not finish");
		return -1.0f;
	}
	if (st.done) {
		snprintf(out, n, "SAVED: %s", st.dest);
		return 1.0f;
	}
	if (n)
		out[0] = 0;
	return -1.0f;
}

void ui_peer_open(cc_ui_t *ui, ui_peer_ref_t r)
{
	const cc_peer_item_t *it = ui_peer_item(r);
	if (!it)
		return;
	char where[48], msg[128];
	ui_peer_where(r.slot, where, sizeof where);
	if (g_src->open_remote(r.slot, it->id))
		snprintf(msg, sizeof msg, "Opening %s from %s", it->title, where);
	else
		snprintf(msg, sizeof msg, "Can't open %s from %s right now", it->title, where);
	ui_set_status(ui, msg);
}

void ui_peer_save(cc_ui_t *ui, ui_peer_ref_t r)
{
	const cc_peer_item_t *it = ui_peer_item(r);
	if (!it)
		return;
	char msg[128];
	if (g_src->save_local(r.slot, it->id, NULL))
		snprintf(msg, sizeof msg, "Saving %s to Local HDD...", it->title);
	else
		snprintf(msg, sizeof msg, "Save to Local HDD failed for %s (one copy at a time)", it->title);
	ui_set_status(ui, msg);
}

void ui_share_toggle(cc_ui_t *ui, int cat)
{
	char msg[64];
	if (cat < 0 || cat >= CC_SHARE_COUNT) {
		const bool on = !g_src->share_enabled();
		g_src->set_share_enabled(on);
		snprintf(msg, sizeof msg, "Share My Library on LAN: %s", on ? "ON" : "OFF");
	} else {
		const bool on = !g_src->share_category((cc_share_cat_t)cat);
		g_src->set_share_category((cc_share_cat_t)cat, on);
		snprintf(msg, sizeof msg, "Share %s on LAN: %s", cc_share_cat_name((cc_share_cat_t)cat), on ? "ON" : "OFF");
	}
	ui_set_status(ui, msg);
}

// --- Shared drawing ----------------------------------------------------------------------------------------

float ui_legend_run(const ui_legend_t *l, uint32_t n, float x, float cy, float gap, cc_font_id_t font, cc_color_t c,
	cc_color_t sh)
{
	for (uint32_t i = 0; i < n; i++)
		x = w_legend(x, cy, l[i].glyph, l[i].text, font, c, sh) + gap;
	return x;
}

void ui_peer_toggle_hint(float right, float cy, bool net, const char *local_name, bool dark_panel)
{
	const char *text = net ? local_name : "Network Peers";
	w_legend_size(8.0f);
	const float w = w_glyph_width(GLYPH_LS, 8.0f) + 6.0f + cc_text_width(CC_FONT_M13, 0, text);
	const cc_color_t ink = dark_panel ? rgb(0xF0F4F6) : ui_ink();
	const cc_color_t sh = dark_panel ? rgba(0x000000, 0.5f) : ui_ink_shadow();
	if (net) {
		// Lit "network" lamp beside the hint while the peers view is on.
		cc_r_glow_disc(right - w - 10, cy, 7.0f, rgba(0x8EE03A, 0.55f));
		cc_r_circle(right - w - 10, cy, 3.5f, rgb(0xB6F070), rgb(0x5FA62A));
	}
	w_legend(right - w, cy, GLYPH_LS, text, CC_FONT_M13, ink, sh);
	w_legend_size(0);
}

void ui_peer_empty(float cx, float y, cc_share_cat_t cat, bool dark_panel)
{
	char title[96], sub[128];
	if (!ui_peer_state(cat, title, sizeof title, sub, sizeof sub))
		return;
	const cc_color_t ink = dark_panel ? rgb(0xF4F7F9) : ui_tc(0x2A343A, 1.0f, 0xE6ECF0, 1.0f);
	const cc_color_t dim = dark_panel ? rgb(0xC9D4DB) : ui_tc(0x56626A, 1.0f, 0xB9C4CB, 1.0f);
	const cc_color_t sh = dark_panel ? rgba(0x000000, 0.5f) : ui_ink_shadow();
	const bool offline = strncmp(title, "NETWORK OFFLINE", 15) == 0;
	const bool fetching = strncmp(title, "FETCHING", 8) == 0;
	w_icon(offline ? CC_ICON_WARNING : fetching ? CC_ICON_SIGNAL : CC_ICON_GLOBE, cx - 14, y - 40, 28,
		offline ? rgb(0xE8A030) : dim);
	cc_txt_sh(CC_FONT_M18, cx - cc_text_width(CC_FONT_M18, 0, title) * 0.5f, y, ink, sh, title);
	cc_txt_al(CC_FONT_R14, cx, y + 27, dim, CC_ALIGN_CENTER, sub);
}

// --- Modal chrome ---------------------------------------------------------------------------------------------

void ui_modal_frame(float x, float y, float w, float h, const char *title)
{
	cc_r_rect(0, 0, CC_SCREEN_W, CC_SCREEN_H, rgba(0x000000, 0.38f));
	cc_r_glow(x + 4, y + 10, w - 8, h - 6, 14, 20.0f, rgba(0x0A1014, 0.5f));
	// A solid backing so the page doesn't show through the frosted / smoked glass.
	cc_r_rrect(x, y, w, h, 12, ui_tc(0xE8ECEF, 0.94f, 0x1E262D, 0.94f), ui_tc(0xD4DADE, 0.94f, 0x141A20, 0.94f));
	w_panel_titled(x, y, w, h, 12, 34, NULL, CC_FONT_B18);
	w_orb(x + 24, y + 17, 11);
	ui_label(CC_FONT_B18, x + 42, y + 9, title);
}

// --- On-screen keyboard ------------------------------------------------------------------------------------------

#if CC_TARGET_XBOX360
static XAM_OVERLAPPED g_kov;
static uint16_t g_kbuf[64], g_ktitle[48], g_kdesc[96], g_kdef[64];
static bool g_kbusy;
static int g_kimmediate; // 0 none, 1 done, -1 failed: a call that finished inside xsdk_xam_keyboard

static void to_wide(uint16_t *dst, size_t n, const char *s)
{
	size_t i = 0;
	for (; s && s[i] && i + 1 < n; i++)
		dst[i] = (uint8_t)s[i];
	dst[i] = 0;
}

bool ui_kbd_open(const char *title, const char *desc, const char *def)
{
	if (g_kbusy)
		return false;
	to_wide(g_ktitle, 48, title);
	to_wide(g_kdesc, 96, desc);
	to_wide(g_kdef, 64, def);
	memset(g_kbuf, 0, sizeof g_kbuf);
	uint32_t user = 0;
	char tag[XSDK_XAM_GAMERTAG_BYTES];
	if (xsdk_xam_signed_in_user(&user, tag) != 0 || user >= XSDK_XAM_USERS)
		user = 0;
	xsdk_xam_prepare(&g_kov);
	const uint32_t r = xsdk_xam_returned(&g_kov, xsdk_xam_keyboard(user, g_ktitle, g_kdesc, g_kdef, g_kbuf, 64, &g_kov));
	g_kbusy = true;
	g_kimmediate = r == ERROR_IO_PENDING ? 0 : r == 0 ? 1 : -1;
	return true;
}

int ui_kbd_poll(char *out, size_t n)
{
	if (!g_kbusy)
		return -1;
	int res = g_kimmediate;
	if (res == 0) {
		const uint32_t r = xsdk_xam_wait(&g_kov, 0, NULL);
		if (r == ERROR_IO_INCOMPLETE)
			return 0;
		res = r == 0 ? 1 : -1;
	}
	g_kbusy = false;
	if (res == 1) {
		size_t i = 0;
		for (; i + 1 < n && i < 63 && g_kbuf[i]; i++)
			out[i] = g_kbuf[i] < 128 ? (char)g_kbuf[i] : '?';
		if (n)
			out[i < n ? i : n - 1] = 0;
	}
	return res;
}

bool ui_kbd_busy(void)
{
	return g_kbusy;
}
#else
bool ui_kbd_open(const char *title, const char *desc, const char *def)
{
	(void)title;
	(void)desc;
	(void)def;
	return false; // no on-screen keyboard on the host: the D-pad editors cover it
}

int ui_kbd_poll(char *out, size_t n)
{
	(void)out;
	(void)n;
	return -1;
}

bool ui_kbd_busy(void)
{
	return false;
}
#endif

// --- Manual IP entry ----------------------------------------------------------------------------------------------

void ui_ip_text(const cc_ui_t *ui, char *out, size_t n)
{
	snprintf(out, n, "%u.%u.%u.%u", ui->ip_oct[0], ui->ip_oct[1], ui->ip_oct[2], ui->ip_oct[3]);
}

void ui_ip_open(cc_ui_t *ui)
{
	ui_end_edit(ui);
	ui->ip_open = true;
	ui->ip_field = 3;
	ui->ip_msg[0] = 0;
	// Start from this console's subnet (most peers share it); the last octet is the one to type.
	const uint32_t me = ui_peer_view()->my_ip;
	if (me) {
		ui->ip_oct[0] = (uint8_t)(me >> 24);
		ui->ip_oct[1] = (uint8_t)(me >> 16);
		ui->ip_oct[2] = (uint8_t)(me >> 8);
		ui->ip_oct[3] = 1;
	} else if (!ui->ip_oct[0]) {
		ui->ip_oct[0] = 192;
		ui->ip_oct[1] = 168;
		ui->ip_oct[2] = 1;
		ui->ip_oct[3] = 1;
	}
}

static void ip_submit(cc_ui_t *ui, const char *text)
{
	char msg[96];
	if (g_src->add_manual(text)) {
		snprintf(msg, sizeof msg, "Added console %s - waiting for it to answer", text);
		ui_set_status(ui, msg);
		ui->ip_open = false;
	} else {
		cc_fmt(ui->ip_msg, sizeof ui->ip_msg, "Couldn't add %s (invalid, or 4 manual consoles already)", text);
	}
}

void ip_input(cc_ui_t *ui, const cc_pad_state_t *pad)
{
	if (ui_kbd_busy())
		return; // the keyboard has the pad
	if (cc_pad_pressed(pad, CC_BTN_B) || (pad->released & CC_BTN_BACK)) {
		ui->ip_open = false;
		return;
	}
	if (pad->repeat & CC_BTN_DPAD_LEFT)
		ui->ip_field = (ui->ip_field + 3) % 4;
	if (pad->repeat & CC_BTN_DPAD_RIGHT)
		ui->ip_field = (ui->ip_field + 1) % 4;
	uint8_t *o = &ui->ip_oct[ui->ip_field % 4];
	if (pad->repeat & CC_BTN_DPAD_UP)
		*o = (uint8_t)(*o + 1);
	if (pad->repeat & CC_BTN_DPAD_DOWN)
		*o = (uint8_t)(*o - 1);
	if (cc_pad_pressed(pad, CC_BTN_RT))
		*o = (uint8_t)(*o > 245 ? 255 : *o + 10);
	if (cc_pad_pressed(pad, CC_BTN_LT))
		*o = (uint8_t)(*o < 10 ? 0 : *o - 10);
	if (cc_pad_pressed(pad, CC_BTN_X))
		*o = 0;
	if (cc_pad_pressed(pad, CC_BTN_Y)) {
		char cur[20];
		ui_ip_text(ui, cur, sizeof cur);
		if (!ui_kbd_open("Add Console by IP", "IP address of a console running ColdChromeBox360 (port optional)", cur))
			snprintf(ui->ip_msg, sizeof ui->ip_msg, "On-screen keyboard: console only - use the D-pad");
	}
	if (cc_pad_pressed(pad, CC_BTN_A)) {
		char text[20];
		ui_ip_text(ui, text, sizeof text);
		ip_submit(ui, text);
	}
}

// Reads "a.b.c.d[:port]" typed on the keyboard back into the octet fields (display only).
static void ip_from_text(cc_ui_t *ui, const char *s)
{
	unsigned v[4] = { 0, 0, 0, 0 };
	uint32_t i = 0;
	for (; *s && i < 4; s++) {
		if (*s >= '0' && *s <= '9')
			v[i] = v[i] * 10u + (unsigned)(*s - '0');
		else if (*s == '.')
			i++;
		else
			break;
	}
	for (uint32_t k = 0; k < 4; k++)
		ui->ip_oct[k] = (uint8_t)(v[k] > 255 ? 255 : v[k]);
}

static void ip_draw(const cc_ui_t *ui)
{
	const float x = 350, y = 214, w = 580, h = 270;
	ui_modal_frame(x, y, w, h, "ADD CONSOLE BY IP");
	ui_label(CC_FONT_R15, x + 24, y + 50, "IP address of another console running ColdChromeBox360:");
	char buf[96];
	for (uint32_t i = 0; i < 4; i++) {
		const float bx = x + 74 + (float)i * 112.0f, by = y + 80;
		const bool sel = i == ui->ip_field;
		if (sel)
			w_select(bx - 4, by - 4, 92, 64, 9, 1.0f);
		w_well(bx, by, 84, 56, 7);
		snprintf(buf, sizeof buf, "%u", ui->ip_oct[i]);
		cc_txt_al(CC_FONT_B28, bx + 42, by + 15, ui_ink(), CC_ALIGN_CENTER, buf);
		if (sel) {
			const cc_color_t a = ui_ink();
			cc_r_tri(bx + 36, by - 8, a, bx + 48, by - 8, a, bx + 42, by - 14, a);
			cc_r_tri(bx + 36, by + 64, a, bx + 48, by + 64, a, bx + 42, by + 70, a);
		}
		if (i < 3)
			cc_r_circle(bx + 98, by + 44, 3.0f, ui_ink(), ui_ink());
	}
	const cc_peer_view_t *v = ui_peer_view();
	if (v->online)
		cc_fmt(buf, sizeof buf, "THIS CONSOLE: %s @ %s  \xE2\x80\xA2  PORT %u", v->my_handle[0] ? v->my_handle : "ME",
			v->my_ip_text, (unsigned)CC_PEER_PORT);
	else
		snprintf(buf, sizeof buf, "NETWORK OFFLINE  \xE2\x80\xA2  PORT %u", (unsigned)CC_PEER_PORT);
	ui_label(CC_FONT_M14, x + 24, y + 166, buf);
	if (ui_kbd_busy())
		cc_txt(CC_FONT_M14, x + 24, y + 188, ui_tc(0x2E7A1E, 1.0f, 0x9EE05A, 1.0f), "On-screen keyboard open...");
	else if (ui->ip_msg[0])
		cc_txt(CC_FONT_M14, x + 24, y + 188, ui_tc(0xB4401C, 1.0f, 0xF0A060, 1.0f), ui->ip_msg);
	w_divider(x + 16, y + 212, w - 32);
	ui_label(CC_FONT_M14, x + 24, y + 232, "D-PAD");
	static const ui_legend_t k_leg[] = {
		{ GLYPH_LT_RT, "-/+10", 0, 0 }, { GLYPH_Y, "Keyboard", 0, 0 }, { GLYPH_A, "Add Console", 0, 0 },
		{ GLYPH_B, "Cancel", 0, 0 },
	};
	w_legend_size(9.0f);
	ui_label(CC_FONT_R14, x + 72, y + 232, "Octet / Value");
	ui_legend_run(k_leg, 4, x + 172, y + 238, 14, CC_FONT_R14, ui_ink(), ui_ink_shadow());
	w_legend_size(0);
}

// --- Modal dispatch ----------------------------------------------------------------------------------------------

void ui_modals_update(cc_ui_t *ui, float dt)
{
	(void)dt;
	if (!ui_kbd_busy())
		return;
	char text[64];
	const int r = ui_kbd_poll(text, sizeof text);
	if (r == 0)
		return;
	if (ui->ip_open) {
		if (r > 0 && text[0]) {
			ip_from_text(ui, text);
			ip_submit(ui, text); // the typed text, port included
		}
	} else if (ui->meta_open && r > 0 && text[0]) {
		snprintf(ui->meta_title, sizeof ui->meta_title, "%s", text);
	}
}

void ui_modals_draw(const cc_ui_t *ui)
{
	if (!ui->ip_open && !ui->meta_open && !ui->pick_open)
		return;
	cc_r_reset_layer();
	if (ui->pick_open)
		pick_draw(ui);
	if (ui->meta_open)
		meta_draw(ui);
	if (ui->ip_open)
		ip_draw(ui);
}
