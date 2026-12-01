English | [简体中文](README.md)

# PowerMac Emulator

PowerMac Emulator is an experimental frontend for Power Macintosh / PowerPC Mac
emulation. It provides a Qt6 interface, a virtual machine manager, a dedicated
Rhapsody launcher, and Windows x64 release builds.

> This emulator is rebuilt on top of the PowerPC Macintosh emulation engine from
> [DingusPPC](https://github.com/dingusdev/dingusppc). This project is not
> affiliated with the official DingusPPC project.

This repository does not include any Apple ROMs, Mac OS installation media, disk
images, or software/game images. Running the emulator requires ROMs and system
installation media that you have obtained legally.

## Executables

- `PowerMacEmulator.exe`: general-purpose emulator for Mac OS 8 / 9 and normal
  configurations.
- `RhapsodyEmulator.exe`: dedicated Rhapsody launcher. DR1 uses PM8500 + Curio
  SCSI; DR2 uses G3 + IDE.
- `PowerMacVMManager.exe`: virtual machine manager; VM settings can choose
  whether to launch `RhapsodyEmulator.exe`.

## Rhapsody DR1 quick start

1. Create a VM in the VM manager, enable **Rhapsody DR1**, and put both the CD
   and the hard disk on Curio SCSI.
2. Drag the VM's `powermac.ini` onto `RhapsodyEmulator.exe` or the running
   emulator window.
3. The first start holds C automatically to boot the installation CD. Once
   Mac OS is running, the Rhapsody Loader writes `nvram.bin`.
4. Hold **Caps Lock** (keyboard or toolbar button) and restart. The emulator
   repairs the loader-written `scsi-int` paths/alias automatically and boots
   the Mach kernel and Rhapsody installer.

`nvram/nvram.bin` is the loader-written reference NVRAM and can be placed in a
VM folder directly; the emulator repairs it for the current SCSI bus on every
start. It is optional: without it the first start generates a fresh one.

## Current features

- **Platform**: Windows x64 (Release builds are produced by GitHub Actions)
- **Machines**: Power Macintosh 8500 / 9500 / 8600 / 9600, Beige G3 desktop/tower
- **CPU**: PowerPC 604 / 604e / 750 (G3)
- **Memory**: configurable RAM, dynamic sparse VHD disks
- **Video**:
  - TNT onboard Control video
  - ATI Rage GT / Rage Pro video
  - Native Qt window rendering with scaling, fullscreen, and resolution changes
  - ATI Rage hardware cursor (G3)
- **Storage**:
  - TNT internal/external SCSI (Curio, MESH)
  - G3 IDE (ATA/ATAPI)
  - Dynamic VHD hard disk images
  - CD-ROM images: ISO, BIN/CUE, CCD/IMG, MDS/MDF
  - Second CD-ROM drive
  - Second G3 IDE hard disk (usable for a BootX disk)
  - Floppy images with runtime hot-swap
- **Networking**:
  - DEC 21140 (Tulip) PCI Ethernet controller with an Open Firmware FCode ROM
  - Built-in Rust userspace Slirp (10.0.2.0/24, DHCP, DNS, TCP/UDP NAT)
  - Statically linked; no external libslirp/glib DLLs
- **Audio**:
  - AWACS / Screamer system sound
  - CD-DA music CD playback using a separate cubeb stream
  - Mac OS 8/9 alert and system sounds
- **Input**:
  - Keyboard and mouse
  - Automatic/manual mouse capture
  - Caps Lock latching and status indication
- **Systems**:
  - Mac OS 8.x
  - Mac OS 9.x
  - Rhapsody DR1 (PM8500 + Curio SCSI, with automatic NVRAM repair)
  - Rhapsody DR2 (through `RhapsodyEmulator.exe` with a G3 + IDE profile)
- **Interface**:
  - Qt menu bar, toolbar, and status bar
  - Virtual machine manager: create/edit/start VMs
  - **Rhapsody mode** toggle in VM settings
  - Runtime CD swap, pause/resume, restart, and quit
  - Optional ImGui fallback frontend

## Rhapsody mode

Edit a VM in the virtual machine manager and enable
**Use RhapsodyEmulator (G3 / IDE profile)**. When that VM starts, the manager
launches the `RhapsodyEmulator.exe` in the same directory.

`RhapsodyEmulator.exe` automatically applies the following configuration:

- **Rhapsody DR2**: machine Beige G3 (`pmg3dt`), CPU PowerPC 750, hard disk on
  `Ide0:0`, CD-ROM on `Ide1:0`. The VM's SCSI disk/CD fields are reinterpreted
  as IDE devices, and DR2 requires a G3 ROM.
- **Rhapsody DR1**: machine PM8500 (`pm8500`), CPU 604, with both the CD and
  hard disk on Curio SCSI (`/bandit/gc/53c94`). Because the DR1 loader only
  writes `scsi-int` (MESH) boot variables, the emulator rewrites the `devalias`
  and `boot-device` / `boot-file` values to the Curio bus on every start. It
  also forces the onboard MACE Ethernet controller on; otherwise the Mach
  kernel stalls polling its registers.

On the first DR1 start without an `nvram.bin` file, the emulator holds C
automatically to boot from the installation CD. Once Mac OS is running, hold
**Caps Lock** and restart so `bootr` enters the Mach kernel and installer.

## Known issues / limitations

- **Rhapsody DR1 cannot boot from a MESH CD yet**
  - A CD on MESH (`scsi-int`) still triggers
    `ignoring xfer_data() in phase 5`, so use Curio for both the DR1 CD and
    hard disk. The emulator already rewrites the boot variables to Curio.
  - The DR1 installer may warn about an invalid Real Time Clock date. It does
    not block installation; setting the VM clock to around 1997 is recommended.
- **Mac OS X Server 1.0 still does not boot completely**
  - Server 1.0 needs an additional BootX disk and the Open Firmware
    `boot-device` / `boot-file` variables; the frontend currently supports only
    one IDE hard disk.
- **G3 MESH/SCSI is not usable yet**
  - `ScsiMesh` duplicate-device and DBDMA `LOAD_QUAD` errors can occur.
  - Use the IDE/ATAPI path on G3; `RhapsodyEmulator.exe` already maps devices to
    IDE.
- **Networking is still being debugged**
  - The DEC 21140 (Tulip) and Rust Slirp backend are integrated, but DHCP, browsing, and
    Internet access under Mac OS 9 are not fully verified yet.
- **Audio input / microphone is not implemented**
- **Serial ports, ADB device hot-plug, and some Open Firmware features are
  incomplete**
- **Releases currently target Windows x64 only**
  - Source builds on Linux/macOS may work, but CI does not provide packages for
    those platforms.
- **No ROMs or system images are provided**
  - `roms/`, `vms/`, and `test-isos/` are ignored by Git and are not uploaded.

## Build (Windows x64)

Requirements:

- Visual Studio 2022/2026 with the "Desktop development with C++" workload
- CMake 3.16+
- Rust stable (`cargo` available on `PATH`, used to build `rust/slirp`)
- Qt 6 (Widgets)
- Vendored SDL2 (`thirdparty/SDL2`) and cubeb (`thirdparty/cubeb`)

```bat
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 ^
      -DCMAKE_PREFIX_PATH=I:/Qt/6.12.0/msvc2022_64
cmake --build build --config Release --parallel
```

Outputs:

```text
build\bin\PowerMacEmulator.exe
build\bin\RhapsodyEmulator.exe
build\bin\PowerMacVMManager.exe
build\bin\SDL2.dll
build\bin\Qt6*.dll
build\bin\platforms\...
```

If Qt6 is not found, CMake falls back to the SDL/ImGui frontend; official
Release builds use Qt6.

## Running

1. Start `PowerMacVMManager.exe`.
2. Select or create a VM directory and configure the machine, CPU, RAM, ROM,
   hard disk, and installation CD.
3. For normal Mac OS 8/9, leave **Rhapsody mode** disabled.
4. For Rhapsody DR2, enable **Rhapsody mode** and use a G3 ROM.
5. For Rhapsody DR1, also enable **Rhapsody mode**, but select PM8500 + 604,
   put both the CD and hard disk on Curio SCSI, and use a PM8500 ROM.
6. Select the VM and click **Start**.

You can also launch directly:

```bat
PowerMacEmulator.exe --run --config <powermac.ini> -b <ROM>
RhapsodyEmulator.exe --run --config <powermac.ini> -b <G3-ROM>
```

ROMs, system disks, and CD images must be supplied by the user and cannot be
distributed with this repository.

## GitHub Actions Release

Workflow: `.github/workflows/release.yml`

- Push to `main` / open a PR: build Windows x64 and upload build artifacts.
- Push a `v*` tag: build and create a GitHub Release with
  `RhapsodyEmulator-Windows-x64.zip` and a standalone `nvram.bin`.
- Manual `workflow_dispatch` is also supported (uploads artifacts only, without
  creating a Release).

The release package contains the general emulator, Rhapsody-specific emulator,
virtual machine manager, Qt runtime, SDL2, the `nvram/` reference NVRAM, and
license/readme files.

## License

This project is derived from the DingusPPC engine and is distributed under the
**GNU General Public License v3.0**. The original DingusPPC code and its
contributors' copyright notices remain in the source files. See
[`LICENSE`](LICENSE) for the complete license text.
