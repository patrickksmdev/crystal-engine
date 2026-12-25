#!/usr/bin/env python3
"""Parse .eh_frame / .eh_frame_hdr / .gcc_except_table (LSDA) from an NSO module."""
import struct
import sys
import os

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from nso import Nso


def read_uleb128(img, off):
    res = 0
    shift = 0
    while True:
        b = img[off]
        off += 1
        res |= (b & 0x7F) << shift
        if not (b & 0x80):
            return res, off
        shift += 7


def read_sleb128(img, off):
    res = 0
    shift = 0
    while True:
        b = img[off]
        off += 1
        res |= (b & 0x7F) << shift
        shift += 7
        if not (b & 0x80):
            if shift < 64 and (b & 0x40):
                res -= (1 << shift)
            return res, off


def read_enc(img, off, enc, pc_base=0, text_base=0, data_base=0):
    if enc == 0xFF:
        return None, off
    fmt = enc & 0x0F
    app = enc & 0x70
    pos = off
    if fmt == 0x00:      # absptr (8 bytes on AArch64)
        v, off = struct.unpack_from('<Q', img, off)[0], off + 8
    elif fmt == 0x01:    # uleb128
        v, off = read_uleb128(img, off)
    elif fmt == 0x02:    # udata2
        v, off = struct.unpack_from('<H', img, off)[0], off + 2
    elif fmt == 0x03:    # udata4
        v, off = struct.unpack_from('<I', img, off)[0], off + 4
    elif fmt == 0x04:    # udata8
        v, off = struct.unpack_from('<Q', img, off)[0], off + 8
    elif fmt == 0x09:    # sleb128
        v, off = read_sleb128(img, off)
    elif fmt == 0x0A:    # sdata2
        v, off = struct.unpack_from('<h', img, off)[0], off + 2
    elif fmt == 0x0B:    # sdata4
        v, off = struct.unpack_from('<i', img, off)[0], off + 4
    elif fmt == 0x0C:    # sdata8
        v, off = struct.unpack_from('<q', img, off)[0], off + 8
    else:
        raise ValueError(f'unsupported DWARF enc {enc:#x} at {pos:#x}')
    if v == 0 and app in (0x10, 0x20, 0x30):
        return 0, off
    if app == 0x10:      # pcrel
        v += pos
    elif app == 0x20:    # textrel
        v += text_base
    elif app == 0x30:    # datarel
        v += pc_base
    elif app == 0x40:    # funcrel
        v += text_base
    if enc & 0x80:       # indirect
        if 0 <= v < len(img) - 7:
            v = struct.unpack_from('<Q', img, v)[0]
    return v, off


def parse_cie(img, cie_off):
    length = struct.unpack_from('<I', img, cie_off)[0]
    if length == 0:
        return None
    end = cie_off + 4 + length
    off = cie_off + 8  # skip length + cie_id(0)
    version = img[off]
    off += 1
    aug_end = img.index(0, off)
    aug = img[off:aug_end].decode('ascii', 'ignore')
    off = aug_end + 1
    code_align, off = read_uleb128(img, off)
    data_align, off = read_sleb128(img, off)
    if version == 1:
        ret_reg = img[off]; off += 1
    else:
        ret_reg, off = read_uleb128(img, off)
    lsda_enc = 0xFF
    fde_enc = 0x00
    personality = None
    if aug.startswith('z'):
        aug_len, off = read_uleb128(img, off)
        aug_start = off
        for ch in aug[1:]:
            if ch == 'L':
                lsda_enc = img[off]; off += 1
            elif ch == 'P':
                p_enc = img[off]; off += 1
                personality, off = read_enc(img, off, p_enc)
            elif ch == 'R':
                fde_enc = img[off]; off += 1
            elif ch == 'S':
                pass
        off = aug_start + aug_len
    return {'lsda_enc': lsda_enc, 'fde_enc': fde_enc, 'personality': personality, 'end': end}


def parse_lsda(img, lsda_off, func_start, base):
    off = lsda_off
    lp_enc = img[off]; off += 1
    if lp_enc == 0xFF:
        lp_base = func_start
    else:
        lp_base, off = read_enc(img, off, lp_enc)
    tt_enc = img[off]; off += 1
    tt_end = None
    if tt_enc != 0xFF:
        tt_off, off = read_uleb128(img, off)
        tt_end = off + tt_off
    cs_enc = img[off]; off += 1
    cs_len, off = read_uleb128(img, off)
    cs_end = off + cs_len
    sites = []
    while off < cs_end:
        start, off = read_enc(img, off, cs_enc)
        length, off = read_enc(img, off, cs_enc)
        lp, off = read_enc(img, off, cs_enc)
        action, off = read_uleb128(img, off)
        if lp:
            sites.append((base + func_start + start, length, base + lp_base + lp, action))
    act_base = cs_end
    actions = {}
    if sites:
        for _, _, _, act in sites:
            idx = act
            seen = set()
            chain = []
            while idx > 0 and idx not in seen:
                seen.add(idx)
                aoff = act_base + idx - 1
                filt, aoff = read_sleb128(img, aoff)
                next_pos = aoff
                nxt, _ = read_sleb128(img, aoff)
                tinfo = None
                if filt > 0 and tt_end is not None:
                    # type table indexed backwards from tt_end
                    fmt = tt_enc & 0x0F
                    esz = 4 if fmt in (0x03, 0x0B) else 8
                    t_off = tt_end - filt * esz
                    if 0 <= t_off <= len(img) - esz:
                        tinfo, _ = read_enc(img, t_off, tt_enc)
                        if tinfo:
                            tinfo += base
                chain.append((filt, tinfo))
                idx = (next_pos - act_base + 1) + nxt if nxt != 0 else 0
            actions[act] = chain
    return sites, actions


def parse_eh(nso_path, base=0x7101000000):
    n = Nso(nso_path)
    img = n.image
    hdr = n.eh_start
    ver, ptr_enc, cnt_enc, tbl_enc = img[hdr:hdr + 4]
    off = hdr + 4
    eh_frame_off, off = read_enc(img, off, ptr_enc, hdr)
    count, off = read_enc(img, off, cnt_enc, hdr)
    cies = {}
    fdes = []
    with_lsda = 0
    with_lp = 0
    for _ in range(count):
        loc, off = read_enc(img, off, tbl_enc, hdr)
        fde_off, off = read_enc(img, off, tbl_enc, hdr)
        length = struct.unpack_from('<I', img, fde_off)[0]
        cie_ptr = struct.unpack_from('<I', img, fde_off + 4)[0]
        cie_off = (fde_off + 4) - cie_ptr
        cie = cies.get(cie_off)
        if cie is None:
            cie = parse_cie(img, cie_off)
            cies[cie_off] = cie
        foff = fde_off + 8
        pc_begin, foff = read_enc(img, foff, cie['fde_enc'])
        pc_range, foff = read_enc(img, foff, cie['fde_enc'] & 0x0F)
        lsda = None
        if cie['lsda_enc'] != 0xFF:
            aug_len, foff = read_uleb128(img, foff)
            if aug_len > 0:
                lsda, _ = read_enc(img, foff, cie['lsda_enc'])
                if lsda:
                    with_lsda += 1
        sites, actions = ([], {})
        if lsda:
            sites, actions = parse_lsda(img, lsda, pc_begin, base)
            if sites:
                with_lp += 1
        fdes.append((base + pc_begin, pc_range, sites, actions))
    return fdes, with_lsda, with_lp


if __name__ == '__main__':
    path = sys.argv[1]
    base = int(sys.argv[2], 16) if len(sys.argv) > 2 else 0x7101000000
    fdes, with_lsda, with_lp = parse_eh(path, base)
    print(f'FDEs: {len(fdes)}, with_lsda: {with_lsda}, with_landing_pads: {with_lp}')
    if len(sys.argv) > 3:
        targets = [int(x, 16) for x in sys.argv[3:]]
        for start, rng, sites, actions in fdes:
            if any(start <= t < start + rng for t in targets):
                print(f'FDE {start:#x}..{start+rng:#x} ({len(sites)} lp sites):')
                for s_pc, s_len, lp_pc, act in sites:
                    print(f'  [{s_pc:#x}..{s_pc+s_len:#x}] -> lp={lp_pc:#x} act={act} chain={[(f, hex(t) if t else None) for f, t in actions.get(act, [])]}')
