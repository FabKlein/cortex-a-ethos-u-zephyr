#!/usr/bin/env python3
"""Prepare the redistributable NASA reference clip; generated media stays ignored."""
import argparse
import hashlib
import json
from pathlib import Path
import shlex
import subprocess
import urllib.request

SOURCE = "https://svs.gsfc.nasa.gov/vis/a010000/a014900/a014934/Kelsey_Young__SOTs_Artemis_II_1.webm"
PAGE = "https://svs.gsfc.nasa.gov/14934/"
LICENSE = "https://www.nasa.gov/nasa-brand-center/images-and-media/"
SOURCE_SHA256 = "8a4441b32b632485b95e8888b01748ac52fa20c26e4cea26abdb8537e5a689c3"


def sha256(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=Path(__file__).resolve().parents[1] / ".cache/usb-video")
    args = parser.parse_args()
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    source = out / "nasa-kelsey-young.webm"
    if not source.exists():
        temporary = source.with_suffix(".download")
        urllib.request.urlretrieve(SOURCE, temporary)
        temporary.replace(source)
    if sha256(source) != SOURCE_SHA256:
        raise RuntimeError("Reference source changed: SHA256 does not match the recorded NASA download")
    # No stretching: 16:9 video becomes 640x360 with black top/bottom padding.
    common = ["ffmpeg", "-nostdin", "-y", "-ss", "20", "-i", str(source), "-t", "10", "-an",
              "-vf", "fps=5,scale=640:480:force_original_aspect_ratio=decrease,pad=640:480:(ow-iw)/2:(oh-ih)/2,setsar=1",
              "-frames:v", "50"]
    raw = out / "faces-10s.rgb565"
    movie = out / "faces-10s.mp4"
    commands = [common + ["-pix_fmt", "rgb565le", "-f", "rawvideo", str(raw)],
                common + ["-c:v", "libx264", "-pix_fmt", "yuv420p", "-movflags", "+faststart", str(movie)]]
    for command in commands:
        subprocess.run(command, check=True)
    if raw.stat().st_size != 50 * 640 * 480 * 2:
        raise RuntimeError("Expected exactly 50 complete RGB565 frames")
    probe = json.loads(subprocess.check_output([
        "ffprobe", "-v", "error", "-show_entries", "format=duration:stream=width,height,nb_frames,r_frame_rate",
        "-of", "json", str(movie)]))
    manifest = dict(source_url=SOURCE, source_page=PAGE, license_url=LICENSE,
                    credit="NASA's Goddard Space Flight Center; interview with Dr. Kelsey Young",
                    usage="NASA public-domain informational footage; see source credits and NASA media guidelines",
                    start_seconds=20, duration_seconds=10, fps=5, frames=50,
                    width=640, height=480, pixel_format="rgb565le", frame_bytes=614400,
                    commands=[shlex.join(command) for command in commands], probe=probe,
                    sha256={path.name: sha256(path) for path in (source, raw, movie)})
    (out / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    print(json.dumps(manifest, indent=2))


if __name__ == "__main__":
    main()
