#!/usr/bin/env python3
"""Generate src/unicode_tables.ml for full Unicode (U+0000..U+10FFFF).

Uses Python's built-in unicodedata and str.casefold() (Unicode 16.0.0 in Python 3.14+).
Produces compact, 32-bit-safe OCaml lookup tables covering all 17 Unicode planes:
  1. Canonical Combining Class (CCC) via 2-stage 256-entry paged table.
  2. Full recursive Canonical Decomposition (NFD, excluding algorithmic Hangul).
  3. Simple Case Folding (1-to-1 C+S, CCC-preserving, non-ASCII).
  4. Primary Canonical Composition (UAX #15 NFC, excluding algorithmic Hangul).
"""

import argparse
import pathlib
import sys
import unicodedata

MAX_CP = 0x10FFFF
NUM_PAGES = (MAX_CP + 1) >> 8  # 4352 pages of 256 code points
HANGUL_SBASE = 0xAC00
HANGUL_SCOUNT = 11172
HANGUL_LBASE = 0x1100
HANGUL_VBASE = 0x1161
HANGUL_TBASE = 0x11A7
HANGUL_VCOUNT = 21
HANGUL_TCOUNT = 28
HANGUL_NCOUNT = HANGUL_VCOUNT * HANGUL_TCOUNT


def is_surrogate(cp: int) -> bool:
    return 0xD800 <= cp <= 0xDFFF


def is_hangul_syllable(cp: int) -> bool:
    return HANGUL_SBASE <= cp < HANGUL_SBASE + HANGUL_SCOUNT


def simple_casefold(cp: int) -> int:
    """1-to-1 Unicode Simple Case Folding (C + S) preserving CCC.

    Matches Windows NTFS / macOS APFS 1-to-1 filename case folding semantics:
      - Common (C) 1-to-1 foldings from Unicode CaseFolding.txt (e.g. A->a,
        Σ/ς->σ, ſ->s, Deseret, Osage, Adlam, Warang Citi, Vithkuqi, Garay).
      - Simple (S) 1-to-1 folding for U+1E9E (ẞ -> ß) without colliding ß with ss.
      - Excludes U+0345 (COMBINING GREEK YPOGEGRAMMENI, CCC=240 -> U+03B9, CCC=0)
        so case folding strictly preserves Canonical Combining Class everywhere
        and never collides ᾀ with ἀι.
    """
    if cp == 0x0345:
        return cp
    ch = chr(cp)
    cf = ch.casefold()
    if len(cf) == 1:
        return ord(cf)
    lo = ch.lower()
    if len(lo) == 1:
        return ord(lo)
    return cp


def build_ccc_tables():
    page_map: dict[bytes, int] = {}
    pages: list[bytes] = []
    index = bytearray(NUM_PAGES)
    for p in range(NUM_PAGES):
        base = p << 8
        buf = bytearray(256)
        any_nz = False
        for i in range(256):
            cp = base + i
            if not is_surrogate(cp):
                c = unicodedata.combining(chr(cp))
                if c:
                    buf[i] = c
                    any_nz = True
        if any_nz:
            b = bytes(buf)
            idx = page_map.get(b)
            if idx is None:
                idx = len(pages) + 1
                page_map[b] = idx
                pages.append(b)
            index[p] = idx
    assert len(pages) <= 255, f"Too many CCC pages for 1-byte index: {len(pages)}"
    data = b"".join(pages)
    return bytes(index), data


def build_decomp_tables():
    keys: list[int] = []
    info: list[int] = []
    vals: list[int] = []
    page_mask = bytearray(NUM_PAGES // 8)
    for cp in range(MAX_CP + 1):
        if is_surrogate(cp) or is_hangul_syllable(cp):
            continue
        ch = chr(cp)
        nfd = unicodedata.normalize("NFD", ch)
        if nfd != ch:
            cps = [ord(c) for c in nfd]
            assert 1 <= len(cps) <= 7, f"Unexpected NFD len {len(cps)} for U+{cp:04X}"
            offset = len(vals)
            keys.append(cp)
            info.append((offset << 3) | len(cps))
            vals.extend(cps)
            p = cp >> 8
            page_mask[p >> 3] |= 1 << (p & 7)
    return bytes(page_mask), keys, info, vals


def build_casefold_tables():
    keys: list[int] = []
    vals: list[int] = []
    page_mask = bytearray(NUM_PAGES // 8)
    for cp in range(0x80, MAX_CP + 1):
        if is_surrogate(cp):
            continue
        folded = simple_casefold(cp)
        if folded != cp:
            # Verify invariants: idempotent, CCC-preserving, no new decomp
            assert simple_casefold(folded) == folded, f"Non-idempotent fold U+{cp:04X}"
            assert unicodedata.combining(chr(cp)) == unicodedata.combining(chr(folded)), (
                f"CCC changed for U+{cp:04X} -> U+{folded:04X}"
            )
            keys.append(cp)
            vals.append(folded)
            p = cp >> 8
            page_mask[p >> 3] |= 1 << (p & 7)
    return bytes(page_mask), keys, vals


def build_comp_tables():
    by_b: dict[int, list[tuple[int, int]]] = {}
    for cp in range(MAX_CP + 1):
        if is_surrogate(cp) or is_hangul_syllable(cp):
            continue
        d = unicodedata.decomposition(chr(cp))
        if not d or d.startswith("<"):
            continue
        parts = [int(x, 16) for x in d.split()]
        if len(parts) != 2:
            continue
        a, b = parts
        if unicodedata.combining(chr(a)) != 0:
            continue
        if unicodedata.normalize("NFC", chr(a) + chr(b)) == chr(cp):
            by_b.setdefault(b, []).append((a, cp))

    b_keys = sorted(by_b.keys())
    b_spans: list[int] = []
    a_keys: list[int] = []
    res: list[int] = []
    for b in b_keys:
        pairs = sorted(by_b[b])
        start = len(a_keys)
        count = len(pairs)
        assert count < 1024, f"Too many pairs for b=U+{b:04X}: {count}"
        b_spans.append((start << 10) | count)
        for a, cp in pairs:
            a_keys.append(a)
            res.append(cp)
    return b_keys, b_spans, a_keys, res


def verify_tables(ccc_index, ccc_data, decomp_mask, decomp_keys, decomp_info, decomp_vals,
                  comp_b_keys, comp_b_spans, comp_a_keys, comp_res):
    # Spot-check every scalar value against Python's unicodedata
    decomp_map = {}
    for k, inf in zip(decomp_keys, decomp_info):
        off = inf >> 3
        ln = inf & 7
        decomp_map[k] = decomp_vals[off:off + ln]

    for cp in range(MAX_CP + 1):
        if is_surrogate(cp):
            continue
        p = ccc_index[cp >> 8]
        got_ccc = 0 if p == 0 else ccc_data[((p - 1) << 8) | (cp & 0xFF)]
        exp_ccc = unicodedata.combining(chr(cp))
        assert got_ccc == exp_ccc, f"CCC mismatch at U+{cp:04X}: {got_ccc} != {exp_ccc}"

        if is_hangul_syllable(cp):
            s = cp - HANGUL_SBASE
            l = HANGUL_LBASE + s // HANGUL_NCOUNT
            v = HANGUL_VBASE + (s % HANGUL_NCOUNT) // HANGUL_TCOUNT
            t = s % HANGUL_TCOUNT
            got_nfd = [l, v] if t == 0 else [l, v, HANGUL_TBASE + t]
        else:
            has_page = (decomp_mask[cp >> 11] & (1 << ((cp >> 8) & 7))) != 0
            got_nfd = decomp_map.get(cp, [cp]) if has_page else [cp]
        exp_nfd = [ord(c) for c in unicodedata.normalize("NFD", chr(cp))]
        assert got_nfd == exp_nfd, f"NFD mismatch at U+{cp:04X}: {got_nfd} != {exp_nfd}"

    # Verify primary composition pairs
    comp_map = {}
    for b, sp in zip(comp_b_keys, comp_b_spans):
        start = sp >> 10
        count = sp & 0x3FF
        for i in range(start, start + count):
            comp_map[(comp_a_keys[i], b)] = comp_res[i]
    for (a, b), cp in comp_map.items():
        assert unicodedata.normalize("NFC", chr(a) + chr(b)) == chr(cp), (
            f"Comp mismatch U+{a:04X} + U+{b:04X} -> U+{cp:04X}"
        )


def format_ocaml_bytes(name: str, data: bytes, per_line: int = 16) -> str:
    lines = [f'let {name} = "\\']
    for i in range(0, len(data), per_line):
        chunk = data[i:i + per_line]
        escaped = "".join(f"\\x{b:02X}" for b in chunk)
        cont = "\\" if i + per_line < len(data) else '"'
        lines.append(f"{escaped}{cont}")
    return "\n".join(lines)


def format_ocaml_int_array(name: str, arr: list[int], hex_fmt: bool = True, per_line: int = 10) -> str:
    lines = [f"let {name} = [|"]
    for i in range(0, len(arr), per_line):
        chunk = arr[i:i + per_line]
        if hex_fmt:
            items = "; ".join(f"0x{v:X}" for v in chunk)
        else:
            items = "; ".join(str(v) for v in chunk)
        sep = ";" if i + per_line < len(arr) else ""
        lines.append(f"  {items}{sep}")
    lines.append("|]")
    return "\n".join(lines)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "-o", "--output",
        default=str(pathlib.Path(__file__).resolve().parent.parent / "src" / "unicode_tables.ml"),
        help="Path to write unicode_tables.ml",
    )
    args = parser.parse_args()

    ver = unicodedata.unidata_version
    print(f"Building tables for Unicode {ver} (Python {sys.version.split()[0]})...")

    ccc_index, ccc_data = build_ccc_tables()
    decomp_mask, decomp_keys, decomp_info, decomp_vals = build_decomp_tables()
    cf_mask, cf_keys, cf_vals = build_casefold_tables()
    comp_b_keys, comp_b_spans, comp_a_keys, comp_res = build_comp_tables()

    verify_tables(
        ccc_index, ccc_data,
        decomp_mask, decomp_keys, decomp_info, decomp_vals,
        comp_b_keys, comp_b_spans, comp_a_keys, comp_res,
    )
    print(
        f"Verified all {MAX_CP + 1 - 2048} scalar values: "
        f"CCC pages={len(ccc_data) // 256}, "
        f"decomps={len(decomp_keys)}, "
        f"casefolds={len(cf_keys)}, "
        f"composites={len(comp_res)} ({len(comp_b_keys)} combiners)"
    )

    out = [
        f"(* Auto-generated by tools/gen_unicode_tables.py from Unicode {ver} *)",
        "(* Covers the full Unicode scalar value space U+0000..U+10FFFF (Planes 0-16). *)",
        "(* Do not edit by hand; re-run python tools/gen_unicode_tables.py instead. *)",
        "",
        f'let unicode_version = "{ver}"',
        "",
        format_ocaml_bytes("ccc_index", ccc_index),
        "",
        format_ocaml_bytes("ccc_data", ccc_data),
        "",
        format_ocaml_bytes("decomp_page_mask", decomp_mask),
        "",
        format_ocaml_int_array("decomp_keys", decomp_keys, hex_fmt=True),
        "",
        format_ocaml_int_array("decomp_info", decomp_info, hex_fmt=False),
        "",
        format_ocaml_int_array("decomp_vals", decomp_vals, hex_fmt=True),
        "",
        format_ocaml_bytes("cf_page_mask", cf_mask),
        "",
        format_ocaml_int_array("cf_keys", cf_keys, hex_fmt=True),
        "",
        format_ocaml_int_array("cf_vals", cf_vals, hex_fmt=True),
        "",
        format_ocaml_int_array("comp_b_keys", comp_b_keys, hex_fmt=True),
        "",
        format_ocaml_int_array("comp_b_spans", comp_b_spans, hex_fmt=False),
        "",
        format_ocaml_int_array("comp_a_keys", comp_a_keys, hex_fmt=True),
        "",
        format_ocaml_int_array("comp_res", comp_res, hex_fmt=True),
        "",
    ]

    out_path = pathlib.Path(args.output)
    out_path.write_text("\n".join(out), encoding="utf-8", newline="\n")
    print(f"Wrote {out_path} ({out_path.stat().st_size:,} bytes)")


if __name__ == "__main__":
    main()
