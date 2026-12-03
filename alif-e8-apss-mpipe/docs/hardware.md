# Package, flash and debug

Choose the build and its ELF from the
[README mode table](../README.md#select-the-operating-mode). Run the commands
below from the application directory with the Zephyr environment active.

## Vendor inputs

APSS boots through the Alif SE/TF-A BL32 handoff. `zephyr.bin` alone is not a
boot package. Install the Alif Security Toolkit separately and provide the
board-compatible BL32 and boot JSON. The validated run used toolkit 1.112.00.

These vendor inputs are not redistributed: BL32, device configuration, any
other enabled CPU images (for example M55 parking stubs), signing material and
the toolkit executables. Supply them through the toolkit's normal setup, with
all boot JSON binary references available under its `build/images/`. The boot
JSON must contain `BOOTLOAD` at `0x80002000` and `A32_APP`; preserve the existing
board/SE configuration. This repository does not create a new device config,
update SE firmware, or change SW4.

```sh
export ALIF_SECURITY_TOOLKIT=/absolute/path/to/alif-security-toolkit
export ALIF_BL32=/absolute/path/to/board-compatible/bl32.bin
export ALIF_BOOT_CONFIG=/absolute/path/to/board-compatible/boot.json
# Choose build, build-usb, build-sds, build-dynamic, or your exact override.
export BUILD_DIR="$PWD/build"
sh scripts/prepare_boot.sh
```

The included Python helper backs up the toolkit's existing `build/` into the
output package, copies BL32/Zephyr into its image staging directory, normalizes
only the application binary/address fields, and runs `app-gen-toc` offline.
It leaves the generated toolkit build in place. It preserves other CPU/device
entries and signing policy from the supplied JSON. Zephyr is padded to 16 bytes.
No probe connection occurs. You can run `python scripts/prepare_boot.py --help`
for the explicit equivalent arguments.

Review `$BUILD_DIR/jlink-package/manifest.json`, `boot-config.json` and `flash.jlink`.
The package should place BL32 at `0x80002000`, Zephyr at `0x80100000`, and ATOC at the address computed by
the toolkit. Check the ELF and image SHA-256 values against the manifest and
confirm `flash.jlink` has one `verifybin` per image. The script uses absolute
paths. If you move a package, update the paths or restore it to its original
location before using it. Preserve the working package, ELF, model export and
Vela INI before replacing a deployed image. Programming targets MRAM.

## Deploy only when requested

Set `JLINK_EXE` to the installed SEGGER Commander executable (V9.80 was tested),
and `JLINK_SERIAL` to the connected probe's serial number. Release other debugger
sessions before programming. For example, on macOS the Commander executable
is `JLinkExe` under the installed SEGGER application directory.

```sh
export JLINK_EXE=/absolute/path/to/JLinkExe
export JLINK_SERIAL=your-probe-serial
```

With deployment authorized, run the programming command first:

```sh
"$JLINK_EXE" -device AE822FA0E5597LS0_M55_HP -if SWD -speed 1000 \
  -SelectEmuBySN "$JLINK_SERIAL" -ExitOnError 1 \
  -CommandFile "$BUILD_DIR/jlink-package/flash.jlink"
```

Check the explicit `Verify successful.` readbacks against the package
manifest. APSS packages have three images and RTSS-HP packages have two.
After all readbacks pass, boot Zephyr using the physical reset pin:

```sh
"$JLINK_EXE" -device AE822FA0E5597LS0_A32_0 -if SWD -speed 1000 \
  -SelectEmuBySN "$JLINK_SERIAL" -ExitOnError 1 \
  -CommandFile debug/reset-pin.jlink
```

The script pulses the physical reset pin for 100 ms. When switching from
RTSS-HP to APSS, select `AE822FA0E5597LS0_M55_HP` for this command so J-Link
can attach to the running core before the reset. Capture UART2 at 115200 8N1
through available MCP serial tools or the IDE's serial monitor. Expect the
startup banner, a passing face fixture,
and rising U85 completions once frames are processed. Save the package, ELF,
and PTE hashes and the startup output for each deployment.

## Attach the matching ELF

The checked-in VS Code `cppdbg` launch reads machine-specific tool paths and
probe selection from local workspace settings:

```sh
test -f .vscode/settings.json || cp .vscode/settings.example.json .vscode/settings.json
code .
```

Edit `.vscode/settings.json` with the installed GDB executable, J-Link GDB server
and probe serial. Use absolute paths and a string for the serial number. This
file is ignored by Git; the checked-in example contains only placeholders.
For SDK 1.0.1 the GDB path includes `gnu/arm-zephyr-eabi/bin/`; older SDKs use
a different layout. These settings work in an already open VS Code window.
Build/export scripts still use their separately documented environment variables.

Install the Microsoft C/C++ extension (`ms-vscode.cpptools`) and open the
application directory in VS Code. Select **Alif E8 APSS with Runtime modes
mpipe gdb attach** for `build-dynamic/zephyr/zephyr.elf`. If you flashed a
standalone build or used a custom build directory, duplicate the launch locally
and set the matching ELF path in both `program` and `-file-exec-and-symbols`.
The launch uses A32_0, SWD at 1 MHz, and ports 3333/3332/3334. GDB loads
`debug/a32-jlink-registers.xml` before target-select and disables flash
breakpoints. Do not add automatic CP15/banked/VFP scans or software breakpoints.
FP locals may be unavailable with this deliberate core-only register view.

Connect the PRG USB cable for J-Link and UART. For host video or SDS, also
connect a data cable to the board's native USB device port.

### Check for an ELF mismatch

Choose the launch that loads the ELF from the flashed package. A mismatched
ELF can resolve idle code to a fault handler such as `z_arm_fault_data`.
Compare the ELF SHA-256 with the flash package manifest and confirm which
package was programmed. If the image is uncertain, compare target MRAM code
bytes with the matching binary before diagnosing a fault.

The configuration deliberately uses cppdbg's `launch` request to own the
server and its custom setup; it still attaches to the existing MRAM image.
J-Link's `-x debug/apss-server.gdb` halts the CPU before GDB inspects registers.
`debug/apss-attach.gdb` changes this session's CLI `kill` command into breakpoint
disable, explicit resume and detach, so VS Code Stop does not issue a remote
kill/reset. The server exits after that connection (`-singlerun`). Keep these
files together with launch.json. No pre-launch task is required.

Press **Continue** after the initial pause. To inspect instructions while
paused, use **Debug: Open Disassembly View** or enter `-exec x/12i $pc` in
the Debug Console.

Use the VS Code step and Continue controls or their DAP equivalents.
The CLI `stepi` command previously caused an adapter thread-ID error.

If VS Code reports `The value of miDebuggerPath is invalid`, check
`alif.gdbPath` in the local settings and verify that it names an executable.
The former environment-based launch could resolve an unset SDK variable to
`/gnu/arm-zephyr-eabi/bin/arm-zephyr-eabi-gdb`. Exporting a variable in an
integrated terminal does not update the environment of the existing VS Code
process. Workspace settings avoid that dependency. VS Code's
[variable reference](https://code.visualstudio.com/docs/reference/variables-reference)
describes `${config:...}` substitution.

Prefer MCP attach/serial controls when available. This is Cortex-A32 with
cppdbg/SEGGER, not a CMSIS Cortex-M solution: `cmsis_action` and pyOCD are not its
build/programming workflow. Where the CMSIS Developer Assistant is present,
use its session/diagnostic tools and follow the current environment's rules.

Before inspection confirm stopped state; discover the adapter's thread ID
rather than assuming 1. On timeouts inspect session status/recent problems and
avoid racing reads. A structured `running` response after Continue is expected
when no stop was requested. Rejected running-state scope reads and termination
read errors were observed; successful DAP replies alone do not establish tool
success. The separate host Continue-state fix is not a firmware patch.

Remove only breakpoints you created, resume, and verify fresh inference output.
If detaching/resetting, verify output afterward as well: a stopped debug session
does not prove the CPU is running. Close owned serial connections. Record exact
final firmware identity, target state and any remaining validation gaps.
