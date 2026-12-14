#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <sddl.h>

#include <cstdint>

namespace wubi::ipc {

constexpr wchar_t kSharedModeName[] = L"Local\\UdonWubi86_ModeState";
constexpr uint32_t kSharedModeMagic = 0x55444D31u; // 'UDM1'

struct SharedModeData {
    volatile LONG magic;
    volatile LONG chinese_mode;
    volatile LONG caps_lock;
    volatile LONG seq;
};

class SharedModeWriter {
public:
    ~SharedModeWriter() { close(); }

    bool init(bool initial_chinese_mode, bool initial_caps_lock = false, const wchar_t* name = kSharedModeName) {
        close();

        PSECURITY_DESCRIPTOR pSD = nullptr;
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
                L"D:(A;;GRGW;;;WD)(A;;GR;;;AC)S:(ML;;NW;;;LW)",
                SDDL_REVISION_1,
                &pSD,
                nullptr)) {
            ConvertStringSecurityDescriptorToSecurityDescriptorW(
                L"D:(A;;GRGW;;;WD)(A;;GR;;;AC)",
                SDDL_REVISION_1,
                &pSD,
                nullptr);
        }

        SECURITY_ATTRIBUTES sa{};
        sa.nLength = sizeof(sa);
        sa.lpSecurityDescriptor = pSD;
        sa.bInheritHandle = FALSE;

        map_ = CreateFileMappingW(
            INVALID_HANDLE_VALUE,
            pSD ? &sa : nullptr,
            PAGE_READWRITE,
            0,
            sizeof(SharedModeData),
            name);
        if (pSD) {
            LocalFree(pSD);
        }
        if (!map_) {
            return false;
        }

        view_ = static_cast<SharedModeData*>(
            MapViewOfFile(map_, FILE_MAP_WRITE, 0, 0, sizeof(SharedModeData)));
        if (!view_) {
            CloseHandle(map_);
            map_ = nullptr;
            return false;
        }

        InterlockedExchange(&view_->chinese_mode, initial_chinese_mode ? 1 : 0);
        InterlockedExchange(&view_->caps_lock, initial_caps_lock ? 1 : 0);
        InterlockedExchange(&view_->seq, 1);
        InterlockedExchange(&view_->magic, static_cast<LONG>(kSharedModeMagic));
        return true;
    }

    void update(bool chinese_mode, bool caps_lock) {
        if (!view_) {
            return;
        }
        InterlockedExchange(&view_->chinese_mode, chinese_mode ? 1 : 0);
        InterlockedExchange(&view_->caps_lock, caps_lock ? 1 : 0);
        InterlockedIncrement(&view_->seq);
    }

    void close() {
        if (view_) {
            UnmapViewOfFile(view_);
            view_ = nullptr;
        }
        if (map_) {
            CloseHandle(map_);
            map_ = nullptr;
        }
    }

private:
    HANDLE map_ = nullptr;
    SharedModeData* view_ = nullptr;
};

class SharedModeReader {
public:
    ~SharedModeReader() { close(); }

    bool read(bool& chinese_mode, uint32_t& seq, const wchar_t* name = kSharedModeName) {
        if (!view_) {
            const ULONGLONG now = GetTickCount64();
            if (last_fail_tick_ != 0 && now - last_fail_tick_ < 2000) {
                return false;
            }
            map_ = OpenFileMappingW(FILE_MAP_READ, FALSE, name);
            if (!map_) {
                last_fail_tick_ = now;
                return false;
            }
            view_ = static_cast<const SharedModeData*>(
                MapViewOfFile(map_, FILE_MAP_READ, 0, 0, sizeof(SharedModeData)));
            if (!view_) {
                CloseHandle(map_);
                map_ = nullptr;
                last_fail_tick_ = now;
                return false;
            }
            last_fail_tick_ = 0;
        }

        MemoryBarrier();
        if (static_cast<uint32_t>(view_->magic) != kSharedModeMagic) {
            return false;
        }
        chinese_mode = (view_->chinese_mode != 0);
        seq = static_cast<uint32_t>(view_->seq);
        return true;
    }

    void close() {
        if (view_) {
            UnmapViewOfFile(view_);
            view_ = nullptr;
        }
        if (map_) {
            CloseHandle(map_);
            map_ = nullptr;
        }
        last_fail_tick_ = 0;
    }

private:
    HANDLE map_ = nullptr;
    const SharedModeData* view_ = nullptr;
    ULONGLONG last_fail_tick_ = 0;
};

} // namespace wubi::ipc
