"""Round 5: who calls the enumerator + with which VID/PID."""
import json
from pathlib import Path
from ghidra_mcp.backend import DeferredBackend
from ghidra_mcp.headless import HeadlessOptions, HeadlessSession

BINARY = Path("/home/kaan/Projects/msi-gaming-center-linux/gaming-center-0.0.2.78/extracted/app/msileddll.dll")
OUT = Path("/home/kaan/Projects/msi-gaming-center-linux/msiled_caller.json")
JAR = Path("/tmp/plugin_extract/GhidraMCP/lib/GhidraMCP.jar")

opts = HeadlessOptions(
    binary=BINARY,
    project_dir=Path("/home/kaan/Projects/msi-gaming-center-linux/GhidraHeadlessLED"),
    project_name="MSILedDll",
    analyze=True, save=False,
    ghidra_install_dir=Path("/opt/ghidra"), extension_jar=JAR,
)
backend = DeferredBackend(5.0, 90.0, 900.0)
session = HeadlessSession(opts, backend)
session.start(); session.load()
R = {}
def q(name, endpoint, **p):
    try:
        R[name] = backend.get(endpoint, **p); print(f"OK {name}", flush=True)
    except Exception as e:
        R[name] = {"error": f"{type(e).__name__}: {e}"}; print(f"FAIL {name}: {e}", flush=True)

q("enum_callers", "function_xrefs", address="0040155c")
OUT.write_text(json.dumps(R, indent=1, default=str))
print(f"Wrote {OUT}", flush=True)
# decompile each caller to read VID/PID immediates
callers = R["enum_callers"].get("items", []) if isinstance(R.get("enum_callers"), dict) else []
addrs = sorted(set(
    (c.get("from_function") or {}).get("address") for c in callers
    if (c.get("from_function") or {}).get("address")
))
print(f"caller functions: {addrs}", flush=True)
R2 = {"callers": {}}
for a in addrs[:5]:
    try:
        R2["callers"][a] = backend.get("decompile_function", address=a)
        print(f"OK decompile {a}", flush=True)
    except Exception as e:
        R2["callers"][a] = {"error": str(e)}; print(f"FAIL {a}: {e}", flush=True)
OUT.write_text(json.dumps({"xrefs": R["enum_callers"], **R2}, indent=1, default=str))
session.close(); print("DONE", flush=True)
