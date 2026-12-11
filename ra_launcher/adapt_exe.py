#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Universal hook-point scanner for Vanilla-Conquer Red Alert x64 exe.

Outputs a JSON profile that the localisation DLL can consume, so any build
(MSVC / MinGW, any optimisation level, any version) can be adapted without
changing game source or hand-editing addresses.

Strategy (all compiler-agnostic):
  1. Locate compiler-invariant global data by byte signature:
       ColorXlat[16][16] = 00 01 02 ... 0f 01 00 00 00
       FontWidth block  = 08 08 00 00 00 00 00 00
  2. Enumerate functions from PE .pdata (mandatory on x64 Windows), merging
     MSVC hot/cold split chunks that are separated only by padding.
  3. Score each function by:
       - prolog strength (push count / sub rsp / stack-arg spills)
       - RIP-relative xrefs to ColorXlat and FontWidth globals
       - size band
  4. Classify:
       Buffer_Print       -> refs XLAT+FONT, strongest prolog, large function
       String_Pixel_Width -> refs FONT, calls CharWidth, medium, many callers
       Char_Pixel_Width   -> tiny leaf reading FontWidth + FontXSpacing
       BGMessageBox       -> refs XLAT? no; distinct: cmp ecx,-2 + 0x2e3b const
       ProgEnd            -> refs ascii strings, "fatal" branch
"""
import struct, sys, json, os, argparse
from capstone import Cs, CS_ARCH_X86, CS_MODE_64
from capstone.x86 import X86_OP_MEM, X86_OP_IMM, X86_REG_RIP
from capstone.x86_const import X86_INS_RET, X86_INS_JMP

XLAT_SIG = bytes(range(16)) + bytes([1, 0, 0, 0])
FW_SIG = bytes([8, 8, 0, 0, 0, 0, 0, 0])


# ------------------------------- PE ----------------------------------------
class PE:
    def __init__(self, path):
        self.path = path
        self.d = open(path, 'rb').read()
        d = self.d
        self.pe = struct.unpack_from('<I', d, 0x3c)[0]
        assert d[self.pe:self.pe+4] == b'PE\0\0', 'not a PE'
        self.machine = struct.unpack_from('<H', d, self.pe + 4)[0]
        self.nsec = struct.unpack_from('<H', d, self.pe + 6)[0]
        self.ts = struct.unpack_from('<I', d, self.pe + 8)[0]
        optsz = struct.unpack_from('<H', d, self.pe + 20)[0]
        self.opt = self.pe + 24
        self.magic = struct.unpack_from('<H', d, self.opt)[0]
        self.imgbase = struct.unpack_from('<Q', d, self.opt + 24)[0]
        self.sizeofimage = struct.unpack_from('<I', d, self.opt + 56)[0]
        self.entry = struct.unpack_from('<I', d, self.opt + 16)[0]
        dd = self.opt + (112 if self.magic == 0x20b else 96)
        self.pdata_rva, self.pdata_sz = struct.unpack_from('<II', d, dd + 3*8)
        self.secs = []
        so = self.pe + 24 + optsz
        for i in range(self.nsec):
            s = so + 40*i
            nm = d[s:s+8].rstrip(b'\0').decode('latin1')
            vs, va, rs, ro = struct.unpack_from('<IIII', d, s + 8)
            self.secs.append(dict(name=nm, va=va, vs=vs, raw=ro, rawsz=rs))

    def r2o(self, r):
        for s in self.secs:
            if s['va'] <= r < s['va'] + max(s['vs'], s['rawsz']):
                return s['raw'] + (r - s['va'])
        return None

    def section_of(self, r):
        for s in self.secs:
            if s['va'] <= r < s['va'] + max(s['vs'], s['rawsz']):
                return s
        return None

    def find_sig(self, sig):
        out = []
        for s in self.secs:
            if not s['name'].startswith(('.data', '.rdata')):
                continue
            i, end = s['raw'], s['raw'] + s['rawsz']
            while True:
                j = self.d.find(sig, i, end)
                if j < 0:
                    break
                out.append(s['va'] + (j - s['raw']))
                i = j + 1
        return out


# ---------------------------- function table -------------------------------
class Func:
    def __init__(self, b, e):
        self.b, self.e = b, e
        self.insns = None

    @property
    def size(self):
        return self.e - self.b

    def __repr__(self):
        return 'Func(%06x..%06x,%d)' % (self.b, self.e, self.size)


def build_functions(pe, md):
    off = pe.r2o(pe.pdata_rva)
    if off is None:
        return []
    chunks = []
    for i in range(0, pe.pdata_sz, 12):
        b, e, u = struct.unpack_from('<III', pe.d, off + i)
        if b == 0 and e == 0:
            break
        if 0 < e - b < 0x40000:
            chunks.append((b, e))
    chunks.sort()

    def tail_terminated(b, e):
        o = pe.r2o(max(b, e - 16))
        if o is None:
            return True
        last = None
        for ins in md.disasm(pe.d[o:pe.r2o(e)], pe.imgbase + max(b, e-16)):
            last = ins.id
        return last in (X86_INS_RET, X86_INS_JMP)

    funcs = []
    for b, e in chunks:
        if funcs:
            pb, pe_ = funcs[-1].b, funcs[-1].e
            if b - pe_ <= 16 and not tail_terminated(pb, pe_):
                funcs[-1].e = e
                funcs[-1].insns = None
                continue
        funcs.append(Func(b, e))
    for f in funcs:
        o = pe.r2o(f.b)
        if o is None:
            f.insns = []
        else:
            f.insns = list(md.disasm(pe.d[o:o+f.size], pe.imgbase + f.b))
    return funcs


def prolog_score(f):
    score = 0
    for ins in f.insns[:10]:
        if ins.mnemonic == 'push':
            score += 1
        elif ins.mnemonic == 'sub' and ins.op_str.startswith('rsp,'):
            score += 2
        elif ins.mnemonic == 'mov' and ('[rsp' in ins.op_str):
            score += 1
        elif ins.mnemonic in ('ret', 'int3'):
            break
    return score


def count_pushes(f):
    return sum(1 for i in f.insns[:8] if i.mnemonic == 'push')


def rip_xrefs(f, pe, ranges):
    """ranges = [(lo,hi,name)] -> list of (mnemonic,name,rva)."""
    out = []
    for ins in f.insns:
        for op in ins.operands:
            if op.type != X86_OP_MEM or op.mem.base != X86_REG_RIP:
                continue
            rva = ins.address + ins.size + op.mem.disp - pe.imgbase
            for lo, hi, name in ranges:
                if lo <= rva < hi:
                    out.append((ins.mnemonic, name, rva))
    return out


def call_targets(f):
    out = set()
    for ins in f.insns:
        if ins.mnemonic == 'call' and ins.op_str.startswith('0x'):
            try:
                out.add(int(ins.op_str, 16))
            except ValueError:
                pass
    return out


def build_caller_count(funcs, imgbase):
    targets = {}
    for f in funcs:
        for t in call_targets(f):
            rva = t - imgbase
            targets[rva] = targets.get(rva, 0) + 1
    return targets


# --------------------------- classification --------------------------------
def scan(path, verbose=True):
    pe = PE(path)
    if pe.machine != 0x8664:
        raise RuntimeError('only x64 supported')
    md = Cs(CS_ARCH_X86, CS_MODE_64)
    md.detail = True

    xlat = pe.find_sig(XLAT_SIG)
    fw = pe.find_sig(FW_SIG)
    if not xlat or not fw:
        raise RuntimeError('data signatures not found')
    XLAT = xlat[0]
    # FontWidth block: prefer the one adjacent to ColorXlat (font globals sit together)
    fw.sort(key=lambda x: abs(x - XLAT))
    FW = fw[0]

    funcs = build_functions(pe, md)
    caller_count = build_caller_count(funcs, pe.imgbase)

    ranges = [(XLAT, XLAT + 0x110, 'XLAT'), (FW, FW + 0x20, 'FONT')]

    scored = []
    for f in funcs:
        xr = rip_xrefs(f, pe, ranges)
        if not xr:
            continue
        kinds = set(k for _, k, _ in xr)
        scored.append(dict(f=f, xr=xr, kinds=kinds,
                           prolog=prolog_score(f), pushes=count_pushes(f),
                           callers=caller_count.get(f.b, 0)))

    # full set: some hooks (SW) reach fonts indirectly and have no data xref.
    allfuncs = []
    for f in funcs:
        xr = rip_xrefs(f, pe, ranges)
        kinds = set(k for _, k, _ in xr)
        allfuncs.append(dict(f=f, xr=xr, kinds=kinds,
                             prolog=prolog_score(f), pushes=count_pushes(f),
                             callers=caller_count.get(f.b, 0)))

    def pick(pred, key, label, pool=None):
        c = [s for s in (pool if pool is not None else scored) if pred(s)]
        if not c:
            if verbose:
                print('  [%s] no candidate' % label)
            return None
        c.sort(key=key, reverse=True)
        best = c[0]
        if verbose:
            print('  [%s] %06x size=%d prolog=%d pushes=%d callers=%d kinds=%s' % (
                label, best['f'].b, best['f'].size, best['prolog'],
                best['pushes'], best['callers'], ','.join(sorted(best['kinds']))))
        return best

    # Buffer_Print: strongest prolog, references ColorXlat palette, large
    # function. GCC refs XLAT only; MSVC refs XLAT+FONT. Both have >=6 pushes
    # (GCC 8 pushes, MSVC 6) and are rarely called (it is a UI primitive).
    bp = pick(
        lambda s: ('XLAT' in s['kinds']
                   and 400 <= s['f'].size <= 3000
                   and s['pushes'] >= 5
                   and s['callers'] <= 8),
        lambda s: (s['pushes'], s['prolog'], -s['callers']),
        'BufferPrint')

    # String_Pixel_Width: heavily called small function. It reaches the font
    # width block through a pointer/helper rather than a direct global, so it
    # has NO direct data xref. Identify by: many distinct callers, small size,
    # weak prolog, and a leading null-check on its string argument.
    def is_string_width(f):
        """Compiler-invariant String_Pixel_Width signature:
           null-check first arg, read first byte, test it for terminator.
           MSVC: test rcx,rcx / jne / xor eax,eax / ret / movzx eax,[rcx]
           GCC:  test rcx,rcx / je  / movzx eax,[rcx] / test al,al / je
        """
        seq = [(i.mnemonic, i.op_str) for i in f.insns[:14]]
        has_nullcheck = any(m in ('test', 'cmp') and o.replace(' ', '').startswith('rcx,rcx')
                            for m, o in seq)
        has_firstchar = any(m == 'movzx' and o.replace(' ', '').endswith('byteptr[rcx]')
                            for m, o in seq)
        return has_nullcheck and has_firstchar

    sw = pick(
        lambda s: (24 <= s['f'].size <= 400
                   and s['callers'] >= 2
                   and 'XLAT' not in s['kinds']
                   and is_string_width(s['f'])),
        lambda s: (s['callers'], -s['f'].size),
        'StringPixelWidth', pool=allfuncs)

    # ProgEnd(const char* why, bool fatal): sub rsp,0x28 / test dl,dl / je.
    pe_hook = pick(
        lambda s: (any(i.mnemonic == 'test' and i.op_str.replace(' ', '') == 'dl,dl'
                       for i in s['f'].insns[:6])
                   and any(i.mnemonic == 'sub' and '0x28' in i.op_str
                           for i in s['f'].insns[:6])
                   and s['f'].size <= 600),
        lambda s: (-s['f'].size,),
        'ProgEnd', pool=allfuncs)

    # ForceCD(int cd): cmp ecx,-2 near entry.
    cd = pick(
        lambda s: (any(i.mnemonic == 'cmp' and i.op_str.replace(' ', '') in ('ecx,-2', 'ecx,0xfffffffe')
                       for i in s['f'].insns[:10])
                   and s['f'].size <= 400),
        lambda s: (-s['f'].size,),
        'ForceCD', pool=allfuncs)

    # BGMessageBox(msg, btn1, btn2): heavy prolog (8 pushes), references XLAT
    # indirectly; excluded from BP by size. Pick large prolog-heavy function
    # that is NOT BufferPrint and has no XLAT direct ref.
    bg = None
    if bp:
        c = [s for s in allfuncs
             if s['f'].b != bp['f'].b and 'XLAT' not in s['kinds']
             and s['pushes'] >= 6 and 200 <= s['f'].size <= 3000
             and any(i.mnemonic == 'test' and 'dl' in i.op_str for i in s['f'].insns[:20])]
        if c:
            c.sort(key=lambda s: (s['pushes'], -s['f'].size), reverse=True)
            bg = c[0]
            if verbose:
                print('  [BGMessageBox] %06x size=%d pushes=%d' % (
                    bg['f'].b, bg['f'].size, bg['pushes']))

    def patch_size(f, minimum=14):
        """Instruction-boundary patch length >= minimum bytes."""
        total = 0
        for ins in f.insns:
            total += ins.size
            if total >= minimum:
                return total
        return 0

    profile = {
        'source': os.path.basename(path),
        'machine': pe.machine,
        'timestamp': '0x%08x' % pe.ts,
        'sizeofimage': '0x%08x' % pe.sizeofimage,
        'imagebase': '0x%016x' % pe.imgbase,
        'ColorXlat': '0x%08x' % XLAT,
        'FontWidth': '0x%08x' % FW,
        'FontHeight': '0x%08x' % (FW + 1),
    }
    if bp:
        profile['BufferPrint'] = '0x%08x' % bp['f'].b
        profile['bpPatchSize'] = patch_size(bp['f'])
    if sw:
        profile['StringPixelWidth'] = '0x%08x' % sw['f'].b
        profile['swPatchSize'] = patch_size(sw['f'])
    if cd:
        profile['ForceCD'] = '0x%08x' % cd['f'].b
    if pe_hook:
        profile['ProgEnd'] = '0x%08x' % pe_hook['f'].b
    if bg:
        profile['BGMessageBox'] = '0x%08x' % bg['f'].b
        profile['bgPatchSize'] = patch_size(bg['f'])

    if verbose:
        print('  profile:', json.dumps(profile, indent=2))
    return profile


def to_dll_profile(prof):
    """Render the JSON profile into the key=value format the DLL parses."""
    lines = [
        '# auto-generated by adapt_exe.py (universal hook scanner)',
        '# source: %s' % prof['source'],
        '# timestamp=%s sizeofimage=%s' % (prof['timestamp'], prof['sizeofimage']),
        'ColorXlat=%s' % prof['ColorXlat'],
        'FontHeight=%s' % prof.get('FontHeight', '0x0'),
        'BufferPrint=%s' % prof['BufferPrint'],
        'bpPatchSize=%d' % prof.get('bpPatchSize', 19),
        'StringPixelWidth=%s' % prof['StringPixelWidth'],
        'swPatchSize=%d' % prof.get('swPatchSize', 19),
    ]
    for key in ('CharPixelWidth', 'ForceCD', 'ProgEnd', 'BGMessageBox'):
        if key in prof:
            lines.append('%s=%s' % (key, prof[key]))
    if 'cwPatchSize' in prof:
        lines.append('cwPatchSize=%d' % prof['cwPatchSize'])
    if 'bgPatchSize' in prof:
        lines.append('bgPatchSize=%d' % prof['bgPatchSize'])
    return '\n'.join(lines) + '\n'


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('exe')
    ap.add_argument('-o', '--output', help='output profile file (default: auto next to vc_i18n_inject.dll)')
    ap.add_argument('--dll-dir', help='directory containing vc_i18n_inject.dll')
    args = ap.parse_args()
    print('=== scanning', args.exe)
    prof = scan(args.exe)

    ts = int(prof['timestamp'], 16)
    img = int(prof['sizeofimage'], 16)
    if args.output:
        out = args.output
    elif args.dll_dir:
        out = os.path.join(args.dll_dir, 'vc_hooks_%08x_%08x.txt' % (ts, img))
    else:
        # default: next to this script's parent game dir if exe is there,
        # otherwise next to the exe itself
        out = os.path.join(os.path.dirname(os.path.abspath(args.exe)),
                           'vc_hooks_%08x_%08x.txt' % (ts, img))
    with open(out, 'w', encoding='ascii') as f:
        f.write(to_dll_profile(prof))
    print('wrote', out)
    print('--- content ---')
    print(to_dll_profile(prof))
