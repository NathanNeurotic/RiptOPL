#!/usr/bin/env python3
"""Verify the immutable evidence trees and generated navigation indexes."""
import json
import pathlib
import subprocess

ROOT = pathlib.Path(__file__).resolve().parent.parent
def git(*args):
    return subprocess.check_output(["git", "-C", str(ROOT), *args])
def require(condition, msg):
    if not condition:
        raise SystemExit(msg)
def jsonl(path):
    return [json.loads(line) for line in (ROOT / path).read_text(encoding="utf-8").splitlines() if line]
manifest = json.loads((ROOT / "ARCHIVE-MANIFEST.json").read_text(encoding="utf-8"))
total = size = 0
for source in manifest["sources"]:
    actual_tree = git("rev-parse", "HEAD:" + source["path"]).decode().strip()
    require(actual_tree == source["tree"], "Tree hash mismatch: " + source["path"])
    actual = {}
    for item in git("ls-tree", "-r", "-l", "-z", "HEAD", "--", source["path"]).split(b"\0"):
        if not item:
            continue
        metadata, name = item.split(b"\t", 1)
        mode, kind, sha, rawsize = metadata.decode().split()
        actual[name.decode()] = (mode, kind, sha, None if rawsize == "-" else int(rawsize))
    expected = {r["path"]: (r["mode"], r["type"], r["sha"], r.get("size")) for r in source["files"]}
    require(actual == expected, "Manifest mismatch: " + source["path"])
    total += len(actual)
    size += sum(x[3] or 0 for x in actual.values())
require(total == manifest["total_files"] == 776, "Original file count mismatch")
require(size == manifest["total_bytes"] == 19589442, "Original byte count mismatch")
counts = {"427": 63, "428-old": 1200, "428-redo": 885, "435-baseline": 164, "435-continuation": 160, "445": 542}
sources = {s["pr"]: s for s in manifest["sources"]}
keys = set()
cache = {}
def check_source(row):
    path = row["path"]
    if path not in cache:
        cache[path] = git("show", "HEAD:" + path).decode("utf-8").split("\n")
    # GitHub content API may normalize CRLF when returning text.
    raw = cache[path][row["line"] - 1]
    require(raw == row["source_text"] or raw.rstrip("\r") == row["source_text"], "Source text mismatch: " + path + ":" + str(row["line"]))
for corpus, expected in counts.items():
    records = jsonl("handoff/findings-" + corpus + ".jsonl")
    require(len(records) == expected, "Record count mismatch: " + corpus)
    for record in records:
        require(record["key"] not in keys, "Duplicate key: " + record["key"])
        keys.add(record["key"])
        require(record["source_commit"] == sources[record["source_pr"]]["head"], "Source commit mismatch")
        check_source(record)
require(len(keys) == 3014, "Overall record count mismatch")
relationships = jsonl("handoff/historical-relationships.jsonl")
require(len(relationships) == 1045, "Relationship count mismatch")
for row in relationships:
    check_source(row)
    require(set(row["keys"]).issubset(keys), "Unknown indexed relationship key")
matches = jsonl("handoff/historical-full-match-candidates.jsonl")
require(len(matches) == 125, "Direct match count mismatch")
for row in matches:
    require(row["old"] in keys and row["redo"] in keys, "Unresolved direct match")
queue = jsonl("handoff/work-queue.jsonl")
require(len(queue) == 2889, "Work unit count mismatch")
assigned = [key for unit in queue for key in unit["source_keys"]]
require(len(assigned) == len(set(assigned)) == 3014 and set(assigned) == keys, "Queue source coverage mismatch")
require(sum(len(unit["source_keys"]) > 1 for unit in queue) == 103, "Grouped work unit count mismatch")
owner = {key: unit["unit"] for unit in queue for key in unit["source_keys"]}
require(all(owner[row["old"]] == owner[row["redo"]] for row in matches), "Direct match split across work units")
print(f"Verified {total} original files ({size} bytes), {len(keys)} source-qualified records, {len(relationships)} relationship rows and {len(matches)} direct match candidates.")
