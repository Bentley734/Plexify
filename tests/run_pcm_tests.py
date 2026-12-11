"""Generate synthetic MP3 tones and exercise the real native streaming decoder.

Usage: python tests/run_pcm_tests.py --cc clang --ffmpeg ffmpeg
Requires a host C compiler and FFmpeg with libmp3lame. No PS5 or Plex required.
"""
import argparse
from pathlib import Path
import subprocess

p = argparse.ArgumentParser()
p.add_argument("--cc", default="clang")
p.add_argument("--ffmpeg", default="ffmpeg")
args = p.parse_args()
root = Path(__file__).resolve().parents[1]
out = root / "tests" / "build"
out.mkdir(parents=True, exist_ok=True)
fixtures = []
for rate, channels in ((44100, 2), (48000, 1)):
    dest = out / f"tone-{rate}-{channels}.mp3"
    subprocess.run([args.ffmpeg, "-hide_banner", "-loglevel", "error", "-y",
                    "-f", "lavfi", "-i", f"sine=frequency=997:sample_rate={rate}:duration=3",
                    "-ac", str(channels), "-c:a", "libmp3lame", "-b:a", "320k",
                    "-write_xing", "0", str(dest)], check=True)
    fixtures.append(str(dest))
exe = out / "pcm_stream_test.exe"
subprocess.run([args.cc, "-std=c11", "-O1", "-Wall", "-Wextra",
                str(root / "tests/pcm_stream_test.c"), str(root / "src/plex/plex_pcm.c"),
                "-lm", "-o", str(exe)], check=True)
subprocess.run([str(exe), *fixtures], check=True)
