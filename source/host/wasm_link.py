#!/usr/bin/env python3
"""A tiny linker for ONE relocatable wasm32 object (clang --target=wasm32 -c): lays the data out from BASE, applies
the relocations, and exports the named functions. Enough for the preview; not a general linker (no function pointers).

    python3 wasm_link.py in.o out.wasm name1 name2 ...
Imports left in the module: env.__linear_memory, env.__stack_pointer, maybe env.__indirect_function_table, and any
function the object did not define (env.<name>).
"""
import sys

BASE = 1024


def uleb(b, i):
    r = s = 0
    while True:
        x = b[i]; i += 1
        r |= (x & 0x7f) << s; s += 7
        if x < 0x80:
            return r, i


def sleb(b, i):
    r = s = 0
    while True:
        x = b[i]; i += 1
        r |= (x & 0x7f) << s; s += 7
        if x < 0x80:
            if x & 0x40:
                r -= 1 << s
            return r, i


def enc_uleb(v, pad=0):
    out = bytearray()
    while True:
        x = v & 0x7f; v >>= 7
        if v or (pad and len(out) < pad - 1):
            out.append(x | 0x80)
        else:
            out.append(x)
            break
    return bytes(out)


def enc_uleb5(v):
    return bytes([((v >> (7 * k)) & 0x7f) | (0x80 if k < 4 else 0) for k in range(5)])


def enc_sleb5(v):
    v &= 0xffffffff
    if v & 0x80000000:
        v -= 1 << 32
    out = []
    for k in range(5):
        x = v & 0x7f; v >>= 7
        out.append(x | (0x80 if k < 4 else 0))
    out[4] &= 0x7f
    return bytes(out)


def enc_sleb(v):
    out = bytearray()
    while True:
        x = v & 0x7f; v >>= 7
        if (v == 0 and not (x & 0x40)) or (v == -1 and (x & 0x40)):
            out.append(x); return bytes(out)
        out.append(x | 0x80)


def name(b, i):
    n, i = uleb(b, i)
    return b[i:i + n].decode(), i + n


def main():
    src, dst, exports = sys.argv[1], sys.argv[2], sys.argv[3:]
    b = open(src, "rb").read()
    assert b[:8] == b"\0asm\1\0\0\0"
    secs = []                      # [id, payload(bytearray), custom name]
    i = 8
    while i < len(b):
        sid = b[i]; size, j = uleb(b, i + 1)
        payload = bytearray(b[j:j + size])
        cname = None
        if sid == 0:
            cname, _ = name(payload, 0)
        secs.append([sid, payload, cname])
        i = j + size

    def sec(sid, cname=None):
        for s in secs:
            if s[0] == sid and s[2] == cname:
                return s
        return None

    # function imports count (function indices start after them)
    n_func_imports = 0
    imp = sec(2)
    if imp:
        p = imp[1]; n, k = uleb(p, 0)
        for _ in range(n):
            _, k = name(p, k); _, k = name(p, k)
            kind = p[k]; k += 1
            if kind == 0:
                _, k = uleb(p, k); n_func_imports += 1
            elif kind == 1:
                k += 1; fl, k = uleb(p, k); _, k = uleb(p, k)
                if fl & 1: _, k = uleb(p, k)
            elif kind == 2:
                fl, k = uleb(p, k); _, k = uleb(p, k)
                if fl & 1: _, k = uleb(p, k)
            elif kind == 3:
                k += 2

    # symbol table
    link = sec(0, "linking")
    p = link[1]; _, k = name(p, 0)
    ver, k = uleb(p, k)
    syms = []
    while k < len(p):
        sub = p[k]; k += 1
        size, k = uleb(p, k); end = k + size
        if sub == 8:
            n, k = uleb(p, k)
            for _ in range(n):
                kind = p[k]; k += 1
                flags, k = uleb(p, k)
                sym = {"kind": kind, "flags": flags, "name": None}
                if kind in (0, 2, 4, 5):
                    sym["index"], k = uleb(p, k)
                    if not (flags & 0x10) or (flags & 0x40):
                        sym["name"], k = name(p, k)
                elif kind == 1:
                    sym["name"], k = name(p, k)
                    if not (flags & 0x10):
                        sym["seg"], k = uleb(p, k); sym["off"], k = uleb(p, k); sym["size"], k = uleb(p, k)
                elif kind == 3:
                    sym["index"], k = uleb(p, k)
                syms.append(sym)
        k = end

    # data segments: parse with their places in the section's payload
    data = sec(11)
    segs = []
    if data:
        p = data[1]; n, k = uleb(p, 0)
        for _ in range(n):
            fl, k = uleb(p, k)
            assert fl == 0, "only active segments of memory 0"
            assert p[k] == 0x41; off, k = sleb(p, k + 1); assert p[k] == 0x0b; k += 1
            size, k = uleb(p, k)
            segs.append({"off": off, "start": k, "bytes": bytearray(p[k:k + size])})
            k += size
    for s in segs:
        s["new"] = s["off"] + BASE

    def addr(sym_i, addend):
        s = syms[sym_i]
        if s["flags"] & 0x10:
            raise SystemExit(f"undefined data symbol {s['name']}")
        return segs[s["seg"]]["new"] + s["off"] + addend

    # relocations
    code = sec(10)
    sec_index = {id(s[1]): n for n, s in enumerate(secs)}
    for s in secs:
        if s[0] != 0 or not s[2] or not s[2].startswith("reloc."):
            continue
        p = s[1]; _, k = name(p, 0)
        target, k = uleb(p, k)
        count, k = uleb(p, k)
        tsec = secs[target]
        for _ in range(count):
            typ = p[k]; k += 1
            off, k = uleb(p, k)
            idx, k = uleb(p, k)
            addend = 0
            if typ in (3, 4, 5, 8, 9, 11, 14, 15, 16, 17, 21, 23, 25):
                addend, k = sleb(p, k)
            if tsec[0] == 11:                                   # a word in a data segment
                for sg in segs:
                    if sg["start"] <= off < sg["start"] + len(sg["bytes"]):
                        o = off - sg["start"]; buf = sg["bytes"]; break
                else:
                    raise SystemExit("reloc outside segments")
            else:
                o = off; buf = tsec[1]
            if typ == 0:                                        # function index, LEB
                buf[o:o + 5] = enc_uleb5(syms[idx]["index"])
            elif typ in (3,):
                buf[o:o + 5] = enc_uleb5(addr(idx, addend))
            elif typ in (4,):
                buf[o:o + 5] = enc_sleb5(addr(idx, addend))
            elif typ == 5:
                buf[o:o + 4] = addr(idx, addend).to_bytes(4, "little")
            elif typ == 7:                                      # global index
                buf[o:o + 5] = enc_uleb5(syms[idx]["index"])
            elif typ in (6, 20):                                # type index, table number: as written
                pass
            elif typ in (8, 9):
                pass
            elif typ in (1, 2):
                raise SystemExit(f"function pointer to {syms[idx]['name']}: not supported")
            else:
                raise SystemExit(f"relocation type {typ} not supported")

    # rebuild the data section from BASE
    if data:
        live = [sg for sg in segs if any(sg["bytes"])]          # zeros need no segment: the memory starts zeroed
        out = bytearray(enc_uleb(len(live)))
        dc = sec(12)
        if dc:
            dc[1] = bytearray(enc_uleb(len(live)))
        for sg in live:
            out += b"\0" + b"\x41" + enc_sleb(sg["new"]) + b"\x0b" + enc_uleb(len(sg["bytes"])) + sg["bytes"]
        data[1] = out
    top = BASE + max((sg["off"] + len(sg["bytes"]) for sg in segs), default=0)

    # exports
    funcs = {s["name"]: s["index"] for s in syms if s["kind"] == 0 and s["name"] and not (s["flags"] & 0x10)}
    ex = bytearray(enc_uleb(len(exports) + 1))
    for e in exports:
        if e not in funcs:
            raise SystemExit(f"no function {e}")
        nb = e.encode(); ex += enc_uleb(len(nb)) + nb + b"\0" + enc_uleb(funcs[e])
    # a global with the end of the data, so the page can put its stack above it
    nb = b"__data_end"
    glob = sec(6)
    n_glob_imports = 0
    if imp:
        p = imp[1]; n, k = uleb(p, 0)
        for _ in range(n):
            _, k = name(p, k); _, k = name(p, k); kind = p[k]; k += 1
            if kind == 0: _, k = uleb(p, k)
            elif kind == 1:
                k += 1; fl, k = uleb(p, k); _, k = uleb(p, k)
                if fl & 1: _, k = uleb(p, k)
            elif kind == 2:
                fl, k = uleb(p, k); _, k = uleb(p, k)
                if fl & 1: _, k = uleb(p, k)
            elif kind == 3:
                k += 2; n_glob_imports += 1
    n_glob_own = uleb(glob[1], 0)[0] if glob else 0
    gentry = b"\x7f\x00\x41" + enc_sleb(top) + b"\x0b"
    if glob:
        cnt, k = uleb(glob[1], 0)
        glob[1] = bytearray(enc_uleb(cnt + 1)) + glob[1][k:] + gentry
    else:
        glob = [6, bytearray(b"\x01" + gentry), None]
        pos = max(n for n, s in enumerate(secs) if s[0] in (1, 2, 3, 4, 5)) + 1
        secs.insert(pos, glob)
    ex += enc_uleb(len(nb)) + nb + b"\x03" + enc_uleb(n_glob_imports + n_glob_own)
    keep = [s for s in secs if s[0] != 0]
    pos = max(n for n, s in enumerate(keep) if s[0] in (1, 2, 3, 4, 5, 6)) + 1
    keep.insert(pos, [7, ex, None])
    out = bytearray(b"\0asm\1\0\0\0")
    for sid, payload, _ in keep:
        out += bytes([sid]) + enc_uleb(len(payload)) + payload
    open(dst, "wb").write(out)
    undefined = [s["name"] for s in syms if s["kind"] == 0 and (s["flags"] & 0x10)]
    print(f"{dst}: {len(out)} bytes, data {BASE}..{top}, imports of functions: {undefined or 'none'}")


if __name__ == "__main__":
    main()
