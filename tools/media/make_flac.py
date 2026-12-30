#!/usr/bin/env python3
# FLAC files written by hand, for what ffmpeg's encoder never writes: residuals held as they
# are ("escaped" partitions) beside Rice-coded ones, 12- and 20-bit samples, 8 channels,
# odd block lengths, and both lengths of Rice parameter. From RFC 9639.
import hashlib, random, struct, sys
class W:
    def __init__(s): s.b = bytearray(); s.acc = 0; s.n = 0
    def put(s, v, n):
        for i in range(n - 1, -1, -1):
            s.acc = s.acc << 1 | ((v >> i) & 1); s.n += 1
            if s.n == 8: s.b.append(s.acc); s.acc = 0; s.n = 0
    def signed(s, v, n): s.put(v & ((1 << n) - 1), n)
    def unary(s, q): s.put(0, q) if q else None; s.put(1, 1)
    def align(s):
        while s.n: s.put(0, 1)
def crc(data, poly, bits):
    c = 0; top = 1 << (bits - 1); mask = (1 << bits) - 1
    for x in data:
        c ^= x << (bits - 8)
        for _ in range(8): c = ((c << 1) ^ poly) & mask if c & top else (c << 1) & mask
    return c
def utf8(n):
    if n < 0x80: return bytes([n])
    out = []; lead = 0xC0; lim = 0x20
    while n >= lim: out.append(0x80 | (n & 0x3F)); n >>= 6; lead = (lead >> 1) | 0x80; lim >>= 1
    return bytes([lead | n] + out[::-1])
def make(path, bits, channels, block, frames, seed):
    rnd = random.Random(seed); rate = 44100; body = bytearray(); md = hashlib.md5()
    code = {8: 1, 12: 2, 16: 4, 20: 5, 24: 6, 32: 7}[bits]
    for f in range(frames):
        n = block if f + 1 < frames else block - 5            # (the last one shorter, and odd)
        chans = []
        for c in range(channels):
            amp = (1 << (bits - 1)) - 1; x = 0; s = []
            for i in range(n):
                step = amp // (4096 if bits == 32 else 16)
                x = max(-amp - 1, min(amp, x + rnd.randint(-step, step))); s.append(x)
            chans.append(s)
        w = W()
        w.put(0x3FFE, 14); w.put(0, 1); w.put(0, 1)
        w.put(7, 4); w.put(0, 4); w.put(channels - 1, 4); w.put(code, 3); w.put(0, 1)
        for x in utf8(f): w.put(x, 8)
        w.put(n - 1, 16)
        w.put(crc(w.b, 0x07, 8), 8)
        for c, s in enumerate(chans):
            order = (f + c) % (2 if bits == 32 else 5)     # (32-bit: what's left over must itself fit 32 bits)
            w.put(0, 1); w.put(8 + order, 6); w.put(0, 1)
            for i in range(order): w.signed(s[i], bits)
            co = [[], [1], [2, -1], [3, -3, 1], [4, -6, 4, -1]][order]
            res = [s[i] - sum(k * s[i - 1 - j] for j, k in enumerate(co)) for i in range(order, n)]
            method = (f + c) % 2; pbits = 4 + method; esc = 15 if method == 0 else 31
            w.put(method, 2); w.put(0, 4)                      # one partition (block lengths here aren't even)
            if (f + c) % 3 == 0:                               # as they are
                raw = max(v.bit_length() for v in res) + 1 if res else 1
                w.put(esc, pbits); w.put(raw, 5)
                for v in res: w.signed(v, raw)
            else:
                k = min(esc - 1, max(0, bits - 6))
                w.put(k, pbits)
                for v in res:
                    u = (v << 1) ^ (v >> 63) if v >= 0 else ((-v) << 1) - 1
                    w.unary(u >> k); w.put(u & ((1 << k) - 1), k) if k else None
        w.align()
        fr = bytes(w.b); body += fr + struct.pack('>H', crc(fr, 0x8005, 16))
        nb = (bits + 7) // 8
        for i in range(n):
            for c in range(channels): md.update((chans[c][i] & ((1 << (8 * nb)) - 1)).to_bytes(nb, 'little'))
    total = block * (frames - 1) + block - 5
    info = struct.pack('>HH', block, block) + b'\0' * 6 + ((rate << 44) | ((channels - 1) << 41) | ((bits - 1) << 36) | total).to_bytes(8, 'big') + md.digest()
    open(path, 'wb').write(b'fLaC' + bytes([0x80, 0, 0, 34]) + info + body)
out = sys.argv[1]
make(out + '/handmade12.flac', 12, 1, 1000, 4, 1); make(out + '/handmade20.flac', 20, 2, 777, 3, 2)
make(out + '/handmade8ch.flac', 16, 8, 500, 2, 3); make(out + '/handmade32.flac', 32, 2, 1024, 2, 5)
