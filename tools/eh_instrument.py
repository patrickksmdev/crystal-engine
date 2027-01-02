#!/usr/bin/env python3
"""Instrument generated main_*.c functions that have .eh_frame LSDA landing pads,
and emit main_eh.c containing the sorted EhSite binary-search table.

Run after gen.py + fix_jumptables.py. Works for all Unity IL2CPP Switch games.
"""
import argparse
import bisect
import glob
import os
import re
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from eh_parse import parse_eh
from nso import Nso

RE_FN = re.compile(r'^void f_([0-9a-f]+)\(Cpu \*c\) \{')
RE_CALL = re.compile(r'c->x\[30\] = 0x([0-9a-f]+)ull; (f_[0-9a-f]+\(c\)|rt_dispatch\(c\));')
RE_RET = re.compile(r'^(\s*)return;$')
RE_TAIL = re.compile(r'__attribute__\(\(musttail\)\) return ([^;]+);')
RE_LABEL = re.compile(r'^L_([0-9a-f]+):;')
RE_STALE_SITE = re.compile(
    r'(_eh\.site = 0x[0-9a-f]+ull; _eh\.saved = \*c; c->x\[30\] = 0x[0-9a-f]+ull; (?:f_[0-9a-f]+\(c\)|rt_dispatch\(c\));)(?! _eh\.site = 0;)'
)


def make_lp_resolver(nso_path, base):
    nso = Nso(nso_path)
    text = nso.image
    text_off, text_sz = nso.text
    text_end = base + text_off + text_sz

    def resolve_lp(pc):
        seen = set()
        cur = pc
        while base <= cur < text_end and cur not in seen:
            seen.add(cur)
            off = cur - base
            if off + 4 > len(text):
                break
            w = struct.unpack_from('<I', text, off)[0]
            if (w & 0xFC000000) == 0x14000000:  # unconditional B imm26
                imm = w & 0x03FFFFFF
                if imm & 0x02000000:
                    imm -= 0x04000000
                cur = cur + (imm << 2)
            else:
                break
        return cur

    return resolve_lp


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--nso', default=None)
    ap.add_argument('--gen-dir', required=True)
    ap.add_argument('--base', default='0x7101000000')
    ap.add_argument('--table-only', action='store_true')
    ap.add_argument('--fix-pops', action='store_true')
    ap.add_argument('--fix-stale-site', action='store_true')
    ap.add_argument('--fix-missing-lps', action='store_true',
                    help='re-emit & instrument functions missing in-range LSDA landing-pad labels')
    args = ap.parse_args()

    if args.fix_stale_site:
        fixed = 0
        fixed_files = 0
        for path in sorted(glob.glob(os.path.join(args.gen_dir, 'main_*.c'))):
            if path.endswith('_table.c') or path.endswith('_eh.c'):
                continue
            with open(path) as f:
                lines = f.readlines()
            changed = False
            for idx, line in enumerate(lines):
                if '_eh.site = 0x' in line:
                    nl, n = RE_STALE_SITE.subn(r'\1 _eh.site = 0;', line)
                    if n:
                        lines[idx] = nl
                        fixed += n
                        changed = True
            if changed:
                with open(path, 'w') as f:
                    f.writelines(lines)
                fixed_files += 1
        print(f'[eh] cleared {fixed} stale _eh.site assignments across {fixed_files} files', flush=True)
        return

    if args.fix_pops:
        fixed = 0
        fixed_files = 0
        for path in sorted(glob.glob(os.path.join(args.gen_dir, 'main_*.c'))):
            if path.endswith('_table.c') or path.endswith('_eh.c'):
                continue
            with open(path) as f:
                lines = f.readlines()
            in_eh = False
            changed = False
            for idx, line in enumerate(lines):
                if RE_FN.match(line):
                    in_eh = False
                elif 'EhFrame _eh;' in line:
                    in_eh = True
                elif in_eh and 'musttail' in line and 'eh_pop' not in line:
                    nl = RE_TAIL.sub(r'eh_pop(&_eh); \1; return;', line)
                    if nl != line:
                        lines[idx] = nl
                        fixed += 1
                        changed = True
            if changed:
                with open(path, 'w') as f:
                    f.writelines(lines)
                fixed_files += 1
        print(f'[eh] fixed {fixed} missing eh_pop tail calls across {fixed_files} files', flush=True)
        return

    if args.fix_missing_lps:
        if not args.nso:
            ap.error('--nso is required for --fix-missing-lps')
        from gen import Module, fname
        base = int(args.base, 16)
        resolve_lp = make_lp_resolver(args.nso, base)
        fdes, _, with_lp = parse_eh(args.nso, base)
        print(f'[eh] parsed {len(fdes)} FDEs, {with_lp} with landing pads', flush=True)

        all_sites = []
        lp_by_fn = {}
        for fstart, frng, sites, actions in fdes:
            if not sites:
                continue
            lps = set()
            for s_pc, s_len, lp_pc, act in sites:
                chain = actions.get(act, [])
                sel, tinfo = chain[0] if chain else (0, 0)
                flp = resolve_lp(lp_pc)
                all_sites.append((s_pc, s_pc + s_len, flp, sel, tinfo or 0))
                lps.add(flp)
            lp_by_fn[fstart] = lps
        all_sites.sort(key=lambda x: (x[0], x[1]))
        site_starts = [s[0] for s in all_sites]

        def in_site(call_pc):
            idx = bisect.bisect_right(site_starts, call_pc) - 1
            return idx >= 0 and all_sites[idx][0] <= call_pc < all_sites[idx][1]

        files = sorted(glob.glob(os.path.join(args.gen_dir, 'main_*.c')))
        files = [p for p in files if not (p.endswith('_table.c') or p.endswith('_eh.c'))]

        # Collect all function boundaries across all chunks to compute exact fn_end
        all_fns = []
        for path in files:
            with open(path) as f:
                for line in f:
                    m = RE_FN.match(line)
                    if m:
                        all_fns.append(int(m.group(1), 16))
        all_fns.sort()
        mod = Module('main', args.nso, base, simd='c')
        fn_end = {all_fns[i]: all_fns[i + 1] for i in range(len(all_fns) - 1)}
        fn_end[all_fns[-1]] = mod.hi

        re_existing_case = re.compile(r'case (0x[0-9a-f]+)ull:')
        re_decl = re.compile(r'^void f_([0-9a-f]+)\(Cpu \*c\);')

        patched_fns = 0
        patched_files = 0
        patched_calls = 0
        skipped_dispatch = 0

        for path in files:
            with open(path) as f:
                lines = f.readlines()

            # Quick scan: does this file have any function needing missing-LP fix?
            needs_fix = set()
            i = 0
            while i < len(lines):
                m = RE_FN.match(lines[i])
                if m:
                    fn_addr = int(m.group(1), 16)
                    if fn_addr in lp_by_fn:
                        body = []
                        while i < len(lines):
                            body.append(lines[i])
                            if lines[i].startswith('}'):
                                i += 1
                                break
                            i += 1
                        if not any('FN_ENTER(' in bl for bl in body):
                            continue
                        end = fn_end[fn_addr]
                        in_range = {lp for lp in lp_by_fn[fn_addr] if fn_addr <= lp < end}
                        if not in_range:
                            continue
                        existing = {int(ml.group(1), 16) for bl in body if (ml := RE_LABEL.match(bl))}
                        has_eh = any('EhFrame _eh;' in bl for bl in body)
                        if (in_range - existing) or not has_eh:
                            if any('L_dispatch:' in bl for bl in body):
                                skipped_dispatch += 1
                                continue
                            needs_fix.add(fn_addr)
                        continue
                i += 1

            if not needs_fix:
                continue

            existing_decls = {int(md.group(1), 16) for l in lines if (md := re_decl.match(l))}
            extra_decls = set()
            has_eh_inc = any('#include "hle_eh.h"' in l for l in lines[:5])

            out = []
            if not has_eh_inc:
                out.append('#include "hle_eh.h"\n')

            i = 0
            while i < len(lines):
                line = lines[i]
                m = RE_FN.match(line)
                if m and int(m.group(1), 16) in needs_fix:
                    fn_addr = int(m.group(1), 16)
                    old_body = []
                    while i < len(lines):
                        old_body.append(lines[i])
                        if lines[i].startswith('}'):
                            i += 1
                            break
                        i += 1

                    end = fn_end[fn_addr]
                    in_range_lps = sorted(lp for lp in lp_by_fn[fn_addr] if fn_addr <= lp < end)

                    # Preserve any jump-table owner switch (c->pc) targets at top of function
                    old_txt = ''.join(old_body)
                    owner_targets = set()
                    sw_idx = old_txt.find('switch (c->pc)')
                    if sw_idx != -1:
                        sw_end = old_txt.find('}', sw_idx)
                        if sw_end != -1:
                            for cm in re_existing_case.finditer(old_txt[sw_idx:sw_end]):
                                t = int(cm.group(1), 16)
                                if fn_addr < t < end:
                                    owner_targets.add(t)

                    labels, _, tables = mod.scan(fn_addr, end)
                    labels = set(labels) | set(in_range_lps) | owner_targets
                    raw_lines = mod.emit_function(fn_addr, end, labels, tables, {})
                    refs = getattr(mod, '_refs', set())
                    mod._refs = set()
                    extra_decls |= (refs - existing_decls)

                    if owner_targets:
                        sw = ['    switch (c->pc) {']
                        for t in sorted(owner_targets):
                            sw.append(f'        case {t:#x}ull: c->pc = 0; goto L_{t:x};')
                        sw.append('        default: c->pc = 0; break;')
                        sw.append('    }')
                        insert_at = 2 if len(raw_lines) > 1 and 'FN_ENTER(' in raw_lines[1] else 1
                        raw_lines = raw_lines[:insert_at] + sw + raw_lines[insert_at:]

                    body = [l + '\n' for l in raw_lines]

                    # Instrument body with EhFrame _eh;
                    prologue = [
                        '    EhFrame _eh;\n',
                        f'    _eh.fn_addr = {fn_addr:#x}ull;\n',
                        '    eh_push(&_eh);\n',
                        '    if (setjmp(_eh.jb)) {\n',
                        '        uint64_t _exc = eh_cur_exc(), _sel = eh_cur_sel(), _lp = eh_cur_lp();\n',
                        '        *c = _eh.saved;\n',
                        '        c->x[0] = _exc;\n',
                        '        c->x[1] = _sel;\n',
                        '        switch (_lp) {\n',
                    ]
                    for lp in in_range_lps:
                        prologue.append(f'        case {lp:#x}ull: goto L_{lp:x};\n')
                    prologue.extend([
                        '        default: break;\n',
                        '        }\n',
                        '        eh_pop(&_eh);\n',
                        '        return;\n',
                        '    }\n',
                    ])

                    new_body = []
                    inserted = False
                    for bl in body:
                        if not inserted and 'FN_ENTER(' in bl:
                            new_body.append(bl)
                            new_body.extend(prologue)
                            inserted = True
                            continue
                        mc = RE_CALL.search(bl)
                        if mc:
                            ret_pc = int(mc.group(1), 16)
                            call_pc = ret_pc - 4
                            if in_site(call_pc):
                                bl = bl.replace(
                                    mc.group(0),
                                    f'_eh.site = {call_pc:#x}ull; _eh.saved = *c; ' + mc.group(0) + ' _eh.site = 0;'
                                )
                                patched_calls += 1
                        mr = RE_RET.match(bl)
                        if mr:
                            new_body.append(f'{mr.group(1)}eh_pop(&_eh); return;\n')
                            continue
                        mt = RE_TAIL.search(bl)
                        if mt:
                            new_body.append(RE_TAIL.sub(r'eh_pop(&_eh); \1; return;', bl))
                            continue
                        new_body.append(bl)

                    out.extend(new_body)
                    patched_fns += 1
                    continue
                out.append(line)
                i += 1

            if extra_decls:
                # Insert missing forward declarations right after the #include block
                ins_pos = 0
                while ins_pos < len(out) and (out[ins_pos].startswith('#include') or out[ins_pos].strip() == ''):
                    ins_pos += 1
                decl_lines = [f'void {fname(r)}(Cpu *c);\n' for r in sorted(extra_decls)]
                out = out[:ins_pos] + decl_lines + out[ins_pos:]

            with open(path, 'w') as f:
                f.writelines(out)
            patched_files += 1

        print(f'[eh] fixed {patched_fns} missing-LP functions ({patched_calls} call sites, {skipped_dispatch} skipped dispatch) across {patched_files} files', flush=True)
        return

    if not args.nso:
        ap.error('--nso is required unless --fix-pops or --fix-stale-site is specified')
    base = int(args.base, 16)
    resolve_lp = make_lp_resolver(args.nso, base)
    fdes, with_lsda, with_lp = parse_eh(args.nso, base)
    print(f'[eh] parsed {len(fdes)} FDEs, {with_lp} with landing pads', flush=True)

    # Collect all non-empty LSDA call sites and landing pads per FDE
    all_sites = []  # (start, end, lp, sel, tinfo)
    lp_by_fn = {}   # fde_start -> set(lp_pc)
    resolved_count = 0
    for fstart, frng, sites, actions in fdes:
        if not sites:
            continue
        lps = set()
        for s_pc, s_len, lp_pc, act in sites:
            chain = actions.get(act, [])
            if chain:
                sel, tinfo = chain[0]
            else:
                sel, tinfo = 0, 0
            flp = resolve_lp(lp_pc)
            if flp != lp_pc:
                resolved_count += 1
            all_sites.append((s_pc, s_pc + s_len, flp, sel, tinfo or 0))
            lps.add(flp)
        lp_by_fn[fstart] = lps
    print(f'[eh] resolved {resolved_count} trampoline landing pads', flush=True)

    all_sites.sort(key=lambda x: (x[0], x[1]))
    # Write main_eh.c
    eh_c_path = os.path.join(args.gen_dir, 'main_eh.c')
    with open(eh_c_path, 'w') as f:
        f.write('#include "hle_eh.h"\n\n')
        f.write('static const EhSite kEhSites[] = {\n')
        for s_pc, s_end, lp_pc, sel, tinfo in all_sites:
            f.write(f'    {{ {s_pc:#x}ull, {s_end:#x}ull, {lp_pc:#x}ull, {sel}, 0, {tinfo:#x}ull }},\n')
        f.write('};\n\n')
        f.write('__attribute__((constructor))\n')
        f.write('static void main_eh_init(void) {\n')
        f.write(f'    eh_register_sites(kEhSites, {len(all_sites)}ull);\n')
        f.write('}\n')
    print(f'[eh] wrote {eh_c_path} ({len(all_sites)} call sites)', flush=True)
    if args.table_only:
        return

    # Map call_pc range lookup
    site_starts = [s[0] for s in all_sites]

    def in_site(call_pc):
        idx = bisect.bisect_right(site_starts, call_pc) - 1
        if idx >= 0 and all_sites[idx][0] <= call_pc < all_sites[idx][1]:
            return True
        return False

    # Instrument generated main_*.c files
    files = sorted(glob.glob(os.path.join(args.gen_dir, 'main_*.c')))
    patched_fns = 0
    patched_files = 0
    patched_calls = 0

    for path in files:
        if path.endswith('_table.c') or path.endswith('_eh.c'):
            continue
        with open(path) as f:
            lines = f.readlines()

        # Check if any function in this file has landing pads
        has_any = False
        for line in lines:
            m = RE_FN.match(line)
            if m and int(m.group(1), 16) in lp_by_fn:
                has_any = True
                break
        if not has_any:
            continue

        # Already instrumented?
        if any('#include "hle_eh.h"' in l for l in lines[:5]):
            continue

        out = ['#include "hle_eh.h"\n']
        i = 0
        while i < len(lines):
            line = lines[i]
            m = RE_FN.match(line)
            if m:
                fn_addr = int(m.group(1), 16)
                if fn_addr in lp_by_fn:
                    # Collect the entire function body up to closing '}'
                    body = [line]
                    i += 1
                    while i < len(lines):
                        body.append(lines[i])
                        if lines[i].startswith('}'):
                            i += 1
                            break
                        i += 1

                    # Find which landing-pad labels actually exist in this function body
                    existing_labels = set()
                    for bl in body:
                        ml = RE_LABEL.match(bl)
                        if ml:
                            existing_labels.add(int(ml.group(1), 16))
                    lps = sorted(lp_by_fn[fn_addr] & existing_labels)
                    if not lps:
                        out.extend(body)
                        continue

                    # Build EhFrame prologue
                    prologue = [
                        '    EhFrame _eh;\n',
                        '    _eh.fn_addr = ' + f'{fn_addr:#x}ull;\n',
                        '    eh_push(&_eh);\n',
                        '    if (setjmp(_eh.jb)) {\n',
                        '        uint64_t _exc = eh_cur_exc(), _sel = eh_cur_sel(), _lp = eh_cur_lp();\n',
                        '        *c = _eh.saved;\n',
                        '        c->x[0] = _exc;\n',
                        '        c->x[1] = _sel;\n',
                        '        switch (_lp) {\n',
                    ]
                    for lp in lps:
                        prologue.append(f'        case {lp:#x}ull: goto L_{lp:x};\n')
                    prologue.extend([
                        '        default: break;\n',
                        '        }\n',
                        '        eh_pop(&_eh);\n',
                        '        return;\n',
                        '    }\n',
                    ])

                    # Insert prologue right after FN_ENTER(...)
                    new_body = []
                    inserted = False
                    for bl in body:
                        if not inserted and 'FN_ENTER(' in bl:
                            new_body.append(bl)
                            new_body.extend(prologue)
                            inserted = True
                            continue
                        # Instrument calls inside call site ranges
                        mc = RE_CALL.search(bl)
                        if mc:
                            ret_pc = int(mc.group(1), 16)
                            call_pc = ret_pc - 4
                            if in_site(call_pc):
                                bl = bl.replace(
                                    mc.group(0),
                                    f'_eh.site = {call_pc:#x}ull; _eh.saved = *c; ' + mc.group(0) + ' _eh.site = 0;'
                                )
                                patched_calls += 1
                        # Pop _eh before return / tail call
                        mr = RE_RET.match(bl)
                        if mr:
                            new_body.append(f'{mr.group(1)}eh_pop(&_eh); return;\n')
                            continue
                        mt = RE_TAIL.search(bl)
                        if mt:
                            # Cannot musttail after eh_pop(&_eh); emit normal call + pop
                            new_body.append(RE_TAIL.sub(r'eh_pop(&_eh); \1; return;', bl))
                            continue
                        new_body.append(bl)
                    out.extend(new_body)
                    patched_fns += 1
                    continue
            out.append(line)
            i += 1

        with open(path, 'w') as f:
            f.writelines(out)
        patched_files += 1

    print(f'[eh] instrumented {patched_fns} functions ({patched_calls} call sites) across {patched_files} files', flush=True)


if __name__ == '__main__':
    main()
