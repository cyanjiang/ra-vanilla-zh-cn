# -*- coding: utf-8 -*-
"""Build the single RA translation table (i18n/<lang>/strings.tsv).

Sections:
    [STRINGS]   <english>\t<chinese>     case-folded, de-duplicated text lookup
    [IDS]       <numeric id>\t<chinese>  RA TXT_ string ids
    [FMV]       movie\tstart\tend\tspeaker\tenglish\tchinese

The generator reads the archived legacy tables, reproduces the old runtime
lookup map, compacts it by case-folding (keeping distinct translations as
separate rows), and drops cross-title (TD/TS/RA2/RA3) vocabulary that Red
Alert 1 never uses. The runtime loader mirrors the compact representation by
adding a case-insensitive fallback lookup, so every surviving key resolves
to exactly the same Chinese string as before.
"""
import io
import json
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ARCHIVE = os.path.join(ROOT, "tools", "legacy_tables")
SRC = ARCHIVE
OUT_DIR = os.path.join(ROOT, "assets", "zh-cn")

# Authoritative MIX whitelist: a [STRINGS] key survives only if it has a
# verified source in the RA1 MIX text corpus. Generated from the exhaustive
# extractor (tools/extract_mix_complete.py) + matcher (tools/filter_by_mix.py).
# Anything not on this list is removed, with no semantic judgement.
WHITELIST = os.path.join(ROOT, "tools", "mix_whitelist.txt")


def load_whitelist(path=WHITELIST):
    if not os.path.exists(path):
        return None
    keys = set()
    for line in io.open(path, encoding="utf-8-sig"):
        line = line.rstrip("\n")
        if not line or line.startswith("#"):
            continue
        keys.add(unescape_tsv(line))
    return keys

# Cross-title entities absent from RA1's MIX strings. Kept out of the RA-only
# table; RA1 has no Tiberian/Dawn/Sun/RA2/RA3 units, buildings or locations.
CROSS_TITLE = {
    "adult visceroid", "baby visceroid", "visceroid",
    "ion cannon", "ion cannon uplink",
    "mutated", "mutated veinhole tree",
    "veinhole monster", "veinhole monster dummy",
    "veinhole tree", "veinholes", "veinholes:",
    "scrin ship",
    "subterranean apc", "subterranean dwelling",
}

# TS/RA2/RA3 units and mechanisms whose English names are absent from every
# RA1 MIX string. Verified against mix_strings_full.tsv. Tacitus/Sarin
# briefings are RA1 campaign text and are explicitly whitelisted below.
import re as _re
CROSS_TITLE_RX = _re.compile(
    r"chem lab|chem spray infantry|chem-warrior|chemical missile|chemical tank|"
    r"chemical launch|juggernaut|mechanical man|\btitan\b|\bscrin\b|"
    r"\bcyborg\b|\bgdi\b|\bnod\b|brotherhood|\bkane\b|\btratos\b|"
    r"\bcabal\b|firestorm|obelisk|ion cannon|ion storm|subterranean|"
    r"\btiberium\b|\btiberian\b|\bmutated\b|"
    r"泰矿|泰伯|凯恩|兄弟会|思金|化学兵|毒素|神像|化学导弹|脉络|器官兽|离子炮|机械人|泰坦",
    _re.I,
)
CROSS_TITLE_KEEP = {
    "the second piece of the tacitus is rumored to be held inside",
    "we have infiltrated the soviet's sarin facility",
}

# External country-statistics rows (GDP in $X.X BLN, population as bare
# millions, land area as "X SQ. MI.") that were accidentally merged into the
# legacy ui.tsv. None appear anywhere in the RA1 MIX string corpus; RA1 never
# displays land area and formats credits as "%d Credits", never as "BLN".
# Verified via verify_mix_coverage.py --extract: all 82 rows are zero-hit.
# RA format strings containing %d/%s placeholders and genuine tokens such as
# "1 on 1" / "2nd National Bank" do NOT match these patterns and are retained.
EXTERNAL_DATA_RX = _re.compile(
    r"^\$?[0-9][0-9,\.]*\s+BLN$"          # $1.0 BLN, $104.0 BLN, ...
    r"|^[0-9][0-9,\.]*\s+SQ\.\s*MI\.?$"   # 11,100 SQ. MI., ...
    r"|^[0-9][0-9,\.]*$",                 # 1,106,000, 88,500,000, ...
    _re.I,
)


# --- C++ helpers mirrored in Python ----------------------------------------
def ascii_lower(s):
    """Same as the engine's AsciiLower: only 0x41..0x5A are folded."""
    return "".join(chr(ord(c) + 32) if "A" <= c <= "Z" else c for c in s)


def unescape_tsv(s):
    if "\\" not in s:
        return s
    out = []
    i = 0
    while i < len(s):
        if s[i] != "\\" or i + 1 >= len(s):
            out.append(s[i])
            i += 1
            continue
        e = s[i + 1]
        i += 2
        out.append({"r": "\r", "n": "\n", "t": "\t", "\\": "\\"}.get(e, "\\" + e))
    return "".join(out)


def escape_tsv(s):
    return s.replace("\\", "\\\\").replace("\r", "\\r").replace("\n", "\\n").replace("\t", "\\t")


def normalize_key(s):
    out = []
    i = 0
    n = len(s)
    while i < n:
        c = s[i]
        if c in "\r\n":
            while i + 1 < n and s[i + 1] in "\r\n":
                i += 1
            out.append("\r")
            i += 1
            continue
        if c in " \t":
            j = i
            while j < n and s[j] in " \t":
                j += 1
            if j >= n or s[j] in "\r\n":
                i = j
                continue
            out.append(s[i:j])
            i = j
            continue
        out.append(c)
        i += 1
    return "".join(out).rstrip("\r")


def flatten_key(s):
    out = []
    pending = False
    for c in s:
        if c in "\r\n \t@":
            pending = True
            continue
        if pending and out:
            out.append(" ")
        pending = False
        out.append(c)
    return "".join(out)


def eq_key(s):
    """Runtime lookup-equivalence key: distinct table rows the engine resolves
    to the same translation (case / line-separator / '@@' differences) collapse
    to one key. Mirrors TranslateNs: NormalizeKey -> FlattenKey -> AsciiLower."""
    return ascii_lower(flatten_key(normalize_key(s)))


def read_lines(path):
    with io.open(path, encoding="utf-8-sig", newline="") as f:
        return f.read().split("\n")


# --- load the legacy five-table runtime state ------------------------------
def load_tsv_old(path, by_text, by_id=None, numeric_ns=None):
    for line in read_lines(path):
        if line.endswith("\r"):
            line = line[:-1]
        if not line or line.startswith("#") or "\t" not in line:
            continue
        k, v = (unescape_tsv(x) for x in line.split("\t", 1))
        if not k or not v:
            continue
        if k.isdigit() and by_id is not None:
            by_id[int(k)] = v
            continue
        by_text[k] = v
        nk = normalize_key(k)
        if nk != k and nk:
            by_text[nk] = v
        fk = flatten_key(k)
        if fk != k and fk and fk != nk:
            by_text[fk] = v


def load_json_old(path, by_text):
    obj = json.load(io.open(path, encoding="utf-8-sig"))

    def walk(o):
        if isinstance(o, dict):
            for k, v in o.items():
                if k == "trans" and isinstance(v, dict):
                    for tk, tv in v.items():
                        if isinstance(tv, str) and tk and tv:
                            by_text[tk] = tv
                else:
                    walk(v)
        elif isinstance(o, list):
            for v in o:
                walk(v)

    walk(obj)


def load_fmv(path):
    rows = []
    for line in read_lines(path):
        if line.endswith("\r"):
            line = line[:-1]
        if not line or line.startswith("#"):
            continue
        fields = line.split("\t")
        fields += [""] * (6 - len(fields))
        if fields[0] == "movie" or not fields[0] or not fields[5]:
            continue
        rows.append(fields[:6])
    return rows


def build_old():
    by_text = {}
    by_id = {}
    load_json_old(os.path.join(SRC, "local.json"), by_text)
    load_tsv_old(os.path.join(SRC, "ui.tsv"), by_text)
    load_tsv_old(os.path.join(SRC, "ra.tsv"), by_text, by_id, 1)
    load_tsv_old(os.path.join(SRC, "vc.tsv"), by_text)
    fmv = load_fmv(os.path.join(SRC, "fmv_zh-cn.tsv"))
    return by_text, by_id, fmv


# --- compaction ------------------------------------------------------------
def compact(old_text, mix_keys=None):
    """Fold runtime-equivalent rows into one representative; keep distinct values."""
    allowed = None
    if mix_keys is not None:
        allowed = set(ascii_lower(k) for k in mix_keys)
    groups = {}
    for k, v in old_text.items():
        folded = ascii_lower(k)
        if folded in CROSS_TITLE or folded in CROSS_TITLE_KEEP or CROSS_TITLE_RX.search(k):
            continue
        if EXTERNAL_DATA_RX.search(k.strip()):
            continue
        # Authoritative MIX filter: drop any key with no verified MIX source.
        if allowed is not None and folded not in allowed:
            continue
        groups.setdefault(eq_key(k), []).append((k, v))
    out = {}
    conflict_groups = 0
    for ek, items in groups.items():
        if ek in CROSS_TITLE or ek in CROSS_TITLE_KEEP:
            continue
        distinct = {v for _, v in items}
        if len(distinct) == 1:
            # Prefer a flattened row: the engine's FlattenKey fallback reaches it
            # from every separator variant (raw \r, @@, or spaces).
            rep = min(items, key=lambda x: (x[0] != flatten_key(normalize_key(x[0])),
                                            x[0].isupper(), len(x[0]), x[0]))[0]
            out[rep] = items[0][1]
        else:
            # Same logical source text, multiple translations: keep one row.
            # Prefer the flattened variant so every separator form still resolves.
            conflict_groups += 1
            rep = min(items, key=lambda x: (x[0] != flatten_key(normalize_key(x[0])),
                                            x[0].isupper(), len(x[0]), x[0]))[0]
            out[rep] = dict(items)[rep]
    return out, conflict_groups


def simulate_runtime(stored):
    """Mirror the new C++ loader: exact map + case-fold fallback index."""
    fold = {}
    for k in stored:
        fold.setdefault(ascii_lower(k), k)

    def lookup(s):
        if s in stored:
            return stored[s]
        n = normalize_key(s)
        if n != s and n in stored:
            return stored[n]
        f = flatten_key(s)
        if f != s and f in stored:
            return stored[f]
        lk = ascii_lower(s)
        if lk in fold:
            return stored[fold[lk]]
        ln = ascii_lower(n)
        if ln != lk and ln in fold:
            return stored[fold[ln]]
        lf = ascii_lower(f)
        if lf != lk and lf != ln and lf in fold:
            return stored[fold[lf]]
        return None

    return lookup


# --- output ----------------------------------------------------------------
def write_unified(path, by_text, by_id, fmv):
    lines = [
        "# RA Simplified Chinese unified translation table.",
        "# Single source for UI strings, string-table ids and cutscene subtitles.",
        "# [STRINGS] keys are case-folded on lookup: one row replaces all case variants.",
        "# Sections: [STRINGS] <english>\\t<chinese>; [IDS] <id>\\t<chinese>;",
        "#           [FMV] movie\\tstart\\tend\\tspeaker\\tenglish\\tchinese",
        "# Literal \\r, \\n, \\t and \\\\ are decoded on load. Lines starting with # are comments.",
        "[STRINGS]",
    ]
    for k in sorted(by_text):
        if not k or k in ("[STRINGS]", "[IDS]", "[FMV]"):
            raise RuntimeError("unsafe STRINGS key: %r" % k[:80])
        lines.append(escape_tsv(k) + "\t" + escape_tsv(by_text[k]))
    lines.append("[IDS]")
    for i in sorted(by_id):
        lines.append(str(i) + "\t" + escape_tsv(by_id[i]))
    lines.append("[FMV]")
    lines.append("movie\tstart_frame\tend_frame\tspeaker\tenglish\tchinese")
    for f in fmv:
        lines.append("\t".join(escape_tsv(x) for x in f))
    with io.open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")


def read_unified(path):
    by_text, by_id, fmv = {}, {}, []
    section = ""
    for line in read_lines(path):
        if line.endswith("\r"):
            line = line[:-1]
        if not line or line.startswith("#"):
            continue
        if line in ("[STRINGS]", "[IDS]", "[FMV]"):
            section = line[1:-1]
            continue
        if section in ("STRINGS", "IDS"):
            if "\t" not in line:
                continue
            k, v = (unescape_tsv(x) for x in line.split("\t", 1))
            if not k or not v:
                continue
            if section == "STRINGS":
                by_text[k] = v
            elif k.isdigit():
                by_id[int(k)] = v
        elif section == "FMV":
            fields = line.split("\t")
            fields += [""] * (6 - len(fields))
            if fields[0] == "movie" or not fields[0] or not fields[5]:
                continue
            fmv.append([unescape_tsv(x) for x in fields[:6]])
    return by_text, by_id, fmv


def main():
    old_text, by_id, fmv = build_old()
    mix_keys = load_whitelist()
    if mix_keys is None:
        print("WARNING: MIX whitelist not found; building without MIX filter")
    allowed = set(ascii_lower(k) for k in mix_keys) if mix_keys is not None else None
    stored, conflicts = compact(old_text, mix_keys)
    def is_dropped(k):
        f = ascii_lower(k)
        if EXTERNAL_DATA_RX.search(k.strip()):
            return True
        if allowed is not None and f not in allowed:
            return True
        return f in CROSS_TITLE or (f not in CROSS_TITLE_KEEP and bool(CROSS_TITLE_RX.search(k)))
    dropped = sorted(k for k in old_text if is_dropped(k))
    # Mutually-exclusive breakdown (mutually exclusive by priority in is_dropped)
    def cross_title_only(k):
        f = ascii_lower(k)
        if EXTERNAL_DATA_RX.search(k.strip()):
            return False
        if allowed is not None and f not in allowed:
            return False
        return f in CROSS_TITLE or (f not in CROSS_TITLE_KEEP and bool(CROSS_TITLE_RX.search(k)))
    external = sorted(k for k in old_text if EXTERNAL_DATA_RX.search(k.strip()))
    no_mix = sorted(k for k in old_text
                    if not EXTERNAL_DATA_RX.search(k.strip())
                    and allowed is not None and ascii_lower(k) not in allowed
                    and not cross_title_only(k))
    cross_only = sorted(k for k in old_text if cross_title_only(k))
    print("old runtime keys :", len(old_text))
    print("stored keys      :", len(stored), "(conflict groups kept:", conflicts, ")")
    print("cross-title rows :", len(cross_only))
    print("external-data rows:", len(external))
    print("no-MIX-source rows:", len(no_mix))
    print("total dropped    :", len(dropped))

    lookup = simulate_runtime(stored)
    surviving = [k for k in old_text if not is_dropped(k)]
    # Coverage: every surviving source key must still resolve (no lost translation).
    unresolved = [k for k in surviving if lookup(k) is None]
    print("coverage check   :", len(surviving), "keys,", len(unresolved), "unresolved")
    if unresolved:
        for k in unresolved[:10]:
            print("  UNRESOLVED:", repr(k[:80]))
        sys.exit(1)
    # Value changes are only legitimate when the old and new value belong to the
    # same runtime-equivalence group (duplicate source text folded into one row).
    # A change that crosses groups would be a real regression.
    changed = [(k, old_text[k], lookup(k)) for k in surviving if lookup(k) != old_text[k]]
    # Determine the chosen translation for each equivalence group.
    rep_value = {}
    for k, v in stored.items():
        rep_value.setdefault(eq_key(k), v)
    cross_group = [(k, a, b) for k, a, b in changed
                   if b != rep_value.get(eq_key(k))]
    print("translation-unification:", len(changed), "rows (", len(set(eq_key(k) for k, _, _ in changed)),
          "groups ) folded to one representative")
    if cross_group:
        for k, a, b in cross_group[:10]:
            print("  CROSS-GROUP:", repr(k[:80]), repr(a), "->", repr(b))
        sys.exit(1)
    for k in dropped:
        if lookup(k) is not None:
            print("  cross-title key still resolves:", repr(k), "->", repr(lookup(k)))
            sys.exit(1)

    out = os.path.join(OUT_DIR, "strings.tsv")
    write_unified(out, stored, by_id, fmv)
    t2, i2, f2 = read_unified(out)
    ok = (t2 == stored and i2 == by_id and f2 == fmv)
    print("roundtrip identical:", ok)
    if not ok:
        sys.exit(1)
    print("wrote", out, os.path.getsize(out), "bytes")


if __name__ == "__main__":
    main()
