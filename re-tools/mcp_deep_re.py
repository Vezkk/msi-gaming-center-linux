"""Deep MCP RE: search functions, strings, decompile key targets."""
import json
from pathlib import Path
from ghidra_mcp.backend import DeferredBackend
from ghidra_mcp.headless import HeadlessOptions, HeadlessSession

BINARY = Path("/home/kaan/Projects/msi-gaming-center-linux/gaming-center-0.0.2.78/extracted/app/gamingcenter.exe")
OUT = Path("/tmp/mcp_deep_results.json")
JAR = Path("/tmp/plugin_extract/GhidraMCP/lib/GhidraMCP.jar")

opts = HeadlessOptions(
    binary=BINARY,
    project_dir=Path("/home/kaan/Projects/msi-gaming-center-linux/GhidraHeadless"),
    project_name="GamingCenterHeadless",
    analyze=True,
    save=False,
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

# Function searches
for term in ["Fan", "LED", "Overclock", "GamingCenter", "Profile", "Control",
             "Dragon", "Nahimic", "Mystic", "Light", "Temp", "Power", "CPU", "GPU",
             "Mainboard", "HDD", "RAM", "Knob", "Menu"]:
    q(f"search_{term}", "functions", filter=term, limit=100)

# All function names (paginated, names only to keep size sane)
all_names = []
offset = 0
while True:
    try:
        page = backend.get("functions", offset=offset, limit=500)
    except Exception as e:
        print(f"FAIL functions page {offset}: {e}", flush=True)
        break
    items = page.get("items", [])
    all_names.extend(items)
    print(f"functions page offset={offset} got={len(items)} total={page.get('total')}", flush=True)
    if not page.get("has_more"):
        break
    offset += 500
    if offset > 5000:
        break
R["all_functions"] = all_names
print(f"Total functions collected: {len(all_names)}", flush=True)

# Strings with more filters
for term in ["GamingCenter", "Overclock", "Profile", "Dragon", "Nahimic",
             "Mystic", "Cpu", "Gpu", "Temp", "Dragon", "Knob", "Menu",
             "Gaming", "Center", "MSI", "msi", "LED", "FAN"]:
    q(f"strings_{term}", "strings", filter=term, limit=100)

# Decompile key targets
for addr in ["0041c9a5", "00b42106", "00402479", "00402353", "00402397", "00402419"]:
    q(f"decompile_{addr}", "decompile_function", address=addr)

# Function details + xrefs for fan/led related
for addr in ["00402479", "00402353"]:
    q(f"funcinfo_{addr}", "function", address=addr)
    q(f"xrefs_to_{addr}", "xrefs_to", address=addr, limit=50)

OUT.write_text(json.dumps(R, indent=1, default=str))
print(f"Wrote {OUT} ({OUT.stat().st_size} bytes)", flush=True)
session.close()
print("DONE", flush=True)
