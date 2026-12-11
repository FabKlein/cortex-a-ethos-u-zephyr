#!/usr/bin/env python3
"""Prepare a reviewable E8 MRAM package offline, using explicit vendor inputs."""
import argparse
import datetime
import hashlib
import json
from pathlib import Path
import re
import shutil
import struct
import subprocess

from elftools.elf.elffile import ELFFile


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, required=True)
    parser.add_argument("--toolkit", type=Path, required=True)
    parser.add_argument("--target", choices=("apss", "rtss-hp"), default="apss")
    parser.add_argument("--bl32", type=Path)
    parser.add_argument("--boot-config", type=Path, required=True)
    args = parser.parse_args()
    build, toolkit, config_path = (path.resolve() for path in
                                   (args.build, args.toolkit, args.boot_config))
    apss = args.target == "apss"
    if apss and not args.bl32:
        parser.error("--bl32 is required for APSS")
    bl32 = args.bl32.resolve() if apss else None
    elf_path, bin_path = build / "zephyr/zephyr.elf", build / "zephyr/zephyr.bin"
    build_config_path = build / "zephyr/.config"
    if not build_config_path.is_file():
        build_config_path = build / "zephyr/zephyr.config"
    paths = [elf_path, bin_path, build_config_path, toolkit / "app-gen-toc", config_path]
    if bl32:
        paths.append(bl32)
    for path in paths:
        if not path.is_file():
            parser.error(f"Missing input: {path}")
    if not (toolkit / "build/images").is_dir():
        parser.error("Toolkit build/images must contain the board's boot inputs")
    build_config = set(build_config_path.read_text().splitlines())
    soc = "AE822FA0E5597LS0"
    if not apss and "CONFIG_SOC_AE822FA0E5597BS0_RTSS_HP=y" in build_config:
        soc = "AE822FA0E5597BS0"
    cpu_config = "CONFIG_CPU_CORTEX_A32=y" if apss else f"CONFIG_SOC_{soc}_RTSS_HP=y"
    app_address = 0x80100000
    if cpu_config not in build_config or f"CONFIG_FLASH_BASE_ADDRESS={app_address:#x}" not in build_config:
        parser.error(f"Expected the {args.target} build linked for {app_address:#x}")
    data = bin_path.read_bytes()
    if not apss:
        sp, reset = struct.unpack_from("<II", data) if len(data) >= 8 else (0, 0)
        if not (0x02000000 < sp <= 0x02400000 and sp % 8 == 0 and reset & 1
                and app_address <= (reset & ~1) < app_address + len(data)):
            parser.error("RTSS-HP image must start with an SRAM0 stack and a Thumb reset vector in MRAM")

    config = json.loads(config_path.read_text())
    if apss:
        if not {"BOOTLOAD", "A32_APP"}.issubset(config):
            parser.error("Boot configuration must define BOOTLOAD and A32_APP")
        if int(config["BOOTLOAD"].get("mramAddress", "0"), 0) != 0x80002000:
            parser.error("This APSS baseline requires BL32 at 0x80002000")
        config["BOOTLOAD"]["binary"] = "bl32.bin"
        app = config["A32_APP"]
        app.pop("flags", None)
    else:
        if not {"DEVICE", "HP_APP"}.issubset(config):
            parser.error("RTSS-HP needs the board's DEVICE configuration and an HP_APP signing policy")
        # One demo owns the shared peripherals. Preserve the board's DEVICE
        # configuration and HP signing policy, and omit all other CPUs.
        config = {key: config[key] for key in ("DEVICE", "HP_APP")}
        app = config["HP_APP"]
        app.update(disabled=False, cpu_id="M55_HP", flags=["boot"])
    app.update(binary="zephyr.bin", mramAddress=f"{app_address:#x}")
    app.pop("loadAddress", None)

    out = build / "jlink-package"
    out.mkdir(exist_ok=True)
    stamp = datetime.datetime.now().strftime("%Y%m%d-%H%M%S-%f")
    shutil.copytree(toolkit / "build", out / ("previous-toolkit-build-" + stamp))
    images = toolkit / "build/images"
    if bl32 and bl32 != images / "bl32.bin":
        shutil.copy2(bl32, images / "bl32.bin")
    (images / "zephyr.bin").write_bytes(data + b"\0" * (-len(data) % 16))
    generated_config = toolkit / f"build/config/template-{args.target}.json"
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
    if bl32 and 0x80002000 + bl32.stat().st_size > app_address:
        raise RuntimeError("BL32 overlaps the Zephyr image")
    if app_address + (images / "zephyr.bin").stat().st_size > toc_address:
        raise RuntimeError("Zephyr image overlaps the generated ATOC")
    programming_device = f"{soc}_M55_HP"
    manifest = {
        "programming_device": programming_device,
        "debug_device": f"{soc}_A32_0" if apss else programming_device,
        "elf_sha256": sha256(elf_path),
        "boot_config_sha256": sha256(config_path),
        "images": [],
    }
    with elf_path.open("rb") as stream:
        manifest["elf_entry"] = hex(ELFFile(stream).header["e_entry"])
    commands = ["connect", "h"]
    image_locations = [("zephyr.bin", app_address), ("AppTocPackage.bin", toc_address)]
    if bl32:
        image_locations.insert(0, ("bl32.bin", 0x80002000))
    for name, address in image_locations:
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
