import sys
sys.path.insert(0, '/tmp')
from il_dis import load, disassemble
pe = load(sys.argv[1])
out = []
for i, m in enumerate(pe.net.mdtables.MethodDef):
    nm = str(m.Name)
    try:
        lines = disassemble(pe, m, 10000)
    except Exception as e:
        lines = [f"<body error: {e}>"]
    out.append(f"== #{i+1} {nm} ==")
    out.extend(lines)
open(sys.argv[2], 'w').write("\n".join(out))
print(f"wrote {sys.argv[2]} ({len(out)} lines)")
