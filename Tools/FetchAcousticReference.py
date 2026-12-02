"""Download pinned acoustic test sources; never package or commit audio."""
import hashlib
import json
from pathlib import Path
import sys
import urllib.parse
import urllib.request

manifest = json.loads(Path("Tools/AcousticReference.json").read_text(encoding="utf-8"))
out = Path(sys.argv[1]).resolve()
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
for entry in manifest["files"]:
    (out / (entry["name"] + ".flac")).write_bytes(verified(entry))
    print("VERIFIED " + entry["name"] + " " + entry["sha"], flush=True)
(out / "provenance.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
