#!/usr/bin/env python3
# Makes include/xkit/media/mp3_tables.h: the fixed tables of ISO/IEC 11172-3 and 13818-3 that the MP3 decoder
# needs. The numbers are the standard's; they're taken from minimp3 (CC0, github.com/lieff/minimp3),
# which holds the Huffman tables packed for its own lookups: here every code is walked out of
# that packing into the plain list the standard prints (length, code, the two values).
import re, sys
src = open(sys.argv[1]).read()
def arr(name, flat=True):
    m = re.search(r'%s\s*(?:\[[^\]]*\])+\s*=\s*\{(.*?)\};' % re.escape(name), src, re.S)
    body = m.group(1)
    if flat: return [int(x) for x in re.findall(r'-?\d+', body)]
    return [[int(x) for x in re.findall(r'-?\d+', row)] for row in re.findall(r'\{([^{}]*)\}', body)]
tabs, tab32, tab33, tabindex, linbits = arr('tabs'), arr('tab32'), arr('tab33'), arr('tabindex'), arr('g_linbits')
longs, shorts, mixed = arr('g_scf_long', False), arr('g_scf_short', False), arr('g_scf_mixed', False)
def codes(n):
    base = tabindex[n]; out = {}
    def walk(off, w, prefix, plen):
        for v in range(1 << w):
            leaf = tabs[base + off + v]
            if leaf < 0: walk(-(leaf >> 3), leaf & 7, prefix << w | v, plen + w)
            else:
                ln = leaf >> 8
                out[(plen + ln, (prefix << ln) | (v >> (w - ln)))] = (leaf & 15, (leaf >> 4) & 15)
    walk(0, 5, 0, 0)
    return sorted((l, c, x, y) for (l, c), (x, y) in out.items())
o = ['// The fixed tables of ISO/IEC 11172-3 and 13818-3 for MPEG audio layer III.', '// Made by mp3gen/gen_tables.py (which says where from); not written by hand.', '#pragma once', '', '#include <cstdint>', '', 'namespace fbx::media::mp3 {', '']
o.append('struct Code { uint32_t code; uint8_t length, x, y; };')
index = []
for n in range(32):
    if tabindex[n] == 0 and n not in (0,):
        if n in (4, 14): index.append((n, 0, 0)); continue
    if n == 0: index.append((0, 0, 0)); continue
    same = next((m for m in range(1, n) if tabindex[m] == tabindex[n]), None)
    if same is not None: index.append((n, same, -1)); continue
    cs = codes(n)
    # Every code must be there once, and the set complete (Kraft's sum exactly 1).
    assert abs(sum(2.0 ** -l for l, _, _, _ in cs) - 1) < 1e-12, n
    side = max(max(x, y) for _, _, x, y in cs) + 1
    assert len(cs) == side * side, (n, len(cs), side)
    o.append('inline constexpr Code kHuff%d[%d] = {' % (n, len(cs)))
    line = '   '
    for l, c, x, y in cs:
        line += ' {%d,%d,%d,%d},' % (c, l, x, y)
        if len(line) > 150: o.append(line); line = '   '
    if line.strip(): o.append(line)
    o.append('};')
    index.append((n, n, len(cs)))
o.append('struct Book { const Code* codes; int count; int linbits; };')
o.append('inline constexpr Book kBooks[32] = {')
sizes = {n: c for n, m, c in index if c > 0}
for n, m, c in index:
    if c == 0: o.append('    {nullptr, 0, 0},')
    else:
        t = m if c == -1 else n
        o.append('    {kHuff%d, %d, %d},' % (t, sizes[t], linbits[n]))
o.append('};')
# The two tables for the small values at the end (four at a time): A is a Huffman code, B is each bit turned over.
a = {}
for v in range(16):
    leaf = tab32[v]
    if leaf & 8: a[(leaf & 7, v >> (4 - (leaf & 7)))] = leaf >> 4
    else:
        more = leaf & 3
        for e in range(1 << more):
            l2 = tab32[(leaf >> 3) + e]
            ln = l2 & 7                                   # (the whole code's length, the first four bits with it)
            a[(ln, ((v << more) | e) >> (4 + more - ln))] = l2 >> 4
ca = sorted((l, c, q) for (l, c), q in a.items())
assert abs(sum(2.0 ** -l for l, _, _ in ca) - 1) < 1e-12 and len(ca) == 16 and sorted(q for _, _, q in ca) == list(range(16))
o.append('// For the last, small values, four at a time (v, w, x, y in bits 3 to 0 of `x`).')
o.append('inline constexpr Code kQuadA[16] = {' + ' '.join('{%d,%d,%d,0},' % (c, l, q) for l, c, q in ca) + '};')
for name, t in (('kLong', longs), ('kShort', shorts), ('kMixed', mixed)):
    width = max(len(r) for r in t)
    o.append('// How many lines each band holds, in the order they come in the stream; a 0 ends a row.' if name == 'kLong' else '')
    o.append('inline constexpr uint8_t %s[8][%d] = {' % (name, width))
    for r in t:
        assert sum(r) == 576 or name != 'kLong', r
        o.append('    {' + ','.join(map(str, r + [0] * (width - len(r)))) + '},')
    o.append('};')
w = [int(x) for x in re.findall(r'-?\d+', open(sys.argv[2]).read().split('{')[1])]
for k in range(8): w[16 + 64 * k] = -w[512 - 16 - 64 * k]       # (the taps the fit can't see: by the window's own symmetry)
o.append('// The synthesis window D[512] (table 3-B.3), times 65536. Recovered by mp3gen/fit_window.cc.')
o.append('inline constexpr int32_t kWindow[512] = {')
for i in range(0, 512, 16): o.append('    ' + ','.join(map(str, w[i:i + 16])) + ',')
o.append('};'); o.append(''); o.append('}  // namespace fbx::media::mp3')
open(sys.argv[3], 'w').write('\n'.join(o) + '\n')
print('tables:', [(n, c) for n, m, c in index if c > 0], 'quad A:', ca[:4])
for name, t in (('long', longs), ('short', shorts), ('mixed', mixed)): print(name, [sum(r) for r in t])
