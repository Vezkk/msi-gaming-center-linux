"""Round 3: HID open/enumerate + write wrappers in msileddll."""
import json
from pathlib import Path
from ghidra_mcp.backend import DeferredBackend
from ghidra_mcp.headless import HeadlessOptions, HeadlessSession

BINARY = Path("/home/kaan/Projects/msi-gaming-center-linux/gaming-center-0.0.2.78/extracted/app/msileddll.dll")
OUT = Path("/home/kaan/Projects/msi-gaming-center-linux/msiled_hid.json")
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

q("open_wrapper", "decompile_function", address="004012c4")
q("write_wrapper", "decompile_function", address="004014a4")
# callers of HidD_GetAttributes / SetupDiGetClassDevsA -> enumeration fn
q("hidattr_xrefs", "function_xrefs", address="00409244")
q("setup_xrefs", "function_xrefs", address="0040925c")
OUT.write_text(json.dumps(R, indent=1, default=str))
print(f"Wrote {OUT}", flush=True)
session.close(); print("DONE", flush=True)
