// ColdChromeBox360 - knob names and value text for the Drum Synths and Synth Rack blades
// (dsp_audio; called by the UI on Core 0, never by the render). Mirrors the parameter maps
// documented in dsp_808.h, dsp_909.h, dsp_drumkit.h, synth_*.h.
#include <stdio.h>

#include "audio_thread.h"
#include "dsp_common.h"

static const char *const k_drum_names[CC_TRACK_PARAMS] = {
	"TONE", "TUNING", "DECAY", "SNAP ATTACK", "PITCH ENV DEPTH", "PITCH ENV DECAY", "DRIVE/SATURATION",
	"BRIDGED-T RESONANCE", "ACCENT", "VCF CUTOFF", "NOISE/SNAPPY", "LEVEL", "HYBRID BLEND", "SYNTH VARIANT",
	"SAMPLE START", "VOICE",
};
static const char *const k_bass_names[CC_TRACK_PARAMS] = {
	"WAVE", "SUB LEVEL", "SUB OCTAVE", "FM GROWL", "DRIVE", "CUTOFF", "RESONANCE", "ENV MOD", "DECAY", "ACCENT",
	"GLIDE", "AMP DECAY", "TUNE", "FINE", "KEY TRACK", "GROWL RATIO",
};
static const char *const k_poly_names[CC_TRACK_PARAMS] = {
	"ENGINE", "OSC 1 WAVE", "OSC 2 WAVE", "DETUNE", "OSC MIX", "UNISON", "CUTOFF", "RESONANCE", "SLOPE",
	"FILTER ENV", "FILTER DECAY", "ATTACK", "DECAY", "SUSTAIN", "RELEASE", "CHORUS",
};
// FM E-PIANO reuses knobs 1..4 (synth_poly_keys.h).
static const char *const k_poly_fm_names[5] = { "ENGINE", "HARDNESS", "TREMOLO", "MOD TUNE", "TINE" };

const char *cc_engine_param_name_for(const cc_track_t *track, uint32_t t, uint32_t index)
{
	if (t == CC_TRACK_CHORD && track && track->params[0] > 0.55f && index < 5)
		return k_poly_fm_names[index];
	return cc_engine_param_name(t, index);
}
static const char *const k_lead_names[CC_TRACK_PARAMS] = {
	"WAVE", "DETUNE", "CUTOFF", "RESONANCE", "ENV AMOUNT", "ATTACK", "DECAY", "SUSTAIN", "RELEASE", "VIBRATO",
	"VIB RATE", "ARP MODE", "ARP RATE", "ARP OCTAVES", "ARP GATE", "GLIDE",
};
static const char *const k_waves[5] = { "SINE", "TRIANGLE", "SAW", "SQUARE", "SUPER-SAW" };
static const char *const k_arp_modes[5] = { "UP", "DOWN", "OFF", "UP/DOWN", "RANDOM" };
static const char *const k_arp_rates[3] = { "1/8", "1/16", "1/32" };

const char *cc_engine_param_name(uint32_t track, uint32_t index)
{
	if (index >= CC_TRACK_PARAMS)
		return "?";
	if (track < CC_DRUM_TRACKS)
		return k_drum_names[index];
	if (track == CC_TRACK_BASS)
		return k_bass_names[index];
	if (track == CC_TRACK_CHORD)
		return k_poly_names[index];
	if (track == CC_TRACK_LEAD)
		return k_lead_names[index];
	return "?";
}

static const char *fmt_hz(char *out, uint32_t n, float hz)
{
	if (hz >= 1000.0f)
		snprintf(out, n, "%.1f kHz", (double)(hz * 0.001f));
	else
		snprintf(out, n, "%d Hz", (int)(hz + 0.5f));
	return out;
}
static const char *fmt_s(char *out, uint32_t n, float s)
{
	if (s >= 1.0f)
		snprintf(out, n, "%.2fs", (double)s);
	else
		snprintf(out, n, "%dms", (int)(s * 1000.0f + 0.5f));
	return out;
}
static const char *fmt_pct(char *out, uint32_t n, float v)
{
	snprintf(out, n, "%d%%", (int)(v * 100.0f + 0.5f));
	return out;
}

const char *cc_engine_param_format(const cc_track_t *track, uint32_t t, uint32_t index, float v, char *out,
	uint32_t n)
{
	if (!out || n == 0)
		return "";
	v = cc_param_sane(v, 0.5f);
	const uint8_t kit = track ? track->kit : CC_KIT_808;
	if (t < CC_DRUM_TRACKS) {
		const cc_drum_voice_t voice = cc_drumkit_voice_for((uint8_t)t, track ? track->params[CC_DP_VOICE] : 0.5f);
		const bool kick = voice == CC_DRUM_KICK;
		switch (index) {
		case CC_DP_TUNING:
			if (kit == CC_KIT_USER_WAV) {
				snprintf(out, n, "%+d st", (int)cc_map_lin(v, -24.0f, 24.49f));
				return out;
			}
			if (kick)
				return fmt_hz(out, n, kit == CC_KIT_909 ? cc_map_exp(v, 40.0f, 90.0f) : cc_map_exp(v, 30.0f, 110.0f));
			return fmt_pct(out, n, cc_map_exp(v, 0.6f, 1.6f));
		case CC_DP_DECAY:
			if (kick)
				return fmt_s(out, n, kit == CC_KIT_909 ? cc_map_exp(v, 0.1f, 1.5f) : cc_map_exp(v, 0.05f, 2.0f));
			if (voice == CC_DRUM_CHAT)
				return fmt_s(out, n, cc_map_exp(v, 0.015f, 0.15f));
			if (voice == CC_DRUM_OHAT)
				return fmt_s(out, n, cc_map_exp(v, 0.12f, 1.2f));
			return fmt_s(out, n, cc_map_exp(v, 0.04f, 0.5f));
		case CC_DP_PENV_DECAY:
			return fmt_s(out, n, cc_map_exp(v, 0.004f, 0.2f));
		case CC_DP_CUTOFF:
			if (voice == CC_DRUM_KICK || voice == CC_DRUM_TOM_LO || voice == CC_DRUM_TOM_MID || voice == CC_DRUM_TOM_HI)
				return v >= 0.98f ? "OPEN" : fmt_hz(out, n, cc_map_exp(v, 40.0f, 16000.0f));
			if (v >= 0.47f && v <= 0.53f)
				return "BYPASS";
			if (v < 0.5f) {
				snprintf(out, n, "LP ");
				fmt_hz(out + 3, n > 3 ? n - 3 : 0, cc_map_exp(v * 2.0f, 400.0f, 20000.0f));
			} else {
				snprintf(out, n, "HP ");
				fmt_hz(out + 3, n > 3 ? n - 3 : 0, cc_map_exp((v - 0.5f) * 2.0f, 20.0f, 4000.0f));
			}
			return out;
		case CC_DP_LEVEL:
			return fmt_pct(out, n, v * 2.0f);
		case CC_DP_HYBRID:
			if (kit == CC_KIT_USER_WAV)
				return v > 0.75f ? "LOOP" : "ONE-SHOT";
			snprintf(out, n, "808 %d / 909 %d", (int)((1.0f - v) * 100.0f + 0.5f), (int)(v * 100.0f + 0.5f));
			return out;
		case CC_DP_VOICE:
			return cc_drum_voice_name(voice);
		default:
			return fmt_pct(out, n, v);
		}
	}
	if (t == CC_TRACK_BASS) {
		switch (index) {
		case 2:
			return v > 0.5f ? "-2 OCT" : "-1 OCT";
		case 5:
			return fmt_hz(out, n, cc_map_exp(v, 30.0f, 12000.0f));
		case 8:
			return fmt_s(out, n, cc_map_exp(v, 0.03f, 2.0f));
		case 10:
			return fmt_s(out, n, cc_map_exp(v, 0.005f, 0.5f));
		case 11:
			return v >= 0.99f ? "HOLD" : fmt_s(out, n, cc_map_exp(v, 0.05f, 8.0f));
		case 12:
			snprintf(out, n, "%+d st", (int)cc_map_lin(v, -12.0f, 12.49f));
			return out;
		case 13:
			snprintf(out, n, "%+d ct", (int)((v - 0.5f) * 100.0f));
			return out;
		case 15: {
			static const char *const r[3] = { "1:0.5", "1:1", "1:2" };
			return r[cc_map_choice(v, 3)];
		}
		default:
			return fmt_pct(out, n, v);
		}
	}
	if (t == CC_TRACK_CHORD) {
		const bool fm = track && track->params[0] > 0.55f;
		switch (index) {
		case 0:
			return v > 0.55f ? "FM E-PIANO" : "VA";
		case 1:
		case 2:
			return fm ? fmt_pct(out, n, v) : k_waves[cc_map_choice(v, 5)];
		case 6:
			return fmt_hz(out, n, cc_map_exp(v, 80.0f, 18000.0f));
		case 8:
			return v >= 0.5f ? "24 dB" : "12 dB";
		case 9:
			snprintf(out, n, "%+.1f oct", (double)((v - 0.5f) * 10.0f));
			return out;
		case 10:
		case 12:
			return fmt_s(out, n, cc_map_exp(v, 0.01f, 4.0f));
		case 11:
			return fmt_s(out, n, cc_map_exp(v, 0.001f, 4.0f));
		case 14:
			return fmt_s(out, n, cc_map_exp(v, 0.005f, 6.0f));
		default:
			return fmt_pct(out, n, v);
		}
	}
	if (t == CC_TRACK_LEAD) {
		switch (index) {
		case 0:
			return k_waves[cc_map_choice(v, 5)];
		case 2:
			return fmt_hz(out, n, cc_map_exp(v, 100.0f, 16000.0f));
		case 5:
			return fmt_s(out, n, cc_map_exp(v, 0.001f, 2.0f));
		case 6:
			return fmt_s(out, n, cc_map_exp(v, 0.01f, 4.0f));
		case 8:
			return fmt_s(out, n, cc_map_exp(v, 0.005f, 3.0f));
		case 10:
			snprintf(out, n, "%.1f Hz", (double)cc_map_exp(v, 0.5f, 10.0f));
			return out;
		case 11:
			return k_arp_modes[cc_map_choice(v, 5)];
		case 12:
			return k_arp_rates[cc_map_choice(v, 3)];
		case 13:
			snprintf(out, n, "%u OCT", 1u + cc_map_choice(v, 3));
			return out;
		case 15:
			return v < 0.02f ? "OFF" : fmt_s(out, n, cc_map_exp(v, 0.006f, 0.6f));
		default:
			return fmt_pct(out, n, v);
		}
	}
	return fmt_pct(out, n, v);
}
