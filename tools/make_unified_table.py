# -*- coding: utf-8 -*-
"""Merge the four RA translation tables + FMV subtitles into one file.

Output: i18n/<lang>/strings.tsv with three sections:

    [STRINGS]   <english>\t<chinese>     -- final, already-expanded text map
    [IDS]       <numeric id>\t<chinese>  -- RA TXT_ string ids
    [FMV]       movie\tstart\tend\tspeaker\tenglish\tchinese

The generator reproduces the C++ loader exactly (LoadJson, LoadTsv with
NormalizeKey/FlattenKey expansion, LoadFmvTable), so the resulting runtime
lookup tables are byte-for-byte identical to the five original files.
"""
import io
import json
import os
import sys

ROOT = os.path.dirname(os.path.abspath(__file__))
# Read the deployed (already de-duplicated) tables; write the merged file to
# the build source tree consumed by CMake.
SRC = os.path.join(ROOT, "legacy_tables")
OUT_DIR = os.path.join(ROOT, os.pardir, "assets", "zh-cn")


# --- C++ UnescapeTsv -------------------------------------------------------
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


# --- C++ NormalizeKey -----------------------------------------------------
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
    res = "".join(out)
    return res.rstrip("\r")


# --- C++ FlattenKey -------------------------------------------------------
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


def read_lines(path):
    with io.open(path, encoding="utf-8-sig", newline="") as f:
        return f.read().split("\n")


def load_tsv(path, ns, by_text, by_id):
    added = 0
    for line in read_lines(path):
        if line.endswith("\r"):
            line = line[:-1]
        if not line or line.startswith("#"):
            continue
        if "\t" not in line:
            continue
        k, v = line.split("\t", 1)
        k = unescape_tsv(k)
        v = unescape_tsv(v)
        if not k or not v:
            continue
        numeric = all("0" <= c <= "9" for c in k)
        if numeric and 0 <= ns < 2:
            by_id.setdefault(ns, {})[int(k)] = v
        elif not numeric:
            by_text[k] = v
            nk = normalize_key(k)
            if nk != k and nk:
                by_text[nk] = v
            fk = flatten_key(k)
            if fk != k and fk and fk != nk:
                by_text[fk] = v
        added += 1
    return added


def load_json(path, by_text):
    with io.open(path, encoding="utf-8-sig") as f:
        obj = json.load(f)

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
    return 0


def load_fmv(path):
    rows = []
    for line in read_lines(path):
        if line.endswith("\r"):
            line = line[:-1]
        if not line or line.startswith("#"):
            continue
        fields = line.split("\t")
        fields += [""] * (6 - len(fields))
        if fields[0] == "movie":
            continue
        if not fields[0] or not fields[5]:
            continue
        rows.append(fields[:6])
    return rows


def build():
    by_text = {}
    by_id = {}
    counts = {}
    counts["local.json"] = (load_json(os.path.join(SRC, "local.json"), by_text), len(by_text))
    before = len(by_text)
    counts["ui.tsv"] = (load_tsv(os.path.join(SRC, "ui.tsv"), -1, by_text, by_id), len(by_text) - before)
    before = len(by_text)
    counts["ra.tsv"] = (load_tsv(os.path.join(SRC, "ra.tsv"), 1, by_text, by_id), len(by_text) - before)
    before = len(by_text)
    counts["vc.tsv"] = (load_tsv(os.path.join(SRC, "vc.tsv"), -1, by_text, by_id), len(by_text) - before)
    fmv = load_fmv(os.path.join(SRC, "fmv_zh-cn.tsv"))
    return by_text, by_id, fmv, counts


def write_unified(path, by_text, by_id, fmv):
    lines = []
    lines.append("# RA Simplified Chinese unified translation table.")
    lines.append("# Single source for UI strings, string-table ids and cutscene subtitles.")
    lines.append("# Sections: [STRINGS] <english>\\t<chinese>; [IDS] <id>\\t<chinese>;")
    lines.append("#           [FMV] movie\\tstart\\tend\\tspeaker\\tenglish\\tchinese")
    lines.append("# Literal \\r, \\n, \\t and \\\\ are decoded on load. Lines starting with # are comments.")
    lines.append("[STRINGS]")
    for k in sorted(by_text):
        if not k or k in ("[STRINGS]", "[IDS]", "[FMV]"):
            raise RuntimeError("unsafe STRINGS key: %r" % k[:80])
        lines.append(escape_tsv(k) + "\t" + escape_tsv(by_text[k]))
    lines.append("[IDS]")
    for i in sorted(by_id.get(1, {})):
        lines.append(str(i) + "\t" + escape_tsv(by_id[1][i]))
    lines.append("[FMV]")
    lines.append("movie\tstart_frame\tend_frame\tspeaker\tenglish\tchinese")
    for f in fmv:
        lines.append("\t".join(escape_tsv(x) for x in f))
    with io.open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")


def read_unified(path):
    """Mirror of the new C++ LoadUnifiedTable (no key expansion)."""
    by_text = {}
    by_id = {}
    fmv = []
    section = ""
    for line in read_lines(path):
        if line.endswith("\r"):
            line = line[:-1]
        if not line or line.startswith("#"):
            continue
        if line in ("[STRINGS]", "[IDS]", "[FMV]"):
            section = line[1:-1]
            continue
        if section == "STRINGS" or section == "IDS":
            if "\t" not in line:
                continue
            k, v = line.split("\t", 1)
            k = unescape_tsv(k)
            v = unescape_tsv(v)
            if not k or not v:
                continue
            if section == "STRINGS":
                by_text[k] = v
            elif k.isdigit():
                by_id[int(k)] = v
        elif section == "FMV":
            fields = line.split("\t")
            fields += [""] * (6 - len(fields))
            if fields[0] == "movie":
                continue
            if not fields[0] or not fields[5]:
                continue
            fmv.append([unescape_tsv(x) for x in fields[:6]])
    return by_text, by_id, fmv


def main():
    by_text, by_id, fmv, counts = build()
    print("source contribution (added rows, cumulative by_text growth):")
    for k, v in counts.items():
        print("  %-12s %6d rows, +%d text keys" % (k, v[0], v[1]))
    print("final: by_text=%d by_id[RA]=%d fmv=%d" % (len(by_text), len(by_id.get(1, {})), len(fmv)))

    out = os.path.join(OUT_DIR, "strings.tsv")
    write_unified(out, by_text, by_id, fmv)

    t2, i2, f2 = read_unified(out)
    ok = (t2 == by_text and i2 == by_id.get(1, {}) and f2 == fmv)
    print("roundtrip identical:", ok)
    if not ok:
        for name, a, b in (("by_text", by_text, t2), ("by_id", by_id.get(1, {}), i2)):
            diff = [k for k in set(a) | set(b) if a.get(k) != b.get(k)]
            print("  %s diffs=%d sample=%s" % (name, len(diff), [(repr(k)[:40], repr(a.get(k))[:30], repr(b.get(k))[:30]) for k in diff[:5]]))
        if f2 != fmv:
            print("  fmv rows src=%d out=%d" % (len(fmv), len(f2)))
        sys.exit(1)
    print("wrote", out, os.path.getsize(out), "bytes")


if __name__ == "__main__":
    main()
