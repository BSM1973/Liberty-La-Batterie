"""Full source-file coverage, not a conversion of SFZ playback semantics."""
import concurrent.futures
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
import urllib.parse
import urllib.request

manifest = json.loads(Path("Tools/AcousticReferenceFull.json").read_text(encoding="utf-8"))
exe = Path(sys.argv[1]).resolve()
out = Path(sys.argv[2]).resolve()
out.mkdir(parents=True, exist_ok=False)
base = "https://raw.githubusercontent.com/" + manifest["source"] + "/" + manifest["commit"] + "/"
def verified(entry):
    url = base + urllib.parse.quote(entry["path"], safe="/")
    with urllib.request.urlopen(url, timeout=60) as response:
        data = response.read(entry["bytes"] + 1)
    if len(data) != entry["bytes"]:
        raise RuntimeError("length mismatch: " + entry["path"])
    digest = hashlib.sha1(("blob %d\0" % len(data)).encode("ascii") + data).hexdigest()
    if digest != entry["sha"]:
        raise RuntimeError("git blob mismatch: " + entry["path"])
    return data
for entry in manifest["documents"]:
    (out / Path(entry["path"]).name).write_bytes(verified(entry))
(out / "provenance.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
sfz = (out / "MuldjordKit 20201018.sfz").read_text(encoding="utf-8")
expected = set(p.strip() for p in re.findall(r"sample=([^\r\n]+)", sfz))
actual = [e["path"] for group in manifest["groups"] for e in group["files"]]
if len(actual) != 240 or len(set(actual)) != 240 or set(actual) != expected or len(manifest["groups"]) != 19:
    raise RuntimeError("full SFZ source coverage mismatch")
totals = {"groups": 0, "takes": 0, "frames": 0, "streaming_reads": 0}
with concurrent.futures.ThreadPoolExecutor(max_workers=6) as pool:
    for group in manifest["groups"]:
        source = out / "source" / group["group"]
        source.mkdir(parents=True, exist_ok=False)
        def download(entry):
            (source / entry["name"]).write_bytes(verified(entry))
        list(pool.map(download, group["files"]))
        report = out / "reports" / group["group"]
        n = len(group["files"])
        p = subprocess.run([str(exe), "--acoustic-only", str(source), str(report), str(group["note"]), str(n)], check=False)
        content = (report / "acoustic-audit.txt").read_text(encoding="utf-8")
        match = re.search(r"ACOUSTIC CONTROL: takes=(\d+) frames=(\d+) streaming reads=(\d+) underruns=0 read errors=0", content)
        if p.returncode != 0 or not content.strip().endswith("ACOUSTIC AUDIT PASS") or not match or int(match[1]) != n:
            raise RuntimeError("acoustic group failed: " + group["group"])
        totals["groups"] += 1
        totals["takes"] += int(match[1])
        totals["frames"] += int(match[2])
        totals["streaming_reads"] += int(match[3])
        print("FULL ACOUSTIC GROUP PASS " + group["group"] + " " + str(n), flush=True)
if totals["groups"] != 19 or totals["takes"] != 240 or totals["streaming_reads"] <= 0:
    raise RuntimeError("full acoustic coverage incomplete")
(out / "summary.json").write_text(json.dumps(totals, indent=2), encoding="utf-8")
print("FULL ACOUSTIC REFERENCE PASS " + json.dumps(totals), flush=True)
