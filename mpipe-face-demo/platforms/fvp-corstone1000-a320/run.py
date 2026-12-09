#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Run the generated Ethernet FVP command in a fresh simulator directory."""

import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile


def trace_flags(plugin, output, run_dir, elf, build):
    symbols = run_dir / "a320.nm"
    images = sorted((build / "tfa").glob("**/bl[23]*/bl*.elf"))
    with symbols.open("wb") as stream:
        for image in (*images, elf):
            subprocess.run(["nm", "-S", image], stdout=stream, check=True)

    return [
        "--plugin", str(plugin),
        "-C", f"TRACE.InstProfiler.symbol-file={symbols}",
        "-C", f"TRACE.InstProfiler.output-file={output}",
        "-C", "TRACE.InstProfiler.demangle=1",
    ]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path, help="Ethernet sysbuild directory")
    parser.add_argument("--port", type=int, default=5538, help="Host TCP port")
    parser.add_argument("--trace-plugin", type=Path, help="Path to InstProfiler.so")
    parser.add_argument("--trace-output", type=Path, help="New Perfetto JSON trace file")
    args = parser.parse_args()
    if (args.trace_plugin is None) != (args.trace_output is None):
        parser.error("--trace-plugin and --trace-output must be used together")
    if args.trace_plugin is not None:
        if not args.trace_plugin.is_file():
            parser.error(f"plugin not found: {args.trace_plugin}")
        if args.trace_output.exists():
            parser.error(f"trace output already exists: {args.trace_output}")
    if args.port is not None and not 1024 <= args.port <= 65535:
        parser.error("port must be between 1024 and 65535")
    build = args.build.resolve()

    commands = []
    for ninja in build.glob("*/build.ninja"):
        for line in ninja.read_text().splitlines():
            if "COMMAND = cd " in line and "/bin/FVP_Corstone-1000-A320 " in line:
                command = shlex.split(line.split(" && ", 1)[1])
                commands.append((command, ninja.parent / "zephyr/zephyr.elf"))
    if len(commands) != 1:
        parser.error("expected one generated Corstone-1000 A320 Ethernet run command")

    (command, elf), = commands
    # The generic Zephyr runner uses bp.*, while this model uses board.*.
    for index in reversed(range(1, len(command))):
        if command[index - 1] == "-C" and command[index].startswith(
            ("bp.smsc_91c111.", "bp.hostbridge.", "board.smsc_91c111.enabled=")
        ):
            del command[index - 1:index + 1]
    command.extend([
        "-C", "board.smsc_91c111.enabled=1",
        "-C", "board.smsc_91c111.not_lan911x=1",
        "-C", "board.hostbridge.userNetworking=1",
        "-C", f"board.hostbridge.userNetPorts=127.0.0.1:{args.port}=5522",
        "-C", "host.ethosu.extra_args=--fast",
        "-C", "vis_dashboard.rate_limit-enable=1",
    ])

    run_dir = tempfile.mkdtemp(prefix="fvp-run.", dir=build)
    if args.trace_plugin is not None:
        command.extend(trace_flags(args.trace_plugin.resolve(), args.trace_output.resolve(),
                                   Path(run_dir), elf, build))
    print(f"FVP run directory {run_dir}", flush=True)
    os.chdir(run_dir)
    os.execv(command[0], command)


if __name__ == "__main__":
    main()
