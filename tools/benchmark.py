"""Time the lamp sketch with one fresh compile and an unchanged incremental build."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import subprocess
import time

root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--jobs", type=int, default=1, choices=range(1, 33), metavar="N")
args = parser.parse_args()
if root.name != "pu850-esp" or any((root / name).exists() for name in ("~secrets.h", "~local.h")):
    raise SystemExit("Use a clean pu850-esp checkout without private or generated headers.")
server = root / "external/ESPAsyncWebServer"
if not (server / ".git").exists():
    subprocess.run(["git", "submodule", "update", "--init", "--depth", "1", "--",
                    "external/ESPAsyncWebServer"], cwd=root, check=True)
if not (server / "src/AsyncUpnpMethods.h").is_file() or subprocess.run(
        ["git", "diff", "--quiet", "--ignore-submodules=none", "--",
         "external/ESPAsyncWebServer"], cwd=root).returncode:
    raise SystemExit("Check the ESPAsyncWebServer submodule and its pinned commit.")
profile = (root / "sketch.yaml").read_text(encoding="utf-8")
fqbn = re.search(r"(?m)^\s+fqbn: (.+)$", profile).group(1).strip()
build = root / "Build" / "benchmark"
build.mkdir(parents=True, exist_ok=True)
cli = ["arduino-cli", "compile", "--fqbn", fqbn, "--jobs", str(args.jobs),
       "--library", str(server),
       "--build-property", "build.extra_flags=-Wall -DARDUINO_CLI -DUSE_LOCALH",
       "--build-path", str(build / "cache"), "--output-dir", str(build / "result")]
os.environ["ARDUINO_UPDATER_ENABLE_NOTIFICATION"] = "false"
info = {"os": platform.system(), "cpu_threads": os.cpu_count(), "jobs": args.jobs,
        "cli": subprocess.check_output(["arduino-cli", "version"], text=True).strip(),
        "fqbn": fqbn, "timings": {}}
for label, flags in (("cold", ["--clean"]), ("warm", [])):
    start = time.perf_counter()
    subprocess.run(cli + flags + [str(root)], cwd=root, check=True)
    elapsed = time.perf_counter() - start
    image = (build / "result" / "pu850-esp.ino.bin").read_bytes()
    if len(image) < 4096 or image[0] != 0xe9:
        raise SystemExit("Unexpected ESP image")
    info["timings"][label] = {"seconds": round(elapsed, 3), "bytes": len(image),
                               "sha256": hashlib.sha256(image).hexdigest()}
    print(f"{label:5}   {elapsed:8.3f} s   {len(image)} bytes", flush=True)
(build / "timings.json").write_text(json.dumps(info, indent=2) + "\n", encoding="utf-8")
