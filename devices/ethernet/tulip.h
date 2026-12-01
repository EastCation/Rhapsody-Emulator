/*
DingusPPC - The Experimental PowerPC Macintosh emulator
Copyright (C) 2018-26 The DingusPPC Development Team

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.
*/

/** @file DEC 21140/21143 Tulip PCI Ethernet controller. */

#ifndef TULIP_H
#define TULIP_H

#include <devices/common/pci/pcidevice.h>
#include <devices/ethernet/slirp_backend.h>

#include <cinttypes>
#include <memory>

class TulipController : public PCIDevice {
public:
    TulipController();
    ~TulipController() override;

    static std::unique_ptr<HWComponent> create() {
        return std::unique_ptr<TulipController>(new TulipController());
    }

    int device_postinit() override;

    bool pci_io_read(uint32_t offset, uint32_t size, uint32_t* res) override;
    bool pci_io_write(uint32_t offset, uint32_t value, uint32_t size) override;

    uint32_t read(uint32_t rgn_start, uint32_t offset, int size) override;
    void     write(uint32_t rgn_start, uint32_t offset, uint32_t value, int size) override;

private:
    struct Descriptor {
        uint32_t status;
        uint32_t control;
        uint32_t buf_addr1;
        uint32_t buf_addr2;
    };

    void reset();
    void ensure_network();
    void notify_bar_change(int bar_num);
    void receive_frame(const uint8_t* frame, int len);
    void send_frame();

    uint32_t read_csr(uint32_t addr);
    void write_csr(uint32_t addr, uint32_t value);
    void update_int();
    void update_rx_state(int state);
    void update_tx_state(int state);
    bool filter_address(const uint8_t* addr);

    bool dma_read(uint32_t addr, uint8_t* data, uint32_t len);
    bool dma_write(uint32_t addr, const uint8_t* data, uint32_t len);
    uint32_t dma_read32(uint32_t addr);
    void dma_write32(uint32_t addr, uint32_t value);

    void desc_read(uint32_t addr, Descriptor& desc);
    void desc_write(uint32_t addr, const Descriptor& desc);
    void next_rx_descriptor(const Descriptor& desc);
    void next_tx_descriptor(const Descriptor& desc);
    void copy_rx_bytes(const Descriptor& desc);
    bool copy_tx_buffers(Descriptor& desc);
    void setup_filter(const Descriptor& desc);
    void setup_frame(Descriptor& desc);
    void transmit_frame(Descriptor& desc);
    void xmit_list_update();

    void mii_tick();
    uint16_t mii_read(int phy, int reg);
    void mii_write(int phy, int reg, uint16_t data);
    uint32_t csr9_read();
    void csr9_write(uint32_t old_value, uint32_t new_value);

    void fill_eeprom();
    void idblock_crc(uint16_t* srom);
    uint16_t srom_crc(const uint8_t* eeprom, size_t len);
    void eeprom_write(int cs, int sk, int di);

    bool enabled = true;
    bool net_started = false;
    bool logged_access = false;
    bool logged_rom = false;

    SlirpBackend net_backend;

    uint32_t csr[16] = {};
    uint32_t old_csr9 = 0;
    uint32_t mii_word = 0;
    uint32_t mii_bitcnt = 0;
    uint16_t mii_regs[32] = {};

    uint32_t current_rx_desc = 0;
    uint32_t current_tx_desc = 0;

    uint8_t  rx_frame[2048] = {};
    uint8_t  tx_frame[2048] = {};
    uint16_t tx_frame_len = 0;
    uint16_t rx_frame_len = 0;
    uint16_t rx_frame_size = 0;
    uint32_t rx_status = 0;

    uint8_t filter[16][6] = {};

    uint32_t io_base = 0;
    uint32_t mmio_base = 0;
    bool     mmio_mapped = false;

    // 93C46 serial EEPROM state.
    uint16_t eeprom[64] = {};
    uint8_t  ee_tick = 0;
    uint8_t  ee_address = 0;
    uint8_t  ee_command = 0;
    uint8_t  ee_writable = 0;
    uint8_t  ee_cs = 0;
    uint8_t  ee_sk = 0;
    uint8_t  ee_do = 1;
    uint16_t ee_data = 0;

    uint8_t mac_addr[6] = {0x08, 0x00, 0x07, 0x12, 0x34, 0x57};
};

#endif // TULIP_H



