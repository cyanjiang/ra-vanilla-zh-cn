#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Build ONE combined, frame-accurate subtitle file for RA cutscenes.

Why this exists:
  The old [FMV] section in strings.tsv carried frame numbers produced by
  rebuild_from_transcripts.py, which DISTRIBUTED sentences across the ASR
  span by word count instead of using the real speech times. That drifted
  further out of sync the longer a movie ran. It also dropped shipyard.vqa
  (the ant mission phone call) entirely.

New design:
  * A single file assets/zh-cn/subtitles.srt. Each cutscene starts with a
    "# movie: <vqa name>" header; beneath it are standard SRT cues.
  * Timecodes are derived from the REAL ASR frame timeline (fmv_raw.tsv).
  * Each authoritative sentence + reviewed Chinese is anchored onto that
    timeline by matching its words against the ASR word stream.

Data sources (all authoritative, already in the repo):
  fmv_raw.tsv             ASR real frames + ASR English   (time anchor)
  fmv_zh-cn.tsv           authoritative sentences + reviewed Chinese (primary)
  fmv_english_clean.tsv   cleaned sentences (fallback for movies not in zh-cn)
  fmv_translation_cache.tsv   English -> Chinese for the cleaned sentences

Frame <-> timecode round-trips exactly at FPS=15:
  frame 176 -> 11733 ms -> frame 176.
"""
import csv
import re
import difflib
from pathlib import Path
from collections import defaultdict

# Works both from the project root (data files at ROOT/) and from the
# published tools/ directory (data files alongside the script). ROOT is the
# directory that actually owns assets/zh-cn; DATA is where the TSVs live.
_HERE = Path(__file__).resolve().parent
ROOT = next((d for d in (_HERE, _HERE.parent, _HERE.parent.parent)
             if (d / "assets" / "zh-cn").is_dir()), _HERE)
DATA = _HERE if (_HERE / "fmv_raw.tsv").exists() else ROOT
OUT_FILE = ROOT / "assets" / "zh-cn" / "subtitles.srt"
FPS = 15
MIN_GAP = 3          # frames of visual gap between consecutive captions
MIN_LEN = 8          # minimum on-screen length of a caption


def norm(w):
    w = w.lower().replace("'s", "").replace("\u2019s", "")
    return re.sub(r"[^a-z0-9]", "", w)


def toks(s):
    return [n for n in (norm(x) for x in re.findall(r"[a-z0-9']+", s)) if n]


def read_tsv(p):
    with open(p, encoding="utf-8", newline="") as f:
        return list(csv.DictReader(f, delimiter="\t"))


def load_asr():
    d = defaultdict(list)
    for r in read_tsv(DATA / "fmv_raw.tsv"):
        d[r["movie"]].append((int(r["start_frame"]), int(r["end_frame"]), r["english"]))
    return d


def load_zhcn():
    d = defaultdict(list)
    for r in read_tsv(DATA / "fmv_zh-cn.tsv"):
        d[r["movie"]].append((r["english"], r["chinese"]))
    return d


def load_cache():
    d = {}
    for line in (DATA / "fmv_translation_cache.tsv").read_text(encoding="utf-8").splitlines():
        if "\t" in line:
            en, zh = line.split("\t", 1)
            d[en] = zh
    return d


def load_clean():
    d = defaultdict(list)
    for r in read_tsv(DATA / "fmv_english_clean.tsv"):
        d[r["movie"]].append(r["english"])
    return d


def anchor(asr_rows, sents):
    """Anchor each (english, chinese) sentence onto the real ASR frame line."""
    # ASR word stream, each word carrying a real frame (linear inside a row).
    aw, awf = [], []
    for s, e, txt in asr_rows:
        ts = toks(txt)
        n = len(ts)
        for i, w in enumerate(ts):
            aw.append(w)
            awf.append(s + (e - s) * i / max(1, n - 1) if n > 1 else s)
    if not aw:
        return None

    sw, owner = [], []
    for si, (en, _zh) in enumerate(sents):
        for w in toks(en):
            sw.append(w)
            owner.append(si)
    if not sw:
        return None

    sm = difflib.SequenceMatcher(None, sw, aw, autojunk=False)
    wf = {}
    for tag, i1, i2, j1, j2 in sm.get_opcodes():
        if tag == "equal":
            for k in range(i2 - i1):
                wf[i1 + k] = awf[j1 + k]

    matched = sorted(wf)
    for i in range(len(sw)):
        if i in wf:
            continue
        prev = [m for m in matched if m < i]
        nxt = [m for m in matched if m > i]
        if prev and nxt:
            wf[i] = wf[prev[-1]] + (wf[nxt[0]] - wf[prev[-1]]) * (i - prev[-1]) / (nxt[0] - prev[-1])
        elif prev:
            wf[i] = min(awf[-1], wf[prev[-1]] + 4)
        else:
            wf[i] = max(awf[0], wf[nxt[0]] - 4)

    sf = defaultdict(list)
    for i, si in enumerate(owner):
        sf[si].append(wf[i])

    out, last = [], -1
    for si, (en, zh) in enumerate(sents):
        f = sf.get(si, [])
        if f:
            a = int(round(min(f)))
            b = int(round(max(f)))
        else:
            a = (last + MIN_GAP) if last >= 0 else int(awf[0])
            b = a + MIN_LEN
        if a <= last:
            a = last + MIN_GAP
        b = max(a + MIN_LEN, b)
        out.append((a, b, zh))
        last = b
    return out


def frame_to_tc(f):
    ms = max(0, int(round(f * 1000.0 / FPS)))
    h, ms = divmod(ms, 3600000)
    m, ms = divmod(ms, 60000)
    s, ms = divmod(ms, 1000)
    return "%02d:%02d:%02d,%03d" % (h, m, s, ms)


def main():
    asr, zh, cache, clean = load_asr(), load_zhcn(), load_cache(), load_clean()

    blocks = [
        "# RA cutscene subtitles - generated by build_srt.py; edit the generator, not this file.",
        "# Timecodes are VQA frames at 15 fps. Each '# movie:' line starts a cutscene section.",
        "",
    ]
    total = 0
    per_movie = {}
    skipped = []
    for movie in sorted(set(asr) | set(zh)):
        rows = asr.get(movie, [])
        sents = None
        if movie in zh and zh[movie]:
            sents = zh[movie]
        elif movie in clean and clean[movie]:
            sents = [(en, cache.get(en, "")) for en in clean[movie]]
        if not sents or not rows:
            skipped.append(movie)
            continue
        # Need a real timeline: at least 2 ASR rows with some words.
        asr_words = sum(len(toks(t)) for _, _, t in rows)
        if asr_words < 4:
            skipped.append(movie + "(asr too thin)")
            continue

        res = anchor(rows, sents)
        if not res:
            skipped.append(movie)
            continue

        kept = [(a, b, z.strip()) for (a, b, z) in res if z.strip()]
        if not kept:
            skipped.append(movie + "(no zh text)")
            continue

        blocks.append("# movie: " + movie)
        for i, (a, b, zhtxt) in enumerate(kept, 1):
            blocks.append(str(i))
            blocks.append("%s --> %s" % (frame_to_tc(a), frame_to_tc(b)))
            blocks.append(zhtxt)
            blocks.append("")
        per_movie[movie] = len(kept)
        total += len(kept)

    OUT_FILE.parent.mkdir(parents=True, exist_ok=True)
    with open(OUT_FILE, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(blocks).rstrip("\n") + "\n")

    print("movies written:", len(per_movie), "subtitle lines:", total)
    print("skipped:", ", ".join(skipped))
    print("wrote:", OUT_FILE, "(%d bytes)" % OUT_FILE.stat().st_size)
    for k in ["ally1.vqa", "shipyard.vqa"]:
        print("%-14s %s lines" % (k, per_movie.get(k, "MISSING")))
    # Show the first section of ally1 as a sanity check.
    txt = OUT_FILE.read_text(encoding="utf-8")
    marker = "# movie: ally1.vqa\n"
    if marker in txt:
        seg = txt.split(marker, 1)[1].split("\n# movie:", 1)[0]
        print("---- ally1.vqa (first 16 lines) ----")
        print("\n".join(seg.splitlines()[:16]))


if __name__ == "__main__":
    main()
