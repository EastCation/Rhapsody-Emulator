/* Host file access for sparse disk images. SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef DISKIMAGEFILE_H
#define DISKIMAGEFILE_H

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>

#ifdef _WIN32
#include <share.h>
#else
#include <sys/file.h>
#endif

class ImgFileBackend {
public:
    virtual ~ImgFileBackend() = default;
    virtual bool open(const std::string& path) = 0;
    virtual void close() = 0;
    virtual uint64_t size() const = 0;
    virtual uint64_t read(void* buffer, uint64_t offset, uint64_t length) const = 0;
    virtual uint64_t write(const void* buffer, uint64_t offset, uint64_t length) = 0;
};

class DiskImageFile {
public:
    bool open(const std::string& path, bool read_only) {
        const auto native = std::filesystem::u8path(path);
#ifdef _WIN32
        file_.reset(_wfsopen(native.c_str(), read_only ? L"rb" : L"r+b",
                             read_only ? _SH_DENYNO : _SH_DENYWR));
        if (!file_ || _fseeki64(file_.get(), 0, SEEK_END) != 0)
            return false;
        const auto end = _ftelli64(file_.get());
#else
        file_.reset(std::fopen(native.c_str(), read_only ? "rb" : "r+b"));
        if (!file_ || (!read_only && flock(fileno(file_.get()), LOCK_EX | LOCK_NB) != 0) ||
            fseeko(file_.get(), 0, SEEK_END) != 0)
            return false;
        const auto end = ftello(file_.get());
#endif
        if (end < 0)
            return false;
        size_ = uint64_t(end);
        return true;
    }

    void close() { file_.reset(); }
    uint64_t size() const { return size_; }

    bool contains(uint64_t offset, uint64_t length) const {
        return offset <= size_ && length <= size_ - offset;
    }

    bool read(uint64_t offset, void* buffer, size_t length) const {
        return contains(offset, length) && seek(offset) &&
               std::fread(buffer, 1, length, file_.get()) == length;
    }

    bool write(uint64_t offset, const void* buffer, size_t length) {
        if (offset > uint64_t(INT64_MAX) || length > uint64_t(INT64_MAX) - offset ||
            !seek(offset) || std::fwrite(buffer, 1, length, file_.get()) != length)
            return false;
        size_ = std::max(size_, offset + length);
        return true;
    }

    bool flush() { return std::fflush(file_.get()) == 0; }

private:
    bool seek(uint64_t offset) const {
        std::clearerr(file_.get());
#ifdef _WIN32
        return _fseeki64(file_.get(), int64_t(offset), SEEK_SET) == 0;
#else
        return fseeko(file_.get(), int64_t(offset), SEEK_SET) == 0;
#endif
    }

    std::unique_ptr<std::FILE, decltype(&std::fclose)> file_{nullptr, &std::fclose};
    uint64_t size_ = 0;
};

// Exclusive creation prevents accidental truncation of an existing guest disk.
template<typename WriteHeader>
bool create_disk_image_file(const std::string& path, WriteHeader write_header) {
    const auto native = std::filesystem::u8path(path);
#ifdef _WIN32
    auto* file = _wfopen(native.c_str(), L"wbx");
#else
    auto* file = std::fopen(native.c_str(), "wbx");
#endif
    if (!file)
        return false;
    const bool written = write_header(file);
    const bool closed = std::fclose(file) == 0;
    if (!written || !closed) {
        std::error_code error;
        std::filesystem::remove(native, error);
    }
    return written && closed;
}

std::unique_ptr<ImgFileBackend> make_qcow2_backend(bool read_only);

#endif
