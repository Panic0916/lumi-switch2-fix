#!/usr/bin/env python3
"""
lumi_switch2_patch.py - unofficial layout fix for running Luminescent Platinum
(a Pokemon Brilliant Diamond romhack by Team Luminescent) on hardware or loaders
that do not place the game's code modules back to back like a Switch 1 does
(for example a Switch 2 running Switch 1 games through kaiHEN + NX2 BreRun).

Luminescent's code patch and code module assume that the mod's module (subsdk1)
sits at a fixed distance after the game's main module. This tool rewrites every
cross-module reference so the real addresses are looked up at runtime from the
system's dynamic-linker module list instead:

  * main  -> mod : every jump the .ips patch adds into the mod goes through a small
                   stub + "walker" that finds the mod's real base address.
  * mod   -> main: every direct jump from the mod back into the game goes through a
                   matching walker inside the mod.
  * pointers     : the mod's stored pointers into the game are rewritten with the
                   correct addresses the first time the game enters the mod.

The tool only reads files you supply (your own dump of the game, and the official
Luminescent release). It does not contain or download any game code.

Usage: see README.md, or run with --help.
"""
import argparse, hashlib, io, os, struct, sys, zipfile

VERSION = "1.3.0"

# True once --home (a game installed on the console, launched from the HOME screen) has been tested.
HOME_CONSOLE_TESTED = False

# Games this tool knows: the exact input files (main and subsdk0 as unpacked by NX2 BreRun, and
# Luminescent 2.2F's exefs/subsdk1 and <buildid>.ips), and the output they give with the 'lz4'
# package. Other inputs, and games not yet tested on a console, need --force.
GAMES = [
    {"name": "Brilliant Diamond 1.3.0", "build_id": "94CEAE325C205C4B9D6F7235552F28FD", "console_tested": True,
     "main":    "9c6b1d847d8fb3a1946b80539de7f0326108568194400044606f4affb5f0a677",
     "subsdk0": "67a38fcf89cd13e040a021eb3d157072f38ebf6680a907874c35c7b231b5d4e2",
     "subsdk1": "9c8a9786e09bef72797cd374296aa633ed2bd6134519bf6a633e2c932d6e4e8a",
     "ips":     "f4fe05e206348f8e13c80f0d23539dd1d6952da8036d32a0fcabf4daa78f4f50",
     "out_main":    "67df39e4a633913cf65ec615694a590f53ab5419f7d080ac0288494d6b4c079e",
     "out_subsdk1": "dd0bacaa83574c59642908b6dafacd048e51f48791946bf64cd76399da524054",
     "out_home_ips": "a025f9ca67897167dc8b5a6915611a56f3c0cc1bbc3d3a2fe38fdd66fcb97d04",
     "title_id": "0100000011D90000",
     # What --home needs from the 1.3.0 game code (the same in every copy): where main and
     # subsdk0 end, main's ModuleObject and dynamic section, and for each place Luminescent's
     # .ips makes a game function jump into the mod, where that function's code ends.
     "layout": {"main_end": 0x5062000, "subsdk0_end": 0x6a6000, "module_object": 0x4c530c8, "dynamic": 0x4b70630,
                "cave_ends": {0x18c1580: 0x18c164c, 0x18c1670: 0x18c1718, 0x18c1740: 0x18c17e4, 0x18c1800: 0x18c1884,
                              0x18c18a0: 0x18c1920, 0x18c1940: 0x18c19e4, 0x18c1a10: 0x18c1ab0, 0x18c1ac0: 0x18c1b84,
                              0x18c1bb0: 0x18c1c60, 0x2ceb850: 0x2ceb9f0}}},
    {"name": "Shining Pearl 1.3.0", "build_id": "38F59CBDA2EB9C44B72F94C4D25935A2", "console_tested": True,
     "main":    "db3b38289975377eae2df2afae24d2e1802d2cbc5af6ec029ed72d1f1cd87c03",
     "subsdk0": "67a38fcf89cd13e040a021eb3d157072f38ebf6680a907874c35c7b231b5d4e2",
     "subsdk1": "9c1e50b7a85821efb7dfba186ee768ffbb49720f14ba244345dac3981663e4b4",
     "ips":     "51caad670a838136dd6f221d95364e9e0110374fdd47e1c5bbfbf08f932d14d2",
     "out_main":    "7e90e7c1a855f764bf65b04371f2e06e3a2378cd4467b7ba31cf2d1e291faeb9",
     "out_subsdk1": "3dc576a5e4fbd9de94ba11f26d674c4c868e25b06360410a6d7479f5b8920efb",
     "out_home_ips": "052802984896fc5ca2ef351f2145dc42acd7f67f3c0c142477b796a6dd65dc9b",
     "title_id": "010018E011D92000",
     "layout": {"main_end": 0x5062000, "subsdk0_end": 0x6a6000, "module_object": 0x4c530c8, "dynamic": 0x4b70630,
                "cave_ends": {0x1d104e0: 0x1d105ac, 0x1d105d0: 0x1d10678, 0x1d106a0: 0x1d10744, 0x1d10760: 0x1d107e4,
                              0x1d10800: 0x1d10880, 0x1d108a0: 0x1d10944, 0x1d10970: 0x1d10a10, 0x1d10a20: 0x1d10ae4,
                              0x1d10b10: 0x1d10bc0, 0x2386d60: 0x2386f00}}},
]

def sha256(b): return hashlib.sha256(b).hexdigest()

# --------------------------------------------------------------------------------------
# LZ4 block codec (pure Python, with an optional fast path through the 'lz4' package)
# --------------------------------------------------------------------------------------
try:
    import lz4.block as _lz4block
except Exception:
    _lz4block = None

def lz4_decompress(src, size):
    if _lz4block is not None:
        return _lz4block.decompress(src, uncompressed_size=size)
    dst = bytearray(); i = 0; n = len(src)
    while i < n:
        tok = src[i]; i += 1
        lit = tok >> 4
        if lit == 15:
            while True:
                b = src[i]; i += 1; lit += b
                if b != 255: break
        dst += src[i:i+lit]; i += lit
        if i >= n: break
        off = src[i] | (src[i+1] << 8); i += 2
        ml = tok & 15
        if ml == 15:
            while True:
                b = src[i]; i += 1; ml += b
                if b != 255: break
        ml += 4
        start = len(dst) - off
        if off >= ml:
            dst += dst[start:start+ml]
        else:
            for k in range(ml): dst.append(dst[start+k])
    if len(dst) != size: raise ValueError("LZ4 size mismatch")
    return bytes(dst)

def _lz4_len(out, n):
    while n >= 255:
        out.append(255); n -= 255
    out.append(n)

def lz4_compress(src):
    """Greedy LZ4 block compressor (valid LZ4 block format)."""
    if _lz4block is not None:
        return _lz4block.compress(src, mode="high_compression", compression=12, store_size=False)
    n = len(src); out = bytearray(); table = {}
    MFLIMIT, LASTLIT = 12, 5
    anchor = 0; i = 0; limit = n - MFLIMIT
    mv = memoryview(src)
    while i < limit:
        key = src[i:i+4]
        cand = table.get(key); table[key] = i
        if cand is None or i - cand > 0xFFFF:
            i += 1; continue
        # extend match forward
        ml = 4; maxml = n - LASTLIT - i
        while ml < maxml and src[cand+ml] == src[i+ml]: ml += 1
        # extend backward
        while i > anchor and cand > 0 and src[i-1] == src[cand-1]:
            i -= 1; cand -= 1; ml += 1
        lit = i - anchor
        tok = (min(lit, 15) << 4) | min(ml - 4, 15)
        out.append(tok)
        if lit >= 15: _lz4_len(out, lit - 15)
        out += mv[anchor:i]
        off = i - cand
        out.append(off & 0xFF); out.append(off >> 8)
        if ml - 4 >= 15: _lz4_len(out, ml - 4 - 15)
        i += ml; anchor = i
        if i - 2 > 0 and i - 2 < limit: table[src[i-2:i+2]] = i - 2
    lit = n - anchor
    out.append(min(lit, 15) << 4)
    if lit >= 15: _lz4_len(out, lit - 15)
    out += mv[anchor:n]
    return bytes(out)

# --------------------------------------------------------------------------------------
# NSO reading / writing
# --------------------------------------------------------------------------------------
class Nso:
    def __init__(self, raw, name):
        if raw[:4] != b"NSO0": raise SystemExit("%s is not an NSO file" % name)
        self.raw = raw; self.name = name
        flags = struct.unpack_from("<I", raw, 0xC)[0]
        csz = struct.unpack_from("<III", raw, 0x60)
        self.segs = []
        for k, o in enumerate((0x10, 0x20, 0x30)):
            fo, mo, sz = struct.unpack_from("<III", raw, o)
            data = raw[fo:fo+csz[k]]
            d = lz4_decompress(data, sz) if flags & (1 << k) else data[:sz]
            if (flags >> (3 + k)) & 1 and hashlib.sha256(d).digest() != raw[0xA0+0x20*k:0xC0+0x20*k]:
                raise SystemExit("%s: segment %d hash mismatch (damaged file?)" % (name, k))
            self.segs.append([mo, bytearray(d)])
        self.bss = struct.unpack_from("<I", raw, 0x3C)[0]
        self.build_id = raw[0x40:0x60]

    def mem_end(self):
        mo, d = self.segs[2]
        return (mo + len(d) + self.bss + 0xFFF) & ~0xFFF

    def image(self):
        img = bytearray(self.mem_end())
        for mo, d in self.segs: img[mo:mo+len(d)] = d
        return img

    def u32(self, addr):
        for mo, d in self.segs:
            if mo <= addr < mo + len(d): return struct.unpack_from("<I", d, addr - mo)[0]
        raise KeyError(hex(addr))

    def put(self, addr, word):
        for mo, d in self.segs:
            if mo <= addr and addr + 4 <= mo + len(d):
                struct.pack_into("<I", d, addr - mo, word); return
        raise KeyError(hex(addr))

    def mod0(self):
        t = self.segs[0][1]
        off = struct.unpack_from("<I", t, 4)[0]
        img = self.image()
        if img[off:off+4] != b"MOD0": raise SystemExit("%s: MOD0 header not found" % self.name)
        dyn, bss_s, bss_e, eh_s, eh_e, mobj = struct.unpack_from("<6i", img, off + 4)
        return {"off": off, "dynamic": off + dyn, "module_object": off + mobj}

    def build(self):
        hdr = bytearray(self.raw[:0x100])
        first = struct.unpack_from("<I", self.raw, 0x10)[0]
        body = bytearray(self.raw[0x100:first]); pos = first
        flags = struct.unpack_from("<I", hdr, 0xC)[0]
        for k, (mo, d) in enumerate(self.segs):
            data = lz4_compress(bytes(d)) if flags & (1 << k) else bytes(d)
            struct.pack_into("<I", hdr, 0x10 + 0x10*k, pos)
            struct.pack_into("<I", hdr, 0x18 + 0x10*k, len(d))
            struct.pack_into("<I", hdr, 0x60 + 4*k, len(data))
            hdr[0xA0+0x20*k:0xC0+0x20*k] = hashlib.sha256(bytes(d)).digest()
            body += data; pos += len(data)
        return bytes(hdr) + bytes(body)

# --------------------------------------------------------------------------------------
# Tiny AArch64 assembler (only what the stubs and walkers need)
# --------------------------------------------------------------------------------------
RET = 0xD65F03C0; BRK = 0xD4200000
EQ, NE, LO = 0, 1, 3
def movz(d, imm, sh=0): return 0xD2800000 | ((sh // 16) << 21) | ((imm & 0xFFFF) << 5) | d
def movk(d, imm, sh=0): return 0xF2800000 | ((sh // 16) << 21) | ((imm & 0xFFFF) << 5) | d
def _rel26(pc, t):
    o = (t - pc) >> 2
    if not -(1 << 25) <= o < (1 << 25): raise ValueError("branch out of range")
    return o & 0x3FFFFFF
def b(pc, t): return 0x14000000 | _rel26(pc, t)
def bl(pc, t): return 0x94000000 | _rel26(pc, t)
def br(n): return 0xD61F0000 | (n << 5)
def sub_sp(i): return 0xD10003FF | (i << 10)
def add_sp(i): return 0x910003FF | (i << 10)
def stp(t1, t2, off): return 0xA9000000 | (((off // 8) & 0x7F) << 15) | (t2 << 10) | (31 << 5) | t1
def ldp(t1, t2, off): return 0xA9400000 | (((off // 8) & 0x7F) << 15) | (t2 << 10) | (31 << 5) | t1
def ldrx(t, n, off): return 0xF9400000 | ((off // 8) << 10) | (n << 5) | t
def movr(d, m): return 0xAA0003E0 | (m << 16) | d
def addr(d, n, m): return 0x8B000000 | (m << 16) | (n << 5) | d
def subr(d, n, m): return 0xCB000000 | (m << 16) | (n << 5) | d
def add_i(d, n, imm): return 0x91000000 | (imm << 10) | (n << 5) | d
def subs_i(d, n, imm): return 0xF1000000 | (imm << 10) | (n << 5) | d
def cmpx(n, m): return 0xEB00001F | (m << 16) | (n << 5)
def bcond(pc, t, c): return 0x54000000 | ((((t - pc) >> 2) & 0x7FFFF) << 5) | c
def adrp(pc, d, target):
    imm = (target >> 12) - (pc >> 12)
    return 0x90000000 | ((imm & 3) << 29) | (((imm >> 2) & 0x7FFFF) << 5) | d
def lsl2(d, n): return 0xD37EF400 | (n << 5) | d
def mrs_nzcv(t): return 0xD53B4200 | t
def msr_nzcv(t): return 0xD51B4200 | t
def ldrw_reg_lsl2(t, n, m): return 0xB8607800 | (m << 16) | (n << 5) | t
def ldrx_reg(t, n, m): return 0xF8606800 | (m << 16) | (n << 5) | t
def strx_reg(t, n, m): return 0xF8206800 | (m << 16) | (n << 5) | t
def ldpw(t1, t2, n, off=0): return 0x29400000 | (((off // 4) & 0x7F) << 15) | (t2 << 10) | (n << 5) | t1
def ldpw_post(t1, t2, n, off): return 0x28C00000 | (((off // 4) & 0x7F) << 15) | (t2 << 10) | (n << 5) | t1
def ldur_w_m4(t, n): return 0xB85FC000 | (n << 5) | t                 # ldur wT, [xN, #-4]
def sbfiz_x_2_26(d, n): return 0x937E6400 | (n << 5) | d              # sbfiz xD, xN, #2, #26
def lsr2(d, n): return 0xD342FC00 | (n << 5) | d                      # lsr xD, xN, #2
def adr(pc, d, target):
    imm = target - pc
    if not -(1 << 20) <= imm < (1 << 20): raise ValueError("adr out of range")
    return 0x10000000 | ((imm & 3) << 29) | (((imm >> 2) & 0x7FFFF) << 5) | d
def mov64(d, val):
    out = [movz(d, val & 0xFFFF, 0)]
    for sh in (16, 32, 48):
        part = (val >> sh) & 0xFFFF
        if part: out.append(movk(d, part, sh))
    return out

def _assemble(base, body):
    """Two-pass assembly: body(emit, here, L) is called twice so labels resolve."""
    L = {}
    for _ in (0, 1):
        code = []
        body(code.append, lambda: base + 4 * len(code), L)
    return code

def _save(emit):
    emit(sub_sp(0x40))
    emit(stp(9, 10, 0x00)); emit(stp(11, 12, 0x10)); emit(stp(13, 14, 0x20))
    emit(mrs_nzcv(9)); emit(stp(15, 9, 0x30))

def _restore_and_jump(emit):
    emit(ldp(15, 9, 0x30)); emit(msr_nzcv(9))
    emit(ldp(9, 10, 0x00)); emit(ldp(11, 12, 0x10)); emit(ldp(13, 14, 0x20))
    emit(add_sp(0x40)); emit(br(17))

def _walk(emit, here, L, key):
    """x9 = list head (own ModuleObject). Leaves the matching module's base in x11."""
    emit(movr(10, 9))
    for w in mov64(12, key): emit(w)
    emit(movz(15, 64))
    L["loop"] = here()
    emit(ldrx(11, 10, 0x20)); emit(ldrx(13, 10, 0x28)); emit(subr(13, 13, 11))
    emit(cmpx(13, 12)); emit(bcond(here(), L.get("found", 0), EQ))
    emit(ldrx(10, 10, 0)); emit(cmpx(10, 9)); emit(bcond(here(), L.get("fail", 0), EQ))
    emit(subs_i(15, 15, 1)); emit(bcond(here(), L["loop"], NE))
    L["fail"] = here(); emit(BRK)
    L["found"] = here()

def walker_main(base, mainobj, key_mod, fixtbl, nfix):
    """Lives in main. x16 = (mod offset >> 2). Finds the mod, fixes its pointers once, jumps."""
    def body(emit, here, L):
        _save(emit)
        emit(lsl2(16, 16))
        emit(adrp(here(), 9, mainobj)); emit(add_i(9, 9, mainobj & 0xFFF))
        _walk(emit, here, L, key_mod)
        emit(adrp(here(), 9, 0))                       # x9 = main base
        for w in mov64(10, fixtbl): emit(w)
        emit(addr(10, 11, 10))
        emit(ldpw(12, 13, 10, 0))
        emit(ldrx_reg(14, 11, 12)); emit(addr(15, 9, 13))
        emit(cmpx(14, 15)); emit(bcond(here(), L.get("done", 0), EQ))
        for w in mov64(17, nfix * 8): emit(w)
        emit(addr(17, 10, 17))
        L["fix"] = here()
        emit(ldpw_post(12, 13, 10, 8)); emit(addr(14, 9, 13)); emit(strx_reg(14, 11, 12))
        emit(cmpx(10, 17)); emit(bcond(here(), L["fix"], LO))
        L["done"] = here()
        emit(addr(17, 11, 16))
        _restore_and_jump(emit)
    return _assemble(base, body)

def walker_mod(base, selfobj, key_main, table):
    """Lives in the mod. x16 = index into a u32 table of main offsets."""
    def body(emit, here, L):
        _save(emit)
        emit(adrp(here(), 9, table)); emit(add_i(9, 9, table & 0xFFF)); emit(ldrw_reg_lsl2(16, 9, 16))
        emit(adrp(here(), 9, selfobj)); emit(add_i(9, 9, selfobj & 0xFFF))
        _walk(emit, here, L, key_main)
        emit(addr(17, 11, 16))
        _restore_and_jump(emit)
    return _assemble(base, body)

def walker_bl_entry(base, bl_stubs):
    """Entry for 4-byte BL stubs ("b walker_bl"). The BL site left its return address in x30,
    so the instruction before it is the "bl stub" that got here; its offset gives the stub,
    and the stub's position gives the index. Uses only x16/x17. Falls through into walker_mod."""
    return [ldur_w_m4(16, 30), sbfiz_x_2_26(16, 16), addr(16, 16, 30),
            adr(base + 12, 17, bl_stubs + 4), subr(16, 16, 17), lsr2(16, 16)]

def branch_target(pc, w):
    imm = w & 0x3FFFFFF
    if imm & 0x2000000: imm -= 1 << 26
    return pc + imm * 4

def is_branch(w): return (w >> 26) in (0x05, 0x25)

# --------------------------------------------------------------------------------------
# Patching
# --------------------------------------------------------------------------------------
def parse_ips(raw):
    if raw[:5] != b"IPS32": raise SystemExit("patch is not an IPS32 file")
    p = 5; words = {}
    while raw[p:p+4] != b"EEOF":
        off = int.from_bytes(raw[p:p+4], "big"); p += 4
        ln = int.from_bytes(raw[p:p+2], "big"); p += 2
        if ln == 0:
            rl = int.from_bytes(raw[p:p+2], "big"); p += 2; v = raw[p:p+1] * rl; p += 1
        else:
            v = raw[p:p+ln]; p += ln
        if len(v) % 4 or (off - 0x100) % 4: raise SystemExit("unexpected IPS record layout")
        for k in range(0, len(v), 4):
            words[off - 0x100 + k] = struct.unpack("<I", v[k:k+4])[0]
    return words

def dynamic_tags(img, dyn):
    tags = {}; i = dyn
    while True:
        tag, val = struct.unpack_from("<qQ", img, i); i += 16
        if tag == 0: return tags
        tags.setdefault(tag, val)

def patch_mod(mod, sub1_sw1_base, key_main):
    """Rewrites mod->main jumps through a walker and builds the pointer fix-up table."""
    text = mod.segs[0][1]; ro_mo, ro = mod.segs[1]; d_mo = mod.segs[2][0]
    n = len(text); memend = mod.mem_end(); img = mod.image()
    m0 = mod.mod0()
    tags = dynamic_tags(img, m0["dynamic"])
    rela, relasz = tags[7], tags[8]
    fix = []
    for j in range(rela, rela + relasz, 24):
        r_off, r_info, r_add = struct.unpack_from("<QQq", img, j)
        if (r_info & 0xFFFFFFFF) == 1027 and (r_add < 0 or r_add > memend):   # R_AARCH64_RELATIVE into main
            if not (d_mo <= r_off < memend): raise SystemExit("unexpected relocation outside the mod's data")
            fix.append((r_off, r_add + sub1_sw1_base))
    sites = []
    for pc in range(0, n, 4):
        w = struct.unpack_from("<I", text, pc)[0]
        if is_branch(w):
            t = branch_target(pc, w)
            if t < 0 or t >= memend: sites.append((pc, w, t + sub1_sw1_base))
    targets = sorted(set(mt for _, _, mt in sites))
    # Compact layout, only when the normal one doesn't fit (e.g. Shining Pearl): 4-byte stubs for
    # targets reached by BL, numbered first in the jump table.
    walker_len = len(walker_mod(n, 0, key_main, 0))
    compact = n + 4 * walker_len + 8 * len(targets) > ro_mo
    if compact:
        bl_t = sorted(set(mt for _, w, mt in sites if (w >> 26) == 0x25))
        targets = bl_t + sorted(set(targets) - set(bl_t))
    idx = {mt: i for i, mt in enumerate(targets)}
    if len(targets) > 0xFFFF: raise SystemExit("too many targets")
    tbl_off = (len(ro) + 3) & ~3; tbl = ro_mo + tbl_off
    ro.extend(b"\0" * (tbl_off - len(ro)))
    for mt in targets: ro.extend(struct.pack("<I", mt))
    fix_off = (len(ro) + 7) & ~7; fixtbl = ro_mo + fix_off
    ro.extend(b"\0" * (fix_off - len(ro)))
    for o, t in fix: ro.extend(struct.pack("<II", o, t))
    if ro_mo + len(ro) > d_mo: raise SystemExit("not enough spare space in the mod's read-only data")
    stub_at = {}; bl_stub_at = {}
    if not compact:
        wk = walker_mod(n, m0["module_object"], key_main, tbl)
        for x in wk: text.extend(struct.pack("<I", x))
        for mt in targets:
            s = len(text); stub_at[mt] = s
            text.extend(struct.pack("<I", movz(16, idx[mt]))); text.extend(struct.pack("<I", b(s + 4, n)))
    else:
        entry = n; wbase = n + 4 * 6
        bl_stubs = wbase + 4 * walker_len
        for x in walker_bl_entry(entry, bl_stubs): text.extend(struct.pack("<I", x))
        wk = walker_mod(wbase, m0["module_object"], key_main, tbl)
        for x in wk: text.extend(struct.pack("<I", x))
        for i, mt in enumerate(bl_t):
            s = len(text); assert s == bl_stubs + 4 * i; bl_stub_at[mt] = s
            text.extend(struct.pack("<I", b(s, entry)))
        for mt in targets:
            if any((w >> 26) == 0x05 and t == mt for _, w, t in sites):
                s = len(text); stub_at[mt] = s
                text.extend(struct.pack("<I", movz(16, idx[mt]))); text.extend(struct.pack("<I", b(s + 4, wbase)))
    if len(text) > ro_mo: raise SystemExit("not enough spare space after the mod's code")
    for pc, w, mt in sites:
        if (w >> 26) == 0x25:
            struct.pack_into("<I", text, pc, bl(pc, bl_stub_at[mt] if compact else stub_at[mt]))
        else:
            struct.pack_into("<I", text, pc, b(pc, stub_at[mt]))
    # verify: follow each rewritten jump to its stub and check that the stub selects the right target
    for pc, w, mt in sites:
        nw = struct.unpack_from("<I", text, pc)[0]; s = branch_target(pc, nw)
        sw = struct.unpack_from("<I", text, s)[0]
        if compact and (w >> 26) == 0x25:
            assert sw == b(s, n) and (s - bl_stubs) % 4 == 0
            i = (s - bl_stubs) // 4
        else:
            i = (sw >> 5) & 0xFFFF
        assert struct.unpack_from("<I", ro, tbl_off + 4 * i)[0] == mt
    return {"jumps": len(sites), "targets": len(targets), "fixups": len(fix), "fixtbl": fixtbl, "compact": compact}

def main_layout(main, s0):
    """The layout details patch_main needs, read from the game's own main and subsdk0."""
    t = bytes(main.segs[0][1]); m0 = main.mod0()
    def cave_end(a):
        r = a
        while struct.unpack_from("<I", t, r)[0] != RET: r += 4
        return r
    return {"main_end": main.mem_end(), "subsdk0_end": s0.mem_end(), "module_object": m0["module_object"],
            "dynamic": m0["dynamic"], "cave_end": cave_end}

def builtin_layout(game):
    """The same details, built in for a known game (for --home, which has no game files)."""
    L = dict(game["layout"]); ends = L.pop("cave_ends")
    def cave_end(a):
        if a not in ends: raise SystemExit("unexpected patch layout for %s" % game["name"])
        return ends[a]
    L["cave_end"] = cave_end
    return L

def patch_main(ips_words, mod_original_text, layout, key_mod, fixtbl, nfix):
    """Rewrites the .ips so every jump into the mod goes through a runtime walker. Returns the
    complete set of words to write into main (address -> word) and some counts."""
    main_end = layout["main_end"]; sub1_sw1_base = main_end + layout["subsdk0_end"]
    words = dict(ips_words)
    caves = []
    for a in sorted(words):
        w = words[a]
        if (w >> 26) == 0x05 and words.get(a + 4) == RET and branch_target(a, w) >= main_end:
            caves.append([a + 8, layout["cave_end"](a)])
    if not caves: raise SystemExit("no free code space found (unexpected patch layout)")
    for x in words:
        for c0, c1 in caves:
            if c0 <= x < c1: raise SystemExit("patch overlaps free code space (unexpected patch layout)")
    caves.sort(key=lambda c: -(c[1] - c[0]))
    W = caves[0][0]
    wk = walker_main(W, layout["module_object"], key_mod, fixtbl, nfix)
    caves[0][0] += 4 * len(wk)
    if caves[0][0] > caves[0][1]: raise SystemExit("walker does not fit")
    extra = {W + 4 * i: x for i, x in enumerate(wk)}
    stubs = {}
    def alloc(T):
        if T in stubs: return stubs[T]
        for c in caves:
            if c[1] - c[0] >= 8:
                s = c[0]; c[0] += 8
                if T % 4 or (T >> 2) > 0xFFFF: raise SystemExit("mod offset out of range")
                extra[s] = movz(16, T >> 2); extra[s + 4] = b(s + 4, W); stubs[T] = s; return s
        raise SystemExit("out of free code space")
    routed = disabled = 0
    for a in sorted(words):
        w = words[a]
        if is_branch(w) and branch_target(a, w) >= main_end:
            T = branch_target(a, w) - sub1_sw1_base
            if not 0 <= T < len(mod_original_text): raise SystemExit("patch jumps outside the mod's code")
            if (w >> 26) == 0x05 and words.get(a + 4) == RET and struct.unpack_from("<I", mod_original_text, T)[0] == RET:
                words[a] = RET; disabled += 1; continue
            words[a] = (bl if (w >> 26) == 0x25 else b)(a, alloc(T)); routed += 1
    for k, v in extra.items():
        if k in words: raise SystemExit("internal overlap")
        words[k] = v
    return words, {"routed": routed, "disabled": disabled, "stubs": len(stubs)}

def build_ips32(words):
    """An IPS32 patch (offsets = memory address + 0x100, as kaiHEN and Atmosphere expect) that
    writes the given words into main."""
    out = bytearray(b"IPS32"); addrs = sorted(words); i = 0
    while i < len(addrs):
        start = addrs[i]; data = bytearray()
        while i < len(addrs) and addrs[i] == start + len(data) and len(data) < 0xFFFC:
            data += struct.pack("<I", words[addrs[i]]); i += 1
        off = start + 0x100
        if off > 0xFFFFFFFF or off == 0x45454F46: raise SystemExit("patch offset can't be stored in IPS32")
        out += struct.pack(">IH", off, len(data)) + data
    return bytes(out + b"EEOF")

# --------------------------------------------------------------------------------------
# Inputs / outputs
# --------------------------------------------------------------------------------------
def read_lumi(path, build_id_hex, game):
    """Returns (subsdk1 bytes, ips bytes) from a Luminescent release zip or extracted folder.
    The subsdk1 is the one next to the .ips (or in an exefs folder beside it); with several
    candidates elsewhere, the one this tool knows for the game is used."""
    ips_name = (build_id_hex + ".ips").lower()
    subs = []; ips = None; ips_dir = None
    if os.path.isfile(path) and zipfile.is_zipfile(path):
        z = zipfile.ZipFile(path)
        for n in z.namelist():
            low = n.replace("\\", "/").lower(); d = low.rsplit("/", 1)[0] if "/" in low else ""
            if low.endswith("/exefs/subsdk1") or low == "exefs/subsdk1": subs.append((d, z.read(n)))
            if low.rsplit("/", 1)[-1] == ips_name: ips = z.read(n); ips_dir = d
        where = "the zip"
    else:
        for root, _, files in os.walk(path):
            for f in files:
                full = os.path.join(root, f); d = os.path.normcase(os.path.abspath(root))
                if f == "subsdk1" and os.path.basename(root).lower() == "exefs": subs.append((d, open(full, "rb").read()))
                if f.lower() == ips_name: ips = open(full, "rb").read(); ips_dir = d
        where = path
    if ips is None: raise SystemExit("could not find %s.ips in %s" % (build_id_hex, where))
    if not subs: raise SystemExit("could not find exefs/subsdk1 in %s" % where)
    sep = "/" if "/" in (ips_dir or "") or where == "the zip" else os.sep
    near = [b for d, b in subs if d == ips_dir or d == (ips_dir + sep + "exefs" if ips_dir else "exefs")]
    known = [b for d, b in subs if game and sha256(b) == game["subsdk1"]]
    for pick in (near, known, [b for _, b in subs] if len(subs) == 1 else []):
        if len(pick) >= 1: return pick[0], ips
    raise SystemExit("found several exefs/subsdk1 files in %s and can't tell which belongs to %s.ips" % (where, build_id_hex))

def update_brerun_lists(folder, outdir, new_files):
    """Rewrites NX2 BreRun's prepared-ExeFS fingerprint lists for the files we replaced."""
    for fn, kind in ((".brerun-exefs-inventory-v1", "size"), (".brerun-exefs-content-v1", "sha")):
        src = os.path.join(folder, fn)
        if not os.path.isfile(src): raise SystemExit("%s not found in %s" % (fn, folder))
        lines = open(src, "rb").read().decode().split("\n")
        for name, data in new_files.items():
            key = name.encode().hex(); stub = (name + ".stub").encode().hex()
            val = str(len(data)) if kind == "size" else sha256(data)
            hit = False
            for i, l in enumerate(lines):
                if l.startswith(key + "=") or l.startswith(stub + "="):
                    lines[i] = key + "=" + val; hit = True
            if not hit: raise SystemExit("%s has no entry for %s" % (fn, name))
        open(os.path.join(outdir, fn), "wb").write("\n".join(lines).encode())

def main_cli():
    ap = argparse.ArgumentParser(description="Unofficial Switch 2 / non-contiguous-layout fix for Luminescent Platinum (BD/SP 1.3.0).")
    ap.add_argument("--exefs", help="folder with YOUR game's unpacked ExeFS (needs 'main' and 'subsdk0'), e.g. NX2 BreRun's import folder ...nsp.nxbrerun/exefs. Not used with --home")
    ap.add_argument("--lumi", required=True, help="the official Luminescent release zip, or the folder you extracted it to")
    ap.add_argument("--out", required=True, help="output folder (created if missing)")
    ap.add_argument("--brerun-prepared", help="optional: NX2 BreRun prepared folder (contains .brerun-exefs-inventory-v1); writes updated fingerprint lists into --out")
    ap.add_argument("--force", action="store_true", help="continue with untested input versions, or a game not yet tested on a console")
    ap.add_argument("--home", action="store_true", help="make files for a game installed on the console (eShop or cartridge, with the 1.3.0 update), launched from the HOME screen with kaiHEN's mods. Needs only --lumi; no game files")
    ap.add_argument("--game", choices=["BD", "SP"], help="with --home: which game, if --lumi has files for both")
    a = ap.parse_args()
    print("lumi_switch2_patch %s" % VERSION)
    if a.home: return home_cli(a)
    if not a.exefs: ap.error("--exefs is required (or use --home)")
    main_raw = open(os.path.join(a.exefs, "main"), "rb").read()
    s0_raw = open(os.path.join(a.exefs, "subsdk0"), "rb").read()
    main = Nso(main_raw, "main"); s0 = Nso(s0_raw, "subsdk0")
    bid = main.build_id[:16].hex().upper()
    game = next((g for g in GAMES if g["build_id"] == bid), None)
    sub_raw, ips_raw = read_lumi(a.lumi, bid, game)
    checks = {"main": main_raw, "subsdk0": s0_raw, "subsdk1": sub_raw, "ips": ips_raw}
    known = game is not None and all(sha256(v) == game[k] for k, v in checks.items())
    if not known:
        what = [k for k, v in checks.items() if not game or sha256(v) != game[k]]
        print("WARNING: untested input(s): %s" % ", ".join(what))
        if not a.force: raise SystemExit("Refusing to continue. Use --force to try anyway (at your own risk).")
    elif not game["console_tested"]:
        print("Inputs match %s + Luminescent 2.2F, which has not been tested on a console yet." % game["name"])
        if not a.force: raise SystemExit("Refusing to continue. Use --force to try it anyway (at your own risk).")
    else:
        print("Inputs match the tested versions (%s + Luminescent 2.2F)." % game["name"])
    mod = Nso(sub_raw, "subsdk1")
    mod_text_orig = bytes(mod.segs[0][1])
    main_end = main.mem_end(); sub1_base = main_end + s0.mem_end()
    mm0 = main.mod0(); md0 = mod.mod0()
    key_main = mm0["dynamic"]; key_mod = md0["dynamic"]
    if key_main == key_mod: raise SystemExit("cannot tell main and the mod apart")
    print("Rewriting the mod ...")
    r1 = patch_mod(mod, sub1_base, key_main)
    print("  %d jumps into the game (%d functions), %d stored pointers%s" % (r1["jumps"], r1["targets"], r1["fixups"],
          ", compact stubs" if r1["compact"] else ""))
    print("Rewriting the game's code patch ...")
    words, r2 = patch_main(parse_ips(ips_raw), mod_text_orig, main_layout(main, s0), key_mod, r1["fixtbl"], r1["fixups"])
    for addr_ in sorted(words): main.put(addr_, words[addr_])
    print("  %d jumps into the mod routed (%d stubs), %d switched off directly" % (r2["routed"], r2["stubs"], r2["disabled"]))
    print("Compressing (this can take a few minutes without the 'lz4' package) ...")
    out_main = main.build(); out_mod = mod.build()
    os.makedirs(os.path.join(a.out, "exefs"), exist_ok=True)
    open(os.path.join(a.out, "exefs", "main"), "wb").write(out_main)
    open(os.path.join(a.out, "exefs", "subsdk1"), "wb").write(out_mod)
    if a.brerun_prepared:
        update_brerun_lists(a.brerun_prepared, a.out, {"main": out_main, "subsdk1": out_mod})
        print("Updated NX2 BreRun fingerprint lists written to %s" % a.out)
    print("Done:")
    print("  exefs/main     %d bytes  sha256 %s" % (len(out_main), sha256(out_main)))
    print("  exefs/subsdk1  %d bytes  sha256 %s" % (len(out_mod), sha256(out_mod)))
    if known:
        if sha256(out_main) == game["out_main"] and sha256(out_mod) == game["out_subsdk1"]:
            print("Result is identical to the %s build." % ("tested" if game["console_tested"] else "expected"))
        elif _lz4block is None:
            print("(Built with the slower built-in compressor, so the files differ from the reference build;")
            print(" they decode to exactly the same code and data.)")
        else:
            print("WARNING: the result differs from the reference build. Please report this.")

def home_cli(a):
    """--home: a rewritten .ips plus the patched subsdk1, for kaiHEN's mod folders."""
    choices = [g for g in GAMES if a.game is None or g["title_id"] == {"BD": "0100000011D90000", "SP": "010018E011D92000"}[a.game]]
    found = []
    for g in choices:
        try: found.append((g,) + read_lumi(a.lumi, g["build_id"], g))
        except SystemExit: pass
    if not found: raise SystemExit("no Luminescent 2.2F files for BD or SP 1.3.0 found in %s" % a.lumi)
    if len(found) > 1: raise SystemExit("found Luminescent files for both games; choose one with --game BD or --game SP")
    game, sub_raw, ips_raw = found[0]
    if sha256(sub_raw) != game["subsdk1"] or sha256(ips_raw) != game["ips"]:
        raise SystemExit("--home needs the exact Luminescent 2.2F release files for %s (they don't match)" % game["name"])
    print("Making home-screen files for %s + Luminescent 2.2F." % game["name"])
    if not HOME_CONSOLE_TESTED:
        print("This --home mode is new: its result is the same code as the tested builds, but it hasn't been")
        print("tested from the HOME screen on a console yet.")
        if not a.force: raise SystemExit("Refusing to continue. Use --force to try it anyway (at your own risk).")
    layout = builtin_layout(game)
    mod = Nso(sub_raw, "subsdk1"); mod_text_orig = bytes(mod.segs[0][1])
    key_main = layout["dynamic"]; key_mod = mod.mod0()["dynamic"]
    print("Rewriting the mod ...")
    r1 = patch_mod(mod, layout["main_end"] + layout["subsdk0_end"], key_main)
    print("  %d jumps into the game (%d functions), %d stored pointers%s" % (r1["jumps"], r1["targets"], r1["fixups"],
          ", compact stubs" if r1["compact"] else ""))
    print("Rewriting the game's code patch ...")
    words, r2 = patch_main(parse_ips(ips_raw), mod_text_orig, layout, key_mod, r1["fixtbl"], r1["fixups"])
    print("  %d jumps into the mod routed (%d stubs), %d switched off directly" % (r2["routed"], r2["stubs"], r2["disabled"]))
    ips_out = build_ips32(words)
    print("Compressing subsdk1 ...")
    out_mod = mod.build()
    exefs_dir = os.path.join(a.out, "kaihen", "contents", game["title_id"], "exefs")
    ips_dir = os.path.join(a.out, "kaihen", "exefs_patches", "lumi-switch2-fix")
    os.makedirs(exefs_dir, exist_ok=True); os.makedirs(ips_dir, exist_ok=True)
    open(os.path.join(exefs_dir, "subsdk1"), "wb").write(out_mod)
    open(os.path.join(ips_dir, game["build_id"] + ".ips"), "wb").write(ips_out)
    print("Done:")
    print("  kaihen/contents/%s/exefs/subsdk1  sha256 %s" % (game["title_id"], sha256(out_mod)))
    print("  kaihen/exefs_patches/lumi-switch2-fix/%s.ips  sha256 %s" % (game["build_id"], sha256(ips_out)))
    if sha256(out_mod) == game["out_subsdk1"] and sha256(ips_out) == game.get("out_home_ips"):
        print("Result is identical to the tested build.")
    elif _lz4block is None and sha256(ips_out) == game.get("out_home_ips"):
        print("(subsdk1 was built with the slower built-in compressor, so it differs from the reference build;")
        print(" it decodes to exactly the same code and data.)")
    print()
    print("Copy the 'kaihen' folder from %s to the root of your SD card, and put Luminescent's" % a.out)
    print("romfs folder in kaihen/contents/%s/romfs/. Remove Luminescent's own %s.ips" % (game["title_id"], game["build_id"]))
    print("from sdmc:/kaihen/exefs_patches/ if you put it there: this .ips replaces it.")

if __name__ == "__main__":
    main_cli()
