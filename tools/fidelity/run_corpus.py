"""Measures Wordforge against a set of Microsoft Word references.

For each document of a reference set (tools/fidelity/word-reference.ps1, verified with
reference_store.py), Wordforge's headless CLI renders the source DOCX to PDF and writes its
layout; compare.py measures that PDF against Word's. Writes <out>/summary.json and
<out>/index.html: per document the severity, pages, word, line-start, font and page agreement
and the root-cause categories, and across the set how often each category occurs.

    python tools/fidelity/run_corpus.py --references out/fidelity/references/<set> \
        --corpus out/fidelity/corpus --tool build/<dir>/wordforge_roundtrip.exe --out out/fidelity/runs/<name>
"""
from __future__ import annotations

import argparse
import hashlib
import html
import json
import os
import shutil
import subprocess
import sys
import time
from collections import Counter

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import compare  # noqa: E402
import reference_store  # noqa: E402


def sha256(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def run(tool: str, *args: str, timeout: int = 300) -> None:
    env = dict(os.environ, QT_QPA_PLATFORM="offscreen")
    deps = r"C:\dev\wordforge-deps\msys64\clangarm64\bin"
    if os.name == "nt" and os.path.isdir(deps):
        env["PATH"] = deps + os.pathsep + env.get("PATH", "")
    result = subprocess.run([tool, *args], env=env, capture_output=True, text=True, timeout=timeout)
    if result.returncode:
        raise RuntimeError(f"{os.path.basename(tool)} {args[0]} failed ({result.returncode}): {result.stderr.strip()[:300]}")


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--references", required=True)
    parser.add_argument("--corpus", required=True)
    parser.add_argument("--tool", required=True)
    parser.add_argument("--out", required=True)
    parser.add_argument("--dpi", type=int, nargs="+", default=[150, 200, 300])
    parser.add_argument("--only", nargs="*", help="document names (without .docx) to measure")
    args = parser.parse_args(argv)

    verified = reference_store.verify(args.references, args.corpus)
    if verified["errors"]:
        print("reference set failed verification:\n  " + "\n  ".join(verified["errors"]), file=sys.stderr)
        return 1
    # A frozen copy, so a rebuild cannot replace the tool during the run.
    os.makedirs(args.out, exist_ok=True)
    tool = os.path.join(args.out, "tool-" + os.path.basename(args.tool))
    shutil.copy2(args.tool, tool)
    rows, categories = [], Counter()
    for name in verified["documents"]:
        if args.only and name not in args.only:
            continue
        reference_dir = os.path.join(args.references, name)
        source = os.path.join(args.corpus, verified["sources"][name])
        out = os.path.join(args.out, name)
        os.makedirs(out, exist_ok=True)
        row = {"name": name}
        start = time.time()
        try:
            pdf, layout = os.path.join(out, "wordforge.pdf"), os.path.join(out, "wordforge-layout.json")
            run(tool, "render-pdf", source, pdf)
            run(tool, "inspect-layout", source, layout)
            report = compare.compare(os.path.join(reference_dir, "word.pdf"), pdf, out, args.dpi,
                                     os.path.join(reference_dir, "word-facts.json"), layout, name)
            g, v = report["geometry"], report["visual"]
            row.update({"severity": report["severity"], "wordPages": v["referencePages"],
                        "wordforgePages": v["candidatePages"],
                        "ssim150": min((p["resolutions"][0]["ssim"] for p in v["pages"] if p.get("resolutions")), default=None),
                        "matchedWords": g.get("matchedWords", 0), "referenceWords": g.get("referenceWords", 0),
                        "samePage": g.get("samePage"), "lineStarts": g.get("lineStartAgreement"),
                        "sameFont": g.get("sameFont"), "dyP95": (g.get("dy") or {}).get("p95AbsPt"),
                        "paragraphSamePage": report.get("paragraphs", {}).get("samePage"),
                        "causes": [c["category"] for c in report["causes"]],
                        "candidateSha256": sha256(pdf)})
            categories.update(row["causes"])
        except Exception as error:  # noqa: BLE001 - recorded per document
            row.update({"severity": "error", "error": str(error)[:400], "causes": ["tool-failure"]})
            categories.update(["tool-failure"])
        row["seconds"] = round(time.time() - start, 1)
        rows.append(row)
        print(f"{name}: {row['severity']} {row.get('wordPages')}->{row.get('wordforgePages')} "
              f"font {row.get('sameFont')} lines {row.get('lineStarts')} {row['causes']}", flush=True)

    def mean(key):
        values = [r[key] for r in rows if isinstance(r.get(key), (int, float))]
        return round(sum(values) / len(values), 4) if values else None

    summary = {"schema": "wordforge-fidelity-run/1", "references": os.path.abspath(args.references),
               "environment": verified["environment"], "tool": os.path.abspath(args.tool), "toolSha256": sha256(tool),
               "documents": len(rows),
               "comparedDocuments": sum("wordPages" in r for r in rows),
               "samePageCount": sum("wordPages" in r and r["wordPages"] == r.get("wordforgePages")
                                    for r in rows),
               "severity": dict(Counter(r["severity"] for r in rows)),
               "mean": {k: mean(k) for k in ("samePage", "lineStarts", "sameFont", "ssim150", "paragraphSamePage", "dyP95")},
               "categories": dict(categories.most_common()), "rows": rows}
    with open(os.path.join(args.out, "summary.json"), "w", encoding="utf-8", newline="") as f:
        json.dump(summary, f, indent=1)
    e = html.escape
    table = "".join(
        f"<tr><td><a href='{e(r['name'])}/report.html'>{e(r['name'])}</a></td><td class={e(r['severity'])}>{e(r['severity'])}</td>"
        f"<td>{r.get('wordPages', '')}→{r.get('wordforgePages', '')}</td><td>{r.get('ssim150', '')}</td>"
        f"<td>{r.get('samePage', '')}</td><td>{r.get('lineStarts', '')}</td><td>{r.get('sameFont', '')}</td>"
        f"<td>{r.get('dyP95', '')}</td><td>{e(', '.join(r['causes']))}{e(r.get('error', ''))}</td></tr>" for r in rows)
    cats = "".join(f"<li>{e(k)}: {v} documents</li>" for k, v in categories.most_common())
    word = (verified["environment"].get("word") or {})
    page = f"""<!doctype html><meta charset=utf-8><title>Word fidelity run</title>
<style>body{{font:14px system-ui;margin:16px}}table{{border-collapse:collapse}}td,th{{border:1px solid #ccc;padding:3px 8px}}
.none{{background:#dfd}}.minor{{background:#efd}}.moderate{{background:#ffd}}.major{{background:#fdb}}.critical,.error{{background:#f99}}</style>
<h1>Wordforge against Microsoft Word {e(str(word.get('build', '?')))}</h1>
<p>{len(rows)} documents; same page count in {summary['samePageCount']}. Means: {e(json.dumps(summary['mean']))}</p>
<h2>Root-cause categories</h2><ul>{cats}</ul>
<table><tr><th>Document</th><th>Severity</th><th>Pages Word→WF</th><th>Lowest SSIM @150</th><th>Words on same page</th>
<th>Line starts kept</th><th>Same font</th><th>Baseline p95 pt</th><th>Causes</th></tr>{table}</table>"""
    with open(os.path.join(args.out, "index.html"), "w", encoding="utf-8", newline="") as f:
        f.write(page)
    print(json.dumps({k: summary[k] for k in ("documents", "samePageCount", "severity", "mean", "categories")}, indent=1))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
