"""Generate the ignored native tree from a verified local H1 checkout."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
from tools.pack_minimap import pack

ROOT = Path(__file__).resolve().parent
BASE = "218f47bdc558c07fac6702919c1e129cdc5c60a3"


def adapt(text, patch):
    # Move data references but leave compiler labels such as joined_r0x83c... intact.
    lines = re.sub(r"\b0x83c", "0x81d", text).replace("-0x7c3", "-0x7e2").splitlines(True)
    if patch.exists():
        hunks = []
        for line in patch.read_text(encoding="utf8").splitlines(True):
            if line.startswith("+"):
                hunks[-1][2].append(line[1:])
            else:
                start, count = map(int, re.fullmatch(r"@@ (\d+) (\d+) @@\n?", line).groups())
                hunks.append((start - 1, count, []))
        for start, count, added in reversed(hunks):
            lines[start:start + count] = added
    return "".join(lines)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, default=ROOT / "vendor/h1")
    parser.add_argument("--fetch", action="store_true", help="Fetch only required upstream paths")
    args = parser.parse_args()
    src = args.source.resolve()
    if args.fetch and not src.exists():
        subprocess.run(["git", "init", "-q", src], check=True)
        def git(*args):
            subprocess.run(["git", "-C", src, *args], check=True)
        git("remote", "add", "origin", "https://github.com/HelloClyde/BBKH1-Mission-PC.git")
        git("sparse-checkout", "set", "h1-mission-pc/native", "assets/mission-ui/minimap")
        git("fetch", "--depth=1", "--filter=blob:none", "origin", BASE)
        git("checkout", "--detach", BASE)
    native = ROOT / "native"
    if native.exists():
        raise SystemExit("native/ already exists. Preserve any changes and move it aside before regenerating.")
    files = json.loads((ROOT / "patches/sources.json").read_text())
    output = {}
    for path, digest in files.items():
        raw = (src / "h1-mission-pc/native" / path).read_text(encoding="utf8")
        if hashlib.sha256(raw.encode()).hexdigest() != digest:
            raise SystemExit(f"Unexpected upstream file: {path}. Expected H1 commit {BASE}")
        output[path] = adapt(raw, ROOT / "patches" / (path + ".patch"))
    if not (ROOT / "data/minimap.bin").exists():
        pack(src / "assets/mission-ui/minimap")
    for path, text in output.items():
        dest = native / path
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_text(text, encoding="utf8", newline="\n")
    print(f"Prepared {len(files)} files from {BASE}")


if __name__ == "__main__":
    main()
