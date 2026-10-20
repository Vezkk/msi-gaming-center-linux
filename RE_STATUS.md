# Reverse Engineering Status - gamingcenter.exe

## Project Setup
- Ghidra 12.1.2 at /opt/ghidra/
- GhidraMCP 2.0 repo at GhidraMCP/ (venv fixed, `pyghidra 3.1` + `dnfile 0.18.0` installed)
- GUI project: GhidraProject/GamingCenter (binary imported, 303 s analysis, db 20 MB)
- Headless MCP project: GhidraHeadless/GamingCenterHeadless (used for all MCP queries)
- Old broken GamingCenter.gpr removed; token file github_msi.txt deleted (security fix)

## MCP: yes, used (headless mode)
- GUI backend :8080 never listened (project open but no program in CodeBrowser; last listen in logs 12:23). Plugin zip IS installed (`~/.config/ghidra/.../Extensions/GhidraMCP/` + `<EXTENSION NAME="GhidraMCP"/>` in `_code_browser.tcd`).
- Headless MCP worked first try: `HeadlessSession` + `DeferredBackend`, jar `/tmp/plugin_extract/GhidraMCP/lib/GhidraMCP.jar`
- Evidence: `mcp_re_results.json` (program_info/segments/imports/exports/functions/classes/strings) + `mcp_deep_results.json` (19 function searches, 2,354/2,354 functions paginated, 18 string filters, 6 decompiles) in this folder

## Binary (verified via MCP program_info + dnfile)
- GamingCenter v0.0.2.78, PE32 i386 .NET, base 0x00400000, 7,741,944 bytes
- MD5 a84400f0824d77575dff5a0dfd9e7407
- 2,354 functions (Ghidra), 3,056 MethodDefs / 507 TypeDefs / 19 AssemblyRefs (dnfile)
- Single native import MSCOREE._CorExeMain; entry decompiles to `_CorExeMain()` call

## Key finding: Ghidra decompilation is useless for this binary
Managed methods show as `/* .NET CLR Managed Code */` x86-misdecoded MSIL garbage (7-byte stubs). Do NOT use Ghidra output for logic. Use dnfile metadata (namespaces/classes/methods) + strings + DLL/XML analysis. Full writeup: ARCHITECTURE.md

## Next steps
1. ~~Identify overlay.bin (79 MB)~~ LED HID protocol DONE (ARCHITECTURE.md §12); VID/PID `2c42:1205` confirmed by disassembly, absent on this MS-B908 (Super-IO board)
2. ~~Super-IO LED/fan path~~ Fan/Super-IO API DONE (§13): NCT6685D/6795D via inpout32, XTU for CPU OC, WMI lib = hotkeys only. Gap: IL register sequences (no mono toolchain); Linux path = nct6775 driver, binding unvalidated
3. Remaining RE: Intel OC SDK + Nahimic details (deprioritized — no Linux path); `overlay.bin` CLOSED (§14); mesioctrl DONE (§15); MysticLight/remote CLOSED (§16); Nuvoton Super-IO LED registers DONE (§17: 0xA00-select protocol, RGB regs 0x12–0x17, Renesas SMBus 0x52/E0–E4)
4. GUI hard requirement (user away): double-click /gamingcenter.exe in CodeBrowser to start :8080 backend if GUI-MCP is ever needed; headless already covers analysis needs
