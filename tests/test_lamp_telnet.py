"""Compile the production session manager with deterministic fake sockets."""
import os
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
board = (root / "firmware/lampcontroller/LocalLib").is_dir()
source = root / ("firmware/lampcontroller/LocalLib" if board else "LocalLib")
fixture = root / "tests/lamp_telnet.cpp"
with tempfile.TemporaryDirectory() as temporary:
    directory = Path(temporary)
    # Keep the actual transport unchanged. Only its embedded SDK and shell
    # headers are replaced. The Board target uses its real PortableShell parser.
    for header in ("Telnet.h", "Shell.h", "ESP8266mDNS.h", "lwip/tcp.h"):
        path = directory / header
        path.parent.mkdir(parents=True, exist_ok=True)
        path.touch()
    (directory / "Telnet.cpp").write_bytes((source / "Telnet.cpp").read_bytes())
    exe = directory / ("telnet.exe" if os.name == "nt" else "telnet")
    flags = ["-DTEST_LAMP_CONTROLLER", "-I", str(root)] if board else []
    subprocess.run([os.environ.get("CXX","g++"), "-std=c++17", "-Wall", "-Wextra",
                    "-Werror", "-I", str(directory), *flags, str(fixture), "-o", str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
