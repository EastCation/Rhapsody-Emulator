/*
DingusPPC - The Experimental PowerPC Macintosh emulator
Copyright (C) 2018-26 The DingusPPC Development Team
          (See CREDITS.MD for more details)

(You may also contact divingkxt or powermax2286 on Discord)

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program.  If not, see <https://www.gnu.org/licenses/>.
*/

#include <utils/imgfile.h>
#include <utils/diskimagefile.h>
#include <loguru.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <sstream>
#include <unordered_map>
#include <vector>

namespace {
inline std::filesystem::path u8_path(const std::string& s)
{
#if defined(__cpp_lib_char8_t)
    return std::filesystem::path(std::u8string(
        reinterpret_cast<const char8_t*>(s.data()), s.size()));
#else
    return std::filesystem::u8path(s);
#endif
}
} // namespace
#if !defined(_WIN32) && \
    (defined(__APPLE__) || defined(__linux__) || defined(__unix__))
#define DPPC_HAS_PRIVATE_MMAP 1
#include <cerrno>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

extern bool is_deterministic;

static std::unique_ptr<ImgFileBackend> make_imgfile_backend(const std::string& img_path,
                                                            bool read_only);

class ImgFile::Impl {
public:
    std::unique_ptr<ImgFileBackend> backend;
};

ImgFile::ImgFile(): impl(std::make_unique<Impl>())
{

}

ImgFile::~ImgFile() = default;

void ImgFile::swap(ImgFile& other) {
    impl.swap(other.impl);
}

bool ImgFile::open(const std::string& img_path, bool read_only)
{
    auto backend = make_imgfile_backend(img_path, read_only);
    if (!backend)
        return false;

    impl->backend = std::move(backend);
    return true;
}

void ImgFile::close()
{
    if (!impl->backend) {
        LOG_F(WARNING, "ImgFile::close before disk was opened, ignoring.");
        return;
    }
    impl->backend->close();
    impl->backend.reset();
}

uint64_t ImgFile::size() const
{
    if (!impl->backend) {
        LOG_F(WARNING, "ImgFile::size before disk was opened, ignoring.");
        return 0;
    }
    return impl->backend->size();
}

uint64_t ImgFile::read(void* buf, uint64_t offset, uint64_t length) const
{
    if (!impl->backend) {
        LOG_F(WARNING, "ImgFile::read before disk was opened, ignoring.");
        return 0;
    }
    return impl->backend->read(buf, offset, length);
}

uint64_t ImgFile::write(const void* buf, uint64_t offset, uint64_t length)
{
    if (!impl->backend) {
        LOG_F(WARNING, "ImgFile::write before disk was opened, ignoring.");
        return 0;
    }
    return impl->backend->write(buf, offset, length);
}

class FileStreamBackend : public ImgFileBackend {
public:
    explicit FileStreamBackend(bool read_only) : read_only(read_only) {}

    bool open(const std::string &img_path) override {
        auto mode = std::ios::in | std::ios::binary;
        if (!read_only)
            mode |= std::ios::out;
        stream = std::make_unique<std::fstream>(
            u8_path(img_path), mode);
        if (!stream->is_open())
            return false;

        stream->seekg(0, std::ios::end);
        file_size = stream->tellg();
        stream->clear();
        return stream->good();
    }

    void close() override {
        stream.reset();
    }

    uint64_t size() const override {
        return file_size;
    }

    uint64_t read(void *buf, uint64_t offset, uint64_t length) const override {
        stream->clear();
        stream->seekg(offset, std::ios::beg);
        stream->read(static_cast<char *>(buf), length);
        return stream->gcount();
    }

    uint64_t write(const void *buf, uint64_t offset, uint64_t length) override {
        stream->clear();
        stream->seekp(offset, std::ios::beg);
        stream->write(static_cast<const char *>(buf), length);
#if defined(WIN32) || defined(__APPLE__) || defined(__linux)
        stream->flush();
#endif
        if (!stream->good())
            return 0;

        file_size = std::max(file_size, offset + length);
        return length;
    }

private:
    bool read_only;
    mutable std::unique_ptr<std::fstream> stream;
    uint64_t file_size = 0;
};

class MemoryStreamBackend : public ImgFileBackend {
public:
    bool open(const std::string &img_path) override {
        std::ifstream file(u8_path(img_path), std::ios::in | std::ios::binary);
        if (!file)
            return false;

        stream = std::make_unique<std::stringstream>();
        *stream << file.rdbuf();
        stream->seekg(0, std::ios::end);
        file_size = stream->tellg();
        stream->clear();
        return stream->good();
    }

    void close() override {
        stream.reset();
    }

    uint64_t size() const override {
        return file_size;
    }

    uint64_t read(void *buf, uint64_t offset, uint64_t length) const override {
        stream->clear();
        stream->seekg(offset, std::ios::beg);
        stream->read(static_cast<char *>(buf), length);
        return stream->gcount();
    }

    uint64_t write(const void *buf, uint64_t offset, uint64_t length) override {
        stream->clear();
        stream->seekp(offset, std::ios::beg);
        stream->write(static_cast<const char *>(buf), length);
        return stream->good() ? length : 0;
    }

private:
    mutable std::unique_ptr<std::stringstream> stream;
    uint64_t file_size = 0;
};

#if DPPC_HAS_PRIVATE_MMAP
class PrivateMmapBackend : public ImgFileBackend {
public:
    ~PrivateMmapBackend() override {
        close();
    }

    bool open(const std::string &img_path) override {
        fd = ::open(img_path.c_str(), O_RDONLY);
        if (fd < 0)
            return false;

        struct stat st {};
        if (::fstat(fd, &st) < 0 || st.st_size <= 0) {
            close();
            return false;
        }

        file_size = st.st_size;

        void *addr = ::mmap(nullptr, file_size, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
        if (addr == MAP_FAILED) {
            LOG_F(WARNING, "Private mmap failed: %s", std::strerror(errno));
            mapping = nullptr;
            close();
            return false;
        }

        mapping = static_cast<uint8_t *>(addr);
        return true;
    }

    void close() override {
        if (mapping) {
            ::munmap(mapping, file_size);
            mapping = nullptr;
        }
        if (fd >= 0) {
            ::close(fd);
            fd = -1;
        }
    }

    uint64_t size() const override {
        return file_size;
    }

    uint64_t read(void *buf, uint64_t offset, uint64_t length) const override {
        std::memcpy(buf, mapping + offset, length);
        return length;
    }

    uint64_t write(const void *buf, uint64_t offset, uint64_t length) override {
        std::memcpy(mapping + offset, buf, length);
        return length;
    }

private:
    int fd = -1;
    uint8_t *mapping = nullptr;
    uint64_t file_size = 0;
};
#endif

// ---------------------------------------------------------------------------
// Microsoft Virtual Hard Disk (VHD) support
//
// Dynamic VHD images are sparse: only blocks that have been written occupy
// space in the host file. This lets a 2 GB Macintosh disk use only a few tens
// of megabytes on the host until the guest actually writes data.
// ---------------------------------------------------------------------------

static uint32_t vhd_get_be32(const uint8_t *p) {
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) |
           (uint32_t(p[2]) << 8)  |  uint32_t(p[3]);
}

static uint64_t vhd_get_be64(const uint8_t *p) {
    return (uint64_t(vhd_get_be32(p)) << 32) | vhd_get_be32(p + 4);
}

static void vhd_put_be32(uint8_t *p, uint32_t v) {
    p[0] = uint8_t(v >> 24); p[1] = uint8_t(v >> 16);
    p[2] = uint8_t(v >> 8);  p[3] = uint8_t(v);
}

static void vhd_put_be64(uint8_t *p, uint64_t v) {
    vhd_put_be32(p, uint32_t(v >> 32));
    vhd_put_be32(p + 4, uint32_t(v));
}

static uint32_t vhd_checksum(const uint8_t *buf, size_t len) {
    uint32_t sum = 0;
    for (size_t i = 0; i < len; i++)
        sum += buf[i];
    return ~sum;
}

static uint64_t vhd_align_up(uint64_t v, uint64_t a) {
    return ((v + a - 1) / a) * a;
}

static void vhd_calc_geometry(uint64_t size_bytes, uint16_t &cyl,
                              uint8_t &heads, uint8_t &spt) {
    uint64_t total_sectors = size_bytes / 512;
    if (total_sectors > 65535ULL * 16 * 255) {
        spt = 16; heads = 255;
    } else if (total_sectors >= 1024ULL * 16 * 63) {
        spt = 63; heads = 16;
    } else if (total_sectors >= 1024ULL * 8 * 63) {
        spt = 63; heads = 8;
    } else if (total_sectors >= 1024ULL * 4 * 63) {
        spt = 63; heads = 4;
    } else {
        spt = 17; heads = 4;
    }
    uint64_t c = total_sectors / (uint64_t(spt) * heads);
    if (c > 65535) c = 65535;
    cyl = uint16_t(c);
}

class DynamicVhdBackend : public ImgFileBackend {
public:
    explicit DynamicVhdBackend(bool read_only) : read_only(read_only) {}

    bool open(const std::string &img_path) override;
    void close() override { file.close(); }

    uint64_t size() const override { return virtual_size; }

    uint64_t read(void *buf, uint64_t offset, uint64_t length) const override;
    uint64_t write(const void *buf, uint64_t offset, uint64_t length) override;

private:
    bool load_bitmap(uint32_t idx) const;
    bool sector_present(uint32_t sector) const;
    bool ensure_block(uint32_t idx);

    DiskImageFile file;
    uint8_t  footer[512] = {};
    uint64_t virtual_size = 0;
    uint64_t table_offset = 0;
    uint32_t block_size = 0;
    uint32_t sectors_per_block = 0;
    uint32_t bitmap_size = 0;
    bool     fixed = false;
    bool     read_only;
    bool     write_failed = false;
    std::vector<uint32_t> bat;
    mutable uint32_t bitmap_block = UINT32_MAX;
    mutable std::vector<uint8_t> bitmap;
};

// Deterministic execution sees guest writes without touching the sparse image.
class PrivateDiskBackend : public ImgFileBackend {
public:
    explicit PrivateDiskBackend(std::unique_ptr<ImgFileBackend> image)
        : image(std::move(image)) {}

    bool open(const std::string& path) override { return image->open(path); }
    void close() override { image->close(); }
    uint64_t size() const override { return image->size(); }

    uint64_t read(void* buffer, uint64_t offset, uint64_t length) const override {
        const uint64_t count = image->read(buffer, offset, length);
        auto* dest = static_cast<uint8_t*>(buffer);
        for (uint64_t done = 0; done < count;) {
            const uint64_t position = offset + done;
            const size_t within = position % 512;
            const size_t chunk = size_t(std::min<uint64_t>(count - done, 512 - within));
            const auto sector = sectors.find(position / 512);
            if (sector != sectors.end())
                std::memcpy(dest + done, sector->second.data() + within, chunk);
            done += chunk;
        }
        return count;
    }

    uint64_t write(const void* buffer, uint64_t offset, uint64_t length) override {
        if (offset >= size())
            return 0;
        length = std::min(length, size() - offset);
        auto* source = static_cast<const uint8_t*>(buffer);
        uint64_t done = 0;
        while (done < length) {
            const uint64_t position = offset + done;
            const size_t within = position % 512;
            const size_t chunk = size_t(std::min<uint64_t>(length - done, 512 - within));
            const uint64_t index = position / 512;
            auto [sector, inserted] = sectors.try_emplace(index);
            if (inserted && chunk != 512 && image->read(sector->second.data(), index * 512, 512) != 512) {
                sectors.erase(sector);
                break;
            }
            std::memcpy(sector->second.data() + within, source + done, chunk);
            done += chunk;
        }
        return done;
    }

private:
    std::unique_ptr<ImgFileBackend> image;
    std::unordered_map<uint64_t, std::array<uint8_t, 512>> sectors;
};

bool DynamicVhdBackend::open(const std::string &img_path) {
    if (!file.open(img_path, read_only) || file.size() < sizeof(footer))
        return false;

    const uint64_t footer_pos = file.size() - sizeof(footer);
    if (!file.read(footer_pos, footer, sizeof(footer)) ||
        std::memcmp(footer, "conectix", 8) || !vhd_get_be64(footer + 48))
        return false;

    const uint32_t disk_type = vhd_get_be32(footer + 60);
    const uint64_t data_offset = vhd_get_be64(footer + 16);
    virtual_size = vhd_get_be64(footer + 48);
    if (virtual_size % 512)
        return false;
    if (disk_type == 2 && data_offset == UINT64_MAX) {
        fixed = true;
        return virtual_size <= footer_pos;
    }

    // The earlier PowerMac frontend wrote type 2 for sparse images it created.
    const bool legacy_dynamic = disk_type == 2 && data_offset == 512 &&
                                !std::memcmp(footer + 28, "pmac", 4);
    if (disk_type != 3 && !legacy_dynamic)
        return false;

    uint8_t header[1024];
    if (data_offset < 512 || !file.read(data_offset, header, sizeof(header)) ||
        std::memcmp(header, "cxsparse", 8))
        return false;

    table_offset = vhd_get_be64(header + 16);
    const uint32_t max_entries = vhd_get_be32(header + 28);
    block_size = vhd_get_be32(header + 32);
    const uint64_t table_size = vhd_align_up(uint64_t(max_entries) * 4, 512);
    if (block_size < 512 || block_size > 32 * 1024 * 1024 ||
        (block_size & (block_size - 1)) || max_entries > 2'097'152 ||
        !virtual_size || virtual_size > uint64_t(max_entries) * block_size ||
        table_offset % 512 || table_offset < data_offset + sizeof(header) ||
        table_offset > footer_pos || table_size > footer_pos - table_offset)
        return false;

    sectors_per_block = block_size / 512;
    bitmap_size = uint32_t(vhd_align_up((sectors_per_block + 7u) / 8u, 512));
    bitmap.resize(bitmap_size);

    bat.resize(max_entries);
    std::vector<uint8_t> raw(size_t(max_entries) * 4u);
    if (!file.read(table_offset, raw.data(), raw.size()))
        return false;
    std::vector<uint64_t> occupied;
    const uint64_t block_span = bitmap_size + uint64_t(block_size);
    for (uint32_t i = 0; i < max_entries; ++i) {
        bat[i] = vhd_get_be32(raw.data() + size_t(i) * 4);
        if (bat[i] == UINT32_MAX)
            continue;
        const uint64_t offset = uint64_t(bat[i]) * 512;
        if (offset < table_offset + table_size || offset > footer_pos ||
            block_span > footer_pos - offset)
            return false;
        occupied.push_back(offset);
    }
    std::sort(occupied.begin(), occupied.end());
    for (size_t i = 1; i < occupied.size(); ++i) {
        if (occupied[i] - occupied[i - 1] < block_span)
            return false;
    }
    return true;
}

bool DynamicVhdBackend::load_bitmap(uint32_t idx) const {
    if (bitmap_block == idx)
        return true;
    bitmap_block = UINT32_MAX;
    if (!file.read(uint64_t(bat[idx]) * 512, bitmap.data(), bitmap.size()))
        return false;
    bitmap_block = idx;
    return true;
}

bool DynamicVhdBackend::sector_present(uint32_t sector) const {
    return (bitmap[sector / 8] & (0x80 >> (sector % 8))) != 0;
}

uint64_t DynamicVhdBackend::read(void *buf, uint64_t offset,
                                  uint64_t length) const {
    length = std::min(length, virtual_size - std::min(virtual_size, offset));
    if (!length || fixed)
        return length && file.read(offset, buf, size_t(length)) ? length : 0;

    uint8_t *out = static_cast<uint8_t *>(buf);
    uint64_t done = 0;
    while (done < length) {
        const uint64_t cur = offset + done;
        const uint32_t blk = uint32_t(cur / block_size);
        const uint32_t in_block = uint32_t(cur % block_size);
        uint64_t chunk = std::min<uint64_t>(length - done, block_size - in_block);
        if (bat[blk] == UINT32_MAX) {
            std::memset(out + done, 0, size_t(chunk));
        } else {
            if (!load_bitmap(blk))
                break;
            const bool present = sector_present(in_block / 512);
            uint32_t end = (in_block / 512 + 1) * 512;
            while (end < in_block + chunk && sector_present(end / 512) == present)
                end += 512;
            chunk = std::min<uint64_t>(chunk, end - in_block);
            const uint64_t off = uint64_t(bat[blk]) * 512 + bitmap_size + in_block;
            if (!present)
                std::memset(out + done, 0, size_t(chunk));
            else if (!file.read(off, out + done, size_t(chunk)))
                break;
        }
        done += chunk;
    }

    return done;
}

uint64_t DynamicVhdBackend::write(const void *buf, uint64_t offset,
                                   uint64_t length) {
    if (read_only || write_failed)
        return 0;
    length = std::min(length, virtual_size - std::min(virtual_size, offset));
    if (!length || fixed)
        return length && file.write(offset, buf, size_t(length)) && file.flush() ? length : 0;

    const uint8_t *in = static_cast<const uint8_t *>(buf);
    uint64_t done = 0;
    while (done < length) {
        const uint64_t cur = offset + done;
        const uint32_t blk = uint32_t(cur / block_size);
        const uint32_t in_block = uint32_t(cur % block_size);
        if ((bat[blk] == UINT32_MAX && !ensure_block(blk)) || !load_bitmap(blk))
            break;

        const uint32_t chunk = uint32_t(std::min<uint64_t>(length - done, block_size - in_block));
        const uint64_t block_offset = uint64_t(bat[blk]) * 512;
        const uint64_t data_offset = block_offset + bitmap_size;
        const uint32_t end = in_block + chunk;
        const uint32_t first_sector = in_block / 512;
        const uint32_t last_sector = (end - 1) / 512;
        const uint8_t zero_sector[512]{};
        if (in_block % 512 && !sector_present(first_sector) &&
            !file.write(data_offset + uint64_t(first_sector) * 512, zero_sector, 512))
            break;
        if (end % 512 && !sector_present(last_sector) &&
            !file.write(data_offset + uint64_t(last_sector) * 512, zero_sector, 512))
            break;
        if (!file.write(data_offset + in_block, in + done, chunk))
            break;

        bool changed = false;
        for (uint32_t sector = first_sector; sector <= last_sector; ++sector) {
            changed |= !sector_present(sector);
            bitmap[sector / 8] |= uint8_t(0x80 >> (sector % 8));
        }
        if (changed && (!file.write(block_offset, bitmap.data(), bitmap.size()) || !file.flush())) {
            bitmap_block = UINT32_MAX;
            break;
        }
        done += chunk;
    }

    if (done && !file.flush()) {
        write_failed = true;
        return 0;
    }
    write_failed = done != length;
    return done;
}

bool DynamicVhdBackend::ensure_block(uint32_t idx) {
    // Write the replacement footer before overwriting the old one. Publish
    // the BAT slot only after the new (entirely unallocated) bitmap exists.
    const uint64_t block_pos = vhd_align_up(file.size() - 512, 512);
    const uint64_t new_footer = block_pos + bitmap_size + block_size;
    if (block_pos / 512 >= UINT32_MAX || new_footer / 512 >= UINT32_MAX)
        return false;

    std::vector<uint8_t> empty_bitmap(bitmap_size, 0);
    if (!file.write(new_footer, footer, sizeof(footer)) || !file.flush() ||
        !file.write(block_pos, empty_bitmap.data(), empty_bitmap.size()) || !file.flush())
        return false;

    const uint32_t sector = uint32_t(block_pos / 512);
    uint8_t entry[4];
    vhd_put_be32(entry, sector);
    if (!file.write(table_offset + uint64_t(idx) * 4, entry, sizeof(entry)) || !file.flush())
        return false;
    bat[idx] = sector;
    return true;
}

bool vhd_create_dynamic(const std::string &img_path, uint64_t size_bytes) {
    if (!size_bytes || size_bytes > (2040ULL << 30))
        return false;
    size_bytes = (size_bytes + 511) & ~uint64_t(511);

    const uint32_t block_size = 2u * 1024u * 1024u;
    const uint32_t max_entries = uint32_t((size_bytes + block_size - 1) / block_size);
    const uint32_t bat_padded = uint32_t(vhd_align_up(uint64_t(max_entries) * 4u, 512));
    const uint64_t table_offset = 1536;

    uint8_t footer[512] = {};
    std::memcpy(footer, "conectix", 8);
    vhd_put_be32(footer + 8, 0x00000002);       // features: reserved
    vhd_put_be32(footer + 12, 0x00010000);      // file format version
    vhd_put_be64(footer + 16, 512);             // data offset (dynamic header)
    uint32_t ts = uint32_t(std::time(nullptr) - 946684800ULL); // since 2000-01-01
    vhd_put_be32(footer + 24, ts);
    std::memcpy(footer + 28, "rhap", 4);        // creator application
    vhd_put_be32(footer + 32, 0x00010000);      // creator version
    std::memcpy(footer + 36, "Wi2k", 4);        // creator host OS
    vhd_put_be64(footer + 40, size_bytes);      // original size
    vhd_put_be64(footer + 48, size_bytes);      // current size

    uint16_t cyl; uint8_t heads, spt;
    vhd_calc_geometry(size_bytes, cyl, heads, spt);
    footer[56] = uint8_t(cyl >> 8);
    footer[57] = uint8_t(cyl);
    footer[58] = heads;
    footer[59] = spt;
    vhd_put_be32(footer + 60, 3);               // dynamic disk

    std::random_device rd;
    for (int i = 0; i < 16; i++)
        footer[68 + i] = uint8_t(rd());
    footer[84] = 0;                             // saved state
    vhd_put_be32(footer + 64, 0);
    vhd_put_be32(footer + 64, vhd_checksum(footer, 512));

    uint8_t header[1024] = {};
    std::memcpy(header, "cxsparse", 8);
    vhd_put_be64(header + 8, 0xFFFFFFFFFFFFFFFFULL);
    vhd_put_be64(header + 16, table_offset);
    vhd_put_be32(header + 24, 0x00010000);
    vhd_put_be32(header + 28, max_entries);
    vhd_put_be32(header + 32, block_size);
    vhd_put_be32(header + 36, 0);
    vhd_put_be32(header + 36, vhd_checksum(header, 1024));

    std::vector<uint8_t> bat(bat_padded, 0xFF);

    return create_disk_image_file(img_path, [&](std::FILE* out) {
        return std::fwrite(footer, sizeof(footer), 1, out) == 1 &&
               std::fwrite(header, sizeof(header), 1, out) == 1 &&
               std::fwrite(bat.data(), bat.size(), 1, out) == 1 &&
               std::fwrite(footer, sizeof(footer), 1, out) == 1;
    });
}

static std::unique_ptr<ImgFileBackend> make_imgfile_backend(const std::string& img_path,
                                                            bool read_only) {
    const auto path = u8_path(img_path);
    auto ext = path.extension().u8string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                    [](unsigned char c) { return char8_t(std::tolower(c)); });
    std::unique_ptr<ImgFileBackend> backend;

    bool vhd = ext == u8".vhd";
    bool qcow2 = ext == u8".qcow2" || ext == u8".qcow";
    if (!vhd && !qcow2) {
        std::ifstream probe(path, std::ios::binary);
        char magic[8];
        if (!probe.read(magic, sizeof(magic))) {
            if (!probe.is_open())
                return nullptr;
        } else {
            qcow2 = std::memcmp(magic, "QFI\xfb", 4) == 0;
            vhd = std::memcmp(magic, "conectix", 8) == 0;
            if (!vhd && !qcow2 && probe.seekg(-512, std::ios::end).read(magic, sizeof(magic)))
                vhd = std::memcmp(magic, "conectix", 8) == 0;
        }
    }
    if (vhd || qcow2) {
        // Never let a failed container open fall through to a writable raw
        // handle; the guest would see and overwrite the container metadata.
        if (vhd)
            backend = std::make_unique<DynamicVhdBackend>(read_only || is_deterministic);
        else
            backend = make_qcow2_backend(read_only || is_deterministic);
        if (is_deterministic && !read_only)
            backend = std::make_unique<PrivateDiskBackend>(std::move(backend));
        if (backend->open(img_path))
            return backend;
        LOG_F(ERROR, "Unsupported or inaccessible disk image: %s", img_path.c_str());
        return nullptr;
    }

    if (is_deterministic && !read_only) {
#if DPPC_HAS_PRIVATE_MMAP
        backend = std::make_unique<PrivateMmapBackend>();
        if (backend->open(img_path))
            return backend;
        // Intentional fallthrough to MemoryStreamBackend if mmap fails.
#else
        backend = std::make_unique<MemoryStreamBackend>();
#endif
    } else {
        backend = std::make_unique<FileStreamBackend>(read_only);
    }

    if (!backend->open(img_path)) {
        return nullptr;
    }

    return backend;
}
