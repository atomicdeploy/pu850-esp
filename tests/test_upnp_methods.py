"""Compile the vendored method adapter, request parser and formatter on the host."""
from pathlib import Path
import tempfile
import subprocess
import re
import os

root = Path(__file__).resolve().parents[1]
src = next(d / "src" for d in [root/"ThirdParty/ESP_Async_WebServer",
                              root/"third_party/lamp-webserver"] if d.is_dir())
header = (src/"ESPAsyncWebServer.h").read_text(encoding="utf-8")
header = header[header.index("// Enable integration"):header.index("// WebRequestMethod string conversion")]
request = (src/"WebRequest.cpp").read_text(encoding="utf-8")
request = request[request.index("namespace asyncsrv {\n// WebRequestMethod conversions"):]
request = request[:request.index("}  // namespace asyncsrv")+1]
base = re.findall(r"^  (HTTP_[A-Z]+) = 1u << \d+,",header,re.MULTILINE)
assert len(base)==24
methods = ["QUERY", "SUBSCRIBE", "UNSUBSCRIBE", "NOTIFY", "MSEARCH"]
all_names = base + ["HTTP_"+s for s in methods]
for n, platform in enumerate([None, [], methods[1:], methods]):
    code = ['#include <string>\n#include <cassert>\n#include <cstdint>',
            'using String=std::string;\n#include "literals.h"']
    if platform is not None:
        names = base[::-1] + ["HTTP_"+s for s in platform]
        code += ["#define http_parser_h", "enum http_method { " + ",".join(names) + ", UNKNOWN_EXTERNAL };"]
    code += [header, request, "int main() {",
             "using W = WebRequestMethod; using namespace asyncsrv;",
             "constexpr auto events = W::HTTP_SUBSCRIBE | W::HTTP_UNSUBSCRIBE;"]
    for bit, name in enumerate(all_names):
        literal = name[5:].replace("MSEARCH","M-SEARCH")
        code += [f'static_assert(W::{name} == (1u << {bit}), "allocation");',
                 f'assert(stringToMethod("{literal}") == W::{name});',
                 f'assert(String(methodToString(W::{name})) == "{literal}");',
                 f'assert(AsyncWebRequestMethod::HTTP_ALL.matches(W::{name}));',
                 f'assert(events.matches(W::{name}) == {int(bit in (25,26))});']
        if platform is not None and name in names:
            code += [f'static_assert(WebRequestMethodComposite({name}) == W::{name}, "adapter");']
    if platform is not None:
        code += ['assert(WebRequestMethodComposite(UNKNOWN_EXTERNAL) == W::HTTP_INVALID);']
    code += ['assert(!AsyncWebRequestMethod::HTTP_ALL.matches(W::HTTP_INVALID));',
             'for (auto s : {"MSEARCH", "subscribe", "QUERY ", "SUBSCRIBE?", ""})',
             '  assert(stringToMethod(s) == W::HTTP_INVALID);', '}']
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp)/"methods.cpp"
        path.write_text("\n".join(code))
        exe = Path(tmp)/("methods.exe" if os.name=="nt" else "methods")
        subprocess.run([os.environ.get("CXX","g++"), "-std=c++17", "-I", src,
                        "-o", exe, path], check=True)
        subprocess.run([exe], check=True)
    print(f"PASS adapter {n}, 29 distinct verbs, exact parsing and event dispatch")
