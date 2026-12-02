#!/usr/bin/env python3
"""Apply the recorded integration patches in a NEW, clean west workspace."""
import argparse
from pathlib import Path
import subprocess

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("workspace", type=Path)
args = parser.parse_args()
template = Path(__file__).resolve().parents[1]
workspace = args.workspace.resolve()
projects = [
    (workspace / "zephyr", "41d10b59730406bbab4ca9f1fbbe9e96aafb4966", "zephyr-4.5-apss.patch"),
    (workspace / "modules/lib/executorch", "660e854b37c83fe2841d74425358d8dc95d670d9", "executorch-zephyr.patch"),
]

def git(repo, *arguments):
    return subprocess.check_output(["git", "-C", str(repo), *arguments], text=True).strip()

# Preflight both repositories before changing either one. Use a fresh workspace;
# do not apply patches over an existing working baseline.
for repo, base, _ in projects:
    if git(repo, "rev-parse", "HEAD") != base or git(repo, "status", "--porcelain"):
        parser.error(f"{repo} must be clean and at its west.yml base revision")
for repo, _, name in projects:
    subprocess.run(["git", "-C", str(repo), "apply", "--check",
                    str(template / "patches" / name)], check=True)
for repo, _, name in projects:
    subprocess.run(["git", "-C", str(repo), "apply",
                    str(template / "patches" / name)], check=True)
    print(f"Applied {name} to {repo.name}")
