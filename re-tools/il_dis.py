"""IL disassembler: dnfile metadata + dncil bodies, tokens resolved."""
import sys
import dnfile
from dncil.cil.body import CilMethodBody

READER = None
try:
    from dncil.cil.body.reader import CilMethodBodyReaderBytes as Reader
except ImportError:
    try:
        from dncil.cil.body.reader import CilMethodBodyReaderBase as Reader
    except ImportError:
        Reader = None

TABLES = {0x02: "TypeDef", 0x04: "Field", 0x06: "MethodDef", 0x0A: "MemberRef",
          0x11: "MethodSpec", 0x1B: "TypeSpec"}


def load(path):
    return dnfile.dnPE(path)


def resolve(pe, token_val):
    table = (token_val >> 24) & 0xFF
    row = token_val & 0xFFFFFF
    if table == 0x70:  # user string
        try:
            s = pe.net.metadata.streams[2].data if False else None
        except Exception:
            pass
        # fallback: read #US heap directly
        try:
            us = [s for s in pe.net.metadata.streams_list if "UserString" in type(s).__name__ or "US" == getattr(s, "name", "")]
        except Exception:
            us = []
        return f"US#{row:08x}"
    name = TABLES.get(table)
    if not name:
        return f"tok:0x{token_val:08x}"
    try:
        tbl = getattr(pe.net.mdtables, name)
        r = tbl[row - 1]
        return f"{name}.{r.Name}"
    except Exception as e:
        return f"{name}#{row} ({e})"


def disassemble(pe, method_row, max_insn=400):
    rva = method_row.Rva
    if not rva:
        return ["<no body (abstract/native/pinvoke)>"]
    off = pe.get_offset_from_rva(rva)
    data = bytes(pe.__data__[off:])
    body = CilMethodBody(Reader(data))
    out = []
    for ins in body.instructions[:max_insn]:
        op = ins.opcode
        operand = ""
        try:
            if ins.operand is not None:
                if hasattr(ins.operand, "value"):
                    v = ins.operand.value
                    if isinstance(v, int) and v > 0x00FFFFFF:
                        operand = f"{resolve(pe, v)} ; 0x{v:x} ({v})"
                    else:
                        operand = repr(v)
                else:
                    operand = repr(ins.operand)
        except Exception as e:
            operand = f"<operren {e}>"
        out.append(f"    {ins.offset:04x}: {op.name if hasattr(op,'name') else op} {operand}")
    if len(body.instructions) > max_insn:
        out.append(f"    ... +{len(body.instructions)-max_insn} more")
    return out


def find_methods(pe, type_substr=None, name_substr=None):
    tdefs = {i + 1: (str(r.TypeNamespace or ""), str(r.TypeName))
             for i, r in enumerate(pe.net.mdtables.TypeDef)}
    # map method index ranges per typedef via MethodList ordering is unreliable in dnfile;
    # instead scan all MethodDefs and match by name, report typedef by searching TypeDef method lists
    results = []
    for i, m in enumerate(pe.net.mdtables.MethodDef):
        nm = str(m.Name)
        if name_substr and name_substr.lower() not in nm.lower():
            continue
        results.append((i + 1, nm, m))
    return results, tdefs


if __name__ == "__main__":
    path, name_filter = sys.argv[1], sys.argv[2] if len(sys.argv) > 2 else ""
    type_filter = sys.argv[3] if len(sys.argv) > 3 else ""
    pe = load(path)
    methods, _ = find_methods(pe, None, name_filter)
    print(f"{path}: {len(methods)} methods matching '{name_filter}'")
    for idx, nm, m in methods[:15]:
        print(f"== MethodDef#{idx} {nm} rva=0x{m.Rva:x} ==")
        for line in disassemble(pe, m, 120):
            print(line)
