// ColdChromeBox360 - the UI texture atlas (ui_blades).
//
// One 1024x1024 A8R8G8B8 texture, built once on the CPU at start-up and uploaded once:
//   rows 0..CC_FONT_ATLAS_H-1   baked Roboto glyph coverage (src/ui/font_data.h), white RGB
//   below that                  an opaque white block (what untextured geometry samples),
//                               the glow sprites (Gaussian blob, blurred rounded square),
//                               the chrome orb, and 32x32 icons drawn by a tiny supersampling
//                               rasteriser (so icons are anti-aliased and tintable).
// Everything the UI draws samples this texture, so the renderer never changes texture state.
// No Microsoft artwork: the orb is a generic chrome sphere, the icons are simple geometry.
#ifndef CC_UI_ATLAS_H
#define CC_UI_ATLAS_H

#include <stdbool.h>
#include <stdint.h>

enum {
	CC_ATLAS_W = 1024,
	CC_ATLAS_H = 1024,
	CC_ICON_CELL = 32,
};

typedef enum {
	CC_ICON_NOTE = 0,   // Song Player
	CC_ICON_GRID,       // Sequencer
	CC_ICON_DRUM,       // Drum Synths
	CC_ICON_CRATE,      // Crate Digger
	CC_ICON_LIST,       // Arranger
	CC_ICON_PEOPLE,     // Community
	CC_ICON_UNDO,
	CC_ICON_REDO,
	CC_ICON_COPY,
	CC_ICON_PASTE,
	CC_ICON_SAVE,
	CC_ICON_RESET,
	CC_ICON_WARNING,
	CC_ICON_FOLDER,
	CC_ICON_FILE,
	CC_ICON_WAVE,
	CC_ICON_DISC,
	CC_ICON_CALENDAR,
	CC_ICON_GLOBE,
	CC_ICON_PLAY,
	CC_ICON_STOP,
	CC_ICON_PAUSE,
	CC_ICON_GAMEPAD,
	CC_ICON_GEAR,
	CC_ICON_SKULL,
	CC_ICON_HELMET,
	CC_ICON_STAR,
	CC_ICON_STAR_OUTLINE,
	CC_ICON_STAR_HALF,
	CC_ICON_CHECKBOX_X,
	CC_ICON_CHEVRON,
	CC_ICON_TURNTABLE,
	CC_ICON_DOT,         // anti-aliased filled circle (status dots, LEDs)
	CC_ICON_RING,        // anti-aliased circle outline
	CC_ICON_SIGNAL,      // signal-strength bars
	CC_ICON_COUNT,
} cc_icon_t;

typedef enum {
	CC_SPRITE_WHITE = 0, // opaque white; solid geometry samples its centre
	CC_SPRITE_BLOB,      // radial Gaussian (glow_disc)
	CC_SPRITE_GLOWSQ,    // blurred rounded square for 9-slice glows and shadows
	CC_SPRITE_ORB,       // generic chrome sphere (logo badge), full colour
	CC_SPRITE_SHEEN,     // diagonal soft light streak (glass sheen, toast shimmer)
	CC_SPRITE_COUNT,
} cc_sprite_t;

typedef struct {
	uint16_t x, y, w, h; // texels
} cc_atlas_rect_t;

// Builds the atlas into its static CPU buffer (idempotent). Not real-time; start-up only.
void cc_atlas_build(void);
// 0xAARRGGBB words, row-major, CC_ATLAS_W x CC_ATLAS_H.
const uint32_t *cc_atlas_pixels(void);
cc_atlas_rect_t cc_atlas_icon(cc_icon_t icon);
cc_atlas_rect_t cc_atlas_sprite(cc_sprite_t sprite);
// The glow square's 9-slice layout (texels from its edge): falloff band, then corner radius.
enum {
	CC_GLOWSQ_SIZE = 64,
	CC_GLOWSQ_FALLOFF = 16,
	CC_GLOWSQ_RADIUS = 8,
};

#endif
