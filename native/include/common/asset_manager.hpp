// Copyright (C) 2017-2026 Chris Liebert

#ifndef _ASSET_MANAGER_HPP_
#define _ASSET_MANAGER_HPP_

#include "common/log.h"
#include <cassert>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <string>
#include <string_view>
#include <vector>

namespace droidgfxsim::asset_manager_detail {

inline constexpr uint64_t kMaxAssetBytes = 512ULL * 1024ULL * 1024ULL;
static_assert(kMaxAssetBytes <= static_cast<uint64_t>((std::numeric_limits<int>::max)()),
              "kMaxAssetBytes must fit in signed int");

inline bool isSafeAssetPath(std::string_view path) {
    if (path.empty()) return false;
    if (path.find('\0') != std::string_view::npos) return false;
    if (path.front() == '/' || path.front() == '\\') return false;
    if (path.back() == '/' || path.back() == '\\') return false;
    if (path.find(':') != std::string_view::npos) return false;

    bool has_non_dot_segment = false;
    size_t start = 0;
    while (start < path.size()) {
        const size_t sep = path.find_first_of("/\\", start);
        const std::string_view seg = (sep == std::string_view::npos)
            ? path.substr(start)
            : path.substr(start, sep - start);

        std::string_view trimmed = seg;
        while (!trimmed.empty() && (trimmed.back() == ' ' || trimmed.back() == '\t')) {
            trimmed.remove_suffix(1);
        }

        if (seg == ".." || trimmed == "..") {
            return false;
        }
        if (!trimmed.empty() && trimmed != ".") {
            has_non_dot_segment = true;
        }
        if (sep == std::string_view::npos) {
            break;
        }
        start = sep + 1;
    }
    return has_non_dot_segment;
}

inline bool isSafeAssetPath(const char* path) {
    return path != nullptr && isSafeAssetPath(std::string_view(path));
}

} // namespace droidgfxsim::asset_manager_detail

#if defined(__ANDROID__)
    #include <android/asset_manager.h>
    #include <android/asset_manager_jni.h>
    class AssetManager {
        AAssetManager* mgr;

        static bool readExactAssetBytes(AAsset* file, void* dst, size_t byte_count) {
            size_t total_read = 0;
            char* out = static_cast<char*>(dst);
            while (total_read < byte_count) {
                const int bytes_read = AAsset_read(file, out + total_read, byte_count - total_read);
                if (bytes_read <= 0) {
                    return false;
                }
                total_read += static_cast<size_t>(bytes_read);
            }
            return true;
        }

    public:
        AssetManager(AAssetManager* _android_mgr) : mgr(_android_mgr) {}

        static bool isSafeAssetPath(const char* path) {
            return droidgfxsim::asset_manager_detail::isSafeAssetPath(path);
        }

        static bool isSafeAssetPath(std::string_view path) {
            return droidgfxsim::asset_manager_detail::isSafeAssetPath(path);
        }

        std::string loadTextFile(const char* path) {
            if (!mgr || !path || !isSafeAssetPath(path)) {
                LOGE("Rejected or invalid Android text asset path: %s", path ? path : "(null)");
                return "";
            }
            AAsset* file = AAssetManager_open(mgr, path, AASSET_MODE_BUFFER);
            if (!file) {
                LOGE("Failed to open Android asset: %s", path);
                return "";
            }
            const off_t raw_length = AAsset_getLength(file);
            if (raw_length < 0 ||
                static_cast<uint64_t>(raw_length) > droidgfxsim::asset_manager_detail::kMaxAssetBytes) {
                LOGE("Invalid Android text asset size for %s (size=%lld)",
                     path, static_cast<long long>(raw_length));
                AAsset_close(file);
                return "";
            }
            if (raw_length == 0) {
                AAsset_close(file);
                return "";
            }
            const size_t file_length = static_cast<size_t>(raw_length);
            std::string buffer(file_length, '\0');
            if (!readExactAssetBytes(file, buffer.data(), file_length)) {
                LOGE("Failed or short read on Android text asset: %s", path);
                AAsset_close(file);
                return "";
            }
            AAsset_close(file);
            return buffer;
        }

        char* loadTextChars(const char* path) {
            if (!mgr || !path || !isSafeAssetPath(path)) {
                LOGE("Rejected or invalid Android text asset path: %s", path ? path : "(null)");
                return nullptr;
            }
            AAsset* file = AAssetManager_open(mgr, path, AASSET_MODE_BUFFER);
            if (!file) return nullptr;
            const off_t raw_length = AAsset_getLength(file);
            if (raw_length < 0 ||
                static_cast<uint64_t>(raw_length) > droidgfxsim::asset_manager_detail::kMaxAssetBytes) {
                LOGE("Invalid Android text chars asset size for %s (size=%lld)",
                     path, static_cast<long long>(raw_length));
                AAsset_close(file);
                return nullptr;
            }
            const size_t file_length = static_cast<size_t>(raw_length);
            char* fileContent = new (std::nothrow) char[file_length + 1];
            if (!fileContent) {
                AAsset_close(file);
                return nullptr;
            }
            if (!readExactAssetBytes(file, fileContent, file_length)) {
                LOGE("Failed or short read on Android text chars asset: %s", path);
                delete[] fileContent;
                AAsset_close(file);
                return nullptr;
            }
            AAsset_close(file);
            fileContent[file_length] = '\0';
            return fileContent;
        }

        unsigned char* loadBinaryFile(const char* filename, size_t& file_length) {
            file_length = 0;
            if (!mgr || !filename || !isSafeAssetPath(filename)) {
                LOGE("Rejected or invalid Android binary asset path: %s", filename ? filename : "(null)");
                return nullptr;
            }
            AAsset* file = AAssetManager_open(mgr, filename, AASSET_MODE_BUFFER);
            if (!file) return nullptr;
            const off_t raw_length = AAsset_getLength(file);
            if (raw_length <= 0 ||
                static_cast<uint64_t>(raw_length) > droidgfxsim::asset_manager_detail::kMaxAssetBytes) {
                AAsset_close(file);
                return nullptr;
            }
            const size_t byte_count = static_cast<size_t>(raw_length);
            unsigned char* file_bytes = new (std::nothrow) unsigned char[byte_count];
            if (!file_bytes) {
                AAsset_close(file);
                return nullptr;
            }
            if (!readExactAssetBytes(file, file_bytes, byte_count)) {
                LOGE("Failed or short read on Android binary asset: %s", filename);
                delete[] file_bytes;
                file_length = 0;
                AAsset_close(file);
                return nullptr;
            }
            AAsset_close(file);
            file_length = byte_count;
            return file_bytes;
        }
    };

#elif defined(DESKTOP_APP) || !defined(__ANDROID__)
#include <fstream>
#include <iostream>
#include <sstream>

class AssetManager {
private:
    std::string resolvePath(const std::string& path) const {
        if (!isSafeAssetPath(path)) return "";
        // 1. Direct path check
        {
            std::ifstream f(path, std::ios::binary);
            if (f.good()) return path;
        }
        // 2. Relative fallbacks
        const std::string candidates[] = {
            "app/src/main/assets/" + path,
            "../app/src/main/assets/" + path,
            "../../app/src/main/assets/" + path,
            "assets/" + path,
            "../assets/" + path
        };
        for (const auto& c : candidates) {
            std::ifstream f(c, std::ios::binary);
            if (f.good()) return c;
        }
        return path;
    }

public:
    static bool isSafeAssetPath(const char* path) {
        return droidgfxsim::asset_manager_detail::isSafeAssetPath(path);
    }

    static bool isSafeAssetPath(std::string_view path) {
        return droidgfxsim::asset_manager_detail::isSafeAssetPath(path);
    }

    std::string loadTextFile(const char* filename) {
        if (!filename || !isSafeAssetPath(filename)) {
            LOGE("Rejected unsafe text asset path: %s", filename ? filename : "(null)");
            return "";
        }
        std::string resolved = resolvePath(filename);
        if (resolved.empty()) {
            return "";
        }
        std::ifstream filestream(resolved, std::ios::in);
        if (!filestream.is_open()) {
            LOGE("Unable to open text file: %s (resolved: %s)", filename, resolved.c_str());
            return "";
        }
        std::stringstream ss;
        ss << filestream.rdbuf();
        if (filestream.bad()) {
            LOGE("Error reading text file: %s (resolved: %s)", filename, resolved.c_str());
            return "";
        }
        return ss.str();
    }

    char* loadTextChars(const char* path) {
        if (!path || !isSafeAssetPath(path)) {
            LOGE("Rejected unsafe text asset path: %s", path ? path : "(null)");
            return nullptr;
        }
        std::string resolved = resolvePath(path);
        if (resolved.empty()) {
            return nullptr;
        }
        std::ifstream filestream(resolved, std::ios::in);
        if (!filestream.is_open()) {
            LOGE("Unable to open text file: %s (resolved: %s)", path, resolved.c_str());
            return nullptr;
        }
        std::stringstream ss;
        ss << filestream.rdbuf();
        if (filestream.bad()) {
            LOGE("Error reading text file: %s (resolved: %s)", path, resolved.c_str());
            return nullptr;
        }
        std::string content = ss.str();
        if (content.size() > droidgfxsim::asset_manager_detail::kMaxAssetBytes) {
            LOGE("Text asset exceeds maximum allowed size: %s", path);
            return nullptr;
        }
        char* file_contents = new (std::nothrow) char[content.size() + 1];
        if (!file_contents) {
            LOGE("Out of memory loading text file: %s", path);
            return nullptr;
        }
        std::memcpy(file_contents, content.c_str(), content.size() + 1);
        return file_contents;
    }

    unsigned char* loadBinaryFile(const char* filename, size_t& file_length) {
        file_length = 0;
        if (!filename || !isSafeAssetPath(filename)) {
            LOGE("Rejected unsafe binary asset path: %s", filename ? filename : "(null)");
            return nullptr;
        }
        std::string resolved = resolvePath(filename);
        if (resolved.empty()) {
            return nullptr;
        }
        std::ifstream filestream(resolved, std::ios::in | std::ios::binary);
        if (!filestream.is_open()) {
            LOGE("Unable to open binary file: %s (resolved: %s)", filename, resolved.c_str());
            return nullptr;
        }
        filestream.seekg(0, std::ios::end);
        const std::streamoff raw_size = filestream.tellg();
        if (!filestream.good() ||
            raw_size <= 0 ||
            static_cast<uint64_t>(raw_size) > droidgfxsim::asset_manager_detail::kMaxAssetBytes) {
            LOGE("Invalid or unsupported binary file size for %s (size=%lld)",
                 filename, static_cast<long long>(raw_size));
            filestream.close();
            return nullptr;
        }
        const size_t byte_count = static_cast<size_t>(raw_size);
        filestream.seekg(0, std::ios::beg);
        if (!filestream.good()) {
            LOGE("Failed to rewind binary file: %s", filename);
            filestream.close();
            return nullptr;
        }
        unsigned char* file_contents = new (std::nothrow) unsigned char[byte_count];
        if (!file_contents) {
            LOGE("Out of memory allocating %zu bytes for binary file: %s", byte_count, filename);
            filestream.close();
            return nullptr;
        }
        filestream.read(reinterpret_cast<char*>(file_contents), static_cast<std::streamsize>(byte_count));
        if ((!filestream && !filestream.eof()) ||
            filestream.gcount() != static_cast<std::streamsize>(raw_size)) {
            LOGE("Short or failed read on binary file: %s (expected=%lld, read=%lld)",
                 filename,
                 static_cast<long long>(raw_size),
                 static_cast<long long>(filestream.gcount()));
            delete[] file_contents;
            file_length = 0;
            filestream.close();
            return nullptr;
        }
        filestream.close();
        file_length = byte_count;
        return file_contents;
    }
};

#endif

#endif // _ASSET_MANAGER_HPP_
