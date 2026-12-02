#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Record or verify the ExecuTorch checkout used to export a face model."""

import argparse
import hashlib
import json
from pathlib import Path
import subprocess


def source_identity(source):
    git = ["git", "-C", str(source)]
    revision = subprocess.check_output([*git, "rev-parse", "HEAD"]).decode("ascii").strip()
    # Include the tracked working tree, including staged changes. git apply
    # leaves the pinned revision intact, so HEAD alone cannot identify the port.
    diff = subprocess.check_output([
        *git, "-c", "core.quotePath=true", "diff", "--binary", "--full-index",
        "--no-color", "--no-ext-diff", "--no-textconv", "--no-renames",
        "--diff-algorithm=myers", "--no-indent-heuristic", "--src-prefix=a/",
        "--dst-prefix=b/", "--ignore-submodules=none", "--submodule=short", "HEAD", "--",
    ])
    return {
        "executorch_source_revision": revision,
        "executorch_worktree_sha256": hashlib.sha256(diff).hexdigest(),
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("metadata", type=Path)
    args = parser.parse_args()
    try:
        expected = json.loads(args.metadata.read_text())
        actual = source_identity(args.source)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"Could not verify ExecuTorch source: {error}\n")
    if any(expected.get(key) != value for key, value in actual.items()):
        parser.exit(1, "Face export does not match the ExecuTorch revision or tracked working tree. "
                       "Run scripts/export_face.sh with the firmware's ExecuTorch checkout.\n")


if __name__ == "__main__":
    main()
