#!/usr/bin/env python3
"""Prepare a reviewable E8 APSS MRAM package offline, using explicit vendor inputs."""
import argparse
import datetime
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess

from elftools.elf.elffile import ELFFile


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, required=True)
    parser.add_argument("--toolkit", type=Path, required=True)
    parser.add_argument("--bl32", type=Path, required=True)
    parser.add_argument("--boot-config", type=Path, required=True)
    args = parser.parse_args()
    build, toolkit, bl32, config_path = (
        path.resolve() for path in
        (args.build, args.toolkit, args.bl32, args.boot_config)
    )
    for path in (build / "zephyr/zephyr.elf", build / "zephyr/zephyr.bin",
                 toolkit / "app-gen-toc", bl32, config_path):
        if not path.is_file():
            parser.error(f"Missing input: {path}")
    if not (toolkit / "build/images").is_dir():
        parser.error("Toolkit build/images must contain the board's boot inputs")
    config = json.loads(config_path.read_text())
    if not {"BOOTLOAD", "A32_APP"}.issubset(config):
        parser.error("Boot configuration must define BOOTLOAD and A32_APP")
    if int(config["BOOTLOAD"].get("mramAddress", "0"), 0) != 0x80002000:
        parser.error("This APSS baseline requires BL32 at 0x80002000")
    config["BOOTLOAD"]["binary"] = "bl32.bin"
    config["A32_APP"]["binary"] = "zephyr.bin"
    config["A32_APP"]["mramAddress"] = "0x80100000"
    config["A32_APP"].pop("flags", None)
    config["A32_APP"].pop("loadAddress", None)

    out = build / "jlink-package"
    out.mkdir(exist_ok=True)
    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S-%f")
    shutil.copytree(toolkit / "build", out / ("previous-toolkit-build-" + stamp))
    images = toolkit / "build/images"
    # Preserve other CPUs, device configuration and signing policy from the
    # supplied board configuration. Never generate a new SE configuration.
    if bl32 != images / "bl32.bin":
        shutil.copy2(bl32, images / "bl32.bin")
    data = (build / "zephyr/zephyr.bin").read_bytes()
    (images / "zephyr.bin").write_bytes(data + b"\0" * (-len(data) % 16))
    generated_config = toolkit / "build/config/template-apss.json"
    generated_config.parent.mkdir(exist_ok=True)
    generated_config.write_text(json.dumps(config, indent=2) + "\n")
    with (out / "generate.log").open("w") as log:
        subprocess.run([str(toolkit / "app-gen-toc"), "-f", str(generated_config)],
                       cwd=toolkit, stdout=log, stderr=subprocess.STDOUT, check=True)
    package_map = (toolkit / "build/app-package-map.txt").read_text()
    match = re.search(r"APP Package Start Address:\s*(0x[0-9a-fA-F]+)", package_map)
    if not match:
        raise RuntimeError("Generated package map has no APP Package Start Address")
    toc_address = int(match[1], 16)
    if 0x80002000 + bl32.stat().st_size > 0x80100000:
        raise RuntimeError("BL32 overlaps the Zephyr image")
    if 0x80100000 + (images / "zephyr.bin").stat().st_size > toc_address:
        raise RuntimeError("Zephyr image overlaps the generated ATOC")
    manifest = {
        "programming_device": "AE822FA0E5597LS0_M55_HP",
        "debug_device": "AE822FA0E5597LS0_A32_0",
        "elf_sha256": sha256(build / "zephyr/zephyr.elf"),
        "boot_config_sha256": sha256(config_path),
        "images": [],
    }
    with (build / "zephyr/zephyr.elf").open("rb") as stream:
        manifest["elf_entry"] = hex(ELFFile(stream).header["e_entry"])
    commands = ["connect", "h"]
    for name, address in (("bl32.bin", 0x80002000), ("zephyr.bin", 0x80100000),
                          ("AppTocPackage.bin", toc_address)):
        source = toolkit / "build/AppTocPackage.bin" if name == "AppTocPackage.bin" else images / name
        dest = out / name
        shutil.copy2(source, dest)
        manifest["images"].append({"file": name, "address": hex(address),
                                   "size": dest.stat().st_size, "sha256": sha256(dest)})
        commands += [f'loadbin "{dest}", 0x{address:08X}',
                     f'verifybin "{dest}", 0x{address:08X}']
    commands += ["g", "IsHalted", "q"]
    (out / "flash.jlink").write_text("\n".join(commands) + "\n")
    shutil.copy2(generated_config, out / "boot-config.json")
    (out / "app-package-map.txt").write_text(package_map)
    (out / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    print(json.dumps(manifest, indent=2))
    print("Prepared only; review before deployment:", out / "flash.jlink")


if __name__ == "__main__":
    main()
