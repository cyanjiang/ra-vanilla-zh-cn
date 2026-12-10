#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Prototype: compiler-agnostic function discovery via .pdata + data xrefs.

Goal: locate Buffer_Print / String_Pixel_Width / ColorXlat without any
per-build RVA profile, using only structures that are mandatory in every
x64 Windows PE (PE headers, .pdata) plus compiler-invariant data signatures.
"""
import struct, sys
from capstone import Cs, CS_ARCH_X86, CS_MODE_64
from capstone.x86 import X86_OP_MEM, X86_REG_RIP

def load_pe(path):
    d = open(path, 'rb').read()
    pe = struct.unpack_from('<I', d, 0x3c)[0]
    machine, nsec, ts, psym, nsym, optsz, chars = struct.unpack_from('<HHIIIHH', d, pe + 4)
    opt = pe + 24
    magic = struct.unpack_from('<H', d, opt)[0]
    imgbase = struct.unpack_from('<Q', d, opt + 24)[0]
    dd_off = opt + (112 if magic == 0x20b else 96)
    secs = []
    so = pe + 24 + optsz
    for i in range(nsec):
        s = so + 40 * i
        nm = d[s:s+8].rstrip(b'\0').decode('latin1')
        vs, va, rs, ro = struct.unpack_from('<IIII', d, s + 8)
        secs.append(dict(name=nm, va=va, vs=vs, raw=ro, rawsz=rs))
    def rva2off(r):
        for s in secs:
            if s['va'] <= r < s['va'] + max(s['vs'], s['rawsz']):
                return s['raw'] + (r - s['va'])
        return None
    # exception directory (.pdata) = data directory index 3
    pdata_rva, pdata_sz = struct.unpack_from('<II', d, dd_off + 3*8)
    return d, imgbase, secs, rva2off, pdata_rva, pdata_sz, ts

def find_data(d, secs, sig):
    hits = []
    for s in secs:
        if not (s['name'].startswith('.data') or s['name'].startswith('.rdata')):
            continue
        start = s['raw']; end = start + s['rawsz']
        i = start
        while True:
            j = d.find(sig, i, end)
            if j < 0: break
            hits.append(s['va'] + (j - start))
            i = j + 1
    return hits

def pdata_functions(d, secs, rva2off, pdata_rva, pdata_sz):
    """Each RUNTIME_FUNCTION entry: BeginAddress, EndAddress, UnwindData (3 dwords)."""
    funcs = []
    if not pdata_rva: return funcs
    off = rva2off(pdata_rva)
    if off is None: return funcs
    for i in range(0, pdata_sz, 12):
        b, e, u = struct.unpack_from('<III', d, off + i)
        if b == 0 and e == 0: break
        if e <= b or e - b > 0x20000: continue
        funcs.append((b, e))
    return funcs

def analyze(path):
    d, imgbase, secs, rva2off, pdata_rva, pdata_sz, ts = load_pe(path)
    print('===', path)
    print('  imagebase=%08x ts=%08x sections=%d pdata=%08x size=%x' %
          (imgbase, ts, len(secs), pdata_rva, pdata_sz))

    xlat_sig = bytes(range(16)) + bytes([1,0,0,0])
    fw_sig = bytes([8,8,0,0,0,0,0,0])
    xlat = find_data(d, secs, xlat_sig)
    fw = find_data(d, secs, fw_sig)
    print('  ColorXlat RVA candidates:', [hex(x) for x in xlat])
    print('  FontWidth RVA candidates:', [hex(x) for x in fw])

    funcs = pdata_functions(d, secs, rva2off, pdata_rva, pdata_sz)
    print('  functions from .pdata:', len(funcs))

    targets = {'xlat': set(xlat), 'fw': set(fw)}
    md = Cs(CS_ARCH_X86, CS_MODE_64)
    md.detail = True

    hits_xlat, hits_fw = [], []
    for (b, e) in funcs:
        o = rva2off(b)
        if o is None: continue
        code = d[o:o + (e - b)]
        refs_x, refs_f = [], []
        for ins in md.disasm(code, imgbase + b):
            for op in ins.operands:
                if op.type != X86_OP_MEM or op.mem.base != X86_REG_RIP:
                    continue
                addr = ins.address + ins.size + op.mem.disp
                rva = addr - imgbase
                for x in xlat:
                    if rva == x or x <= rva < x + 0x110:
                        refs_x.append((ins.mnemonic, ins.op_str, hex(rva)))
                for f in fw:
                    if f <= rva < f + 0x40:
                        refs_f.append((ins.mnemonic, ins.op_str, hex(rva)))
        if refs_x: hits_xlat.append((b, e, len(refs_x), refs_x[:6]))
        if refs_f: hits_fw.append((b, e, len(refs_f), refs_f[:6]))

    print('  --- functions referencing ColorXlat (%d) ---' % len(hits_xlat))
    for b,e,n,refs in hits_xlat[:15]:
        print('   RVA %06x..%06x size=%4d refs=%d  %s' % (b,e,e-b,n,refs[:3]))
    print('  --- functions referencing FontWidth (%d) ---' % len(hits_fw))
    for b,e,n,refs in hits_fw[:15]:
        print('   RVA %06x..%06x size=%4d refs=%d  %s' % (b,e,e-b,n,refs[:3]))

if __name__ == '__main__':
    for p in sys.argv[1:]:
        analyze(p)
