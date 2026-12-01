"""Tests for the fidelity framework (compare.py, reference_store.py, matrix.py).

    python -m unittest discover -s tools/fidelity -p "test_*.py"

Needs PyMuPDF and NumPy. PDFs are made here with PyMuPDF, so the tests need no Word.
"""
from __future__ import annotations

import hashlib
import json
import os
import shutil
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pymupdf  # noqa: E402

import compare  # noqa: E402
import matrix  # noqa: E402
import reference_store  # noqa: E402

WORDS = ("Fidelity is measured against Microsoft Word only and nothing is normalised away "
         "so that changed wrapping and pagination are always visible in the report").split()


def make_pdf(path: str, lines: list[list[str]], *, top: float = 72, pitch: float = 16, x: float = 72,
             size: float = 12, per_page: int = 40, width: float = 595.32, height: float = 841.92) -> None:
    doc = pymupdf.open()
    for start in range(0, max(1, len(lines)), per_page):
        page = doc.new_page(width=width, height=height)
        for n, words in enumerate(lines[start:start + per_page]):
            page.insert_text((x, top + n * pitch), " ".join(words), fontname="helv", fontsize=size)
    doc.save(path)


def wrap(words: list[str], per_line: int) -> list[list[str]]:
    return [words[i:i + per_line] for i in range(0, len(words), per_line)]


class CompareTest(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.dir)

    def path(self, name):
        return os.path.join(self.dir, name)

    def test_identical_documents_have_no_differences(self):
        make_pdf(self.path("a.pdf"), wrap(WORDS, 8))
        make_pdf(self.path("b.pdf"), wrap(WORDS, 8))
        report = compare.compare(self.path("a.pdf"), self.path("b.pdf"), self.path("out"), [72, 100])
        self.assertEqual(report["severity"], "none")
        page = report["visual"]["pages"][0]
        self.assertEqual([r["dpi"] for r in page["resolutions"]], [72, 100])
        self.assertAlmostEqual(page["resolutions"][0]["ssim"], 1.0, places=6)
        self.assertEqual(page["resolutions"][0]["boxCount"], 0)
        g = report["geometry"]
        self.assertEqual(g["matchedWords"], len(WORDS))
        self.assertEqual(g["lineStartAgreement"], 1.0)
        self.assertEqual(g["dy"]["maxAbsPt"], 0)
        self.assertIsNone(g["firstDivergence"])
        self.assertEqual(report["causes"], [])
        for name in ("report.json", "report.html", "page-001-heatmap.png", "page-001-side-by-side.png"):
            self.assertTrue(os.path.exists(self.path(os.path.join("out", name))), name)

    def test_changed_wrapping_is_reported_not_normalised(self):
        make_pdf(self.path("a.pdf"), wrap(WORDS, 8))
        make_pdf(self.path("b.pdf"), wrap(WORDS, 7))
        report = compare.compare(self.path("a.pdf"), self.path("b.pdf"), self.path("out"), [72])
        g = report["geometry"]
        self.assertEqual(g["matchedWords"], len(WORDS))  # same words...
        self.assertLess(g["lineStartAgreement"], 0.5)  # ...wrapped differently
        self.assertIn("line-breaking", [c["category"] for c in report["causes"]])
        self.assertNotEqual(report["severity"], "none")
        self.assertGreater(report["visual"]["pages"][0]["resolutions"][0]["boxCount"], 0)
        self.assertIn("line break", g["firstDivergence"]["reasons"])

    def test_vertical_drift_is_measured_in_points_and_millimetres(self):
        make_pdf(self.path("a.pdf"), wrap(WORDS, 8), pitch=16)
        make_pdf(self.path("b.pdf"), wrap(WORDS, 8), pitch=17)
        g = compare.compare(self.path("a.pdf"), self.path("b.pdf"), self.path("out"), [72])["geometry"]
        lines = len(wrap(WORDS, 8))
        self.assertAlmostEqual(g["dy"]["maxAbsPt"], lines - 1, places=1)  # one point per line
        self.assertAlmostEqual(g["drift"][0]["endDyPt"], lines - 1, places=1)
        self.assertAlmostEqual(g["drift"][0]["endDyMm"], (lines - 1) * 25.4 / 72, places=2)
        self.assertEqual(g["lineStartAgreement"], 1.0)

    def test_pagination_and_missing_pages(self):
        lines = wrap(WORDS * 6, 8)
        make_pdf(self.path("a.pdf"), lines, per_page=40)
        make_pdf(self.path("b.pdf"), lines, per_page=10)
        report = compare.compare(self.path("a.pdf"), self.path("b.pdf"), self.path("out"), [50])
        v = report["visual"]
        self.assertLess(v["referencePages"], v["candidatePages"])
        self.assertEqual(v["pages"][-1]["missing"], "reference")
        self.assertEqual(report["severity"], "critical")
        self.assertIn("pagination", [c["category"] for c in report["causes"]])
        self.assertLess(report["geometry"]["samePage"], 1.0)

    def test_font_and_page_size_differences_get_categories(self):
        make_pdf(self.path("a.pdf"), wrap(WORDS, 8))
        doc = pymupdf.open()
        page = doc.new_page(width=595, height=842)
        for n, words in enumerate(wrap(WORDS, 8)):
            page.insert_text((72, 72 + n * 16), " ".join(words), fontname="tiro", fontsize=12)
        doc.save(self.path("b.pdf"))
        categories = [c["category"] for c in compare.compare(
            self.path("a.pdf"), self.path("b.pdf"), self.path("out"), [50])["causes"]]
        self.assertIn("font-resolution", categories)
        self.assertIn("page-geometry", categories)

    def test_ligature_text_and_reading_order_are_not_lost_content(self):
        # Word's PDF says "figure", Wordforge's said U+FB01 "ﬁgure"; and a header drawn after
        # the body comes last in the text stream. Neither is missing content.
        self.assertEqual(compare.norm("ﬁgure."), "figure")
        lines = wrap(WORDS, 8)
        make_pdf(self.path("a.pdf"), [["Company", "confidential"]] + lines)
        doc = pymupdf.open()
        page = doc.new_page(width=595.32, height=841.92)
        for n, words in enumerate(lines):
            page.insert_text((72, 72 + (n + 1) * 16), " ".join(words), fontname="helv", fontsize=12)
        page.insert_text((72, 72), "Company confidential", fontname="helv", fontsize=12)  # drawn last
        doc.save(self.path("b.pdf"))
        g = compare.compare(self.path("a.pdf"), self.path("b.pdf"), self.path("out"), [50])["geometry"]
        self.assertEqual(g["unmatchedReference"], 0)
        self.assertEqual(g["movedWords"], 2)
        self.assertEqual(g["dy"]["maxAbsPt"], 0)

    def test_font_family_names(self):
        self.assertEqual(compare.font_family("BCDEEE+Aptos"), "aptos")
        self.assertEqual(compare.font_family("AAAAAA+Aptos-Bold"), "aptos")
        self.assertEqual(compare.font_family("ArialMT,Italic"), "arial")
        self.assertNotEqual(compare.font_family("ArialNarrow"), compare.font_family("Arial"))

    def test_ssim_and_boxes(self):
        import numpy as np
        a = np.ones((60, 60), dtype=np.float32)
        b = a.copy()
        b[10:20, 30:50] = 0
        self.assertAlmostEqual(compare.ssim(a, a), 1.0)
        self.assertLess(compare.ssim(a, b), 1.0)
        boxes = compare.difference_boxes(np.abs(a - b) > compare.DIFF, 72)
        self.assertEqual(len(boxes), 1)
        self.assertLessEqual(boxes[0]["x"], 30)
        self.assertGreaterEqual(boxes[0]["x"] + boxes[0]["width"], 50)


class ReferenceStoreTest(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.dir)
        self.corpus = os.path.join(self.dir, "corpus")
        self.set = os.path.join(self.dir, "set")
        os.makedirs(self.corpus)
        os.makedirs(os.path.join(self.set, "doc"))
        with open(os.path.join(self.corpus, "doc.docx"), "wb") as f:
            f.write(b"docx bytes")
        make_pdf(os.path.join(self.set, "doc", "word.pdf"), wrap(WORDS, 8))
        with open(os.path.join(self.set, "doc", "word-facts.json"), "w", encoding="utf-8") as f:
            json.dump({"schema": "word-facts/1", "pages": 1}, f)
        sha = reference_store.sha256
        manifest = {"schema": "word-reference/1", "status": "ok",
                    "source": {"name": "doc.docx", "sha256": sha(os.path.join(self.corpus, "doc.docx"))},
                    "artifacts": {a: {"sha256": sha(os.path.join(self.set, "doc", a))} for a in ("word.pdf", "word-facts.json")}}
        with open(os.path.join(self.set, "doc", "manifest.json"), "w", encoding="utf-8") as f:
            json.dump(manifest, f)
        self.write_environment()

    def write_environment(self, status="ok"):
        env = {"schema": "word-reference-environment/1", "status": status, "reason": "",
               "word": {"build": "16.0.test"}, "documents": [
                   {"name": "doc", "manifestSha256": reference_store.sha256(os.path.join(self.set, "doc", "manifest.json"))}]}
        with open(os.path.join(self.set, "environment.json"), "w", encoding="utf-8") as f:
            json.dump(env, f)

    def test_verifies_and_imports(self):
        result = reference_store.verify(self.set, self.corpus)
        self.assertEqual(result["errors"], [])
        self.assertEqual(result["documents"], ["doc"])
        into = os.path.join(self.dir, "store")
        self.assertEqual(reference_store.main(["import", self.set, "--into", into, "--corpus", self.corpus]), 0)
        self.assertTrue(os.path.exists(os.path.join(into, "set", "doc", "word.pdf")))
        # Never overwritten.
        self.assertEqual(reference_store.main(["import", self.set, "--into", into]), 1)

    def test_rejects_changed_artifacts_sources_and_blocked_sets(self):
        with open(os.path.join(self.set, "doc", "word.pdf"), "ab") as f:
            f.write(b"%tampered")
        self.assertTrue(any("word.pdf" in e for e in reference_store.verify(self.set)["errors"]))
        self.setUp()
        with open(os.path.join(self.corpus, "doc.docx"), "wb") as f:
            f.write(b"another file")
        self.assertTrue(any("differs" in e for e in reference_store.verify(self.set, self.corpus)["errors"]))
        self.setUp()
        self.write_environment("blocked")
        self.assertTrue(any("blocked" in e for e in reference_store.verify(self.set)["errors"]))

    def test_successful_reference_must_list_both_word_artifacts(self):
        path = os.path.join(self.set, "doc", "manifest.json")
        manifest = reference_store.load(path)
        del manifest["artifacts"]["word-facts.json"]
        with open(path, "w", encoding="utf-8", newline="") as f:
            json.dump(manifest, f)
        self.write_environment()
        result = reference_store.verify(self.set, self.corpus)
        self.assertEqual(result["documents"], [])
        self.assertIn("missing a Word PDF or document facts", result["errors"][0])


class MatrixTest(unittest.TestCase):
    def test_repository_matrix_is_valid(self):
        self.assertEqual(matrix.check(matrix.load()), [])

    def test_conflated_claims_are_rejected(self):
        m = matrix.load()
        bad = dict(m["features"][0], id="x", parsed="no", rendered="yes")
        errors = matrix.check(dict(m, features=[bad]))
        self.assertTrue(any("rendered is yes but in_model" in e or "in_model is" in e for e in errors), errors)
        certified = dict(m["features"][0], id="y", roundtrip_certified="yes", word_verified="partial")
        self.assertTrue(any("round-trip" in e for e in matrix.check(dict(m, features=[certified]))))

    def test_status_is_the_contiguous_level(self):
        levels = matrix.load()["levels"]
        f = {l: "no" for l in levels}
        self.assertEqual(matrix.status(f, levels), "unsupported")
        f.update(parsed="yes", in_model="partial", rendered="yes", editable="no", exported="yes")
        self.assertEqual(matrix.status(f, levels), "rendered")


if __name__ == "__main__":
    unittest.main()
