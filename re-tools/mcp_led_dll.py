"""Headless MCP RE for msileddll.dll (native HID shim)."""
import json
from pathlib import Path
from ghidra_mcp.backend import DeferredBackend
from ghidra_mcp.headless import HeadlessOptions, HeadlessSession

BINARY = Path("/home/kaan/Projects/msi-gaming-center-linux/gaming-center-0.0.2.78/extracted/app/msileddll.dll")
OUT = Path("/home/kaan/Projects/msi-gaming-center-linux/msiled_results.json")
JAR = Path("/tmp/plugin_extract/GhidraMCP/lib/GhidraMCP.jar")

opts = HeadlessOptions(
    binary=BINARY,
    project_dir=Path("/home/kaan/Projects/msi-gaming-center-linux/GhidraHeadlessLED"),
    project_name="MSILedDll",
    analyze=True,
    save=True,
    ghidra_install_dir=Path("/opt/ghidra"),
    extension_jar=JAR,
)
backend = DeferredBackend(5.0, 90.0, 900.0)
session = HeadlessSession(opts, backend)
print("Starting JVM...", flush=True)
session.start()
print("Loading...", flush=True)
session.load()
print(f"Backend: {backend.base_url}", flush=True)
R = {}
def q(name, endpoint, **p):
    try:
        R[name] = backend.get(endpoint, **p)
        print(f"OK {name}", flush=True)
    except Exception as e:
        R[name] = {"error": f"{type(e).__name__}: {e}"}
        print(f"FAIL {name}: {e}", flush=True)

q("program_info", "program_info")
q("imports", "imports", limit=100)
q("exports", "exports", limit=50)
# all functions
allf, off = [], 0
while True:
    page = backend.get("functions", offset=off, limit=500)
    allf.extend(page.get("items", []))
    if not page.get("has_more"):
        break
    off += 500
R["all_functions"] = allf
print(f"functions: {len(allf)}", flush=True)
q("strings_hid", "strings", filter="Hid", limit=50)
q("strings_led", "strings", filter="LED", limit=50)
q("strings_msi", "strings", filter="MSI", limit=50)
q("strings_setup", "strings", filter="Setup", limit=50)
# decompile _SetType + any HID-related functions
targets = [f for f in allf if "SetType" in f.get("name", "") or "Hid" in f.get("name", "")]
for f in targets[:10]:
    q(f"decompile_{f['address']}_{f['name']}", "decompile_function", address=f["address"])
OUT.write_text(json.dumps(R, indent=1, default=str))
print(f"Wrote {OUT}", flush=True)
session.close()
print("DONE", flush=True)
