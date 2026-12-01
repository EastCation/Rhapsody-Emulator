/* Standalone QCOW2 disk images. SPDX-License-Identifier: GPL-3.0-or-later */
#include <utils/diskimagefile.h>
#include <utils/imgfile.h>
#include <core/memaccess.h>

#include <cstring>
#include <vector>

namespace {

constexpr uint32_t qcow_magic = 0x514649fb;
constexpr uint64_t offset_mask = 0x00fffffffffffe00ULL;
constexpr uint64_t copied = 1ULL << 63;
constexpr uint64_t zero_cluster = 1;
constexpr uint64_t max_disk_size = 32ULL << 30;

uint64_t round_up(uint64_t value, uint64_t alignment) {
    return (value + alignment - 1) & ~(alignment - 1);
}

class Qcow2Backend : public ImgFileBackend {
public:
    explicit Qcow2Backend(bool read_only) : read_only_(read_only) {}

    bool open(const std::string& path) override;
    void close() override { file_.close(); }
    uint64_t size() const override { return size_; }
    uint64_t read(void* buffer, uint64_t offset, uint64_t length) const override;
    uint64_t write(const void* buffer, uint64_t offset, uint64_t length) override;

private:
    bool load_l2(uint64_t offset) const;
    bool load_refs(uint64_t offset) const;
    bool validate_mappings(uint64_t ref_table_size);
    bool write_entry(uint64_t slot, uint64_t value);
    uint64_t allocate_cluster();
    bool write_chunk(const uint8_t* source, uint64_t guest_offset, size_t count);

    DiskImageFile file_;
    const bool read_only_;
    bool write_failed_ = false;
    bool allow_zero_ = false;
    uint64_t size_ = 0;
    uint64_t cluster_size_ = 0;
    uint64_t l1_offset_ = 0;
    uint64_t ref_table_offset_ = 0;
    std::vector<uint64_t> l1_;
    std::vector<uint64_t> ref_blocks_;
    std::vector<uint8_t> zeros_;
    mutable std::vector<uint8_t> l2_;
    mutable std::vector<uint8_t> refs_;
    mutable uint64_t cached_l2_ = 0;
    mutable uint64_t cached_refs_ = 0;
};

bool Qcow2Backend::open(const std::string& path) {
    uint8_t header[104];
    if (!file_.open(path, read_only_) || !file_.read(0, header, sizeof(header)) ||
        READ_DWORD_BE_U(header) != qcow_magic)
        return false;

    const uint32_t version = READ_DWORD_BE_U(header + 4);
    const uint32_t cluster_bits = READ_DWORD_BE_U(header + 20);
    if ((version != 2 && version != 3) || cluster_bits < 12 || cluster_bits > 21 ||
        READ_QWORD_BE_U(header + 8) || READ_DWORD_BE_U(header + 16) ||
        READ_DWORD_BE_U(header + 32) || READ_DWORD_BE_U(header + 60) ||
        READ_QWORD_BE_U(header + 64))
        return false; // No backing file, encryption or internal snapshots.

    cluster_size_ = 1ULL << cluster_bits;
    allow_zero_ = version == 3;
    if (allow_zero_ && (READ_QWORD_BE_U(header + 72) || READ_QWORD_BE_U(header + 88) ||
                        READ_DWORD_BE_U(header + 96) != 4 ||
                        READ_DWORD_BE_U(header + 100) < 104 ||
                        READ_DWORD_BE_U(header + 100) > cluster_size_))
        return false; // Only standard L2 entries and 16-bit refcounts.

    size_ = READ_QWORD_BE_U(header + 24);
    l1_offset_ = READ_QWORD_BE_U(header + 40);
    ref_table_offset_ = READ_QWORD_BE_U(header + 48);
    const uint64_t l1_entries = READ_DWORD_BE_U(header + 36);
    const uint64_t ref_table_size = uint64_t(READ_DWORD_BE_U(header + 56)) * cluster_size_;
    const uint64_t coverage = cluster_size_ * (cluster_size_ / 8);
    if (!size_ || size_ > max_disk_size || size_ % 512 ||
        l1_entries < (size_ + coverage - 1) / coverage || l1_entries > 65536 ||
        !ref_table_size || ref_table_size > 8 * 1024 * 1024 ||
        !l1_offset_ || l1_offset_ % cluster_size_ ||
        !ref_table_offset_ || ref_table_offset_ % cluster_size_ ||
        !file_.contains(l1_offset_, l1_entries * 8) ||
        !file_.contains(ref_table_offset_, ref_table_size))
        return false;

    std::vector<uint8_t> encoded(size_t(std::max(l1_entries * 8, ref_table_size)), 0);
    if (!file_.read(l1_offset_, encoded.data(), size_t(l1_entries * 8)))
        return false;
    l1_.resize(size_t(l1_entries));
    for (size_t i = 0; i < l1_.size(); ++i)
        l1_[i] = READ_QWORD_BE_U(encoded.data() + i * 8);

    if (!file_.read(ref_table_offset_, encoded.data(), size_t(ref_table_size)))
        return false;
    ref_blocks_.resize(size_t(ref_table_size / 8));
    for (size_t i = 0; i < ref_blocks_.size(); ++i) {
        const uint64_t offset = READ_QWORD_BE_U(encoded.data() + i * 8);
        if (offset && (offset % cluster_size_ || !file_.contains(offset, cluster_size_)))
            return false;
        ref_blocks_[i] = offset;
    }

    l2_.resize(size_t(cluster_size_));
    refs_.resize(size_t(cluster_size_));
    if (!read_only_)
        zeros_.resize(size_t(cluster_size_));
    return validate_mappings(ref_table_size);
}

bool Qcow2Backend::load_l2(uint64_t offset) const {
    if (cached_l2_ != offset) {
        cached_l2_ = 0;
        if (!offset || !file_.read(offset, l2_.data(), l2_.size()))
            return false;
        cached_l2_ = offset;
    }
    return cached_l2_ != 0;
}

bool Qcow2Backend::load_refs(uint64_t offset) const {
    if (cached_refs_ != offset) {
        cached_refs_ = 0;
        if (!offset || !file_.read(offset, refs_.data(), refs_.size()))
            return false;
        cached_refs_ = offset;
    }
    return cached_refs_ != 0;
}

bool Qcow2Backend::validate_mappings(uint64_t ref_table_size) {
    // Reject overlapping or shared clusters before allowing any in-place writes.
    // QEMU can leave the last data cluster partially written at the end of the file.
    std::vector<uint64_t> occupied;
    const uint64_t counts_per_block = cluster_size_ / 2;
    auto mark = [&](uint64_t offset, uint64_t bytes) {
        if (offset % cluster_size_ || !file_.contains(offset, bytes))
            return false;
        const uint64_t index = offset / cluster_size_;
        const uint64_t table_slot = index / counts_per_block;
        if (table_slot >= ref_blocks_.size() || !load_refs(ref_blocks_[table_slot]) ||
            READ_WORD_BE_U(refs_.data() + (index % counts_per_block) * 2) != 1)
            return false;
        occupied.push_back(offset);
        return true;
    };

    if (!mark(0, cluster_size_))
        return false;
    for (uint64_t i = 0; i < ref_table_size; i += cluster_size_) {
        if (!mark(ref_table_offset_ + i, cluster_size_))
            return false;
    }
    for (uint64_t offset : ref_blocks_) {
        if (offset && !mark(offset, cluster_size_))
            return false;
    }
    const uint64_t l1_bytes = l1_.size() * 8ULL;
    for (uint64_t i = 0; i < l1_bytes; i += cluster_size_) {
        if (!mark(l1_offset_ + i, std::min(cluster_size_, l1_bytes - i)))
            return false;
    }
    const uint64_t data_flags = copied | offset_mask | (allow_zero_ ? zero_cluster : 0);
    for (uint64_t entry : l1_) {
        if (!entry)
            continue;
        const uint64_t table = entry & offset_mask;
        if ((entry & ~(copied | offset_mask)) || !table ||
            !mark(table, cluster_size_) || !load_l2(table))
            return false;
        for (size_t i = 0; i < l2_.size(); i += 8) {
            const uint64_t value = READ_QWORD_BE_U(l2_.data() + i);
            const uint64_t data = value & offset_mask;
            if ((value & ~data_flags) || (data && !mark(data, 1)))
                return false;
        }
    }
    std::sort(occupied.begin(), occupied.end());
    return std::adjacent_find(occupied.begin(), occupied.end()) == occupied.end();
}

uint64_t Qcow2Backend::read(void* buffer, uint64_t offset, uint64_t length) const {
    if (offset >= size_)
        return 0;
    length = std::min(length, size_ - offset);
    auto* dest = static_cast<uint8_t*>(buffer);
    uint64_t done = 0;
    while (done < length) {
        const uint64_t position = offset + done;
        const uint64_t index = position / cluster_size_;
        const uint64_t within = position % cluster_size_;
        const uint64_t count = std::min(length - done, cluster_size_ - within);
        const uint64_t table = l1_[index / (cluster_size_ / 8)] & offset_mask;
        uint64_t entry = 0;
        if (table) {
            if (!load_l2(table))
                break;
            entry = READ_QWORD_BE_U(l2_.data() + (index % (cluster_size_ / 8)) * 8);
        }

        const uint64_t data = entry & offset_mask;
        const uint64_t host_offset = data + within;
        uint64_t stored = 0;
        if (data && !(entry & zero_cluster) && host_offset < file_.size()) {
            stored = std::min(count, file_.size() - host_offset);
            if (!file_.read(host_offset, dest + done, size_t(stored)))
                break;
        }
        std::memset(dest + done + stored, 0, size_t(count - stored));
        done += count;
    }
    return done;
}

bool Qcow2Backend::write_entry(uint64_t slot, uint64_t value) {
    uint8_t entry[8];
    WRITE_QWORD_BE_U(entry, value);
    return file_.write(slot, entry, sizeof(entry)) && file_.flush();
}

uint64_t Qcow2Backend::allocate_cluster() {
    uint64_t offset = round_up(file_.size(), cluster_size_);
    const uint64_t counts_per_block = cluster_size_ / 2;
    uint64_t index = offset / cluster_size_;
    uint64_t table_slot = index / counts_per_block;
    uint8_t one[2] = {0, 1};

    while (table_slot < ref_blocks_.size() && !ref_blocks_[table_slot]) {
        // Allocate a refcount block that accounts for itself, then publish it.
        if (!file_.write(offset, zeros_.data(), zeros_.size()) ||
            !file_.write(offset + (index % counts_per_block) * 2, one, sizeof(one)) ||
            !file_.flush() || !write_entry(ref_table_offset_ + table_slot * 8, offset))
            return 0;
        ref_blocks_[table_slot] = offset;
        offset += cluster_size_;
        ++index;
        table_slot = index / counts_per_block;
    }
    if (table_slot >= ref_blocks_.size())
        return 0;

    cached_refs_ = 0;
    if (!file_.write(offset, zeros_.data(), zeros_.size()) ||
        !file_.write(ref_blocks_[table_slot] + (index % counts_per_block) * 2, one, sizeof(one)) ||
        !file_.flush())
        return 0;
    return offset;
}

bool Qcow2Backend::write_chunk(const uint8_t* source, uint64_t guest_offset, size_t count) {
    const uint64_t index = guest_offset / cluster_size_;
    const uint64_t within = guest_offset % cluster_size_;
    const uint64_t l1_index = index / (cluster_size_ / 8);
    const uint64_t l2_byte = (index % (cluster_size_ / 8)) * 8;
    uint64_t table = l1_[l1_index] & offset_mask;
    if (!table) {
        table = allocate_cluster();
        if (!table || !write_entry(l1_offset_ + l1_index * 8, table | copied))
            return false;
        l1_[l1_index] = table | copied;
    }
    if (!load_l2(table))
        return false;

    const uint64_t entry = READ_QWORD_BE_U(l2_.data() + l2_byte);
    uint64_t data = entry & offset_mask;
    const bool publish = !data || (entry & zero_cluster);
    if (!data) {
        data = allocate_cluster();
        if (!data)
            return false;
    } else if ((entry & zero_cluster) && !file_.write(data, zeros_.data(), zeros_.size())) {
        return false;
    }
    if (!file_.write(data + within, source, count) || !file_.flush())
        return false;
    if (publish) {
        cached_l2_ = 0;
        if (!write_entry(table + l2_byte, data | copied))
            return false;
    }
    return true;
}

uint64_t Qcow2Backend::write(const void* buffer, uint64_t offset, uint64_t length) {
    if (read_only_ || write_failed_ || offset >= size_)
        return 0;
    length = std::min(length, size_ - offset);
    auto* source = static_cast<const uint8_t*>(buffer);
    uint64_t done = 0;
    while (done < length) {
        const uint64_t position = offset + done;
        const size_t count = size_t(std::min(length - done, cluster_size_ - position % cluster_size_));
        if (!write_chunk(source + done, position, count)) {
            write_failed_ = true;
            break;
        }
        done += count;
    }
    return done;
}

} // namespace

std::unique_ptr<ImgFileBackend> make_qcow2_backend(bool read_only) {
    return std::make_unique<Qcow2Backend>(read_only);
}

bool qcow2_create(const std::string& img_path, uint64_t size_bytes) {
    if (!size_bytes || size_bytes > max_disk_size)
        return false;
    size_bytes = round_up(size_bytes, 512);
    constexpr uint32_t cluster_bits = 16;
    constexpr uint64_t cluster_size = 1ULL << cluster_bits;
    const uint32_t l1_entries = uint32_t(round_up(size_bytes, cluster_size * (cluster_size / 8)) /
                                          (cluster_size * (cluster_size / 8)));

    // Cluster 0: header; 1: refcount table; 2: first refcount block; 3: L1 table.
    std::vector<uint8_t> metadata(4 * cluster_size, 0);
    auto* header = metadata.data();
    WRITE_DWORD_BE_U(header, qcow_magic);
    WRITE_DWORD_BE_U(header + 4, 3);
    WRITE_DWORD_BE_U(header + 20, cluster_bits);
    WRITE_QWORD_BE_U(header + 24, size_bytes);
    WRITE_DWORD_BE_U(header + 36, l1_entries);
    WRITE_QWORD_BE_U(header + 40, 3 * cluster_size);
    WRITE_QWORD_BE_U(header + 48, cluster_size);
    WRITE_DWORD_BE_U(header + 56, 1);
    WRITE_DWORD_BE_U(header + 96, 4); // 2^4-bit refcounts
    WRITE_DWORD_BE_U(header + 100, 104);
    WRITE_QWORD_BE_U(header + cluster_size, 2 * cluster_size);
    for (size_t i = 0; i < 4; ++i)
        metadata[2 * cluster_size + i * 2 + 1] = 1;

    return create_disk_image_file(img_path, [&](std::FILE* out) {
        return std::fwrite(metadata.data(), metadata.size(), 1, out) == 1;
    });
}
