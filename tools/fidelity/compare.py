"""Compares a candidate PDF (Wordforge's) with a Microsoft Word reference PDF.

Both PDFs are rasterised by the same renderer (PyMuPDF/MuPDF) at the same resolutions, so
differences come from the documents, not from two different rasterisers. Nothing is
normalised away: pages are compared where they are, so changed wrapping, pagination or moved
content shows up as differences.

    python tools/fidelity/compare.py reference.pdf candidate.pdf out-dir \
        [--dpi 150 200 300] [--word-facts word-facts.json] [--layout layout.json]

Writes out-dir/report.json and out-dir/report.html, plus for the first resolution a heatmap
and a side-by-side image of each page. Lengths are in points (pt) and millimetres (mm).

Visual measures per page and resolution: the share of pixels that differ, the share of inked
pixels that differ, SSIM, difference boxes and a severity. Geometry measures: words of the two
PDFs aligned in reading order; for each matched word its page, x and baseline in both; page
assignment, line-start agreement, horizontal and vertical offsets, cumulative vertical drift
per page and the first point of divergence; fonts and sizes. With Word's own facts
(word-reference.ps1) and Wordforge's layout (wordforge_roundtrip inspect-layout), it also
compares each paragraph's page.
"""
from __future__ import annotations

import argparse
import difflib
import html
import json
import math
import os
import re
import statistics
import unicodedata
import sys
from collections import Counter, deque

import numpy as np
import pymupdf

MM_PER_PT = 25.4 / 72
INK = 0.75  # a pixel darker than this (0 black, 1 white) carries ink
DIFF = 0.125  # pixels whose grey levels differ by more than this differ
TILE_PT = 4.0  # difference boxes are built from tiles of this size

SEVERITY_ORDER = ["none", "minor", "moderate", "major", "critical"]


def mm(points: float) -> float:
    return round(points * MM_PER_PT, 3)


# ---------------------------------------------------------------- rasterising and pixels
def render(document: pymupdf.Document, index: int, dpi: int) -> np.ndarray:
    """Page `index` as greyscale floats in [0, 1] (1 white)."""
    pix = document[index].get_pixmap(dpi=dpi, colorspace=pymupdf.csGRAY, alpha=False)
    data = np.frombuffer(pix.samples, dtype=np.uint8).reshape(pix.height, pix.stride)[:, : pix.width]
    return data.astype(np.float32) / 255.0


def pad(a: np.ndarray, b: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    """Both images on the same canvas (white), anchored at the top-left as on paper."""
    h, w = max(a.shape[0], b.shape[0]), max(a.shape[1], b.shape[1])

    def grow(x):
        out = np.ones((h, w), dtype=np.float32)
        out[: x.shape[0], : x.shape[1]] = x
        return out

    return grow(a), grow(b)


def box_filter(x: np.ndarray, radius: int) -> np.ndarray:
    """Mean over a (2r+1)^2 window, edges clamped, through summed-area tables."""
    p = np.pad(x, radius + 1, mode="edge").astype(np.float64)
    s = p.cumsum(0).cumsum(1)
    k = 2 * radius + 1
    total = s[k:, k:] - s[:-k, k:] - s[k:, :-k] + s[:-k, :-k]
    return (total / (k * k))[: x.shape[0], : x.shape[1]]


def ssim(a: np.ndarray, b: np.ndarray, radius: int = 3) -> float:
    """Mean structural similarity (Wang et al. 2004) with a uniform 7x7 window."""
    c1, c2 = (0.01) ** 2, (0.03) ** 2
    mu_a, mu_b = box_filter(a, radius), box_filter(b, radius)
    var_a = box_filter(a * a, radius) - mu_a * mu_a
    var_b = box_filter(b * b, radius) - mu_b * mu_b
    cov = box_filter(a * b, radius) - mu_a * mu_b
    value = ((2 * mu_a * mu_b + c1) * (2 * cov + c2)) / ((mu_a**2 + mu_b**2 + c1) * (var_a + var_b + c2))
    return float(value.mean())


def difference_boxes(mask: np.ndarray, dpi: int) -> list[dict]:
    """Connected regions of differing tiles, as rectangles in points."""
    tile = max(1, int(round(TILE_PT * dpi / 72)))
    h, w = mask.shape
    th, tw = math.ceil(h / tile), math.ceil(w / tile)
    padded = np.zeros((th * tile, tw * tile), dtype=bool)
    padded[:h, :w] = mask
    tiles = padded.reshape(th, tile, tw, tile).sum(axis=(1, 3))
    hot = tiles > 0
    seen = np.zeros_like(hot)
    boxes = []
    for y, x in zip(*np.nonzero(hot)):
        if seen[y, x]:
            continue
        queue = deque([(y, x)])
        seen[y, x] = True
        y0 = y1 = y
        x0 = x1 = x
        pixels = 0
        while queue:
            cy, cx = queue.popleft()
            pixels += int(tiles[cy, cx])
            y0, y1, x0, x1 = min(y0, cy), max(y1, cy), min(x0, cx), max(x1, cx)
            for ny in (cy - 1, cy, cy + 1):  # 8-connected
                for nx in (cx - 1, cx, cx + 1):
                    if 0 <= ny < th and 0 <= nx < tw and hot[ny, nx] and not seen[ny, nx]:
                        seen[ny, nx] = True
                        queue.append((ny, nx))
        scale = tile * 72 / dpi
        boxes.append({"x": round(x0 * scale, 2), "y": round(y0 * scale, 2),
                      "width": round((x1 - x0 + 1) * scale, 2), "height": round((y1 - y0 + 1) * scale, 2),
                      "pixels": pixels})
    boxes.sort(key=lambda b: -b["pixels"])
    return boxes


def severity(ink_changed: float, ssim_value: float) -> str:
    if ink_changed < 0.001:
        return "none"
    if ink_changed < 0.02 and ssim_value > 0.99:
        return "minor"
    if ink_changed < 0.10:
        return "moderate"
    if ink_changed < 0.35:
        return "major"
    return "critical"


def save_grey_rgb(path: str, rgb: np.ndarray) -> None:
    h, w, _ = rgb.shape
    pix = pymupdf.Pixmap(pymupdf.csRGB, w, h, np.ascontiguousarray(rgb, dtype=np.uint8).tobytes(), False)
    pix.save(path)


def heatmap(a: np.ndarray, b: np.ndarray, mask: np.ndarray) -> np.ndarray:
    """Reference in light grey, candidate-only ink blue, reference-only ink red, other differences orange."""
    base = (200 + 55 * np.minimum(a, b)).astype(np.uint8)
    rgb = np.stack([base, base, base], axis=-1)
    only_ref = mask & (a < INK) & (b >= INK)
    only_cand = mask & (b < INK) & (a >= INK)
    other = mask & ~only_ref & ~only_cand
    rgb[only_ref] = (220, 40, 40)
    rgb[only_cand] = (40, 90, 220)
    rgb[other] = (240, 150, 20)
    return rgb


def visual(reference: pymupdf.Document, candidate: pymupdf.Document, out_dir: str, dpis: list[int]) -> dict:
    pages = max(len(reference), len(candidate))
    result = {"referencePages": len(reference), "candidatePages": len(candidate), "dpi": dpis, "pages": []}
    for index in range(pages):
        page = {"page": index + 1, "resolutions": []}
        if index >= len(reference) or index >= len(candidate):
            page["missing"] = "candidate" if index >= len(candidate) else "reference"
            page["severity"] = "critical"
            result["pages"].append(page)
            continue
        ref_rect, cand_rect = reference[index].rect, candidate[index].rect
        page["size"] = {"reference": [round(ref_rect.width, 2), round(ref_rect.height, 2)],
                        "candidate": [round(cand_rect.width, 2), round(cand_rect.height, 2)]}
        worst = "none"
        for n, dpi in enumerate(dpis):
            a, b = pad(render(reference, index, dpi), render(candidate, index, dpi))
            mask = np.abs(a - b) > DIFF
            ink = (a < INK) | (b < INK)
            changed = float(mask.mean())
            ink_count = int(ink.sum())
            ink_changed = float((mask & ink).sum() / ink_count) if ink_count else 0.0
            value = ssim(a, b)
            level = severity(ink_changed, value)
            entry = {"dpi": dpi, "changedPixels": round(changed, 6), "changedInk": round(ink_changed, 6),
                     "ssim": round(value, 6), "severity": level}
            if n == 0:
                boxes = difference_boxes(mask, dpi)
                entry["boxes"] = boxes[:200]
                entry["boxCount"] = len(boxes)
                stem = f"page-{index + 1:03d}"
                save_grey_rgb(os.path.join(out_dir, f"{stem}-heatmap.png"), heatmap(a, b, mask))
                grey = lambda x: np.repeat((x * 255).astype(np.uint8)[:, :, None], 3, axis=2)
                gap = np.full((a.shape[0], 8, 3), 255, dtype=np.uint8)
                gap[:, 3:5] = (120, 120, 120)
                side = np.concatenate([grey(a), gap, grey(b), gap, heatmap(a, b, mask)], axis=1)
                save_grey_rgb(os.path.join(out_dir, f"{stem}-side-by-side.png"), side)
                entry["heatmap"] = f"{stem}-heatmap.png"
                entry["sideBySide"] = f"{stem}-side-by-side.png"
            page["resolutions"].append(entry)
            if SEVERITY_ORDER.index(level) > SEVERITY_ORDER.index(worst):
                worst = level
        page["severity"] = worst
        result["pages"].append(page)
    return result


# ---------------------------------------------------------------- text geometry
SUBSET = re.compile(r"^[A-Z]{6}\+")


def font_family(name: str) -> str:
    """'BCDEEE+Aptos-Bold' and 'AAAAAA+Aptos,Bold' -> 'aptos'."""
    name = SUBSET.sub("", name)
    name = re.split(r"[-,]", name)[0]
    name = re.sub(r"(?i)(PSMT|MT|PS)$", "", name)
    name = re.sub(r"(?i)(bold|italic|oblique|regular)", "", name)
    return re.sub(r"[^a-z0-9]", "", name.lower())


def words(document: pymupdf.Document) -> list[dict]:
    """Every word in reading order with its page, box, baseline, font and size."""
    out = []
    for p, page in enumerate(document):
        raw = page.get_text("rawdict")
        for b, block in enumerate(raw["blocks"]):
            for l, line in enumerate(block.get("lines", [])):
                first = True
                current = None
                for span in line["spans"]:
                    for char in span["chars"]:
                        c = char["c"]
                        if c.isspace():
                            if current:
                                out.append(current)
                            current = None
                            continue
                        x0, y0, x1, y1 = char["bbox"]
                        if current is None:
                            current = {"text": "", "page": p, "x0": x0, "x1": x1, "top": y0, "bottom": y1,
                                       "baseline": char["origin"][1], "font": span["font"],
                                       "size": span["size"], "line": (p, b, l), "lineStart": first}
                            first = False
                        current["text"] += c
                        current["x1"] = max(current["x1"], x1)
                if current:
                    out.append(current)
    return out


def norm(text: str) -> str:
    """Matching key of a word. NFKC folds presentation forms (a PDF that extracts the "fi"
    ligature as U+FB01 still has the word "figure"); positions are never normalised."""
    return unicodedata.normalize("NFKC", text).strip(".,;:!?\"'()[]{}“”‘’").lower()


def geometry(reference: pymupdf.Document, candidate: pymupdf.Document) -> dict:
    ref, cand = words(reference), words(candidate)
    a, b = [norm(w["text"]) for w in ref], [norm(w["text"]) for w in cand]
    matcher = difflib.SequenceMatcher(None, a, b, autojunk=False)
    pairs, used_a, used_b = [], set(), set()
    for block in matcher.get_matching_blocks():
        for k in range(block.size):
            pairs.append((ref[block.a + k], cand[block.b + k]))
            used_a.add(block.a + k)
            used_b.add(block.b + k)
    # Words the sequence alignment left over that exist on both sides were drawn in another
    # order (Wordforge draws headers and footers after the body); pair each with the nearest
    # unpaired word of the same text on the same page, and report them as moved, not lost.
    spare = {}
    for j, w in enumerate(cand):
        if j not in used_b:
            spare.setdefault(b[j], []).append(j)
    moved = 0
    for i, w in enumerate(ref):
        if i in used_a or not spare.get(a[i]):
            continue
        options = spare[a[i]]
        j = min(options, key=lambda j: (cand[j]["page"] != w["page"], abs(cand[j]["baseline"] - w["baseline"]) + abs(cand[j]["x0"] - w["x0"])))
        options.remove(j)
        pairs.append((w, cand[j]))
        moved += 1
    order = {id(w): i for i, w in enumerate(ref)}
    pairs.sort(key=lambda p: order[id(p[0])])
    result = {"referenceWords": len(ref), "candidateWords": len(cand), "matchedWords": len(pairs),
              "movedWords": moved,
              "unmatchedReference": len(ref) - len(pairs), "unmatchedCandidate": len(cand) - len(pairs)}
    if not pairs:
        result["firstDivergence"] = None
        return result
    same_page = [r["page"] == c["page"] for r, c in pairs]
    starts = [(r, c) for r, c in pairs if r["lineStart"]]
    agree = sum(1 for r, c in starts if c["lineStart"])
    dx = [c["x0"] - r["x0"] for r, c in pairs if r["page"] == c["page"]]
    dy = [c["baseline"] - r["baseline"] for r, c in pairs if r["page"] == c["page"]]
    fonts_same = sum(1 for r, c in pairs if font_family(r["font"]) == font_family(c["font"]))
    sizes_same = sum(1 for r, c in pairs if abs(r["size"] - c["size"]) < 0.05)

    def summary(values):
        if not values:
            return None
        absolute = sorted(abs(v) for v in values)
        p95 = absolute[min(len(absolute) - 1, int(0.95 * len(absolute)))]
        return {"medianPt": round(statistics.median(values), 3), "medianAbsPt": round(statistics.median(absolute), 3),
                "p95AbsPt": round(p95, 3), "maxAbsPt": round(absolute[-1], 3),
                "medianAbsMm": mm(statistics.median(absolute)), "p95AbsMm": mm(p95)}

    # Cumulative drift: the median baseline offset of each reference page's matched words, and
    # the offset of the page's last matched word (how far the page has drifted by its end).
    drift = []
    for page in sorted({r["page"] for r, _ in pairs}):
        on = [(r, c) for r, c in pairs if r["page"] == page]
        same = [(r, c) for r, c in on if c["page"] == page]
        entry = {"page": page + 1, "words": len(on), "onSamePage": len(same)}
        if same:
            offsets = [c["baseline"] - r["baseline"] for r, c in same]
            entry["medianDyPt"] = round(statistics.median(offsets), 3)
            entry["endDyPt"] = round(offsets[-1], 3)
            entry["endDyMm"] = mm(offsets[-1])
        candidate_pages = Counter(c["page"] for _, c in on)
        entry["candidatePages"] = {str(k + 1): v for k, v in sorted(candidate_pages.items())}
        drift.append(entry)

    first = None
    for r, c in pairs:
        reasons = []
        if r["page"] != c["page"]:
            reasons.append("page")
        if r["lineStart"] != c["lineStart"]:
            reasons.append("line break")
        if r["page"] == c["page"] and abs(c["baseline"] - r["baseline"]) > 1.0:
            reasons.append("baseline")
        if r["page"] == c["page"] and abs(c["x0"] - r["x0"]) > 1.0:
            reasons.append("x")
        if font_family(r["font"]) != font_family(c["font"]):
            reasons.append("font")
        if reasons:
            first = {"word": r["text"], "reasons": reasons,
                     "reference": {"page": r["page"] + 1, "x": round(r["x0"], 2), "baseline": round(r["baseline"], 2),
                                   "font": SUBSET.sub("", r["font"]), "size": round(r["size"], 2)},
                     "candidate": {"page": c["page"] + 1, "x": round(c["x0"], 2), "baseline": round(c["baseline"], 2),
                                   "font": SUBSET.sub("", c["font"]), "size": round(c["size"], 2)}}
            break
    result.update({
        "samePage": round(sum(same_page) / len(pairs), 4),
        "lineStartAgreement": round(agree / len(starts), 4) if starts else 1.0,
        "referenceLines": len({r["line"] for r in ref}), "candidateLines": len({c["line"] for c in cand}),
        "dx": summary(dx), "dy": summary(dy),
        "sameFont": round(fonts_same / len(pairs), 4), "sameSize": round(sizes_same / len(pairs), 4),
        "fonts": {"reference": dict(Counter(SUBSET.sub("", w["font"]) for w in ref).most_common(8)),
                  "candidate": dict(Counter(SUBSET.sub("", w["font"]) for w in cand).most_common(8))},
        "drift": drift, "firstDivergence": first})
    return result


def paragraphs(word_facts: dict, layout: dict) -> dict:
    """Word's page for each paragraph against Wordforge's, aligned by paragraph text."""
    ref = [p for p in word_facts.get("paragraphs", []) if p.get("text")]
    first_line = {}
    for line in layout.get("lines", []):
        first_line.setdefault(line["paragraph"], line)
    texts = {}
    for line in layout.get("lines", []):
        texts[line["paragraph"]] = texts.get(line["paragraph"], "") + line.get("text", "")
    cand = [{"index": i, "text": re.sub(r"\s+", " ", t).strip()[:80], "page": first_line[i]["page"] + 1,
             "lines": sum(1 for l in layout["lines"] if l["paragraph"] == i), "y": first_line[i]["top"]}
            for i, t in sorted(texts.items()) if t.strip()]
    key = lambda t: re.sub(r"\s+", " ", t).strip()[:40]
    matcher = difflib.SequenceMatcher(None, [key(p["text"]) for p in ref], [key(p["text"]) for p in cand],
                                      autojunk=False)
    rows = []
    for block in matcher.get_matching_blocks():
        for k in range(block.size):
            r, c = ref[block.a + k], cand[block.b + k]
            rows.append({"text": r["text"][:40], "wordPage": r["page"], "wordforgePage": c["page"],
                         "wordLines": r.get("lines"), "wordforgeLines": c["lines"],
                         "wordY": r.get("y"), "wordforgeY": round(c["y"], 2)})
    if not rows:
        return {"matched": 0}
    first = next((row for row in rows if row["wordPage"] != row["wordforgePage"]), None)
    return {"wordParagraphs": len(ref), "wordforgeParagraphs": len(cand), "matched": len(rows),
            "samePage": round(sum(r["wordPage"] == r["wordforgePage"] for r in rows) / len(rows), 4),
            "sameLineCount": round(sum(r["wordLines"] == r["wordforgeLines"] for r in rows) / len(rows), 4),
            "firstPageDifference": first, "rows": rows[:400]}


# ---------------------------------------------------------------- root causes
def causes(report: dict) -> list[dict]:
    """Root-cause categories suggested by the measurements, most fundamental first."""
    out = []
    v, g = report["visual"], report.get("geometry", {})
    sizes = [p.get("size") for p in v["pages"] if p.get("size")]
    if any(abs(s["reference"][0] - s["candidate"][0]) > 0.1 or abs(s["reference"][1] - s["candidate"][1]) > 0.1
           for s in sizes):
        out.append({"category": "page-geometry", "evidence": "page sizes differ: " + json.dumps(sizes[0])})
    if g.get("matchedWords"):
        if g["sameFont"] < 0.98:
            out.append({"category": "font-resolution", "evidence":
                        f"only {g['sameFont']:.1%} of matched words use the same font family; reference "
                        f"{list(g['fonts']['reference'])[:3]}, candidate {list(g['fonts']['candidate'])[:3]}"})
        if g["sameSize"] < 0.98:
            out.append({"category": "font-size", "evidence": f"{g['sameSize']:.1%} of matched words have the same size"})
        if g["lineStartAgreement"] < 0.98:
            out.append({"category": "line-breaking", "evidence":
                        f"{g['lineStartAgreement']:.1%} of Word's line starts are line starts in the candidate"})
        if g["dy"] and g["dy"]["p95AbsPt"] > 1.0:
            out.append({"category": "vertical-metrics", "evidence":
                        f"baseline offset p95 {g['dy']['p95AbsPt']} pt ({g['dy']['p95AbsMm']} mm)"})
        if g["dx"] and g["dx"]["p95AbsPt"] > 1.0:
            out.append({"category": "horizontal-position", "evidence": f"x offset p95 {g['dx']['p95AbsPt']} pt"})
        if g["samePage"] < 1.0 or v["referencePages"] != v["candidatePages"]:
            out.append({"category": "pagination", "evidence":
                        f"{v['referencePages']} pages in Word, {v['candidatePages']} in the candidate; "
                        f"{g['samePage']:.1%} of matched words on the same page"})
        lost = g["unmatchedReference"] / max(1, g["referenceWords"])
        extra = g["unmatchedCandidate"] / max(1, g["candidateWords"])
        if lost > 0.01:
            out.append({"category": "missing-content", "evidence": f"{g['unmatchedReference']} reference words unmatched"})
        if extra > 0.01:
            out.append({"category": "extra-content", "evidence": f"{g['unmatchedCandidate']} candidate words unmatched"})
    if not out and any(p["severity"] not in ("none", "minor") for p in v["pages"]):
        out.append({"category": "rendering", "evidence": "pixels differ while text geometry agrees (lines, shading, pictures?)"})
    return out


# ---------------------------------------------------------------- report
def write_html(report: dict, path: str) -> None:
    e = html.escape
    v, g = report["visual"], report.get("geometry", {})
    rows = []
    for p in v["pages"]:
        if p.get("missing"):
            rows.append(f"<tr><td>{p['page']}</td><td colspan=5 class=critical>missing in the {e(p['missing'])}</td></tr>")
            continue
        r = p["resolutions"]
        cells = "".join(f"<td>{x['ssim']:.4f}<br><small>{x['changedInk']:.2%} ink</small></td>" for x in r)
        rows.append(f"<tr><td>{p['page']}</td><td class={p['severity']}>{p['severity']}</td>{cells}"
                    f"<td>{r[0].get('boxCount', 0)}</td></tr>")
    images = "".join(
        f"<figure><figcaption>Page {p['page']} — Word | candidate | differences</figcaption>"
        f"<img loading=lazy src='{e(p['resolutions'][0]['sideBySide'])}'></figure>"
        for p in v["pages"] if p.get("resolutions"))
    drift_rows = "".join(
        f"<tr><td>{d['page']}</td><td>{d['words']}</td><td>{d['onSamePage']}</td>"
        f"<td>{d.get('medianDyPt', '')}</td><td>{d.get('endDyPt', '')}</td><td>{d.get('endDyMm', '')}</td></tr>"
        for d in g.get("drift", []))
    cause_items = "".join(f"<li><b>{e(c['category'])}</b>: {e(c['evidence'])}</li>" for c in report["causes"]) or "<li>none</li>"
    header = "".join(f"<th>SSIM @{d}</th>" for d in v["dpi"])
    doc = f"""<!doctype html><meta charset=utf-8><title>Fidelity: {e(report['name'])}</title>
<style>body{{font:14px system-ui;margin:16px;max-width:1400px}}table{{border-collapse:collapse}}td,th{{border:1px solid #ccc;padding:3px 8px}}
.none{{background:#dfd}}.minor{{background:#efd}}.moderate{{background:#ffd}}.major{{background:#fdb}}.critical{{background:#f99}}
img{{max-width:100%;border:1px solid #999}}pre{{background:#f4f4f4;padding:8px;overflow:auto}}</style>
<h1>{e(report['name'])}</h1>
<p>Reference (Microsoft Word): <code>{e(report['reference'])}</code><br>Candidate: <code>{e(report['candidate'])}</code></p>
<p>Pages: Word {v['referencePages']}, candidate {v['candidatePages']}. Words matched {g.get('matchedWords', 0)} of
{g.get('referenceWords', 0)}; same page {g.get('samePage', 0):.1%}; Word's line starts kept {g.get('lineStartAgreement', 0):.1%};
same font {g.get('sameFont', 0):.1%}.</p>
<h2>Root-cause categories</h2><ul>{cause_items}</ul>
<h2>First divergence</h2><pre>{e(json.dumps(g.get('firstDivergence'), indent=1))}</pre>
<h2>Pages</h2><table><tr><th>Page</th><th>Severity</th>{header}<th>Boxes</th></tr>{''.join(rows)}</table>
<h2>Vertical drift (matched words on the same page; positive = lower than Word)</h2>
<table><tr><th>Word page</th><th>Words</th><th>On same page</th><th>Median dy pt</th><th>End dy pt</th><th>End dy mm</th></tr>{drift_rows}</table>
<h2>Pages side by side</h2>{images}"""
    with open(path, "w", encoding="utf-8", newline="") as f:
        f.write(doc)


def compare(reference_path: str, candidate_path: str, out_dir: str, dpis: list[int],
            word_facts: str | None = None, layout: str | None = None, name: str | None = None) -> dict:
    os.makedirs(out_dir, exist_ok=True)
    reference, candidate = pymupdf.open(reference_path), pymupdf.open(candidate_path)
    report = {"schema": "wordforge-fidelity-compare/1", "name": name or os.path.basename(out_dir),
              "reference": reference_path, "candidate": candidate_path,
              "renderer": f"PyMuPDF {pymupdf.VersionBind} (MuPDF {pymupdf.VersionFitz})",
              "thresholds": {"ink": INK, "diff": DIFF, "tilePt": TILE_PT},
              "visual": visual(reference, candidate, out_dir, dpis),
              "geometry": geometry(reference, candidate)}
    if word_facts and layout and os.path.exists(word_facts) and os.path.exists(layout):
        with open(word_facts, encoding="utf-8-sig") as f:
            facts = json.load(f)
        with open(layout, encoding="utf-8") as f:
            report["paragraphs"] = paragraphs(facts, json.load(f))
    report["causes"] = causes(report)
    pages = report["visual"]["pages"]
    report["severity"] = max((p["severity"] for p in pages), key=SEVERITY_ORDER.index, default="none")
    with open(os.path.join(out_dir, "report.json"), "w", encoding="utf-8", newline="") as f:
        json.dump(report, f, indent=1)
    write_html(report, os.path.join(out_dir, "report.html"))
    return report


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("reference")
    parser.add_argument("candidate")
    parser.add_argument("out")
    parser.add_argument("--dpi", type=int, nargs="+", default=[150, 200, 300])
    parser.add_argument("--word-facts")
    parser.add_argument("--layout")
    args = parser.parse_args(argv)
    report = compare(args.reference, args.candidate, args.out, args.dpi, args.word_facts, args.layout)
    g = report["geometry"]
    print(f"{report['name']}: severity {report['severity']}; pages {report['visual']['referencePages']}"
          f"->{report['visual']['candidatePages']}; same font {g.get('sameFont', 0):.1%}; line starts "
          f"{g.get('lineStartAgreement', 0):.1%}; causes {[c['category'] for c in report['causes']]}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
