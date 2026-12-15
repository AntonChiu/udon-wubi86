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
constexpr LONG kSharedModeExtVersion = 2;

struct SharedModeData {
    volatile LONG magic;           // offset 0 ('UDM1')
    volatile LONG chinese_mode;    // offset 4
    volatile LONG caps_lock;       // offset 8
    volatile LONG seq;             // offset 12
    volatile LONG ext_version;     // offset 16 (>=2 means extended fields valid)
    volatile LONG chinese_punct;   // offset 20
    volatile LONG smart_num_punct; // offset 24
    volatile LONG page_size;       // offset 28
};

class SharedModeWriter {
public:
    ~SharedModeWriter() { close(); }

    bool init(bool initial_chinese_mode,
              bool initial_caps_lock,
              const wchar_t* name) {
        return init(initial_chinese_mode, initial_caps_lock, true, true, 5, name);
    }

    bool init(bool initial_chinese_mode,
              bool initial_caps_lock = false,
              bool initial_chinese_punct = true,
              bool initial_smart_num_punct = true,
              uint32_t initial_page_size = 5,
              const wchar_t* name = kSharedModeName) {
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
        InterlockedExchange(&view_->ext_version, kSharedModeExtVersion);
        InterlockedExchange(&view_->chinese_punct, initial_chinese_punct ? 1 : 0);
        InterlockedExchange(&view_->smart_num_punct, initial_smart_num_punct ? 1 : 0);
        InterlockedExchange(&view_->page_size, static_cast<LONG>(initial_page_size));
        InterlockedExchange(&view_->magic, static_cast<LONG>(kSharedModeMagic));
        return true;
    }

    void update(bool chinese_mode,
                bool caps_lock,
                bool chinese_punct = true,
                bool smart_num_punct = true,
                uint32_t page_size = 5) {
        if (!view_) {
            return;
        }
        InterlockedExchange(&view_->chinese_mode, chinese_mode ? 1 : 0);
        InterlockedExchange(&view_->caps_lock, caps_lock ? 1 : 0);
        InterlockedExchange(&view_->ext_version, kSharedModeExtVersion);
        InterlockedExchange(&view_->chinese_punct, chinese_punct ? 1 : 0);
        InterlockedExchange(&view_->smart_num_punct, smart_num_punct ? 1 : 0);
        InterlockedExchange(&view_->page_size, static_cast<LONG>(page_size));
        InterlockedIncrement(&view_->seq);
    }

    void close() {
        if (view_) {
            InterlockedExchange(&view_->magic, 0);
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
    struct ModeSnapshot {
        bool chinese_mode = true;
        bool caps_lock = false;
        bool chinese_punct = true;
        bool smart_num_punct = true;
        uint32_t page_size = 5;
        uint32_t seq = 0;
    };

    ~SharedModeReader() { close(); }

    bool read(bool& chinese_mode, uint32_t& seq, const wchar_t* name = kSharedModeName) {
        ModeSnapshot snap;
        if (!read_snapshot(snap, name)) {
            return false;
        }
        chinese_mode = snap.chinese_mode;
        seq = snap.seq;
        return true;
    }

    bool read_snapshot(ModeSnapshot& out, const wchar_t* name = kSharedModeName) {
        for (int attempt = 0; attempt < 2; ++attempt) {
            if (!view_) {
                const ULONGLONG now = GetTickCount64();
                if (fail_streak_ >= 2 && last_fail_tick_ != 0 && now - last_fail_tick_ < 250) {
                    return false;
                }
                map_ = OpenFileMappingW(FILE_MAP_READ, FALSE, name);
                if (!map_) {
                    ++fail_streak_;
                    last_fail_tick_ = now;
                    return false;
                }
                view_ = static_cast<const SharedModeData*>(
                    MapViewOfFile(map_, FILE_MAP_READ, 0, 0, sizeof(SharedModeData)));
                if (!view_) {
                    CloseHandle(map_);
                    map_ = nullptr;
                    ++fail_streak_;
                    last_fail_tick_ = now;
                    return false;
                }
                fail_streak_ = 0;
                last_fail_tick_ = 0;
            }

            MemoryBarrier();
            if (static_cast<uint32_t>(view_->magic) != kSharedModeMagic) {
                close();
                continue;
            }
            out.chinese_mode = (view_->chinese_mode != 0);
            out.caps_lock = (view_->caps_lock != 0);
            out.seq = static_cast<uint32_t>(view_->seq);
            if (view_->ext_version >= kSharedModeExtVersion) {
                out.chinese_punct = (view_->chinese_punct != 0);
                out.smart_num_punct = (view_->smart_num_punct != 0);
                const LONG ps = view_->page_size;
                out.page_size = (ps >= 1 && ps <= 9) ? static_cast<uint32_t>(ps) : 5u;
            } else {
                out.chinese_punct = true;
                out.smart_num_punct = true;
                out.page_size = 5u;
            }
            return true;
        }
        return false;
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
        fail_streak_ = 0;
        last_fail_tick_ = 0;
    }

private:
    HANDLE map_ = nullptr;
    const SharedModeData* view_ = nullptr;
    ULONGLONG last_fail_tick_ = 0;
    uint32_t fail_streak_ = 0;
};

} // namespace wubi::ipc
