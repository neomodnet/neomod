#!/usr/bin/env python3
"""headless UI test runner: pipes each scripts/*.txt into the binary, checks UITEST
assertions and (when a golden exists) diffs the uitrace event log.

usage:
  run.py [script-name ...]        run the named scripts (no args = run all)
  run.py --record [...]           (re)record golden traces instead of checking
  run.py --bin /path/to/neomod    use a specific binary
  run.py -j N                     run N scripts at a time (default: half the cpus)
  run.py --no-gl                  use the automatic renderer on linux too (e.g. to test SDL_gpu)

the binary is autodiscovered as the most recently built <repo>/*/dist/bin-*/neomod (neomod.exe on
windows); --bin or the NEOMOD_BIN env var override it, and a neomod.exe given there runs under wine
elsewhere. --record or RECORD_GOLDEN=1 records goldens.

read-only fixtures (uitest_osu_folder*, uitest_import) live next to the binary, since the scripts
reference them relative to it; everything a run writes (cfg, dbs, the maps/ drop-zone, skins,
screenshots, logs) goes to a data dir of its own, out/data/<script>, made anew for each run, so
no run touches the install dir's state or sees another run's.
"""

import argparse
import concurrent.futures
import difflib
import hashlib
import os
import re
import shlex
import shutil
import struct
import subprocess
import sys
import time
import wave
import zipfile
import zlib
from pathlib import Path

import pixelprobe

TESTS_DIR = Path(__file__).resolve().parent
REPO_ROOT = TESTS_DIR.parents[1]
SCRIPTS_DIR = TESTS_DIR / "scripts"
GOLDEN_DIR = TESTS_DIR / "golden"
PROBES_DIR = TESTS_DIR / "probes"
OUT_DIR = TESTS_DIR / "out"
DATA_DIR = OUT_DIR / "data"
# a script that runs longer than this hangs
TIMEOUT_SECS = 300
# the renderer "Automatic" comes to on this host (r_renderer's value, the options' name for it), which scripts write as
# {renderer} and {renderer_name}
RENDERER, RENDERER_NAME = {"darwin": ("metal", "Metal"), "win32": ("direct3d12", "Direct3D 12")}.get(
    sys.platform, ("vulkan", "Vulkan")
)


def find_binary(explicit):
    """resolve the neomod binary: explicit override, else most recently built one."""
    if explicit:
        p = Path(explicit).expanduser().resolve()
        if not (p.is_file() and os.access(p, os.X_OK)):
            sys.exit(f"error: binary not found or not executable: {p}")
        return p
    name = "neomod.exe" if os.name == "nt" else "neomod"
    candidates = sorted(
        (p for p in REPO_ROOT.glob(f"*/dist/bin-*/{name}") if os.access(p, os.X_OK)),
        key=lambda p: p.stat().st_mtime,
        reverse=True,
    )
    if not candidates:
        sys.exit(
            f"error: no {name} under {REPO_ROOT}/*/dist/bin-*/ "
            "(build one, set NEOMOD_BIN, or pass --bin)"
        )
    chosen = candidates[0]
    note = "" if len(candidates) == 1 else f" (most recent of {len(candidates)}; --bin to override)"
    print(f"using {chosen.relative_to(REPO_ROOT)}{note}")
    return chosen


def beatmap(title, version, audio, n_objects, set_id=-1, level=0):
    """minimal v14 .osu: metadata + n_objects evenly-spaced circles (500ms apart). a level from 1 to 9 makes them
    jumps instead, wider and faster with each level (so a higher level has more stars)."""
    lines = [
        "osu file format v14",
        "",
        "[General]",
        f"AudioFilename: {audio}",
        "Mode: 0",
        "",
        "[Metadata]",
        f"Title:{title}",
        "Artist:UITest",
        "Creator:uitest",
        f"Version:{version}",
        "BeatmapID:0",
        f"BeatmapSetID:{set_id}",
        "",
        "[Difficulty]",
        "HPDrainRate:5",
        "CircleSize:4",
        "OverallDifficulty:5",
        "ApproachRate:5",
        "SliderMultiplier:1.4",
        "SliderTickRate:1",
        "",
        "[TimingPoints]",
        "0,500,4,2,0,100,1,0",
        "",
        "[HitObjects]",
    ]
    t = 1000
    for i in range(n_objects):
        x = 256 + (20 * level if i % 2 else -20 * level)
        lines.append(f"{x},192,{t},1,0,0:0:0:0:")
        t += 500 - 40 * level
    return "\n".join(lines) + "\n"


def png(path, width, height, rgb):
    """a solid-colour RGB PNG."""
    rows = b"".join(b"\x00" + bytes(rgb) * width for _ in range(height))

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)

    header = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


def maps_set(datadir, folder, set_id, n_diffs, age_days=0):
    """a raw beatmapset folder in the data dir's maps/ drop-zone (metadata-only diffs, last modified age_days ago),
    for the '# uitest-maps:' directive."""
    d = datadir / "maps" / folder
    d.mkdir(parents=True, exist_ok=True)
    mtime = time.time() - age_days * 86400
    for i in range(1, n_diffs + 1):
        f = d / f"diff{i:02d}.osu"
        f.write_bytes(beatmap(f"UITest {folder}", f"diff {i:02d}", "none.mp3", i, set_id).encode())
        os.utime(f, (mtime, mtime))
    return d


def maps_diffs(datadir, folder, title, diffs):
    """a raw beatmapset folder in the data dir's maps/ drop-zone with one difficulty per (version, level), see
    beatmap(), for the '# uitest-diffs:' directive."""
    d = datadir / "maps" / folder
    d.mkdir(parents=True, exist_ok=True)
    for version, level in diffs:
        (d / f"{version}.osu").write_bytes(beatmap(title, version, "none.mp3", 40, level=level).encode())
    return d


def osu_str(s):
    """osu!'s serialized string (.db files): 0x00 for an empty one, else 0x0b, the uleb128 byte length and utf-8"""
    if not s:
        return b"\x00"
    data, n, length = s.encode(), len(s.encode()), bytearray()
    while True:
        length.append((n & 0x7F) | (0x80 if n > 0x7F else 0))
        n >>= 7
        if not n:
            break
    return b"\x0b" + bytes(length) + data


def stable_install(osu_dir, folder, set_id, n_diffs, offsets):
    """an osu!stable install: Songs/<folder>/ with the diffs maps_set() makes for the same arguments, and an osu!.db
    listing them as stable would (diff i with the local offset offsets[i], if any)"""
    songs = osu_dir / "Songs" / folder
    songs.mkdir(parents=True, exist_ok=True)
    entries = b""
    for i in range(1, n_diffs + 1):
        name, version = f"diff{i:02d}.osu", f"diff {i:02d}"
        (songs / name).write_bytes(beatmap(f"UITest {folder}", version, "none.mp3", i, set_id).encode())
        md5 = hashlib.md5((songs / name).read_bytes()).hexdigest()
        length = 1000 + 500 * (i - 1)
        # artist, title (each with its unicode one), creator, version, audio, md5, file
        e = b"".join(osu_str(s) for s in ("UITest", "", f"UITest {folder}", "", "uitest", version, "none.mp3", md5, name))
        e += struct.pack("<BHHHq", 4, i, 0, 0, 0)  # ranked, circles, sliders, spinners, modification time
        e += struct.pack("<ffffd", 5, 4, 5, 5, 1.4)  # AR, CS, HP, OD, slider multiplier
        e += struct.pack("<IIII", 0, 0, 0, 0)  # star ratings per mode
        e += struct.pack("<III", length // 1000, length, 0)  # drain time, length, preview time
        e += struct.pack("<I", 1) + struct.pack("<dd?", 500.0, 0.0, True)  # timing points
        e += struct.pack("<iiI", 0, set_id, 0) + bytes(4)  # map id, set id, thread id, grades
        e += struct.pack("<hfB", offsets.get(i, 0), 0.7, 0)  # local offset, stack leniency, mode
        e += osu_str("") + osu_str("") + struct.pack("<h", 0) + osu_str("")  # source, tags, online offset, title font
        e += struct.pack("<?q?", True, 0, False) + osu_str(folder)  # unplayed, last played, osz2, folder
        e += struct.pack("<Q", 0) + bytes(5) + struct.pack("<IB", 0, 0)  # last online check, flags, last edit, mania
        entries += e
    header = struct.pack("<II?q", 20250108, 1, True, 0) + osu_str("uitest") + struct.pack("<I", n_diffs)
    (osu_dir / "osu!.db").write_bytes(header + entries + struct.pack("<I", 0))


def script_directives(text):
    """'# uitest-<key>: <value>' lines in a script's leading comment block:
    maps: '<folder>|<set_id>|<n_diffs>[|<age in days>]' provisions maps/<folder>/ before the run, its files last
          modified that long ago (default now)
    diffs: '<folder>|<title>|<version>:<level> ...' provisions maps/<folder>/ with difficulties of a level from 1 to
           9 each, which orders them by stars
    renderer: 'automatic' starts the script without the -gl that linux runs get by default
    args: extra binary argv (e.g. an .osz path relative to the bin dir, imported like a drag/drop)
    datadir: 'empty' starts the script on an empty data dir, without what seed_datadir() puts there
    copy: '<source>|<path>' copies a fixture file (relative to the bin dir) into the data dir before the run
    file: '<path>|<line>|<line>...' writes a fixture file (relative to the data dir) before the run; backslash
          escapes (\\x01) write raw bytes
    png: '<path>|<width>x<height>|<RRGGBB>' writes a solid-colour PNG (relative to the data dir) before the run, e.g. a
         skin image
    cfg: '[<file>|]<convar> <value>' is what osu.cfg (or cfg/<file>) has to hold for the convar after the run ('-' = no
         line at all)
    log: '<count> <text>' is how many lines of the log have to contain the text (0 = none)
    unchanged: a fixture directory (relative to the bin dir) the run must leave byte for byte as it was
    xfail: a known failure that planned work fixes: the script is reported as XFAIL as long as every
           failed assert line contains (one of) the given text(s), any other failure still fails it, and
           it fails once it passes (so the directive gets removed together with the fix)"""
    out = {}
    for ln in text.splitlines():
        if not ln.startswith("#"):
            break
        m = re.match(r"#\s*uitest-(\w+):\s*(.*)", ln)
        if m:
            out.setdefault(m.group(1), []).append(m.group(2).strip())
    return out


def tree_digest(root):
    """every file under root (relative path -> md5), for '# uitest-unchanged:'"""
    return {str(p.relative_to(root)): hashlib.md5(p.read_bytes()).hexdigest() for p in sorted(root.rglob("*")) if p.is_file()}


def cfg_checks(datadir, specs):
    """check the '# uitest-cfg:' expectations against the saved configs; returns CFG OK/FAIL log lines."""
    saved = {}
    lines = []
    for spec in specs:
        name, sep, rest = spec.partition("|")
        if not sep:
            name, rest = "osu.cfg", spec
        if name not in saved:
            saved[name] = {}
            cfg = datadir / "cfg" / name
            if cfg.is_file():
                for ln in cfg.read_text(encoding="utf-8").splitlines():
                    key, _, value = ln.strip().partition(" ")
                    if key and not key.startswith(("#", "//")):
                        saved[name][key] = value.strip()
        key, _, expected = rest.partition(" ")
        expected = expected.strip()
        actual = saved[name].get(key, "-")
        result = "OK" if actual == expected else "FAIL"
        where = key if name == "osu.cfg" else f"{name}:{key}"
        lines.append(f"CFG {result} {where} expected='{expected}' actual='{actual}'")
    return lines


def seed_datadir(datadir):
    """what every script's data dir starts with, unless the script asks for an empty one."""
    # the skins dropdown only opens if at least one skin folder exists
    # (skins_dropdown relies on the deterministic "default" + "UITestSkin" item pair)
    (datadir / "skins" / "UITestSkin").mkdir(parents=True)
    # element names and texts are translated: without a language the game follows the host one.
    # the engine gui (console) follows the host display scale unless high dpi is off
    (datadir / "cfg").mkdir()
    (datadir / "cfg" / "engine.cfg").write_bytes(b"language en\nwin_highdpi 0\n")
    # without an osu.cfg the first start imports the settings and collections of the host's McOsu and osu!stable, and
    # without a folder in it the menu music (and a database load before the script sets one) comes from the host's maps
    (datadir / "cfg" / "osu.cfg").write_bytes(b"osu_folder uitest_osu_folder\n")


def provision_fixtures(bindir):
    """create the read-only test fixtures next to the binary (the scripts reference them relative to it)."""
    # the empty osu folder keeps songbrowser db loads empty and machine-independent
    (bindir / "uitest_osu_folder").mkdir(parents=True, exist_ok=True)

    # carousel fixture: ONE beatmapset with 20 diffs makes the carousel scrollable AND
    # keeps the boot selection deterministic (selectRandomBeatmap skips prand() for a single
    # set), so goldens stay stable without seeding the rng. metadata only (the referenced
    # audio file deliberately doesn't exist)
    full_songs = bindir / "uitest_osu_folder_full" / "Songs" / "uitest set"
    if not full_songs.is_dir():
        full_songs.mkdir(parents=True)
        for i in range(1, 21):
            (full_songs / f"diff{i:02d}.osu").write_bytes(
                beatmap("UITest Map", f"diff {i:02d}", "none.mp3", i).encode()
            )

    # play-mode fixture: ONE set with ONE PLAYABLE map. unlike the carousel fixture above, this
    # has REAL (silent) audio so the map actually starts instead of hanging forever on
    # "Loading..." (a missing/empty AudioFilename never resolves). ~30s of evenly-spaced circles
    # gives a wide mid-play window for the play-mode pins; single set+diff keeps the boot
    # selection deterministic. the pins run mod_nofail 1 so missed circles don't end the map.
    play_songs = bindir / "uitest_osu_folder_play" / "Songs" / "play set"
    if not play_songs.is_dir():
        play_songs.mkdir(parents=True)
        # 35s of 8kHz 16-bit mono PCM silence (covers the whole map; SoLoud decodes WAV)
        with wave.open(str(play_songs / "silence.wav"), "wb") as w:
            w.setnchannels(1)
            w.setsampwidth(2)
            w.setframerate(8000)
            w.writeframes(b"\x00\x00" * (8000 * 35))
        (play_songs / "play.osu").write_bytes(beatmap("UITest Play", "play", "silence.wav", 60).encode())

    # an osu!stable install with an osu!.db: ONE set of two diffs ("uitest stable", set 456; diff 02 with a local
    # offset of 7 ms), made like '# uitest-maps: uitest stable|456|<n>' makes its folder in maps/
    stable = bindir / "uitest_osu_folder_stable"
    if not (stable / "osu!.db").is_file():
        stable_install(stable, "uitest stable", 456, 2, {2: 7})

    # .osz import fixtures (passed to the binary via '# uitest-args:', i.e. the drag/drop path):
    # a set with an id, the same set with one more diff (merges into the installed folder), a set
    # without any id (unsubmitted-style, named after the file) and an unsubmitted one whose name starts
    # with a number that isn't a set id
    imports = bindir / "uitest_import"
    imports.mkdir(exist_ok=True)
    for name, set_id, diffs, title in (
        ("set123.osz", 123, (1, 2), "UITest Set123"),
        ("set123_extra.osz", 123, (1, 2, 3), "UITest Set123"),
        ("idless.osz", -1, (1, 2), "UITest Idless"),
        ("07th Expansion - Import.osz", -1, (1,), "uitestsetidf"),
    ):
        if (imports / name).is_file():
            continue
        with zipfile.ZipFile(imports / name, "w", zipfile.ZIP_DEFLATED) as z:
            for i in diffs:
                z.writestr(f"diff{i:02d}.osu", beatmap(title, f"diff {i:02d}", "none.mp3", i, set_id))
    # an image dropped on the editor (its background)
    if not (imports / "background.png").is_file():
        png(imports / "background.png", 64, 48, (40, 120, 200))


def run_one(name, binary, bindir, record, force_gl):
    """run one script; return whether it passed/recorded and its result line(s)."""
    script = SCRIPTS_DIR / f"{name}.txt"
    log_path = OUT_DIR / f"{name}.log"
    out_trace = OUT_DIR / f"{name}.trace"
    diff_path = OUT_DIR / f"{name}.trace.diff"
    golden = GOLDEN_DIR / f"{name}.trace"

    # binary runs from its install dir (the read-only fixtures are relative to it), writes go to
    # the data dir. ui_validate_ticks: every screen must be ticked every frame (debug builds). the
    # script starts once the startup skin is loaded, which otherwise lands at any frame (and lays out again)
    text = script.read_text(encoding="utf-8")
    text = text.replace("{renderer}", RENDERER).replace("{renderer_name}", RENDERER_NAME)
    directives = script_directives(text)
    datadir = DATA_DIR / name
    shutil.rmtree(datadir, ignore_errors=True)
    datadir.mkdir(parents=True)
    if "empty" not in directives.get("datadir", []):
        seed_datadir(datadir)
    for spec in directives.get("copy", []):
        source, path = (s.strip() for s in spec.split("|"))
        (datadir / path).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(bindir / source, datadir / path)
    for spec in directives.get("file", []):
        path, *lines = spec.split("|")
        (datadir / path.strip()).parent.mkdir(parents=True, exist_ok=True)
        content = "\n".join(lines) + "\n"
        (datadir / path.strip()).write_bytes(content.encode().decode("unicode_escape").encode("latin-1"))
    for spec in directives.get("png", []):
        path, size, color = (s.strip() for s in spec.split("|"))
        (datadir / path).parent.mkdir(parents=True, exist_ok=True)
        png(datadir / path, *(int(n) for n in size.split("x")), bytes.fromhex(color))
    shot = datadir / "screenshots" / f"uitest_{name}.png"
    for spec in directives.get("maps", []):
        folder, set_id, n_diffs, *age = (s.strip() for s in spec.split("|"))
        maps_set(datadir, folder, int(set_id), int(n_diffs), float(age[0]) if age else 0)
    for spec in directives.get("diffs", []):
        folder, title, diffs = (s.strip() for s in spec.split("|"))
        diffs = [(version, int(level)) for version, level in (d.split(":") for d in diffs.split())]
        maps_diffs(datadir, folder, title, diffs)
    extra_args = [a for spec in directives.get("args", []) for a in shlex.split(spec)]
    unchanged = {d: tree_digest(bindir / d) for d in directives.get("unchanged", [])}

    # -multi: without it, an already running instance takes the run (this one forwards its argv and exits).
    # rich_presence 0 comes before the first frame that could reach the real Discord client.
    # a windows build runs under wine elsewhere, which maps / to Z:
    cmd = [str(binary), "-headless", "-multi", "-datadir", str(datadir), *extra_args]
    if force_gl and "automatic" not in directives.get("renderer", []):
        cmd.append("-gl")
    if binary.suffix == ".exe" and os.name != "nt":
        cmd[0:1] = ["wine", str(binary)]
        cmd[cmd.index("-datadir") + 1] = f"Z:{datadir}"
    script_input = "rich_presence 0\nui_validate_ticks 1\nui_wait skin loading 0\n" + text
    try:
        proc = subprocess.run(
            cmd,
            cwd=bindir,
            input=script_input.encode(),
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            timeout=TIMEOUT_SECS,
        )
        output, returncode = proc.stdout, proc.returncode
    except subprocess.TimeoutExpired as e:
        output, returncode = e.output or b"", None
    log = output.decode(errors="replace").replace("\r\n", "\n")
    game_lines = log.splitlines()

    log += "".join(ln + "\n" for ln in cfg_checks(datadir, directives.get("cfg", [])))
    for d, before in unchanged.items():
        log += f"UNCHANGED {'OK' if tree_digest(bindir / d) == before else 'FAIL'} {d}\n"
    for spec in directives.get("log", []):
        count, text = spec.split(None, 1)
        actual = sum(text in ln for ln in game_lines)
        log += f"LOG {'OK' if actual == int(count) else 'FAIL'} '{text}' expected={count} actual={actual}\n"

    reasons = []
    if returncode is None:
        reasons.append(f"timeout({TIMEOUT_SECS}s)")
    elif returncode != 0:
        reasons.append(f"crash(rc={returncode})")
    if "UITEST FAIL" in log:
        reasons.append("assert")
    if "CFG FAIL" in log:
        reasons.append("cfg")
    if "LOG FAIL" in log:
        reasons.append("log")
    if "UNCHANGED FAIL" in log:
        reasons.append("unchanged")

    # known failures: only the asserts the directive names may fail
    xfail = directives.get("xfail", [])
    failed_asserts = [ln for ln in log.splitlines() if "UITEST FAIL" in ln or "CFG FAIL" in ln]
    if xfail and reasons and all(r in ("assert", "cfg") for r in reasons):
        if all(any(x in ln for x in xfail) for ln in failed_asserts):
            log_path.write_bytes(log.encode())
            return True, [f"XFAIL {name} ({len(failed_asserts)} known failing assert(s))"]
    elif xfail and not reasons:
        reasons.append("xpass: remove the uitest-xfail directive")

    trace = "".join(ln + "\n" for ln in log.splitlines() if ln.startswith("uitrace "))
    out_trace.write_bytes(trace.encode())

    if record:
        log_path.write_bytes(log.encode())
        if reasons:
            return False, [f"RECORD FAILED {name} ({' '.join(reasons)}) -- golden NOT updated, see {log_path}"]
        GOLDEN_DIR.mkdir(exist_ok=True)
        golden.write_bytes(trace.encode())
        return True, [f"RECORDED {name} ({trace.count(chr(10))} trace lines)"]

    if golden.is_file():
        diff = list(
            difflib.unified_diff(
                golden.read_text(encoding="utf-8").splitlines(keepends=True),
                trace.splitlines(keepends=True),
                fromfile=str(golden),
                tofile=str(out_trace),
            )
        )
        if diff:
            reasons.append("trace-diff")
            diff_path.write_bytes("".join(diff).encode())
        else:
            diff_path.unlink(missing_ok=True)

    # pixel probes (phase 3+ draw-order checks): probes/<name>.probes lines are
    # "<relx> <rely> <rrggbb> <tol>" (# = comment), checked against the script's
    # take_screenshot capture at screenshots/uitest_<name>.png; results are appended to the log
    probes = PROBES_DIR / f"{name}.probes"
    if probes.is_file():
        if not shot.is_file():
            reasons.append("no-screenshot")
        else:
            for line in probes.read_text(encoding="utf-8").splitlines():
                parts = line.split()
                if not parts or parts[0].startswith("#"):
                    continue
                px, py, color, tol = parts[:4]
                ok, message = pixelprobe.probe(str(shot), float(px), float(py), color, int(tol))
                log += message + "\n"
                if not ok and "probe" not in reasons:
                    reasons.append("probe")

    log_path.write_bytes(log.encode())

    if not reasons:
        return True, [f"PASS {name}"]

    lines = [f"FAIL {name} ({' '.join(reasons)}) -- see {log_path}"]
    for ln in log.splitlines():
        if "UITEST FAIL" in ln or "PROBE FAIL" in ln or "CFG FAIL" in ln or "LOG FAIL" in ln:
            lines.append(f"    {ln}")
    if diff_path.is_file():
        lines += [f"    {ln}" for ln in diff_path.read_text(encoding="utf-8").splitlines()[:15]]
    return False, lines


def main():
    ap = argparse.ArgumentParser(description="headless UI test runner")
    ap.add_argument("scripts", nargs="*", help="script names without .txt (default: all)")
    ap.add_argument(
        "-r", "--record", action="store_true", help="record golden traces instead of checking"
    )
    ap.add_argument("--bin", help="neomod binary path (default: autodiscover; or set NEOMOD_BIN)")
    ap.add_argument(
        "-j", "--jobs", type=int, default=max(1, (os.cpu_count() or 2) // 2), help="scripts run at a time (default: half the cpus)"
    )
    ap.add_argument("--no-gl", action="store_true", help="use the automatic renderer on linux too (e.g. to test SDL_gpu)")
    args = ap.parse_args()

    record = args.record or os.environ.get("RECORD_GOLDEN") == "1"
    binary = find_binary(args.bin or os.environ.get("NEOMOD_BIN"))
    bindir = binary.parent
    # the nvidia driver sets up and tears down vulkan devices one at a time across processes, which stalls parallel runs
    force_gl = sys.platform == "linux" and binary.suffix != ".exe" and not args.no_gl

    OUT_DIR.mkdir(exist_ok=True)
    provision_fixtures(bindir)

    if args.scripts:
        names = args.scripts
        missing = [n for n in names if not (SCRIPTS_DIR / f"{n}.txt").is_file()]
        if missing:
            sys.exit(f"error: no such script(s): {', '.join(missing)}")
    else:
        names = sorted(p.stem for p in SCRIPTS_DIR.glob("*.txt"))

    failed = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs) as pool:
        runs = {pool.submit(run_one, name, binary, bindir, record, force_gl): name for name in names}
        for run in concurrent.futures.as_completed(runs):
            ok, lines = run.result()
            print("\n".join(lines), flush=True)
            if not ok:
                failed.append(runs[run])

    print("----")
    print(f"{len(names) - len(failed)} passed, {len(failed)} failed")
    if failed:
        print(f"failed: {' '.join(sorted(failed))}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
