#include "ipc_client.hpp"

#include "../common/paths.hpp"

#include <filesystem>

namespace wubi::tsf {

bool IpcClient::send_request(const ipc::Request& req, ipc::Response& resp) {
    const auto wire_req = ipc::serialize_request(req);
    uint8_t resp_buf[8192]{};
    DWORD read_bytes = 0;

    BOOL ok = CallNamedPipeW(
        ipc::kPipeName,
        const_cast<uint8_t*>(wire_req.data()),
        static_cast<DWORD>(wire_req.size()),
        resp_buf,
        sizeof(resp_buf),
        &read_bytes,
        50);

    if (!ok) {
        const DWORD err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PIPE_BUSY) {
            maybe_launch_daemon();
            if (WaitNamedPipeW(ipc::kPipeName, 120)) {
                ok = CallNamedPipeW(
                    ipc::kPipeName,
                    const_cast<uint8_t*>(wire_req.data()),
                    static_cast<DWORD>(wire_req.size()),
                    resp_buf,
                    sizeof(resp_buf),
                    &read_bytes,
                    50);
            }
        }
    }

    if (!ok || read_bytes == 0) {
        return false;
    }
    return ipc::deserialize_response(resp_buf, read_bytes, resp);
}

void IpcClient::maybe_launch_daemon() {
    const ULONGLONG now = GetTickCount64();
    ULONGLONG prev = last_launch_tick_.load();
    if (now - prev < 3000) {
        return;
    }
    if (!last_launch_tick_.compare_exchange_strong(prev, now)) {
        return;
    }

    const auto dll_dir = win::get_module_dir(dll_module_);
    const auto daemon_path = dll_dir / L"Wubi86Daemon.exe";
    std::error_code ec;
    if (!std::filesystem::exists(daemon_path, ec)) {
        return;
    }

    std::wstring cmd = L"\"" + daemon_path.wstring() + L"\" --background";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(
            daemon_path.c_str(),
            cmd.data(),
            nullptr,
            nullptr,
            FALSE,
            DETACHED_PROCESS | CREATE_NO_WINDOW,
            nullptr,
            dll_dir.c_str(),
            &si,
            &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

} // namespace wubi::tsf
