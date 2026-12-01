/*
 * PowerMac Emulator - pre-boot device selection.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#include "frontend.h"

#include <devices/common/ofnvram.h>

#include <cctype>
#include <fstream>
#include <iostream>
#include <string>

#include <loguru.hpp>

namespace frontend {

namespace {

const char* target_name(BootTarget target) {
    switch (target) {
    case BootTarget::CdRom:       return "CD-ROM";
    case BootTarget::HardDisk:    return "Hard disk";
    case BootTarget::RhapsodyMach: return "Rhapsody Mach kernel";
    default:                      return "default";
    }
}

} // namespace

BootTarget prompt_boot_target()
{
    const FrontendConfig& c = cfg();

    std::cout << "\nBoot device selection:\n";
    std::cout << "  1) CD-ROM";
    if (!c.scsi_cd.empty())
        std::cout << "  [" << c.scsi_cd.front() << "]";
    std::cout << "\n";
    std::cout << "  2) Hard disk";
    if (!c.scsi_hdd.empty())
        std::cout << "  [" << c.scsi_hdd.front() << "]";
    std::cout << "\n";
    std::cout << "  3) Rhapsody Mach kernel directly (CD)\n";
    std::cout << "  0) Default\n";
    std::cout << "Select: " << std::flush;

    std::string line;
    if (!std::getline(std::cin, line))
        return BootTarget::Default;

    std::cout << "Selected: ";
    switch (line.empty() ? '0' : line[0]) {
    case '1':
        std::cout << target_name(BootTarget::CdRom) << "\n";
        return BootTarget::CdRom;
    case '2':
        std::cout << target_name(BootTarget::HardDisk) << "\n";
        return BootTarget::HardDisk;
    case '3':
        std::cout << target_name(BootTarget::RhapsodyMach) << "\n";
        return BootTarget::RhapsodyMach;
    default:
        std::cout << target_name(BootTarget::Default) << "\n";
        return BootTarget::Default;
    }
}

BootTarget parse_boot_target(const std::string& value)
{
    std::string v;
    for (char ch : value) {
        if (std::isalnum(static_cast<unsigned char>(ch)))
            v.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    if (v == "cd" || v == "cdrom")
        return BootTarget::CdRom;
    if (v == "hdd" || v == "disk" || v == "harddisk")
        return BootTarget::HardDisk;
    if (v == "mach" || v == "rhapsody" || v == "rhapsodymach")
        return BootTarget::RhapsodyMach;
    return BootTarget::Default;
}

void select_boot_target(BootTarget target)
{
    // "Default" keeps the saved preference instead of silently overwriting
    // it, so a configuration that boots from CD stays that way.
    if (target == BootTarget::CdRom)
        cfg().boot_cd = true;
    else if (target == BootTarget::HardDisk)
        cfg().boot_cd = false;
}

void apply_boot_target_nvram(BootTarget target)
{
    if (target != BootTarget::RhapsodyMach)
        return;

    OfConfigUtils nvram;
    if (nvram.init()) {
        std::cerr << "boot menu: cannot open Open Firmware NVRAM\n";
        return;
    }

    std::string nvramrc = nvram.getenv("nvramrc");
    size_t pos = nvramrc.find(": bootr");
    if (pos != std::string::npos) {
        size_t end = nvramrc.find(';', pos);
        if (end != std::string::npos) {
            size_t key = nvramrc.find("\" kbd\"", pos);
            if (key != std::string::npos && key < end)
                nvramrc.replace(key, end - key, "cr boot ");
            else
                nvramrc.replace(pos, end - pos + 1, ": bootr cr boot ;");
            nvram.setenv("nvramrc", nvramrc);
            nvram.setenv("use-nvramrc?", "true");
        }
    } else {
        std::cerr << "boot menu: nvramrc has no bootr; using boot-device directly\n";
    }

    nvram.setenv("boot-command", "bootr");
    nvram.setenv("boot-device", "scsi-int/sd@1:0");
    nvram.setenv("boot-file", "scsi-int/sd@1:A,mach_kernel");
    nvram.setenv("auto-boot?", "true");
    nvram.setenv("use-nvramrc?", "true");
}

bool rhapsody_nvram_ready(const std::string& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return false;

    std::string data((std::istreambuf_iterator<char>(in)),
                     std::istreambuf_iterator<char>());
    // The Rhapsody loader defines "bootr" in nvramrc. A freshly formatted
    // Open Firmware NVRAM does not contain it yet.
    return data.find(": bootr") != std::string::npos;
}

void prepare_rhapsody_nvram()
{
    if (!cfg().rhapsody_dr1)
        return;

    // On a fresh VM Open Firmware has not formatted its NVRAM partition yet.
    // Nothing to repair until the Rhapsody loader has written nvramrc.
    if (!rhapsody_nvram_ready("nvram.bin"))
        return;

    OfConfigUtils nvram;
    if (nvram.init()) {
        LOG_F(WARNING, "Rhapsody NVRAM: cannot open Open Firmware NVRAM");
        return;
    }

    std::string nvramrc = nvram.getenv("nvramrc");
    if (nvramrc.empty() || nvramrc.find(": bootr") == std::string::npos)
        return; // Machine has not run the Rhapsody loader yet.

    const bool curio_buses =
        cfg().hdd_bus != "mesh" && cfg().cd_bus != "mesh";

    bool changed = false;

    if (curio_buses) {
        // The loader's fallback is `devalias scsi-int scsi`. This Open
        // Firmware does not chain aliases, so the alias must point directly
        // at the Curio 53C94 controller (the "scsi" alias target).
        const std::string bad_alias = "devalias scsi-int scsi";
        const std::string good_alias = "devalias scsi-int /bandit/gc/53c94";
        size_t pos;
        while ((pos = nvramrc.find(bad_alias)) != std::string::npos) {
            nvramrc.replace(pos, bad_alias.size(), good_alias);
            changed = true;
        }

        auto fix_boot_path = [&](const char* name) {
            std::string value = nvram.getenv(name);
            if (value.compare(0, 8, "scsi-int") == 0) {
                value.replace(0, 8, "scsi");
                if (nvram.setenv(name, value)) {
                    LOG_F(INFO, "Rhapsody NVRAM: %s -> %s", name, value.c_str());
                    changed = true;
                }
            }
        };
        fix_boot_path("boot-device");
        fix_boot_path("boot-file");
        fix_boot_path("diag-device");
        fix_boot_path("diag-file");
    }

    if (changed) {
        if (nvram.setenv("nvramrc", nvramrc))
            LOG_F(INFO, "Rhapsody NVRAM: pointed scsi-int at the Curio SCSI bus");
    }

    if (nvram.getenv("use-nvramrc?") != "true")
        nvram.setenv("use-nvramrc?", "true");
    if (nvram.getenv("auto-boot?") != "true")
        nvram.setenv("auto-boot?", "true");
}

} // namespace frontend



