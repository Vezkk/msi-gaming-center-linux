"""Headless MCP RE session for gamingcenter.exe - full analysis via GhidraMCP backend."""
import json
import sys
import traceback
from pathlib import Path

from ghidra_mcp.backend import DeferredBackend
from ghidra_mcp.headless import HeadlessOptions, HeadlessSession

BINARY = Path("/home/kaan/Projects/msi-gaming-center-linux/gaming-center-0.0.2.78/extracted/app/gamingcenter.exe")
PROJECT_DIR = Path("/home/kaan/Projects/msi-gaming-center-linux/GhidraHeadless")
JAR = Path("/tmp/plugin_extract/GhidraMCP/lib/GhidraMCP.jar")
OUT = Path("/tmp/mcp_re_results.json")

def main():
    opts = HeadlessOptions(
        binary=BINARY,
        project_dir=PROJECT_DIR,
        project_name="GamingCenterHeadless",
        analyze=True,
        save=True,
        ghidra_install_dir=Path("/opt/ghidra"),
        extension_jar=JAR,
    )
    backend = DeferredBackend(connect_timeout=5.0, read_timeout=90.0, wait_timeout=900.0)
    session = HeadlessSession(opts, backend)
    print("Starting JVM...", flush=True)
    session.start()
    print("Loading program (import + analysis, may take ~5 min)...", flush=True)
    try:
        session.load()
    except Exception:
        traceback.print_exc()
        print("LOAD_FAILED", flush=True)
        try:
            session.close()
        except Exception:
            pass
        sys.exit(1)

    print(f"Backend ready at {backend.base_url}", flush=True)
    results = {}
    def q(name, endpoint, **params):
        try:
            data = backend.get(endpoint, **params)
            results[name] = data
            print(f"OK {name}", flush=True)
        except Exception as e:
            results[name] = {"error": f"{type(e).__name__}: {e}"}
            print(f"FAIL {name}: {e}", flush=True)

    q("program_info", "program_info")
    q("segments", "segments", limit=50)
    q("imports_0", "imports", offset=0, limit=100)
    q("exports", "exports", limit=100)
    q("functions_0", "functions", offset=0, limit=100)
    q("classes_0", "classes", offset=0, limit=100)
    q("namespaces_0", "namespaces", offset=0, limit=100)
    q("strings_dotnet", "strings", filter=".NET", limit=50)
    q("strings_msi", "strings", filter="MSI", limit=50)
    q("strings_fan", "strings", filter="fan", limit=50)
    q("strings_led", "strings", filter="led", limit=50)

    OUT.write_text(json.dumps(results, indent=2, default=str))
    print(f"Wrote {OUT}", flush=True)
    try:
        session.close()
    except Exception:
        traceback.print_exc()
    print("DONE", flush=True)

if __name__ == "__main__":
    main()
