#!/bin/sh
# Makes the media layer's test files and what the tests expect of them. See README.md.
#   make_test_files.sh <sdk/xkit folder>
set -e
root=$(cd "$1" && pwd)
here=$(cd "$(dirname "$0")" && pwd)
out=$root/tests/data/media
tmp=$(mktemp -d)
mkdir -p "$out"
python3 - "$tmp" <<'PY'
import math, random, struct, sys, wave
tmp = sys.argv[1]
random.seed(4)
def sound(name, rate, ch, seconds):
    n = int(rate * seconds); frames = bytearray()
    for i in range(n):
        t = i / rate
        for c in range(ch):
            v = 0.3 * math.sin(2 * math.pi * (300 + 200 * c + 900 * t) * t) + 0.05 * (random.random() - 0.5)
            if abs(t - 0.2) < 0.002 or abs(t - 0.31 - 0.05 * c) < 0.001: v += 0.5 * (random.random() - 0.5) * 2     # (clicks: short blocks)
            frames += struct.pack('<h', int(max(-1, min(1, v)) * 32000))
    w = wave.open(f'{tmp}/{name}.wav', 'wb'); w.setnchannels(ch); w.setsampwidth(2); w.setframerate(rate); w.writeframes(bytes(frames)); w.close()
sound('s44', 44100, 2, 0.5); sound('s22', 22050, 2, 0.5); sound('m8', 8000, 1, 0.7); sound('s48', 48000, 2, 0.4); sound('m16', 16000, 1, 0.25)
PY
q="-v error -y"
cp "$tmp/m16.wav" "$out/tone.wav"
lame --quiet -m j -b 128 "$tmp/s44.wav" "$out/joint44.mp3"
lame --quiet -m s -b 48 "$tmp/s22.wav" "$out/stereo22.mp3"
lame --quiet -m m -b 16 "$tmp/m8.wav" "$out/mono8.mp3"
for f in joint44 stereo22 mono8; do ffmpeg $q -i "$out/$f.mp3" -c:a flac -sample_fmt s16 -compression_level 12 "$out/$f.expected.flac"; done
ffmpeg $q -t 0.12 -i "$tmp/s44.wav" -c:a flac "$out/tone16.flac"
ffmpeg $q -t 0.1 -i "$tmp/s48.wav" -af volume=0.9 -c:a flac -sample_fmt s32 -bits_per_raw_sample 24 "$out/tone24.flac"
ffmpeg $q -i "$tmp/m16.wav" -c:a flac -f ogg "$out/flac.ogg"
ffmpeg $q -i "$tmp/s48.wav" -c:a libopus -b:a 48k "$out/opus.ogg"
ffmpeg $q -i "$tmp/s44.wav" -c:a libvorbis -q:a 2 "$out/vorbis.ogg"
ffmpeg $q -i "$tmp/s48.wav" -c:a libopus -b:a 48k "$out/opus.webm"
ffmpeg $q -t 0.12 -i "$tmp/s44.wav" -c:a flac "$out/flac.mp4"
python3 "$here/make_flac.py" "$out"
python3 - "$out" "$root/tests/unit/media/files_expected.inc" "$root/tests/data" <<'PY'
import json, os, subprocess, sys
out, inc, older = sys.argv[1:4]
rows = []
files = [(out, f) for f in sorted(os.listdir(out)) if not f.endswith('.expected.flac')] + [(older, f) for f in ('tone.mp4', 'frags.mp4', 'audio_only.mp4', 'tracks.mkv') if os.path.exists(os.path.join(older, f))]
for folder, f in files:
    path = os.path.join(folder, f)
    j = json.loads(subprocess.run(['ffprobe', '-v', 'error', '-show_packets', '-show_streams', '-of', 'json', path], capture_output=True).stdout or b'{}')
    for s in j.get('streams', []):
        if s.get('codec_type') not in ('audio', 'video'): continue
        ps = [p for p in j.get('packets', []) if p['stream_index'] == s['index']]
        pcm = s['codec_name'].startswith('pcm')
        rows.append('    {"%s%s", %d, "%s", %d, %d, %d, %d, %d, %d},' % ('media/' if folder == out else '', f, s['index'], s['codec_name'], 0 if pcm else len(ps), sum(int(p['size']) for p in ps),
                    0 if pcm else sum(1 for p in ps if 'K' in p['flags']), int(s.get('sample_rate', 0)), int(s.get('channels', 0)), int(s.get('width', 0))))
open(inc, 'w').write('// Made by tools/media/make_test_files.sh from ffprobe\'s reading of the test files: not written by hand.\n// file, track, codec, packets (0: plain samples, cut as the reader likes), bytes in all, packets that need no other, rate, channels, width\n' + '\n'.join(rows) + '\n')
PY
rm -rf "$tmp"
ls -l "$out" | awk '{s += $5; print $5, $9} END {print s, "bytes in all"}'
