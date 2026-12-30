"""Generate the integer operations for the unmapped SH-2 entry handler.

Use the same version of the decoder and instruction semantics as the AOT
compiler. Branches and delay slots are handled in fallback.cpp.
"""
from saturnkit import sh2
from saturnkit.recomp import emit


def statement(value, op, kind, nsh, msh):
    # Use out-of-range register numbers and displacement values as tokens.
    ins = sh2.decode(value, 0x76543210)
    assert ins.op == op
    if nsh is not None:
        ins.n = 1001
    if msh is not None:
        ins.m = 1002
    if ins.disp is not None:
        ins.disp = 1003
    if ins.imm is not None:
        ins.imm = 1004
    if ins.target is not None:
        ins.target = 0x76543214
    code = emit.stmt(ins)
    if "Rm,@-Rn" in ins.fmt or "@Rm+,Rn" in ins.fmt:
        # Pre-decrement stores take the old source and post-increment loads
        # leave the loaded value in the register when n and m coincide.
        ins.m = ins.n
        code = f"if (rn == rm) {{ {emit.stmt(ins)} }} else {{ {code} }}"
    code = code.replace("1001", "rn").replace("1002", "rm")
    imm = "uint32_t(int8_t(word))" if "s8" in kind else "(word & 255u)"
    code = code.replace("0x3ECu", imm).replace("1004", imm)
    bits = 15 if "d4" in kind else 255
    scale = 2 if kind.endswith("w") else 4 if kind.endswith("l") else 1
    code = code.replace("1003", f"((word & {bits}) * {scale})")
    literal = "(pc + 4 + 2*(word & 255))" if "pcw" in kind else "((pc & ~3u) + 4 + 4*(word & 255))"
    code = code.replace("0x76543214u", literal)
    return code.replace("0x76543212u", "pc + 2").replace("0x76543210u", "pc")


def generate(path):
    with path.open("w") as out:
        for mask, value, op, fmt, kind, nsh, msh in sh2._TABLE:
            if op in emit.BRANCHES:
                continue
            print(f"if ((word & 0x{mask:04x}) == 0x{value:04x}) {{ // {fmt}", file=out)
            for reg, shift in (("rn", nsh), ("rm", msh)):
                if shift is not None:
                    print(f"    const unsigned {reg} = (word >> {shift}) & 15;", file=out)
            print("    " + statement(value, op, kind, nsh, msh), file=out)
            print("    return;\n}", file=out)
