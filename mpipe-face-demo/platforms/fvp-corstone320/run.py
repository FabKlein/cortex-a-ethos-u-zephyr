#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Boot the Cortex-M85 ELF with the modeled LAN91C111 and fast U85."""
import argparse
import os
from pathlib import Path
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("--port", type=int, default=5538)
    args = parser.parse_args()
    executable = Path(os.environ["ARMFVP_BIN_PATH"]).resolve() / "FVP_Corstone_SSE-320"
    build = args.build.resolve()
    parameters = {
        "mps4_board.subsystem.iotss3_systemcontrol.INITSVTOR_RST": 0,
        "mps4_board.subsystem.cpu0.MPU_S": 16,
        "mps4_board.subsystem.ethosu.num_macs": 256,
        "mps4_board.subsystem.ethosu.extra_args": "--fast",
        "mps4_board.visualisation.disable-visualisation": 1,
        "mps4_board.visualisation.rate_limit-enable": 1,
        "vis_hdlcd.disable_visualisation": 1,
        "mps4_board.uart0.out_file": "-",
        "mps4_board.uart0.unbuffered_output": 1,
        "mps4_board.telnetterminal0.start_telnet": 0,
        "mps4_board.telnetterminal1.start_telnet": 0,
        "mps4_board.telnetterminal2.start_telnet": 0,
        "mps4_board.smsc_91c111.enabled": 1,
        "mps4_board.smsc_91c111.not_lan911x": 1,
        "mps4_board.hostbridge.userNetworking": 1,
        "mps4_board.hostbridge.userNetPorts": f"127.0.0.1:{args.port}=5522",
    }
    command = [str(executable), "-a", str(build / "zephyr/zephyr.elf")]
    for name, value in parameters.items():
        command.extend(("-C", f"{name}={value}"))
    os.chdir(tempfile.mkdtemp(prefix="fvp-run.", dir=build))
    os.execv(command[0], command)


if __name__ == "__main__":
    main()
