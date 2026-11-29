#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Generate src/ui_kit/kit_font_data.cpp: the launcher kit's embedded UI text face and icon subset.

Developer-time font generator; CI runs `--scan-binary` on built executables. Inputs are upstream font
files kept in the git-ignored .local/fonts/ folder (they are never committed):

  Inter-Variable.ttf       Inter variable font (axes opsz, wght), SIL Open Font License 1.1
  Inter-OFL.txt            its licence text
  Phosphor.ttf             Phosphor Icons, regular weight, MIT
  Phosphor-LICENSE.txt     its licence text
  Phosphor-selection.json  IcoMoon selection map (icon names -> code points)

Outputs three TrueType blobs, each XOR-masked with a seeded 32-bit LCG keystream, as decimal
`unsigned char` initialisers. Masking keeps raw font bytes from matching the release audit's text and
binary token scans by chance; the generator runs those same scans (imported from tools/audit_release.py)
on every masked blob and on the generated text, and moves to the next seed on any hit.

Usage:
  python tools/gen_ui_kit_fonts.py                       # regenerate src/ui_kit/kit_font_data.cpp
  python tools/gen_ui_kit_fonts.py --check               # fail if the committed output is stale
  python tools/gen_ui_kit_fonts.py --scan-binary <file>  # audit token scan of a built binary
"""

from __future__ import annotations

import argparse
import hashlib
import io
import json
import pathlib
import re
import sys
from dataclasses import dataclass

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
TOOLS_DIR = REPO_ROOT / "tools"
DEFAULT_FONTS_DIR = REPO_ROOT / ".local" / "fonts"
ICONS_HEADER = REPO_ROOT / "src" / "ui_kit" / "kit_icons.h"
OUTPUT_CPP = REPO_ROOT / "src" / "ui_kit" / "kit_font_data.cpp"
OUTPUT_REL = "src/ui_kit/kit_font_data.cpp"

INPUT_FILES = (
    "Inter-Variable.ttf",
    "Inter-OFL.txt",
    "Phosphor.ttf",
    "Phosphor-LICENSE.txt",
    "Phosphor-selection.json",
)

# Text face instances (Inter axes: opsz 14..32, wght 100..900).
TEXT_OPSZ = 14.0
TEXT_INSTANCES = (("TextRegular", 400.0, "Regular"), ("TextSemibold", 600.0, "SemiBold"))

# Code points kept in the text subset. U+007F..U+009F are control characters with no glyphs in Inter
# and are therefore not part of the set. U+00AD (soft hyphen) has no glyph of its own in Inter; it is
# mapped onto the hyphen glyph so every code point in the runtime glyph ranges renders.
TEXT_RANGES = (
    (0x0020, 0x007E),
    (0x00A0, 0x00FF),
    (0x2013, 0x2014),
    (0x2018, 0x201D),
    (0x2022, 0x2022),
    (0x2026, 0x2026),
    (0x2192, 0x2192),
)
SOFT_HYPHEN = 0x00AD
HYPHEN = 0x002D

ICON_BASE = 0xE000

# kit_icons.h entry (in enum order) -> Phosphor icon name. Keep in the same order as the header.
ICON_TABLE = (
    ("Play", "play"),
    ("Disc", "disc"),
    ("Sparkle", "sparkle"),
    ("Monitor", "monitor"),
    ("Speaker", "speaker-high"),
    ("SpeakerMute", "speaker-slash"),
    ("Gamepad", "game-controller"),
    ("Keyboard", "keyboard"),
    ("Mouse", "mouse"),
    ("Wrench", "wrench"),
    ("Gear", "gear"),
    ("Lightning", "lightning"),
    ("Search", "magnifying-glass"),
    ("Check", "check"),
    ("Close", "x"),
    ("Minimize", "minus"),
    ("Save", "floppy-disk"),
    ("Exit", "sign-out"),
    ("Refresh", "arrows-clockwise"),
    ("Download", "download-simple"),
    ("ExternalLink", "arrow-square-out"),
    ("Trash", "trash"),
    ("Plus", "plus"),
    ("Minus", "minus"),
    ("ChevronUp", "caret-up"),
    ("ChevronDown", "caret-down"),
    ("ChevronLeft", "caret-left"),
    ("ChevronRight", "caret-right"),
    ("ArrowUp", "arrow-up"),
    ("ArrowLeft", "arrow-left"),
    ("Info", "info"),
    ("Warning", "warning"),
    ("Error", "x-circle"),
    ("Success", "check-circle"),
    ("Lock", "lock"),
    ("Clock", "clock"),
    ("Folder", "folder"),
    ("FolderOpen", "folder-open"),
    ("File", "file"),
    ("Home", "house"),
    ("Desktop", "desktop"),
    ("HardDrive", "hard-drive"),
    ("SdCard", "sim-card"),  # this Phosphor release has no SD-card glyph; sim-card has the same outline
    ("Cpu", "cpu"),
    ("Palette", "palette"),
    ("Eye", "eye"),
    ("Image", "image"),
)

# Tables dropped from every subset: layout (stb_truetype does not shape), hinting, variation leftovers.
DROP_TABLES = (
    "GSUB", "GPOS", "GDEF", "BASE", "JSTF", "MATH", "kern", "morx", "feat",
    "STAT", "fvar", "avar", "gvar", "cvar", "HVAR", "VVAR", "MVAR",
    "gasp", "prep", "fpgm", "cvt ", "hdmx", "LTSH", "VDMX", "DSIG", "meta", "vhea", "vmtx",
)

# Keystream for the masks. Must match ui_kit::detail in src/ui_kit/kit_font_data.h.
LCG_MUL = 1664525
LCG_ADD = 1013904223
SEED_BASE = 0x6B8B4567
SEED_STRIDE = 0x9E3779B9
MAX_SEED_TRIES = 4096

LINE_WIDTH = 100
MEMBER_NAME = "PsiOps.exe"  # project-owned binary name, so the strict project-only token rules apply


class GenError(RuntimeError):
    pass


@dataclass
class Blob:
    name: str
    data: bytes
    desc: str
    seed: int = 0
    masked: bytes = b""


# --------------------------------------------------------------------------------------------------------
# Audit integration


def load_audit():
    sys.path.insert(0, str(TOOLS_DIR))
    try:
        import audit_release  # noqa: PLC0415  (import-safe module)
    except Exception as exc:  # pragma: no cover - environment problem
        raise GenError(f"cannot import tools/audit_release.py: {exc}") from exc
    finally:
        sys.path.pop(0)
    return audit_release


def static_path_leaks(audit, data: bytes) -> list[str]:
    """Gate 2b's fixed host-path regexes on the printable strings of `data` (machine-independent subset)."""
    hits: list[str] = []
    for rx_bytes, enc in ((audit._BINARY_ASCII_STR_RE, "ascii"), (audit._BINARY_UTF16LE_STR_RE, "utf-16le")):
        for m in rx_bytes.finditer(data):
            s = m.group(0).decode(enc, errors="ignore")
            for label, rx in audit.BINARY_PATH_LEAK_REGEXES:
                if rx.search(s):
                    hits.append(f"{label} ({enc})")
    return hits


def scan_masked_blob(audit, data: bytes) -> list[str]:
    return audit._scan_binary_and_text_pii(MEMBER_NAME, data) + static_path_leaks(audit, data)


# --------------------------------------------------------------------------------------------------------
# Masking


def lcg_mask(data: bytes, seed: int) -> bytes:
    state = seed & 0xFFFFFFFF
    out = bytearray(len(data))
    for i, b in enumerate(data):
        state = (state * LCG_MUL + LCG_ADD) & 0xFFFFFFFF
        out[i] = b ^ (state >> 24)
    return bytes(out)


def fnv1a32(data: bytes) -> int:
    h = 0x811C9DC5
    for b in data:
        h = ((h ^ b) * 0x01000193) & 0xFFFFFFFF
    return h


def choose_seed(audit, blob: Blob, index: int, scan=None) -> None:
    scan = scan or scan_masked_blob
    first = (SEED_BASE + SEED_STRIDE * index) & 0xFFFFFFFF
    for attempt in range(MAX_SEED_TRIES):
        seed = (first + attempt) & 0xFFFFFFFF
        masked = lcg_mask(blob.data, seed)
        hits = scan(audit, masked)
        if not hits:
            blob.seed, blob.masked = seed, masked
            return
        print(f"  {blob.name}: seed {seed} rejected ({hits[0]}); trying next seed", file=sys.stderr)
    raise GenError(f"{blob.name}: no clean mask seed found in {MAX_SEED_TRIES} attempts")


# --------------------------------------------------------------------------------------------------------
# Font building


def require_fonttools():
    try:
        import fontTools  # noqa: PLC0415
        from fontTools import subset  # noqa: F401, PLC0415
        from fontTools.varLib import instancer  # noqa: F401, PLC0415
    except ImportError as exc:
        raise GenError("fontTools is required (pip install fonttools)") from exc
    return fontTools.version


def text_codepoints() -> list[int]:
    cps: list[int] = []
    for lo, hi in TEXT_RANGES:
        cps.extend(range(lo, hi + 1))
    return cps


def set_cmap(font, mapping: dict[int, str]) -> None:
    """Replaces the cmap with a single Windows Unicode BMP (3,1) format 4 subtable."""
    from fontTools.ttLib.tables._c_m_a_p import CmapSubtable  # noqa: PLC0415

    sub = CmapSubtable.newSubtable(4)
    sub.platformID, sub.platEncID, sub.language = 3, 1, 0
    sub.cmap = dict(sorted(mapping.items()))
    font["cmap"].tableVersion = 0
    font["cmap"].tables = [sub]


def set_names(font, names: dict[int, str]) -> None:
    """Replaces the name table with Windows/English records only."""
    table = font["name"]
    table.names = []
    for name_id in sorted(names):
        table.setName(names[name_id], name_id, 3, 1, 0x409)


def subset_font(font, unicodes: list[int]) -> None:
    from fontTools import subset  # noqa: PLC0415

    opts = subset.Options()
    opts.layout_features = []
    opts.layout_scripts = []
    opts.hinting = False
    opts.legacy_kern = False
    opts.glyph_names = False
    opts.notdef_glyph = True
    opts.notdef_outline = True
    opts.recommended_glyphs = False
    opts.name_IDs = ["*"]  # rewritten by set_names()
    opts.name_legacy = False
    opts.name_languages = [0x409]
    opts.drop_tables = sorted(set(opts.drop_tables) | set(DROP_TABLES))
    opts.prune_unicode_ranges = True
    opts.recalc_bounds = True
    opts.recalc_timestamp = False
    sub = subset.Subsetter(opts)
    sub.populate(unicodes=unicodes)
    sub.subset(font)


def serialize(font) -> bytes:
    font.recalcTimestamp = False
    font.recalcBBoxes = True
    buf = io.BytesIO()
    font.save(buf, reorderTables=True)
    return buf.getvalue()


def keep_tables_only(font, keep: set[str]) -> None:
    for tag in list(font.keys()):
        if tag != "GlyphOrder" and tag not in keep:
            del font[tag]


KEEP_TABLES = {"cmap", "glyf", "loca", "head", "hhea", "hmtx", "maxp", "name", "OS/2", "post"}


def read_inter_licence(fonts_dir: pathlib.Path) -> tuple[str, str | None]:
    text = (fonts_dir / "Inter-OFL.txt").read_text(encoding="utf-8")
    first = next((ln.strip() for ln in text.splitlines() if ln.strip()), "")
    if "SIL OPEN FONT LICENSE" not in text.upper():
        raise GenError("Inter-OFL.txt does not look like an SIL Open Font License text")
    m = re.search(r"with\s+Reserved\s+Font\s+Names?\s+([^\n]+)", text, re.IGNORECASE)
    return first, (m.group(1).strip().strip('"').strip(".") if m else None)


def build_text_blobs(fonts_dir: pathlib.Path) -> tuple[list[Blob], str]:
    from fontTools.ttLib import TTFont  # noqa: PLC0415
    from fontTools.varLib import instancer  # noqa: PLC0415

    copyright_line, rfn = read_inter_licence(fonts_dir)
    family = "Inter"
    rfn_note = "no Reserved Font Name declared; family name kept"
    if rfn:
        family = "UI Kit Sans"
        rfn_note = f"Reserved Font Name {rfn!r} declared; family renamed to {family!r}"

    src_path = fonts_dir / "Inter-Variable.ttf"
    probe = TTFont(src_path)
    axes = {a.axisTag for a in probe["fvar"].axes} if "fvar" in probe else set()
    if not {"wght", "opsz"} <= axes:
        raise GenError(f"Inter-Variable.ttf lacks the wght/opsz axes (has {sorted(axes)})")
    src_cmap = probe.getBestCmap()
    wanted = [c for c in text_codepoints() if c != SOFT_HYPHEN]
    missing = [f"U+{c:04X}" for c in wanted if c not in src_cmap]
    if missing:
        raise GenError(f"Inter-Variable.ttf is missing code points: {', '.join(missing)}")
    if HYPHEN not in src_cmap:
        raise GenError("Inter-Variable.ttf has no hyphen glyph")
    src_names = probe["name"]
    copyright_rec = src_names.getDebugName(0) or copyright_line
    trademark_rec = src_names.getDebugName(7)
    version_rec = src_names.getDebugName(5) or "Version unknown"
    licence_rec = src_names.getDebugName(13) or "Licensed under the SIL Open Font License, Version 1.1."
    licence_url = src_names.getDebugName(14) or "https://openfontlicense.org"
    probe.close()

    blobs: list[Blob] = []
    for blob_name, wght, style in TEXT_INSTANCES:
        vf = TTFont(src_path)
        font = instancer.instantiateVariableFont(vf, {"wght": wght, "opsz": TEXT_OPSZ}, inplace=False)
        subset_font(font, wanted)
        cmap = font.getBestCmap()
        mapping = {c: cmap[c] for c in wanted}
        mapping[SOFT_HYPHEN] = cmap[HYPHEN]
        set_cmap(font, mapping)
        names = {
            0: copyright_rec,
            1: family,
            2: style,
            4: f"{family} {style}",
            5: f"{version_rec}; ui_kit subset",
            6: f"{family.replace(' ', '')}-{style}",
            13: licence_rec,
            14: licence_url,
        }
        if trademark_rec:
            names[7] = trademark_rec
        set_names(font, names)
        font["post"].formatType = 3.0
        keep_tables_only(font, KEEP_TABLES)
        data = serialize(font)
        verify_font(data, list(mapping), f"{blob_name}")
        blobs.append(Blob(blob_name, data, f"{family} {style} (wght {wght:g}, opsz {TEXT_OPSZ:g})"))
    return blobs, rfn_note


def parse_icon_enum(header: pathlib.Path) -> list[str]:
    text = header.read_text(encoding="utf-8")
    text = re.sub(r"//[^\n]*", "", text)
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.DOTALL)
    m = re.search(r"enum\s+class\s+Icon\b[^{]*\{(.*?)\}", text, re.DOTALL)
    if not m:
        raise GenError(f"{header.name}: enum class Icon not found")
    entries = [e.strip() for e in m.group(1).split(",") if e.strip()]
    names: list[str] = []
    started = False
    for entry in entries:
        ident = entry.split("=")[0].strip()
        if ident == "First_":
            started = True
            continue
        if ident == "Count_":
            return names
        if not started:
            continue
        if "=" in entry and entry.split("=", 1)[1].strip() != "First_":
            raise GenError(f"{header.name}: entry {ident!r} has an explicit value; icons must be contiguous")
        names.append(ident)
    raise GenError(f"{header.name}: Count_ not found after First_")


def load_phosphor_names(fonts_dir: pathlib.Path) -> dict[str, int]:
    sel = json.loads((fonts_dir / "Phosphor-selection.json").read_text(encoding="utf-8"))
    out: dict[str, int] = {}
    for icon in sel.get("icons", []):
        props = icon.get("properties", {})
        code = props.get("code")
        if not isinstance(code, int):
            continue
        for alias in str(props.get("name", "")).split(","):
            alias = alias.strip()
            if alias:
                out.setdefault(alias, code)
    if not out:
        raise GenError("Phosphor-selection.json contains no icons")
    return out


def build_icon_blob(fonts_dir: pathlib.Path) -> tuple[Blob, list[tuple[str, str, int]]]:
    from fontTools.ttLib import TTFont  # noqa: PLC0415

    enum_names = parse_icon_enum(ICONS_HEADER)
    table_names = [k for k, _ in ICON_TABLE]
    if len(enum_names) != len(ICON_TABLE):
        raise GenError(
            f"kit_icons.h has {len(enum_names)} icons but ICON_TABLE has {len(ICON_TABLE)}; update the table"
        )
    if enum_names != table_names:
        bad = next(i for i, (a, b) in enumerate(zip(enum_names, table_names)) if a != b)
        raise GenError(f"ICON_TABLE order differs from kit_icons.h at index {bad}: {table_names[bad]!r} vs {enum_names[bad]!r}")

    by_name = load_phosphor_names(fonts_dir)
    missing = [p for _, p in ICON_TABLE if p not in by_name]
    if missing:
        raise GenError(f"Phosphor-selection.json has no icons named: {', '.join(missing)}")

    lic = (fonts_dir / "Phosphor-LICENSE.txt").read_text(encoding="utf-8")
    if "MIT License" not in lic:
        raise GenError("Phosphor-LICENSE.txt does not look like the MIT License")
    copyright_line = next((ln.strip() for ln in lic.splitlines() if ln.strip().startswith("Copyright")), "")
    if not copyright_line:
        raise GenError("Phosphor-LICENSE.txt has no copyright line")

    font = TTFont(fonts_dir / "Phosphor.ttf")
    src_names = font["name"]
    version_rec = src_names.getDebugName(5) or "Version unknown"
    licence_url = src_names.getDebugName(14) or "https://phosphoricons.com"
    src_cmap = font.getBestCmap()
    resolved: list[tuple[str, str, int]] = []
    for enum_name, ph_name in ICON_TABLE:
        code = by_name[ph_name]
        if code not in src_cmap:
            raise GenError(f"Phosphor.ttf has no glyph for {ph_name!r} (U+{code:04X})")
        resolved.append((enum_name, ph_name, code))

    source_codes = sorted({c for _, _, c in resolved})
    subset_font(font, source_codes)
    sub_cmap = font.getBestCmap()
    mapping = {ICON_BASE + n: sub_cmap[code] for n, (_, _, code) in enumerate(resolved)}
    set_cmap(font, mapping)
    set_names(
        font,
        {
            0: copyright_line,
            1: "Phosphor",
            2: "Regular",
            4: "Phosphor Regular",
            5: f"{version_rec}; ui_kit subset",
            6: "Phosphor-Regular",
            13: "MIT License",
            14: licence_url,
        },
    )
    font["post"].formatType = 3.0
    keep_tables_only(font, KEEP_TABLES)
    data = serialize(font)
    verify_font(data, list(mapping), "Icons")
    return Blob("Icons", data, f"Phosphor Regular, {len(resolved)} icons at U+E000.."), resolved


def verify_font(data: bytes, codepoints: list[int], label: str) -> None:
    from fontTools.ttLib import TTFont  # noqa: PLC0415

    font = TTFont(io.BytesIO(data))
    tags = set(font.keys()) - {"GlyphOrder"}
    if tags != KEEP_TABLES:
        raise GenError(f"{label}: unexpected table set {sorted(tags)}")
    cmap = font["cmap"]
    if len(cmap.tables) != 1 or (cmap.tables[0].platformID, cmap.tables[0].platEncID) != (3, 1):
        raise GenError(f"{label}: cmap is not a single (3,1) subtable")
    got = cmap.tables[0].cmap
    absent = [f"U+{c:04X}" for c in codepoints if c not in got]
    if absent:
        raise GenError(f"{label}: subset lost code points {absent}")
    if data[:4] != b"\x00\x01\x00\x00":
        raise GenError(f"{label}: not a TrueType (glyf) font")


# --------------------------------------------------------------------------------------------------------
# Output


def sha256_file(path: pathlib.Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def format_array(data: bytes) -> list[str]:
    lines: list[str] = []
    cur = ""
    for b in data:
        tok = f"{b},"
        if len(cur) + len(tok) > LINE_WIDTH:
            lines.append(cur)
            cur = ""
        cur += tok
    if cur:
        lines.append(cur)
    return lines


def render_cpp(blobs: list[Blob], hashes: dict[str, str], ft_version: str, rfn_note: str,
               icons: list[tuple[str, str, int]]) -> str:
    out: list[str] = []
    w = out.append
    w("// SPDX-License-Identifier: GPL-2.0-or-later AND OFL-1.1 AND MIT")
    w("// GENERATED FILE - DO NOT EDIT. Regenerate with: python tools/gen_ui_kit_fonts.py")
    w("//")
    w("// Embedded launcher kit fonts (see src/ui_kit/kit_font_data.h for the mask keystream).")
    w(f"// Generator: tools/gen_ui_kit_fonts.py, fontTools {ft_version}.")
    w("// Inputs (SHA-256):")
    for name in INPUT_FILES:
        w(f"//   {name:<24} {hashes[name]}")
    w(f"//   {'kit_icons.h':<24} {hashes['kit_icons.h']}")
    w("//")
    w("// Fonts:")
    w("//   Inter - Copyright 2020 The Inter Project Authors (https://github.com/rsms/inter).")
    w("//     Licensed under the SIL Open Font License, Version 1.1 (https://openfontlicense.org).")
    w(f"//     Static instances at opsz {TEXT_OPSZ:g}, wght 400 and 600, subset to Latin-1 and a few punctuation")
    w(f"//     marks, layout and hinting tables removed; {rfn_note}.")
    w("//   Phosphor Icons - Copyright (c) 2020-2021 Phosphor Icons (https://phosphoricons.com).")
    w("//     Licensed under the MIT License. Regular weight, subset to the kit icons, remapped to U+E000..")
    w("//   Full licence texts: THIRD_PARTY_NOTICES.md. The font data below stays under those licences.")
    w("//")
    w("// Blobs (unmasked size, mask seed):")
    for b in blobs:
        w(f"//   k{b.name:<14} {len(b.data):>7} bytes  seed {b.seed:<10}  {b.desc}")
    w("//")
    w("// Icon map (kit_icons.h entry -> Phosphor icon):")
    for n, (enum_name, ph_name, _) in enumerate(icons):
        w(f"//   {n:>2} {enum_name:<13} {ph_name}")
    w("")
    w('#include "kit_font_data.h"')
    w("")
    w("namespace ui_kit::detail {")
    w("")
    w("namespace {")
    for b in blobs:
        w("")
        w(f"const unsigned char k{b.name}Bytes[{len(b.masked)}] = {{")
        out.extend(format_array(b.masked))
        w("};")
    w("")
    w("}  // namespace")
    w("")
    for b in blobs:
        w(
            f"const MaskedFontBlob k{b.name} = {{k{b.name}Bytes, sizeof(k{b.name}Bytes), {b.seed}u, "
            f"{fnv1a32(b.data)}u}};"
        )
    w("")
    w("}  // namespace ui_kit::detail")
    return "\n".join(out) + "\n"


def generate(fonts_dir: pathlib.Path, audit, scan=None) -> tuple[str, list[Blob]]:
    for name in INPUT_FILES:
        if not (fonts_dir / name).is_file():
            raise GenError(f"missing input {name} in the fonts directory (see --fonts-dir)")
    ft_version = require_fonttools()
    hashes = {name: sha256_file(fonts_dir / name) for name in INPUT_FILES}
    hashes["kit_icons.h"] = hashlib.sha256(ICONS_HEADER.read_bytes().replace(b"\r\n", b"\n")).hexdigest()

    text_blobs, rfn_note = build_text_blobs(fonts_dir)
    icon_blob, icons = build_icon_blob(fonts_dir)
    blobs = text_blobs + [icon_blob]
    for i, blob in enumerate(blobs):
        choose_seed(audit, blob, i, scan)

    text = render_cpp(blobs, hashes, ft_version, rfn_note, icons)
    hits = audit._scan_sanitization(OUTPUT_REL, text.encode("utf-8"))
    if hits:
        # Only the comment header carries letters; the decimal arrays cannot match the text rules.
        raise GenError(f"generated text matches the audit sanitisation rules: {hits}")
    if len(text.encode("utf-8")) > (1 << 20):
        raise GenError(f"generated file is {len(text):,} bytes; must stay under 1 MiB")
    return text, blobs


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    ap.add_argument("--fonts-dir", type=pathlib.Path, default=DEFAULT_FONTS_DIR,
                    help="folder with the upstream font inputs (default: .local/fonts in the repository)")
    ap.add_argument("--check", action="store_true",
                    help="regenerate in memory and fail if the committed output differs")
    ap.add_argument("--scan-binary", type=pathlib.Path, metavar="PATH",
                    help="run the release audit's binary token scan on PATH and exit non-zero on any hit")
    args = ap.parse_args(argv)

    try:
        audit = load_audit()
        if args.scan_binary:
            path = args.scan_binary
            if not path.is_file():
                raise GenError(f"--scan-binary: not a file: {path}")
            data = path.read_bytes()
            hits = [h.replace(MEMBER_NAME, path.name, 1) for h in audit._scan_binary_and_text_pii(MEMBER_NAME, data)]
            hits.extend(f"{path.name}: binary host-path leak ({leak})" for leak in audit.scan_binary_paths(data))
            for h in hits:
                print(h)
            print(f"scan-binary: {path.name}: {'CLEAN' if not hits else f'{len(hits)} hit(s)'}")
            return 1 if hits else 0

        text, blobs = generate(args.fonts_dir.resolve(), audit)
        for b in blobs:
            print(f"{b.name:<14} {len(b.data):>7} bytes  seed {b.seed}")
        data = text.encode("utf-8")
        if args.check:
            current = OUTPUT_CPP.read_bytes() if OUTPUT_CPP.is_file() else b""
            if current != data:
                print(f"check: {OUTPUT_REL} is out of date; run tools/gen_ui_kit_fonts.py", file=sys.stderr)
                return 1
            print(f"check: {OUTPUT_REL} is up to date ({len(data):,} bytes)")
            return 0
        OUTPUT_CPP.write_bytes(data)
        print(f"wrote {OUTPUT_REL} ({len(data):,} bytes)")
        return 0
    except GenError as exc:
        print(f"gen_ui_kit_fonts: error: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
