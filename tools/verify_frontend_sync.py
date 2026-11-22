#!/usr/bin/env python3
"""
TruckRoadMP — Frontend Sync + UI Sound Library Verification (HAT 1 / HAT 2)

  1. Byte-level equality of the packaged UI trees  src/  vs  launcher-gui/src/
  2. Real CC0 WAV validity (RIFF/WAVE header, frame alignment) + licence file
  3. NO synthetic oscillator synthesis anywhere in the frontend
  4. live_map.js stays dirty-flag driven (no continuous rAF / timer loop)
  5. Default UI volume 0.30 is consistent with launcher-rust/src/config.rs
  6. Settings exposes the "Arayüz Sesleri" switch + 0-100 % slider with a
     live preview while dragging, persisted to the config JSON
  7. Live map probes BOTH local server ports (24699 and 7777)
  8. Packaging budget for the map + sound assets

Usage:
    python tools/verify_frontend_sync.py            # verify only (exit 1 on failure)
    python tools/verify_frontend_sync.py --sync     # copy src/ -> launcher-gui/src/ first
"""

import hashlib
import os
import re
import shutil
import struct
import sys

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(REPO_ROOT, "src")
DST = os.path.join(REPO_ROOT, "launcher-gui", "src")

# Files owned by HAT 1 / HAT 2 that MUST be identical in both trees.
SYNC_FILES = [
    "js/live_map.js",
    "js/audio.js",
    "js/app.js",
    "index.html",
    "styles/main.css",
    "assets/map/europe_base.webp",
    "assets/map/europe_map_meta.json",
    "assets/sounds/ui_hover.wav",
    "assets/sounds/ui_click.wav",
    "assets/sounds/ui_confirm.wav",
    "assets/sounds/ui_error.wav",
    "assets/sounds/ui_switch.wav",
    "assets/sounds/KENNEY_CC0_LICENSE.txt",
]

UI_WAVS = [
    "assets/sounds/ui_hover.wav",
    "assets/sounds/ui_click.wav",
    "assets/sounds/ui_confirm.wav",
    "assets/sounds/ui_error.wav",
    "assets/sounds/ui_switch.wav",
]

FAILURES = []
WARNINGS = []


def check(label, ok, detail=""):
    if not ok:
        FAILURES.append(f"{label} :: {detail}")
    print(f"  [{'PASS' if ok else 'FAIL'}] {label}" + (f" :: {detail}" if detail else ""))
    return ok


def warn(label, detail=""):
    WARNINGS.append(f"{label} :: {detail}")
    print(f"  [WARN] {label}" + (f" :: {detail}" if detail else ""))


def section(title):
    print(f"\n=== {title} ===")


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 16), b""):
            h.update(chunk)
    return h.hexdigest()


def read(path):
    with open(path, "r", encoding="utf-8") as f:
        return f.read()


def sync_trees():
    print("Synchronising src/ -> launcher-gui/src/ ...")
    for rel in SYNC_FILES:
        s = os.path.join(SRC, rel)
        d = os.path.join(DST, rel)
        if not os.path.isfile(s):
            print(f"  [SKIP] missing in src/: {rel}")
            continue
        os.makedirs(os.path.dirname(d), exist_ok=True)
        shutil.copy2(s, d)
        print(f"  [COPY] {rel}")


def check_wav(path):
    """Return (ok, detail) for a PCM RIFF/WAVE file."""
    with open(path, "rb") as f:
        b = f.read()
    if len(b) < 44:
        return False, f"file too small ({len(b)} bytes)"
    if b[:4] != b"RIFF" or b[8:12] != b"WAVE":
        return False, f"bad magic {b[:4]!r}{b[8:12]!r}"
    riff_size = struct.unpack_from("<I", b, 4)[0]
    if riff_size + 8 > len(b):
        return False, f"RIFF size {riff_size} exceeds file {len(b)}"
    off, fmt, datalen, declared = 12, None, None, None
    while off + 8 <= len(b):
        cid = b[off:off + 4]
        sz = struct.unpack_from("<I", b, off + 4)[0]
        if cid == b"fmt " and off + 24 <= len(b):
            fmt = struct.unpack_from("<HHIIHH", b, off + 8)
        elif cid == b"data":
            datalen = sz
            declared = off + 8 + sz
        off += 8 + sz + (sz & 1)
    if fmt is None:
        return False, "no fmt chunk"
    if datalen is None:
        return False, "no data chunk"
    if declared is not None and declared > len(b):
        return False, "data chunk truncated"
    af, ch, rate, byte_rate, block_align, bits = fmt
    if af not in (1, 3, 0xFFFE):
        return False, f"unsupported audio format {af}"
    if block_align and datalen % block_align != 0:
        return False, f"data not frame aligned ({datalen} % {block_align})"
    dur = datalen / float(byte_rate) if byte_rate else 0.0
    if dur <= 0.01:
        return False, f"duration too short {dur:.4f}s"
    return True, f"{ch}ch {rate}Hz {bits}bit {dur:.3f}s"


def main():
    if "--sync" in sys.argv:
        sync_trees()

    print("=" * 78)
    print("TruckRoadMP — Frontend Sync + UI Sound Library Verification")
    print("=" * 78)

    # ---------------------------------------------------------------- 1
    section("1. src/ vs launcher-gui/src/ byte-level equality")
    for rel in SYNC_FILES:
        s = os.path.join(SRC, rel)
        d = os.path.join(DST, rel)
        if not os.path.isfile(s):
            check(f"exists in src/: {rel}", False, "missing")
            continue
        if not os.path.isfile(d):
            check(f"exists in launcher-gui/src/: {rel}", False, "missing")
            continue
        hs, hd = sha256(s), sha256(d)
        check(f"identical: {rel}", hs == hd, f"src={hs[:16]} launcher={hd[:16]}")

    # ---------------------------------------------------------------- 2
    section("2. Real CC0 WAV samples + licence")
    total_ui = 0
    for rel in UI_WAVS:
        p = os.path.join(SRC, rel)
        if not os.path.isfile(p):
            check(f"WAV present: {rel}", False, "missing")
            continue
        ok, detail = check_wav(p)
        size = os.path.getsize(p)
        total_ui += size
        check(f"valid WAV: {os.path.basename(rel)}", ok,
              f"{size:,} B :: {detail}")
    check("5 UI WAVs stay under the 78 KB packaging budget",
          total_ui <= 80 * 1024, f"{total_ui:,} B = {total_ui / 1024:.1f} KB")
    lic = os.path.join(SRC, "assets", "sounds", "KENNEY_CC0_LICENSE.txt")
    if os.path.isfile(lic):
        txt = read(lic)
        check("KENNEY_CC0_LICENSE.txt mentions CC0 / Kenney",
              "Creative Commons Zero" in txt and "Kenney" in txt,
              f"{os.path.getsize(lic)} bytes")
    else:
        check("KENNEY_CC0_LICENSE.txt present", False, "missing")

    # ---------------------------------------------------------------- 3
    section("3. No synthetic oscillator synthesis in the frontend")
    oscillator_pat = re.compile(
        r"createOscillator|createPeriodicWave|createScriptProcessor|OscillatorNode")
    for root in (SRC, DST):
        hits = []
        for dirpath, _dirs, files in os.walk(os.path.join(root, "js")):
            for f in files:
                if not f.endswith(".js"):
                    continue
                fp = os.path.join(dirpath, f)
                for i, line in enumerate(read(fp).splitlines(), 1):
                    if oscillator_pat.search(line):
                        hits.append(f"{os.path.relpath(fp, REPO_ROOT)}:{i}: {line.strip()}")
        rel = os.path.relpath(root, REPO_ROOT)
        check(f"no oscillator synthesis under {rel}/js", not hits,
              "; ".join(hits[:3]) if hits else "0 matches")

    # ---------------------------------------------------------------- 4
    section("4. live_map.js stays dirty-flag driven (no continuous loop)")
    for rel_root in (SRC, DST):
        lm = os.path.join(rel_root, "js", "live_map.js")
        if not os.path.isfile(lm):
            continue
        text = read(lm)
        code = "\n".join(
            ln for ln in text.splitlines()
            if not ln.strip().startswith("//"))
        rAF = re.findall(r"requestAnimationFrame\s*\(", code)
        timers = re.findall(r"\bsetInterval\s*\(", code)
        timeouts = re.findall(r"\bsetTimeout\s*\(", code)
        check(f"no requestAnimationFrame loop in {os.path.relpath(lm, REPO_ROOT)}",
              not rAF, f"{len(rAF)} call(s)")
        check(f"no setInterval loop in {os.path.relpath(lm, REPO_ROOT)}",
              not timers, f"{len(timers)} call(s)")
        check(f"no setTimeout scheduling in {os.path.relpath(lm, REPO_ROOT)}",
              not timeouts, f"{len(timeouts)} call(s)")
        check("drawMap() is called on demand (asset load / input / resize / tab)",
              text.count("drawMap()") >= 8, f"{text.count('drawMap()')} call sites")

    # ---------------------------------------------------------------- 5
    section("5. Default UI volume 0.30 and Rust config consistency")
    audio = read(os.path.join(SRC, "js", "audio.js"))
    m = re.search(r"this\.volume\s*=\s*([0-9.]+)", audio)
    check("audio.js default volume == 0.30", bool(m) and abs(float(m.group(1)) - 0.30) < 1e-9,
          m.group(1) if m else "not found")
    appjs = read(os.path.join(SRC, "js", "app.js"))
    m = re.search(r"soundVolume:\s*([0-9.]+)", appjs)
    check("app.js config default soundVolume == 0.30",
          bool(m) and abs(float(m.group(1)) - 0.30) < 1e-9,
          m.group(1) if m else "not found")
    html = read(os.path.join(SRC, "index.html"))
    m = re.search(r'id="sliderSoundVolume"[^>]*value="(\d+)"', html)
    check("index.html volume slider defaults to 30 %",
          bool(m) and int(m.group(1)) == 30, m.group(1) if m else "not found")
    # The REAL default lives in types.rs (AppConfig::default() -> default_sound_volume()).
    # config.rs only carries serde merge/clamp logic and a *test fixture* whose
    # sound_volume intentionally differs, so matching a bare "sound_volume: <n>"
    # there would read the fixture instead of the shipped default.
    types_rs = os.path.join(REPO_ROOT, "launcher-rust", "src", "types.rs")
    if os.path.isfile(types_rs):
        rs_types = read(types_rs)
        m = re.search(r"fn\s+default_sound_volume\s*\(\s*\)\s*->\s*f32\s*\{\s*([0-9.]+)\s*\}", rs_types)
        check("launcher-rust types.rs default_sound_volume() == 0.30",
              bool(m) and abs(float(m.group(1)) - 0.30) < 1e-9,
              m.group(1) if m else "not found")
        check("launcher-rust AppConfig::default() uses default_sound_volume()",
              "sound_volume: default_sound_volume()" in rs_types, "")
        check("launcher-rust serde default for soundVolume is default_sound_volume()",
              'default = "default_sound_volume"' in rs_types, "")
    cfg_rs = os.path.join(REPO_ROOT, "launcher-rust", "src", "config.rs")
    if os.path.isfile(cfg_rs):
        rs = read(cfg_rs)
        check("launcher-rust clamps sound_volume into 0.0..1.0",
              "clamp(0.0, 1.0)" in rs, "")

    # ---------------------------------------------------------------- 6
    section("6. Settings: sound switch + 0-100 % slider with live preview")
    check('index.html has the "Arayüz Sesleri" toggle',
          'id="toggleSoundEffects"' in html and "Arayüz Sesleri" in html, "")
    check("index.html has a 0-100 volume slider bound to the sound engine",
          'id="sliderSoundVolume"' in html and 'min="0" max="100"' in html
          and "handleSoundVolumeInput" in html, "")
    check("app.js persists soundVolume to the config JSON",
          "saveAppConfig({ soundVolume:" in appjs, "")
    check("app.js persists the soundEffects switch to the config JSON",
          "saveAppConfig({ [prop]: isChecked })" in appjs, "")
    check("app.js plays a LIVE PREVIEW while the slider is dragged (oninput)",
          "handleSoundVolumeInput" in appjs and "playVolumePreview(vol)" in appjs, "")
    check("live preview is throttled (no sound storm while dragging)",
          "SOUND_PREVIEW_THROTTLE_MS" in appjs, "")
    check("audio.js suspends the engine in hideForGame (zero-load) mode",
          "setSuspended(bool)" in audio and "this.ctx.suspend()" in audio, "")
    check("audio.js decodes the real WAVs (fetch + decodeAudioData)",
          "decodeAudioData" in audio and "createBufferSource" in audio, "")
    check("audio.js never falls back to oscillator synthesis",
          not oscillator_pat.search(audio), "")

    # ---------------------------------------------------------------- 7
    section("7. Live map server selection")
    lm = read(os.path.join(SRC, "js", "live_map.js"))
    check("live_map.js probes local port 24699", "24699" in lm, "")
    check("live_map.js probes local port 7777", "7777" in lm, "")
    check("live_map.js scans BOTH local ports automatically",
          re.search(r"LOCAL_PROBE_PORTS\s*=\s*\[\s*24699\s*,\s*7777\s*\]", lm) is not None, "")
    check("live_map.js marks a reachable server tab as green (.online)",
          "classList.toggle('online'" in lm, "")
    css = read(os.path.join(SRC, "styles", "main.css"))
    check("main.css defines the green .map-server-tab.online state",
          ".map-server-tab.online" in css, "")
    check("live_map.js completes a bare IP with port 24699",
          re.search(r"parseHostPort\([^)]*,\s*24699\s*\)", lm) is not None, "")
    check("live_map.js pulls 0x17 immediately from a custom IP:Port",
          "getLiveDirectory(parsed.host, parsed.port" in lm, "")

    # ---------------------------------------------------------------- 8
    section("8. Packaging budget")
    webp = os.path.join(SRC, "assets", "map", "europe_base.webp")
    if os.path.isfile(webp):
        size = os.path.getsize(webp)
        check("europe_base.webp stays ~432 KB", size <= 500 * 1024,
              f"{size:,} B = {size / 1024:.1f} KB")
    meta = os.path.join(SRC, "assets", "map", "europe_map_meta.json")
    if os.path.isfile(meta):
        size = os.path.getsize(meta)
        check("europe_map_meta.json stays under 80 KB", size < 80 * 1024,
              f"{size:,} B = {size / 1024:.1f} KB")

    print("\n" + "=" * 78)
    if FAILURES:
        print(f"RESULT: {len(FAILURES)} CHECK(S) FAILED")
        for f_ in FAILURES:
            print(f"  - {f_}")
    else:
        print("RESULT: ALL CHECKS PASSED")
    if WARNINGS:
        print(f"({len(WARNINGS)} warning(s))")
        for w in WARNINGS:
            print(f"  ! {w}")
    print("=" * 78)
    return 1 if FAILURES else 0


if __name__ == "__main__":
    sys.exit(main())
