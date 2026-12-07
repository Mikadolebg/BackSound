"""Test audio for BackSound, made from synthetic signals with ffmpeg (LAME).

    python tools/make_test_audio.py vectors        tests/data/*.mp3 and manifest.txt
    python tools/make_test_audio.py formats        the files of the other formats
    python tools/make_test_audio.py demo OUT.mp3   a 30-minute track for the console

The vectors cover what the parser must handle: CBR with an Info frame, VBR
with a Xing table, MPEG-2 mono, 48 kHz, ID3v2.3 (Latin-1 and UTF-16),
ID3v2.4 (UTF-8), ID3v1, and garbage before the first frame. manifest.txt
records what ffprobe measures, for tests/test_mp3.c to compare with.

The demo track is an ambient loop with a bell at every minute (two every
five minutes), to follow the position by ear during a game.
"""
import argparse
import json
import os
import random
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
DATA = os.path.join(os.path.dirname(HERE), "tests", "data")


def find_tool(name, given):
    if given:
        return given
    found = shutil.which(name)
    if found:
        return found
    default = os.path.join(r"C:\Program Files\ffmpeg", name + ".exe")
    if os.path.exists(default):
        return default
    sys.exit(f"{name} not found: pass --{name}")


def run(cmd):
    subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def sine(ffmpeg, out, freq, rate, seconds, channels, codec_args, meta, id3v2=3, id3v1=False):
    cmd = [ffmpeg, "-y", "-f", "lavfi", "-i", f"sine=frequency={freq}:sample_rate={rate}:duration={seconds}",
           "-ac", str(channels), "-c:a", "libmp3lame", *codec_args]
    if meta:
        cmd += ["-id3v2_version", str(id3v2)]
        for k, v in meta.items():
            cmd += ["-metadata", f"{k}={v}"]
    else:
        cmd += ["-write_id3v2", "0"]
    if id3v1:
        cmd += ["-write_id3v1", "1"]
    run(cmd + ["-f", "mp3", out])


def probe(ffprobe, path):
    out = subprocess.run([ffprobe, "-v", "error", "-show_entries", "stream=sample_rate,channels:format=duration",
                          "-of", "json", path], check=True, capture_output=True, text=True).stdout
    j = json.loads(out)
    s = j["streams"][0]
    return int(s["sample_rate"]), int(s["channels"]), round(float(j["format"]["duration"]) * 1000)


def vectors(ffmpeg, ffprobe):
    os.makedirs(DATA, exist_ok=True)
    specs = [
        ("cbr44.mp3", 1000, 44100, 3, 2, ["-b:a", "128k"],
         {"title": "Tonalit\u00e9 1 kHz", "artist": "BackSound", "album": "Tests"}, 3, True),
        ("vbr44.mp3", 440, 44100, 4, 2, ["-q:a", "4"],
         {"title": "\u65e5\u672c\u306e\u6b4c", "artist": "\u00c9t\u00e9"}, 4, False),
        ("mono22.mp3", 500, 22050, 2, 1, ["-b:a", "64k"], {}, 3, False),
        ("s48.mp3", 2000, 48000, 2, 2, ["-b:a", "192k"],
         {"title": "\u0395\u03bb\u03bb\u03b7\u03bd\u03b9\u03ba\u03ac", "artist": "\u00dcn\u00efc\u00f6d\u00e9"}, 3, False),
    ]
    lines = []
    for name, freq, rate, secs, ch, codec, meta, v2, v1 in specs:
        path = os.path.join(DATA, name)
        sine(ffmpeg, path, freq, rate, secs, ch, codec, meta, v2, v1)
        r, c, d = probe(ffprobe, path)
        lines.append(f"{name}\t{r}\t{c}\t{d}\t{meta.get('title', '')}\t{meta.get('artist', '')}")
    # Garbage, then the frames of cbr44.mp3 without its tags.
    plain = os.path.join(DATA, "plain.tmp")
    sine(ffmpeg, plain, 1000, 44100, 3, 2, ["-b:a", "128k"], {}, 3, False)
    rng = random.Random(4)
    junk = bytes(rng.randrange(256) for _ in range(3000)).replace(b"\xff", b"\x00")
    with open(plain, "rb") as f:
        audio = f.read()
    os.remove(plain)
    if audio[:3] == b"ID3":
        # ffmpeg writes its encoder tag even when asked for no ID3v2.
        size = 10 + ((audio[6] & 0x7F) << 21 | (audio[7] & 0x7F) << 14 | (audio[8] & 0x7F) << 7 | (audio[9] & 0x7F))
        audio = audio[size:]
    path = os.path.join(DATA, "junk.mp3")
    with open(path, "wb") as f:
        f.write(junk + audio)
    r, c, d = probe(ffprobe, path)
    lines.append(f"junk.mp3\t{r}\t{c}\t{d}\t\t")
    with open(os.path.join(DATA, "manifest.txt"), "w", encoding="utf-8", newline="\n") as f:
        f.write("# file\trate\tchannels\tffprobe duration (ms)\ttitle\tartist\n")
        f.write("\n".join(lines) + "\n")
    print("\n".join(lines))


# The other formats: one file of each kind of stream BackSound reads, made
# from two tones (left and right), with titles where the format has them.
FORMATS = [
    ("s16.wav", 44100, 2, 1.5, ["-c:a", "pcm_s16le"], {"title": "Pluie \u00e0 Paris", "artist": "BackSound",
                                                        "album": "Tests"}),
    ("s24.wav", 48000, 1, 1.0, ["-c:a", "pcm_s24le"], {}),
    ("f32.wav", 96000, 2, 0.5, ["-c:a", "pcm_f32le"], {}),
    ("u8.wav", 8000, 1, 1.0, ["-c:a", "pcm_u8"], {}),
    ("s16.flac", 44100, 2, 1.5, ["-c:a", "flac", "-sample_fmt", "s16"], {"title": "Forest", "artist": "BackSound",
                                                                        "album": "Tests"}),
    ("s24.flac", 96000, 2, 0.5, ["-c:a", "flac", "-sample_fmt", "s32", "-bits_per_raw_sample", "24"], {}),
    ("sine.ogg", 44100, 2, 1.5, ["-c:a", "libvorbis", "-q:a", "4", "-page_duration", "100000"], {"title": "Rain", "artist": "BackSound"}),
    ("sine.opus", 48000, 2, 1.5, ["-c:a", "libopus", "-b:a", "96k", "-page_duration", "100000"], {"title": "Wind", "artist": "BackSound"}),
    ("sine.aac", 44100, 2, 1.5, ["-c:a", "aac", "-b:a", "128k", "-f", "adts", "-write_id3v2", "1"],
     {"title": "Sea", "artist": "BackSound"}),
    ("sine.m4a", 48000, 2, 1.5, ["-c:a", "aac", "-b:a", "128k"], {"title": "Snow", "artist": "BackSound",
                                                                  "album": "Tests"}),
    ("sine.mp2", 44100, 2, 1.5, ["-c:a", "mp2", "-b:a", "192k"], {}),
]


def tones(ffmpeg, out, rate, channels, seconds, codec_args, meta):
    cmd = [ffmpeg, "-y", "-f", "lavfi", "-i", f"sine=frequency=440:sample_rate={rate}:duration={seconds}",
           "-f", "lavfi", "-i", f"sine=frequency=660:sample_rate={rate}:duration={seconds}"]
    if channels == 2:
        cmd += ["-filter_complex", "[0:a][1:a]join=inputs=2:channel_layout=stereo"]
    else:
        cmd += ["-map", "0:a"]
    cmd += ["-fflags", "+bitexact", "-flags:a", "+bitexact", *codec_args]
    for k, v in meta.items():
        cmd += ["-metadata", f"{k}={v}"]
    run(cmd + [out])


def formats(ffmpeg, ffprobe):
    os.makedirs(DATA, exist_ok=True)
    lines = []
    for name, rate, ch, secs, codec, meta in FORMATS:
        path = os.path.join(DATA, name)
        tones(ffmpeg, path, rate, ch, secs, codec, meta)
        r, c, d = probe(ffprobe, path)
        lines.append(f"{name}\t{r}\t{c}\t{d}\t{meta.get('title', '')}\t{meta.get('artist', '')}")
    print("\n".join(lines))


def demo(ffmpeg, out, minutes):
    import numpy as np

    sr = 44100
    block = 10 * sr
    midi = lambda n: 440.0 * 2 ** ((n - 69) / 12)
    chords = [(57, 60, 64), (53, 57, 60), (48, 52, 55), (55, 59, 62)]  # Am F C G
    proc = subprocess.Popen([ffmpeg, "-y", "-f", "s16le", "-ar", str(sr), "-ac", "2", "-i", "-",
                             "-c:a", "libmp3lame", "-q:a", "4", "-id3v2_version", "3",
                             "-metadata", "title=BackSound \u2014 test 30 min",
                             "-metadata", "artist=BackSound", "-metadata", "album=Tests", out],
                            stdin=subprocess.PIPE, stderr=subprocess.DEVNULL)
    total = minutes * 60 * sr
    for start in range(0, total, block):
        n = min(block, total - start)
        t = (start + np.arange(n)) / sr
        chord = (t // 4.0).astype(int) % 4
        swell = np.sqrt(np.sin(np.pi * (t % 4.0) / 4.0))
        pad = np.zeros(n)
        for k in range(3):
            f = np.array([midi(c[k]) for c in chords])[chord]
            pad += np.sin(2 * np.pi * f * t) + 0.5 * np.sin(2 * np.pi * (f * 1.003) * t)
        pad *= 0.045 * swell
        step = (t // 0.25).astype(int)
        tau = t - step * 0.25
        tone = np.array([0, 1, 2, 1])[step % 4]
        f = np.array([[midi(c[i] + 12) for i in range(3)] for c in chords])[chord, tone]
        arp = np.sin(2 * np.pi * f * tau) * (1 - np.exp(-200 * tau)) * np.exp(-7 * tau) * 0.11
        left = pad + arp * np.where(step % 2 == 0, 1.0, 0.45)
        right = pad + arp * np.where(step % 2 == 0, 0.45, 1.0)
        bell = np.zeros(n)
        for offset in (0.0, 0.6):
            m = t % 60.0 - offset
            on = (m >= 0) & ((offset == 0.0) | ((t // 60.0) % 5 == 0))
            m = np.where(on, m, 0.0)
            bell += np.where(on, (np.sin(2 * np.pi * 880 * m) + 0.4 * np.sin(2 * np.pi * 2430 * m))
                             * np.exp(-1.6 * m) * (1 - np.exp(-400 * m)) * 0.2, 0.0)
        left += bell
        right += bell
        pcm = np.stack([left, right], axis=1)
        pcm = np.tanh(pcm * 1.2) / np.tanh(1.2) * 0.8
        proc.stdin.write((pcm * 32767).astype("<i2").tobytes())
    proc.stdin.close()
    if proc.wait() != 0:
        sys.exit("ffmpeg failed")
    print(f"{out}: {os.path.getsize(out)} bytes")


def main():
    sys.stdout.reconfigure(encoding="utf-8")
    ap = argparse.ArgumentParser()
    ap.add_argument("what", choices=["vectors", "formats", "demo"])
    ap.add_argument("out", nargs="?")
    ap.add_argument("--minutes", type=int, default=30)
    ap.add_argument("--ffmpeg")
    ap.add_argument("--ffprobe")
    args = ap.parse_args()
    ffmpeg = find_tool("ffmpeg", args.ffmpeg)
    if args.what == "vectors":
        vectors(ffmpeg, find_tool("ffprobe", args.ffprobe))
    elif args.what == "formats":
        formats(ffmpeg, find_tool("ffprobe", args.ffprobe))
    else:
        if not args.out:
            sys.exit("demo needs an output file")
        demo(ffmpeg, args.out, args.minutes)


if __name__ == "__main__":
    main()
