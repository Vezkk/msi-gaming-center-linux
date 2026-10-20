"""Round 6: disasm around VID/PID compare to fix field order."""
import json
from pathlib import Path
from ghidra_mcp.backend import DeferredBackend
from ghidra_mcp.headless import HeadlessOptions, HeadlessSession

BINARY = Path("/home/kaan/Projects/msi-gaming-center-linux/gaming-center-0.0.2.78/extracted/app/msileddll.dll")
OUT = Path("/home/kaan/Projects/msi-gaming-center-linux/msiled_disasm.json")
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
# full disasm of enum fn; we grep the HidD_GetAttributes call + compares
page = backend.get("disassemble_function", address="0040155c", limit=500)
R["enum_disasm"] = page
OUT.write_text(json.dumps(R, indent=1, default=str))
print("wrote", OUT, flush=True)
session.close(); print("DONE", flush=True)
