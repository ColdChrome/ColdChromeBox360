#!/usr/bin/env python3
"""Converts tools/preview's PPM frames to PNG and builds side-by-side comparison sheets against the
reference renders in ui_concepts/ (ui_blades).

    python3 tools/preview/render_preview.py build/preview [--docs]

--docs also copies the light/dark screen PNGs into docs/preview/ for the README table.
"""
import glob
import os
import shutil
import sys

from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
REFS = {
    "01_sequencer": "01_SEQUENCER_BLADE.png",
    "02_crate_digger": "02_CRATE_DIGGER_BLADE.png",
    "03_song_player": "03_SONG_PLAYER_RIPPER_BLADE.png",
    "04_drum_synths": "04_DRUM_SYNTHS_BLADE.png",
    "05_arranger": "05_ARRANGER_BLADE.png",
    "06_community_hub": "06_SYNTH_RACK_BLADE_v1.png",
    "08_synth_rack": "08_QUICK_MENU_UNDO_REDO_v1.png",
    "09_community": "09_QUICK_MENU_UNDO_REDO_v2.png",
    "11_quick_menu": ("10_COMMUNITY_BLADE_v2.png", "11_BACKGROUND_EXTRACTION_TOAST_AND_QUICK_MENU.png"),
    "12_media_vault": "12_MEDIA_VAULT_LAUNCHER_BLADE.png",
}


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else "build/preview"
    docs = "--docs" in sys.argv
    for ppm in sorted(glob.glob(os.path.join(out, "*.ppm"))):
        png = ppm[:-4] + ".png"
        img = Image.open(ppm).convert("RGB")
        img.save(png)
        base = os.path.basename(ppm)[:-4]
        name, theme = base.rsplit("_", 1)
        ref = REFS.get(name)
        if isinstance(ref, tuple):  # (light reference, dark reference)
            ref = ref[1] if theme == "dark" else ref[0]
        if ref and os.path.exists(os.path.join(ROOT, "ui_concepts", ref)):
            r = Image.open(os.path.join(ROOT, "ui_concepts", ref)).convert("RGB").resize((1280, 720), Image.LANCZOS)
            sheet = Image.new("RGB", (1280, 1440))
            sheet.paste(r, (0, 0))
            sheet.paste(img, (0, 720))
            sheet.save(os.path.join(out, f"compare_{base}.png"))
        if docs:
            os.makedirs(os.path.join(ROOT, "docs", "preview"), exist_ok=True)
            shutil.copy(png, os.path.join(ROOT, "docs", "preview", os.path.basename(png)))
        os.remove(ppm)
    print(f"previews in {out}/")


if __name__ == "__main__":
    main()
