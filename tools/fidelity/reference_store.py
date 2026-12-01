"""Verifies and imports Microsoft Word reference sets made by word-reference.ps1.

A reference set is a directory with environment.json and, for each document, a folder with
word.pdf, word-facts.json and manifest.json. Every artifact carries its SHA-256 in the
manifest, each manifest's SHA-256 is in environment.json, and each manifest records the
SHA-256 of the source DOCX. A set made on another machine (for example one with a different
Word build or fonts) is imported by copying it here after verification.

    python tools/fidelity/reference_store.py verify <set-dir> [--corpus <dir>]
    python tools/fidelity/reference_store.py import <set-dir> --into out/fidelity/references [--corpus <dir>]
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import sys


def sha256(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def load(path: str) -> dict:
    with open(path, encoding="utf-8-sig", newline="") as f:
        return json.load(f)


def verify(root: str, corpus: str | None = None) -> dict:
    """Checks every checksum. Returns the usable documents, their source names and errors."""
    errors, documents, sources = [], [], {}
    env_path = os.path.join(root, "environment.json")
    if not os.path.exists(env_path):
        return {"errors": [f"{root}: no environment.json"], "documents": [], "sources": {}, "environment": {}}
    environment = load(env_path)
    if environment.get("schema") != "word-reference-environment/1":
        errors.append("environment.json: unknown schema")
    if environment.get("status") != "ok":
        errors.append(f"reference set is {environment.get('status')}: {environment.get('reason')}")
    for entry in environment.get("documents", []):
        name = entry["name"]
        folder = os.path.join(root, name)
        manifest_path = os.path.join(folder, "manifest.json")
        if not os.path.exists(manifest_path):
            errors.append(f"{name}: no manifest.json")
            continue
        if sha256(manifest_path) != entry.get("manifestSha256"):
            errors.append(f"{name}: manifest.json does not match its checksum in environment.json")
            continue
        manifest = load(manifest_path)
        if manifest.get("status") != "ok":
            continue  # recorded as failed or timed out in Word: not a reference
        bad = False
        artifacts = manifest.get("artifacts", {})
        if not {"word.pdf", "word-facts.json"}.issubset(artifacts):
            errors.append(f"{name}: manifest is missing a Word PDF or document facts")
            continue
        for artifact, info in artifacts.items():
            path = os.path.join(folder, artifact)
            if not os.path.exists(path) or sha256(path) != info["sha256"]:
                errors.append(f"{name}: {artifact} is missing or does not match its checksum")
                bad = True
        if corpus:
            source = os.path.join(corpus, manifest["source"]["name"])
            if not os.path.exists(source):
                errors.append(f"{name}: source {manifest['source']['name']} is not in the corpus")
                bad = True
            elif sha256(source) != manifest["source"]["sha256"]:
                errors.append(f"{name}: the corpus file differs from the one Word measured")
                bad = True
        if not bad:
            documents.append(name)
            sources[name] = manifest["source"]["name"]
    return {"errors": errors, "documents": documents, "sources": sources, "environment": environment}


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("command", choices=["verify", "import"])
    parser.add_argument("set")
    parser.add_argument("--corpus")
    parser.add_argument("--into")
    args = parser.parse_args(argv)
    result = verify(args.set, args.corpus)
    for error in result["errors"]:
        print("error:", error)
    word = result["environment"].get("word") or {}
    print(f"{len(result['documents'])} verified documents; Word {word.get('build')}; "
          f"Windows {result['environment'].get('windows', {}).get('version')}")
    if result["errors"]:
        return 1
    if args.command == "import":
        if not args.into:
            parser.error("import needs --into")
        target = os.path.join(args.into, os.path.basename(os.path.normpath(args.set)))
        if os.path.exists(target):
            print(f"error: {target} exists; reference sets are never overwritten")
            return 1
        shutil.copytree(args.set, target)
        again = verify(target, args.corpus)
        if again["errors"]:
            print("error: the imported copy failed verification")
            return 1
        print(f"imported to {target}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
