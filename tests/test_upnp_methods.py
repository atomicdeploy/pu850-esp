"""Run the HTTP method tests from the same Git revision as the firmware."""
from pathlib import Path
import subprocess
import sys

root = Path(__file__).resolve().parents[1]
module = "external/ESPAsyncWebServer"
suite = root / module / "tests/test_upnp_methods.py"
if not suite.is_file():
    raise SystemExit("Run git submodule update --init -- external/ESPAsyncWebServer first.")
if subprocess.run(["git", "diff", "--quiet", "--ignore-submodules=none", "--", module], cwd=root).returncode:
    raise SystemExit("Check local changes and the ESPAsyncWebServer submodule pin.")
if __name__ == "__main__":
    subprocess.run([sys.executable, "-B", suite], check=True)
