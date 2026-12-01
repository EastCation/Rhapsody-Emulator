/*
DingusPPC - The Experimental PowerPC Macintosh emulator
Copyright (C) 2018-26 The DingusPPC Development Team

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.
*/

/** @file DEC 21140/21143 Tulip PCI Ethernet controller.
 *
 * Ported from QEMU's hw/net/tulip.c (Sven Schnelle, GPLv2-or-later) and
 * adapted to the emulator's PCI and userspace-network interfaces.
 */

#include <devices/ethernet/tulip.h>
#include <devices/ethernet/tulip_fcode.h>

#include <core/endianswap.h>
#include <core/memaccess.h>
#include <devices/deviceregistry.h>
#include <devices/memctrl/memctrlbase.h>
#include <loguru.hpp>
#include <machines/machinebase.h>
#include <machines/machineproperties.h>

#include <algorithm>
#include <cstring>
#include <vector>

namespace {

constexpr uint32_t CSR_REG(uint32_t n) { return n << 3; }

// CSR0
constexpr uint32_t CSR0_SWR      = 1u << 0;
constexpr uint32_t CSR0_DSL_SHIFT = 2;
constexpr uint32_t CSR0_DSL_MASK  = 0x1f;
constexpr uint32_t CSR0_DBO      = 1u << 20;

// CSR5
constexpr uint32_t CSR5_TI       = 1u << 0;
constexpr uint32_t CSR5_TPS      = 1u << 1;
constexpr uint32_t CSR5_TU       = 1u << 2;
constexpr uint32_t CSR5_TJT      = 1u << 3;
constexpr uint32_t CSR5_LNP_ANC  = 1u << 4;
constexpr uint32_t CSR5_UNF      = 1u << 5;
constexpr uint32_t CSR5_RI       = 1u << 6;
constexpr uint32_t CSR5_RU       = 1u << 7;
constexpr uint32_t CSR5_RPS      = 1u << 8;
constexpr uint32_t CSR5_RWT      = 1u << 9;
constexpr uint32_t CSR5_ETI      = 1u << 10;
constexpr uint32_t CSR5_GTE      = 1u << 11;
constexpr uint32_t CSR5_LNF      = 1u << 12;
constexpr uint32_t CSR5_FBE      = 1u << 13;
constexpr uint32_t CSR5_ERI      = 1u << 14;
constexpr uint32_t CSR5_AIS      = 1u << 15;
constexpr uint32_t CSR5_NIS      = 1u << 16;
constexpr uint32_t CSR5_RS_SHIFT = 17;
constexpr uint32_t CSR5_RS_MASK  = 7;
constexpr uint32_t CSR5_TS_SHIFT = 20;
constexpr uint32_t CSR5_TS_MASK  = 7;
constexpr uint32_t CSR5_GPI      = 1u << 26;
constexpr uint32_t CSR5_LC       = 1u << 27;

enum : uint32_t {
    CSR5_TS_STOPPED            = 0,
    CSR5_TS_RUNNING_FETCH      = 1,
    CSR5_TS_RUNNING_WAIT_EOT   = 2,
    CSR5_TS_RUNNING_READ_BUF   = 3,
    CSR5_TS_RUNNING_SETUP      = 5,
    CSR5_TS_SUSPENDED          = 6,
    CSR5_TS_RUNNING_CLOSE      = 7,

    CSR5_RS_STOPPED            = 0,
    CSR5_RS_RUNNING_FETCH      = 1,
    CSR5_RS_RUNNING_CHECK_EOR  = 2,
    CSR5_RS_RUNNING_WAIT_RX    = 3,
    CSR5_RS_SUSPENDED          = 4,
    CSR5_RS_RUNNING_CLOSE      = 5,
    CSR5_RS_RUNNING_FLUSH      = 6,
    CSR5_RS_RUNNING_QUEUE      = 7,
};

// CSR6
constexpr uint32_t CSR6_SR       = 1u << 1;
constexpr uint32_t CSR6_IF       = 1u << 4;
constexpr uint32_t CSR6_PR       = 1u << 6;
constexpr uint32_t CSR6_PM       = 1u << 7;
constexpr uint32_t CSR6_OM_SHIFT = 10;
constexpr uint32_t CSR6_OM_MASK  = 3;
constexpr uint32_t CSR6_ST       = 1u << 13;
constexpr uint32_t CSR6_RA       = 1u << 30;

// CSR9
constexpr uint32_t CSR9_SR_CS    = 1u << 0;
constexpr uint32_t CSR9_SR_SK    = 1u << 1;
constexpr uint32_t CSR9_SR_DI    = 1u << 2;
constexpr uint32_t CSR9_SR_DO    = 1u << 3;
constexpr uint32_t CSR9_SR       = 1u << 11;
constexpr uint32_t CSR9_MDC      = 1u << 16;
constexpr uint32_t CSR9_MDO      = 1u << 17;
constexpr uint32_t CSR9_MII      = 1u << 18;
constexpr uint32_t CSR9_MDI      = 1u << 19;

// CSR12
constexpr uint32_t CSR12_MRA      = 1u << 0;
constexpr uint32_t CSR12_ARA      = 1u << 8;
constexpr uint32_t CSR12_TRA      = 1u << 9;
constexpr uint32_t CSR12_ANS_SHIFT = 12;

// RX descriptor status
constexpr uint32_t RDES0_LS   = 1u << 8;
constexpr uint32_t RDES0_FS   = 1u << 9;
constexpr uint32_t RDES0_MF   = 1u << 10;
constexpr uint32_t RDES0_FF   = 1u << 30;
constexpr uint32_t RDES0_OWN  = 1u << 31;
constexpr uint32_t RDES0_FL_SHIFT = 16;
constexpr uint32_t RDES0_FL_MASK  = 0x3fff;

// RX descriptor control
constexpr uint32_t RDES1_BUF1_SIZE_SHIFT = 0;
constexpr uint32_t RDES1_BUF1_SIZE_MASK  = 0x7ff;
constexpr uint32_t RDES1_BUF2_SIZE_SHIFT = 11;
constexpr uint32_t RDES1_BUF2_SIZE_MASK  = 0x7ff;
constexpr uint32_t RDES1_RCH = 1u << 24;
constexpr uint32_t RDES1_RER = 1u << 25;

// TX descriptor status/control
constexpr uint32_t TDES0_OWN = 1u << 31;
constexpr uint32_t TDES1_BUF1_SIZE_SHIFT = 0;
constexpr uint32_t TDES1_BUF1_SIZE_MASK  = 0x7ff;
constexpr uint32_t TDES1_BUF2_SIZE_SHIFT = 11;
constexpr uint32_t TDES1_BUF2_SIZE_MASK  = 0x7ff;
constexpr uint32_t TDES1_TCH = 1u << 24;
constexpr uint32_t TDES1_TER = 1u << 25;
constexpr uint32_t TDES1_SET = 1u << 27;
constexpr uint32_t TDES1_FS  = 1u << 29;
constexpr uint32_t TDES1_LS  = 1u << 30;
constexpr uint32_t TDES1_IC  = 1u << 31;

constexpr uint16_t mii_defaults[32] = {
    0x3100, 0xf02c, 0x7810, 0x0000, 0x0501, 0x4181, 0x0000, 0x0000,
    0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
    0x0003, 0x0000, 0x0001, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
    0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
};

constexpr uint16_t mii_masks[32] = {
    0x0000, 0xffff, 0xffff, 0xffff, 0xc01f, 0xffff, 0xffff, 0x0000,
    0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
    0x0fff, 0x0000, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff, 0xffff,
    0xffff, 0xffff, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
};

const uint8_t eeprom_default[128] = {
    0x3c, 0x10, 0x4f, 0x10, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x56, 0x08, 0x04, 0x01, 0x00, 0x80, 0x48, 0xb3,
    0x0e, 0xa7, 0x00, 0x1e, 0x00, 0x00, 0x00, 0x08,
    0x01, 0x8d, 0x03, 0x00, 0x00, 0x00, 0x00, 0x78,
    0xe0, 0x01, 0x00, 0x50, 0x00, 0x18, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe8, 0x6b,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80,
    0x48, 0xb3, 0x0e, 0xa7, 0x40, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

} // namespace

TulipController::TulipController() : PCIDevice("Tulip") {
    this->supports_types(HWCompType::PCI_DEV);

    this->vendor_id     = 0x1011; // Digital Equipment Corporation
    this->device_id     = 0x0009; // DECchip 21140
    this->subsys_vndr   = 0x106b; // Apple
    this->subsys_id     = 0x0010;
    this->class_rev     = 0x02000000; // network | ethernet
    this->max_lat       = 0x80;
    this->min_gnt       = 0x40;
    this->irq_pin       = 1;

    this->setup_bars({
        {0, 0xFFFFFF81UL}, // 128-byte I/O BAR
        {1, 0xFFFFFF80UL}, // 128-byte memory BAR
    });

    this->pci_notify_bar_change = [this](int bar_num) {
        this->notify_bar_change(bar_num);
    };

    std::memcpy(this->mii_regs, mii_defaults, sizeof(this->mii_regs));

    this->exp_rom_size = tulip_fcode_rom_len;
    this->exp_rom_data = std::unique_ptr<uint8_t[]>(new uint8_t[this->exp_rom_size]);
    std::memcpy(this->exp_rom_data.get(), tulip_fcode_rom, this->exp_rom_size);
    this->exp_bar_cfg = ~(this->exp_rom_size - 1);

    this->fill_eeprom();
    this->reset();
}

TulipController::~TulipController() {
    this->net_backend.shutdown();
}

int TulipController::device_postinit() {
    this->enabled = GET_BIN_PROP("net_enabled");
    return 0;
}

void TulipController::reset() {
    std::memset(this->csr, 0, sizeof(this->csr));
    this->csr[0]  = 0xfe000000;
    this->csr[1]  = 0xffffffff;
    this->csr[2]  = 0xffffffff;
    this->csr[5]  = 0xf0000000;
    this->csr[6]  = 0x32000040;
    this->csr[7]  = 0xf3fe0000;
    this->csr[8]  = 0xe0000000;
    this->csr[9]  = 0xfff483ff;
    this->csr[11] = 0xfffe0000;
    this->csr[12] = 0x000000c6;
    this->csr[13] = 0xffff0000;
    this->csr[14] = 0xffffffff;
    this->csr[15] = 0x8ff00000;

    this->current_rx_desc = 0;
    this->current_tx_desc = 0;
    this->rx_frame_len = 0;
    this->tx_frame_len = 0;
    this->rx_frame_size = 0;
    this->rx_status = 0;
}

void TulipController::ensure_network() {
    if (!this->enabled || this->net_started)
        return;

    this->net_started = true;
    if (!this->net_backend.init([this](const uint8_t* frame, int len) {
            this->receive_frame(frame, len);
        })) {
        LOG_F(ERROR, "Tulip: failed to start userspace network");
    } else {
        LOG_F(INFO, "Tulip: userspace network started");
    }
}

static MemCtrlBase* get_memctrl() {
    return dynamic_cast<MemCtrlBase*>(gMachineObj->get_comp_by_type(HWCompType::MEM_CTRL));
}

bool TulipController::dma_read(uint32_t addr, uint8_t* data, uint32_t len) {
    if (!len)
        return true;

    MemCtrlBase* mem = get_memctrl();
    if (!mem)
        return false;

    AddressMapEntry* entry = mem->find_range(addr);
    if (!entry || (entry->type & RT_MMIO) ||
        uint64_t(addr) + len - 1 > entry->end) {
        LOG_F(ERROR, "Tulip: invalid DMA read @%08x len %u", addr, len);
        return false;
    }

    uint8_t* host = mem->get_region_hostmem_ptr(addr);
    if (!host)
        return false;

    std::memcpy(data, host, len);
    return true;
}

bool TulipController::dma_write(uint32_t addr, const uint8_t* data, uint32_t len) {
    if (!len)
        return true;

    MemCtrlBase* mem = get_memctrl();
    if (!mem)
        return false;

    AddressMapEntry* entry = mem->find_range(addr);
    if (!entry || (entry->type & RT_MMIO) ||
        uint64_t(addr) + len - 1 > entry->end) {
        LOG_F(ERROR, "Tulip: invalid DMA write @%08x len %u", addr, len);
        return false;
    }

    uint8_t* host = mem->get_region_hostmem_ptr(addr);
    if (!host)
        return false;

    std::memcpy(host, data, len);
    return true;
}

uint32_t TulipController::dma_read32(uint32_t addr) {
    uint8_t b[4] = {};
    if (!this->dma_read(addr, b, sizeof(b)))
        return 0;

    if (this->csr[0] & CSR0_DBO)
        return (uint32_t(b[0]) << 24) | (uint32_t(b[1]) << 16) |
               (uint32_t(b[2]) << 8) | b[3];
    return uint32_t(b[0]) | (uint32_t(b[1]) << 8) |
           (uint32_t(b[2]) << 16) | (uint32_t(b[3]) << 24);
}

void TulipController::dma_write32(uint32_t addr, uint32_t value) {
    uint8_t b[4];
    if (this->csr[0] & CSR0_DBO) {
        b[0] = value >> 24;
        b[1] = value >> 16;
        b[2] = value >> 8;
        b[3] = value;
    } else {
        b[0] = value;
        b[1] = value >> 8;
        b[2] = value >> 16;
        b[3] = value >> 24;
    }
    this->dma_write(addr, b, sizeof(b));
}

void TulipController::desc_read(uint32_t addr, Descriptor& desc) {
    desc.status   = this->dma_read32(addr);
    desc.control  = this->dma_read32(addr + 4);
    desc.buf_addr1 = this->dma_read32(addr + 8);
    desc.buf_addr2 = this->dma_read32(addr + 12);
}

void TulipController::desc_write(uint32_t addr, const Descriptor& desc) {
    this->dma_write32(addr, desc.status);
    this->dma_write32(addr + 4, desc.control);
    this->dma_write32(addr + 8, desc.buf_addr1);
    this->dma_write32(addr + 12, desc.buf_addr2);
}

void TulipController::update_int() {
    uint32_t ie = this->csr[5] & this->csr[7];
    this->csr[5] &= ~(CSR5_AIS | CSR5_NIS);

    if (ie & (CSR5_TI | CSR5_TU | CSR5_RI | CSR5_GTE | CSR5_ERI)) {
        this->csr[5] |= CSR5_NIS;
    }

    if (ie & (CSR5_LC | CSR5_GPI | CSR5_FBE | CSR5_LNF | CSR5_ETI |
              CSR5_RWT | CSR5_RPS | CSR5_RU | CSR5_UNF | CSR5_LNP_ANC |
              CSR5_TJT | CSR5_TPS)) {
        this->csr[5] |= CSR5_AIS;
    }

    bool assert = (this->csr[5] & this->csr[7] & (CSR5_AIS | CSR5_NIS)) != 0;
    this->pci_interrupt(assert ? 1 : 0);
}

bool TulipController::filter_address(const uint8_t* addr) {
    static const uint8_t broadcast[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
    bool found = false;
    for (int i = 0; i < 16 && !found; i++) {
        if (!std::memcmp(this->filter[i], addr, 6))
            found = true;
    }

    if (!std::memcmp(addr, broadcast, 6))
        return true;

    if (this->csr[6] & (CSR6_PR | CSR6_RA)) {
        this->rx_status |= RDES0_FF;
        return true;
    }

    if ((this->csr[6] & CSR6_PM) && (addr[0] & 1)) {
        this->rx_status |= RDES0_MF;
        return true;
    }

    if (this->csr[6] & CSR6_IF)
        found = !found;
    return found;
}

void TulipController::next_rx_descriptor(const Descriptor& desc) {
    if (desc.control & RDES1_RER) {
        this->current_rx_desc = this->csr[3];
    } else if (desc.control & RDES1_RCH) {
        this->current_rx_desc = desc.buf_addr2;
    } else {
        this->current_rx_desc += 16 +
            (((this->csr[0] >> CSR0_DSL_SHIFT) & CSR0_DSL_MASK) << 2);
    }
    this->current_rx_desc &= ~3u;
}

void TulipController::copy_rx_bytes(const Descriptor& desc) {
    int len1 = (desc.control >> RDES1_BUF1_SIZE_SHIFT) & RDES1_BUF1_SIZE_MASK;
    int len2 = (desc.control >> RDES1_BUF2_SIZE_SHIFT) & RDES1_BUF2_SIZE_MASK;

    if (this->rx_frame_len && len1) {
        int len = std::min<int>(this->rx_frame_len, len1);
        this->dma_write(desc.buf_addr1,
                        this->rx_frame + (this->rx_frame_size - this->rx_frame_len),
                        len);
        this->rx_frame_len -= len;
    }

    if (this->rx_frame_len && len2) {
        int len = std::min<int>(this->rx_frame_len, len2);
        this->dma_write(desc.buf_addr2,
                        this->rx_frame + (this->rx_frame_size - this->rx_frame_len),
                        len);
        this->rx_frame_len -= len;
    }
}

void TulipController::receive_frame(const uint8_t* frame, int len) {
    if (!this->enabled || !frame || len <= 0 || this->rx_frame_len)
        return;
    if (len < 14 || len > int(sizeof(this->rx_frame)) - 4)
        return;
    if (((this->csr[5] >> CSR5_RS_SHIFT) & CSR5_RS_MASK) == CSR5_RS_STOPPED)
        return;
    if (!this->filter_address(frame))
        return;

    int guard = 128;
    do {
        Descriptor desc;
        this->desc_read(this->current_rx_desc, desc);
        if (!(desc.status & RDES0_OWN)) {
            this->csr[5] |= CSR5_RU;
            this->update_int();
            return;
        }

        desc.status = 0;
        if (!this->rx_frame_len) {
            this->rx_frame_size = len + 4;
            this->rx_status = RDES0_LS |
                ((this->rx_frame_size & RDES0_FL_MASK) << RDES0_FL_SHIFT);
            desc.status |= RDES0_FS;
            std::memcpy(this->rx_frame, frame, len);
            this->rx_frame_len = this->rx_frame_size;
        }

        this->copy_rx_bytes(desc);

        if (!this->rx_frame_len) {
            desc.status |= this->rx_status;
            this->csr[5] |= CSR5_RI;
            this->update_int();
        }

        this->desc_write(this->current_rx_desc, desc);
        this->next_rx_descriptor(desc);
    } while (this->rx_frame_len && --guard > 0);
}

bool TulipController::copy_tx_buffers(Descriptor& desc) {
    int len1 = (desc.control >> TDES1_BUF1_SIZE_SHIFT) & TDES1_BUF1_SIZE_MASK;
    int len2 = (desc.control >> TDES1_BUF2_SIZE_SHIFT) & TDES1_BUF2_SIZE_MASK;

    if (this->tx_frame_len + len1 > sizeof(this->tx_frame) ||
        this->tx_frame_len + len1 + len2 > sizeof(this->tx_frame)) {
        LOG_F(ERROR, "Tulip: TX descriptor overflow");
        return false;
    }

    if (len1 &&
        !this->dma_read(desc.buf_addr1, this->tx_frame + this->tx_frame_len, len1)) {
        return false;
    }
    this->tx_frame_len += len1;

    if (len2 &&
        !this->dma_read(desc.buf_addr2, this->tx_frame + this->tx_frame_len, len2)) {
        return false;
    }
    this->tx_frame_len += len2;

    desc.status = (len1 + len2) ? 0 : 0x7fffffff;
    return true;
}

void TulipController::send_frame() {
    if (!this->tx_frame_len)
        return;

    if ((this->csr[6] >> CSR6_OM_SHIFT) & CSR6_OM_MASK) {
        this->receive_frame(this->tx_frame, this->tx_frame_len);
    } else {
        this->ensure_network();
        if (this->net_backend.is_ready())
            this->net_backend.input_frame(this->tx_frame, this->tx_frame_len);
    }
}

void TulipController::transmit_frame(Descriptor& desc) {
    this->send_frame();

    if (desc.control & TDES1_IC) {
        this->csr[5] |= CSR5_TI;
        this->update_int();
    }
}

void TulipController::setup_filter(const Descriptor& desc) {
    uint8_t buf[192];
    int len = (desc.control >> TDES1_BUF1_SIZE_SHIFT) & TDES1_BUF1_SIZE_MASK;
    if (len == 192 && this->dma_read(desc.buf_addr1, buf, sizeof(buf))) {
        for (int i = 0; i < 16; i++) {
            int off = i * 12;
            this->filter[i][0] = buf[off];
            this->filter[i][1] = buf[off + 1];
            this->filter[i][2] = buf[off + 4];
            this->filter[i][3] = buf[off + 5];
            this->filter[i][4] = buf[off + 8];
            this->filter[i][5] = buf[off + 9];
        }
    }
}

void TulipController::setup_frame(Descriptor& desc) {
    this->setup_filter(desc);
    desc.status = 0x7fffffff;
    if (desc.control & TDES1_IC) {
        this->csr[5] |= CSR5_TI;
        this->update_int();
    }
}

void TulipController::next_tx_descriptor(const Descriptor& desc) {
    if (desc.control & TDES1_TER) {
        this->current_tx_desc = this->csr[4];
    } else if (desc.control & TDES1_TCH) {
        this->current_tx_desc = desc.buf_addr2;
    } else {
        this->current_tx_desc += 16 +
            (((this->csr[0] >> CSR0_DSL_SHIFT) & CSR0_DSL_MASK) << 2);
    }
    this->current_tx_desc &= ~3u;
}

void TulipController::xmit_list_update() {
    if (((this->csr[5] >> CSR5_TS_SHIFT) & CSR5_TS_MASK) != CSR5_TS_SUSPENDED)
        return;

    for (int i = 0; i < 128; i++) {
        Descriptor desc;
        this->desc_read(this->current_tx_desc, desc);

        if (!(desc.status & TDES0_OWN)) {
            this->update_tx_state(CSR5_TS_SUSPENDED);
            this->csr[5] |= CSR5_TU;
            this->update_int();
            return;
        }

        if (desc.control & TDES1_SET) {
            this->setup_frame(desc);
        } else {
            if (desc.control & TDES1_FS)
                this->tx_frame_len = 0;

            if (this->copy_tx_buffers(desc)) {
                if (desc.control & TDES1_LS)
                    this->transmit_frame(desc);
            }
        }

        this->desc_write(this->current_tx_desc, desc);
        this->next_tx_descriptor(desc);
    }
}

void TulipController::update_rx_state(int state) {
    this->csr[5] &= ~(CSR5_RS_MASK << CSR5_RS_SHIFT);
    this->csr[5] |= (state & CSR5_RS_MASK) << CSR5_RS_SHIFT;
}

void TulipController::update_tx_state(int state) {
    this->csr[5] &= ~(CSR5_TS_MASK << CSR5_TS_SHIFT);
    this->csr[5] |= (state & CSR5_TS_MASK) << CSR5_TS_SHIFT;
}

void TulipController::mii_tick() {
    uint32_t changed = this->old_csr9 ^ this->csr[9];
    if (!(changed & CSR9_MDC) || !(this->csr[9] & CSR9_MDC))
        return;

    this->mii_bitcnt++;
    this->mii_word <<= 1;
    if ((this->csr[9] & CSR9_MDO) &&
        (this->mii_bitcnt < 16 || !(this->csr[9] & CSR9_MII))) {
        this->mii_word |= 1;
    }

    if (this->mii_bitcnt >= 16 && (this->csr[9] & CSR9_MII)) {
        if (this->mii_word & 0x8000)
            this->csr[9] |= CSR9_MDI;
        else
            this->csr[9] &= ~CSR9_MDI;
    }

    if (this->mii_word == 0xffffffff) {
        this->mii_bitcnt = 0;
    } else if (this->mii_bitcnt == 16) {
        int op  = (this->mii_word >> 12) & 0x0f;
        int phy = (this->mii_word >> 7) & 0x1f;
        int reg = (this->mii_word >> 2) & 0x1f;
        if (op == 6)
            this->mii_word = this->mii_read(phy, reg);
    } else if (this->mii_bitcnt == 32) {
        int op   = (this->mii_word >> 28) & 0x0f;
        int phy  = (this->mii_word >> 23) & 0x1f;
        int reg  = (this->mii_word >> 18) & 0x1f;
        uint16_t data = this->mii_word & 0xffff;
        if (op == 5)
            this->mii_write(phy, reg, data);
    }
}

uint16_t TulipController::mii_read(int phy, int reg) {
    if (phy == 1 && reg >= 0 && reg < 32)
        return this->mii_regs[reg];
    return 0;
}

void TulipController::mii_write(int phy, int reg, uint16_t data) {
    if (phy != 1 || reg < 0 || reg >= 32)
        return;
    this->mii_regs[reg] =
        (this->mii_regs[reg] & ~mii_masks[reg]) | (data & mii_masks[reg]);
}

uint32_t TulipController::csr9_read() {
    if (this->csr[9] & CSR9_SR) {
        if (this->ee_do)
            this->csr[9] |= CSR9_SR_DO;
        else
            this->csr[9] &= ~CSR9_SR_DO;
    }

    this->mii_tick();
    return this->csr[9];
}

void TulipController::csr9_write(uint32_t old_value, uint32_t new_value) {
    (void)old_value;
    if (new_value & CSR9_SR) {
        this->eeprom_write(!!(new_value & CSR9_SR_CS),
                           !!(new_value & CSR9_SR_SK),
                           !!(new_value & CSR9_SR_DI));
    }
}

void TulipController::eeprom_write(int cs, int sk, int di) {
    uint8_t tick = this->ee_tick;
    uint8_t eedo = this->ee_do;
    uint16_t address = this->ee_address;
    uint8_t command = this->ee_command;

    if (!this->ee_cs && cs) {
        tick = 0;
        command = 0;
        address = 0;
    } else if (this->ee_cs && !cs) {
        if (this->ee_writable) {
            uint8_t subcommand = address >> 4;
            if (command == 0 && subcommand == 2) {
                for (auto& word : this->eeprom)
                    word = 0xffff;
            } else if (command == 3) {
                this->eeprom[address] = 0xffff;
            } else if (tick >= 2 + 2 + 6 + 16) {
                if (command == 1) {
                    this->eeprom[address] &= this->ee_data;
                } else if (command == 0 && subcommand == 1) {
                    for (auto& word : this->eeprom)
                        word &= this->ee_data;
                }
            }
        }
        eedo = 1;
    } else if (this->ee_cs && !this->ee_sk && sk) {
        if (tick == 0) {
            if (!di)
                tick++;
            else
                tick = 2;
        } else if (tick == 1) {
            if (di)
                tick++;
        } else if (tick < 4) {
            tick++;
            command = (command << 1) | (di != 0);
        } else if (tick < 10) {
            tick++;
            address = (address << 1) | (di != 0);
            if (tick == 10) {
                if (command == 2)
                    eedo = 0;
                address %= 64;
                if (command == 0) {
                    switch (address >> 4) {
                    case 0: this->ee_writable = 0; break;
                    case 3: this->ee_writable = 1; break;
                    default: break;
                    }
                } else {
                    this->ee_data = this->eeprom[address];
                }
            }
        } else if (tick < 26) {
            tick++;
            if (command == 2)
                eedo = (this->ee_data & 0x8000) != 0;
            this->ee_data <<= 1;
            this->ee_data += (di != 0);
        }
    }

    this->ee_tick = tick;
    this->ee_cs = cs;
    this->ee_sk = sk;
    this->ee_do = eedo;
    this->ee_address = address;
    this->ee_command = command;
}

void TulipController::idblock_crc(uint16_t* srom) {
    uint8_t crc = 0xff;
    for (int word = 0; word < 9; word++) {
        for (int bit = 15; bit >= 0; bit--) {
            if (word == 8 && bit == 7) {
                srom[8] = (srom[8] & 0xff00) | crc;
                break;
            }
            uint8_t bitval = ((srom[word] >> bit) & 1) ^ ((crc >> 7) & 1);
            crc <<= 1;
            if (bitval) {
                crc ^= 6;
                crc |= 1;
            }
        }
    }
}

uint16_t TulipController::srom_crc(const uint8_t* eeprom, size_t len) {
    uint32_t crc = 0xffffffff;
    uint32_t flipped = 0;

    for (size_t i = 0; i < len; i++) {
        uint8_t current = eeprom[i];
        for (int bit = 0; bit < 8; bit++) {
            uint32_t msb = (crc >> 31) & 1;
            crc <<= 1;
            if (msb ^ (current & 1)) {
                crc ^= 0x04c11db6;
                crc |= 1;
            }
            current >>= 1;
        }
    }

    for (int i = 0; i < 32; i++) {
        flipped <<= 1;
        flipped += crc & 1;
        crc >>= 1;
    }
    return (flipped ^ 0xffffffff) & 0xffff;
}

void TulipController::fill_eeprom() {
    std::memcpy(this->eeprom, eeprom_default, sizeof(eeprom_default));
    this->eeprom[10] = uint16_t(this->mac_addr[0] | (this->mac_addr[1] << 8));
    this->eeprom[11] = uint16_t(this->mac_addr[2] | (this->mac_addr[3] << 8));
    this->eeprom[12] = uint16_t(this->mac_addr[4] | (this->mac_addr[5] << 8));
    this->idblock_crc(this->eeprom);
    this->eeprom[63] = this->srom_crc(
        reinterpret_cast<const uint8_t*>(this->eeprom), 126);
}

uint32_t TulipController::read_csr(uint32_t addr) {
    if (addr & 7)
        return 0;

    uint32_t index = addr >> 3;
    if (index >= 16)
        return 0;

    switch (addr) {
    case CSR_REG(9):
        return this->csr9_read();
    case CSR_REG(12):
        return 5u << CSR12_ANS_SHIFT;
    default:
        return this->csr[index];
    }
}

void TulipController::write_csr(uint32_t addr, uint32_t value) {
    if (addr & 7)
        return;

    switch (addr) {
    case CSR_REG(0):
        this->csr[0] = value;
        if (value & CSR0_SWR) {
            this->reset();
            this->update_int();
        }
        break;
    case CSR_REG(1):
        this->xmit_list_update();
        break;
    case CSR_REG(2):
        break;
    case CSR_REG(3):
        this->csr[3] = value & ~3u;
        this->current_rx_desc = this->csr[3];
        break;
    case CSR_REG(4):
        this->csr[4] = value & ~3u;
        this->current_tx_desc = this->csr[4];
        this->xmit_list_update();
        break;
    case CSR_REG(5):
        this->csr[5] &= ~(value & (CSR5_TI | CSR5_TPS | CSR5_TU | CSR5_TJT |
            CSR5_LNP_ANC | CSR5_UNF | CSR5_RI | CSR5_RU | CSR5_RPS |
            CSR5_RWT | CSR5_ETI | CSR5_GTE | CSR5_LNF | CSR5_FBE |
            CSR5_ERI | CSR5_AIS | CSR5_NIS | CSR5_GPI | CSR5_LC));
        this->update_int();
        break;
    case CSR_REG(6):
        this->csr[6] = value;
        if (value & CSR6_SR)
            this->update_rx_state(CSR5_RS_RUNNING_WAIT_RX);
        else
            this->update_rx_state(CSR5_RS_STOPPED);

        if (value & CSR6_ST) {
            this->update_tx_state(CSR5_TS_SUSPENDED);
            this->xmit_list_update();
        } else {
            this->update_tx_state(CSR5_TS_STOPPED);
        }
        break;
    case CSR_REG(7):
        this->csr[7] = value;
        this->update_int();
        break;
    case CSR_REG(8):
        this->csr[8] = value;
        break;
    case CSR_REG(9): {
        uint32_t old_value = this->csr[9];
        this->csr9_write(old_value, value);
        this->csr[9] = (value & ~CSR9_MDI) | (old_value & CSR9_MDI);
        this->mii_tick();
        this->old_csr9 = this->csr[9];
        break;
    }
    case CSR_REG(10):
        this->csr[10] = value;
        break;
    case CSR_REG(11):
        this->csr[11] = value;
        break;
    case CSR_REG(12):
        this->csr[12] &= ~(value & (CSR12_MRA | CSR12_TRA | CSR12_ARA));
        break;
    case CSR_REG(13):
        this->csr[13] = value;
        break;
    case CSR_REG(14):
        this->csr[14] = value;
        break;
    case CSR_REG(15):
        this->csr[15] = value;
        break;
    default:
        LOG_F(WARNING, "%s: write to unknown CSR @%x", this->name.c_str(), addr);
        break;
    }
}

uint32_t TulipController::read(uint32_t rgn_start, uint32_t offset, int size) {
    if (this->exp_rom_addr && rgn_start == this->exp_rom_addr &&
        this->exp_rom_data) {
        if (!this->logged_rom) {
            LOG_F(INFO, "Tulip: reading FCode ROM @%x.%c", offset, SIZE_ARG(size));
            this->logged_rom = true;
        }
        if (offset >= this->exp_rom_size)
            return 0xffffffff;
        int count = std::min<int>(size, this->exp_rom_size - offset);
        return read_mem(this->exp_rom_data.get() + offset, count);
    }

    this->ensure_network();

    if (size != 4 || (offset & 3)) {
        LOG_F(WARNING, "%s: unsupported read @%x.%c", this->name.c_str(),
              offset, SIZE_ARG(size));
        return 0xffffffff;
    }

    return BYTESWAP_32(this->read_csr(offset));
}

void TulipController::write(uint32_t rgn_start, uint32_t offset,
                            uint32_t value, int size) {
    if (this->exp_rom_addr && rgn_start == this->exp_rom_addr)
        return;

    this->ensure_network();

    if (size != 4 || (offset & 3)) {
        LOG_F(WARNING, "%s: unsupported write @%x.%c", this->name.c_str(),
              offset, SIZE_ARG(size));
        return;
    }

    if (!this->logged_access) {
        LOG_F(INFO, "Tulip: first register write @%03x = 0x%08x",
              offset, BYTESWAP_32(value));
        this->logged_access = true;
    }
    this->write_csr(offset, BYTESWAP_32(value));
}

bool TulipController::pci_io_read(uint32_t offset, uint32_t size, uint32_t* res) {
    if (!this->io_base || (offset & ~0x7Fu) != this->io_base)
        return false;

    *res = this->read(this->io_base, offset & 0x7Fu, (int)size);
    return true;
}

bool TulipController::pci_io_write(uint32_t offset, uint32_t value, uint32_t size) {
    if (!this->io_base || (offset & ~0x7Fu) != this->io_base)
        return false;

    this->write(this->io_base, offset & 0x7Fu, value, (int)size);
    return true;
}

void TulipController::notify_bar_change(int bar_num) {
    if (bar_num == 0) {
        this->io_base = this->bars[0] & ~0x7Fu;
    } else if (bar_num == 1) {
        if (this->mmio_mapped) {
            this->host_instance->pci_unregister_mmio_region(
                this->mmio_base, 0x80, this);
            this->mmio_mapped = false;
        }
        this->mmio_base = this->bars[1] & ~0x7Fu;
        if (this->mmio_base) {
            if (this->host_instance->pci_register_mmio_region(
                    this->mmio_base, 0x80, this)) {
                this->mmio_mapped = true;
            } else {
                LOG_F(ERROR, "%s: could not map MMIO BAR at 0x%08x",
                      this->name.c_str(), this->mmio_base);
            }
        }
    }
}

static const PropMap Tulip_properties = {
    {"net_enabled", new BinProperty(1)},
};

static const DeviceDescription Tulip_Descriptor = {
    TulipController::create, {}, Tulip_properties,
    HWCompType::PCI_DEV
};

REGISTER_DEVICE(Tulip, Tulip_Descriptor);









