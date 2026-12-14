#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "../common/ipc_protocol.hpp"

#include <atomic>

namespace wubi::tsf {

class IpcClient {
public:
    explicit IpcClient(HMODULE dll_module = nullptr) : dll_module_(dll_module) {}

    void set_module(HMODULE mod) noexcept { dll_module_ = mod; }
    bool send_request(const ipc::Request& req, ipc::Response& resp);

private:
    void maybe_launch_daemon();

    HMODULE dll_module_ = nullptr;
    std::atomic<ULONGLONG> last_launch_tick_{0};
};

} // namespace wubi::tsf
