#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <sddl.h>

#ifdef _MSC_VER
#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")
#endif

#include "../common/ipc_protocol.hpp"
#include "../common/paths.hpp"
#include "../common/shared_mode.hpp"
#include "candidate_window.hpp"
#include "status_bar.hpp"
#include "tray_and_manager.hpp"
#include "wubi/aux_dict.hpp"
#include "wubi/dict_format.hpp"
#include "wubi/engine.hpp"
#include "wubi/freq_store.hpp"
#include "wubi/user_dict.hpp"

#include <atomic>
#include <cstdio>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr wchar_t kSingleInstanceMutex[] = L"Local\\UdonWubi86_Daemon_Mutex";
constexpr wchar_t kShowManagerBroadcast[] = L"UdonWubi86_ShowManagerMsg";

struct DaemonState {
    wubi::BinaryDict dict;
    wubi::AuxDict aux_dict;
    wubi::UserDict user_dict;
    wubi::FreqStore freq_store;
    std::filesystem::path emoji_mru_path;
    std::unique_ptr<wubi::WubiEngine> engine;
    std::mutex mutex;
    HWND host_hwnd = nullptr;
    int caret_x = 0;
    int caret_y = 0;
    int caret_h = 22;
    wubi::KeyAction last_action;
    std::atomic<bool> running{true};
};

void persist_post_action(DaemonState& state, const wubi::KeyAction& act) {
    if (act.committed_emoji && !act.commit_text.empty()) {
        state.aux_dict.record_emoji_use(act.commit_text);
        if (!state.emoji_mru_path.empty()) {
            state.aux_dict.save_emoji_mru(state.emoji_mru_path);
        }
    }
    if (state.freq_store.is_dirty() && !state.freq_store.loaded_path().empty()) {
        state.freq_store.save(state.freq_store.loaded_path());
    }
}

wubi::ipc::Response action_to_response(const wubi::KeyAction& act) {
    wubi::ipc::Response resp;
    resp.ok = true;
    resp.consumed = act.consumed;
    resp.chinese_mode = act.chinese_mode;
    resp.chinese_punctuation = act.chinese_punctuation;
    resp.commit_text = act.commit_text;
    resp.preedit = act.preedit;
    resp.page_index = static_cast<uint32_t>(act.page_index);
    resp.total_pages = static_cast<uint32_t>(act.total_pages);
    resp.highlight_index = static_cast<uint32_t>(act.highlight_index);
    resp.status_toast = act.status_toast;
    resp.candidates.reserve(act.page_candidates.size());
    for (const auto& c : act.page_candidates) {
        resp.candidates.push_back(wubi::ipc::CandidateWire{c.text, c.code_hint, c.is_user_phrase});
    }
    return resp;
}

void post_candidate_update(DaemonState& state, const wubi::KeyAction& act) {
    if (!state.host_hwnd) {
        return;
    }
    auto* upd = new wubi::win::UiCandidateUpdate{act, state.caret_x, state.caret_y, state.caret_h};
    PostMessageW(state.host_hwnd, wubi::win::WM_APP_UPDATE_CAND, 0, reinterpret_cast<LPARAM>(upd));
}

wubi::ipc::Response handle_ipc_request(DaemonState& state, const wubi::ipc::Request& req) {
    using wubi::ipc::MsgType;

    switch (req.type) {
    case MsgType::Ping: {
        const bool caps_lock = (req.modifiers & 8u) != 0;
        bool cm = true;
        bool cp = true;
        bool hid_cand = false;
        {
            std::lock_guard<std::mutex> lk(state.mutex);
            if (caps_lock && state.engine->has_composition()) {
                state.engine->reset_composition(false);
                state.last_action = {};
                hid_cand = true;
            }
            cm = state.engine->is_chinese_mode();
            cp = state.engine->is_chinese_punctuation();
        }
        if (state.host_hwnd) {
            if (hid_cand) {
                PostMessageW(state.host_hwnd, wubi::win::WM_APP_HIDE_CAND, 0, 0);
            }
            PostMessageW(state.host_hwnd, wubi::win::WM_APP_SYNC_MODE, cm ? 1 : 0, caps_lock ? 1 : 0);
        }
        wubi::ipc::Response r;
        r.ok = true;
        r.chinese_mode = cm;
        r.caps_lock = caps_lock;
        r.chinese_punctuation = cp;
        return r;
    }
    case MsgType::TipActivated: {
        const bool caps_lock = (req.modifiers & 8u) != 0;
        bool cm = true;
        bool cp = true;
        {
            std::lock_guard<std::mutex> lk(state.mutex);
            cm = state.engine->is_chinese_mode();
            cp = state.engine->is_chinese_punctuation();
        }
        if (state.host_hwnd) {
            PostMessageW(state.host_hwnd, wubi::win::WM_APP_TIP_ACTIVE, cm ? 1 : 0, caps_lock ? 1 : 0);
        }
        wubi::ipc::Response r;
        r.ok = true;
        r.chinese_mode = cm;
        r.caps_lock = caps_lock;
        r.chinese_punctuation = cp;
        return r;
    }
    case MsgType::TipDeactivated: {
        std::lock_guard<std::mutex> lk(state.mutex);
        state.engine->on_focus_lost();
        state.last_action = {};
        if (state.host_hwnd) {
            PostMessageW(state.host_hwnd, wubi::win::WM_APP_HIDE_CAND, 0, 0);
            PostMessageW(state.host_hwnd, wubi::win::WM_APP_TIP_INACTIVE, 0, 0);
        }
        wubi::ipc::Response r;
        r.ok = true;
        r.chinese_mode = state.engine->is_chinese_mode();
        r.chinese_punctuation = state.engine->is_chinese_punctuation();
        return r;
    }
    case MsgType::UpdateCaret: {
        std::lock_guard<std::mutex> lk(state.mutex);
        state.caret_x = req.caret_x;
        state.caret_y = req.caret_y;
        state.caret_h = req.caret_h > 0 ? req.caret_h : 22;
        if (state.engine->has_composition() && !state.last_action.preedit.empty()) {
            post_candidate_update(state, state.last_action);
        }
        return {};
    }
    case MsgType::FocusLost: {
        std::lock_guard<std::mutex> lk(state.mutex);
        state.engine->on_focus_lost();
        state.last_action = {};
        if (state.host_hwnd) {
            PostMessageW(state.host_hwnd, wubi::win::WM_APP_HIDE_CAND, 0, 0);
            PostMessageW(state.host_hwnd, wubi::win::WM_APP_TIP_INACTIVE, 0, 0);
        }
        wubi::ipc::Response r;
        r.ok = true;
        r.chinese_mode = state.engine->is_chinese_mode();
        r.chinese_punctuation = state.engine->is_chinese_punctuation();
        return r;
    }
    case MsgType::TogglePunctuation: {
        const bool caps_lock = (req.modifiers & 8u) != 0;
        wubi::KeyAction act;
        {
            std::lock_guard<std::mutex> lk(state.mutex);
            if (req.caret_x != 0 || req.caret_y != 0) {
                state.caret_x = req.caret_x;
                state.caret_y = req.caret_y;
                state.caret_h = req.caret_h > 0 ? req.caret_h : 22;
            }
            act = state.engine->toggle_punctuation();
            state.last_action = act;
            post_candidate_update(state, act);
            if (state.host_hwnd) {
                PostMessageW(state.host_hwnd, wubi::win::WM_APP_SYNC_MODE,
                             act.chinese_mode ? 1 : 0, caps_lock ? 1 : 0);
            }
        }
        return action_to_response(act);
    }
    case MsgType::ResetComposition: {
        std::lock_guard<std::mutex> lk(state.mutex);
        state.engine->reset_composition(false);
        state.last_action = {};
        if (state.host_hwnd) {
            PostMessageW(state.host_hwnd, wubi::win::WM_APP_HIDE_CAND, 0, 0);
        }
        wubi::ipc::Response r;
        r.ok = true;
        r.chinese_mode = state.engine->is_chinese_mode();
        r.chinese_punctuation = state.engine->is_chinese_punctuation();
        return r;
    }
    case MsgType::FlipPage: {
        wubi::KeyAction act;
        {
            std::lock_guard<std::mutex> lk(state.mutex);
            act = state.engine->flip_page(req.caret_x);
            state.last_action = act;
            post_candidate_update(state, act);
        }
        return action_to_response(act);
    }
    case MsgType::ToggleMode: {
        const bool caps_lock = (req.modifiers & 8u) != 0;
        wubi::KeyAction act;
        {
            std::lock_guard<std::mutex> lk(state.mutex);
            if (req.caret_x != 0 || req.caret_y != 0) {
                state.caret_x = req.caret_x;
                state.caret_y = req.caret_y;
                state.caret_h = req.caret_h > 0 ? req.caret_h : 22;
            }
            act = state.engine->toggle_mode();
            state.last_action = act;
            post_candidate_update(state, act);
            if (state.host_hwnd) {
                PostMessageW(state.host_hwnd, wubi::win::WM_APP_SYNC_MODE,
                             act.chinese_mode ? 1 : 0, caps_lock ? 1 : 0);
            }
        }
        return action_to_response(act);
    }
    case MsgType::KeyEvent: {
        const bool shift = (req.modifiers & 1u) != 0;
        const bool ctrl = (req.modifiers & 2u) != 0;
        const bool alt = (req.modifiers & 4u) != 0;
        const bool caps_lock = (req.modifiers & 8u) != 0;
        const bool after_digit = (req.modifiers & 16u) != 0;
        wubi::KeyAction act;
        {
            std::lock_guard<std::mutex> lk(state.mutex);
            if (req.caret_x != 0 || req.caret_y != 0) {
                state.caret_x = req.caret_x;
                state.caret_y = req.caret_y;
                state.caret_h = req.caret_h > 0 ? req.caret_h : 22;
            }
            act = state.engine->handle_key(req.vk, req.ascii, shift, ctrl, alt, caps_lock, after_digit);
            state.last_action = act;
            persist_post_action(state, act);
            if (act.consumed) {
                post_candidate_update(state, act);
            }
            if (state.host_hwnd) {
                PostMessageW(state.host_hwnd, wubi::win::WM_APP_SYNC_MODE,
                             act.chinese_mode ? 1 : 0, caps_lock ? 1 : 0);
            }
        }
        return action_to_response(act);
    }
    case MsgType::ReloadUserDict: {
        std::lock_guard<std::mutex> lk(state.mutex);
        state.user_dict.load(state.user_dict.loaded_path(), state.dict, nullptr);
        state.engine->refresh_candidates();
        if (state.host_hwnd) {
            PostMessageW(state.host_hwnd, wubi::win::WM_APP_REFRESH_PHRASES, 0, 0);
        }
        wubi::ipc::Response r;
        r.ok = true;
        return r;
    }
    case MsgType::OpenQuickAdd: {
        if (state.host_hwnd) {
            PostMessageW(state.host_hwnd, wubi::win::WM_APP_SHOW_QUICKADD, 0, 0);
        }
        wubi::ipc::Response r;
        r.ok = true;
        return r;
    }
    case MsgType::AddPhrase: {
        wubi::AddPhraseResult add_res;
        {
            std::lock_guard<std::mutex> lk(state.mutex);
            add_res = state.user_dict.add_phrase(req.str1, req.str2, state.dict);
            if (add_res.ok) {
                state.engine->refresh_candidates();
            }
        }
        if (add_res.ok && state.host_hwnd) {
            PostMessageW(state.host_hwnd, wubi::win::WM_APP_REFRESH_PHRASES, 0, 0);
        }
        wubi::ipc::Response r;
        r.ok = add_res.ok;
        r.info_text = add_res.ok ? add_res.final_code : add_res.error;
        return r;
    }
    default: {
        wubi::ipc::Response r;
        r.ok = false;
        return r;
    }
    }
}

void serve_pipe_client(HANDLE hPipe, DaemonState* state) {
    uint8_t buf[8192];
    DWORD read_bytes = 0;
    if (ReadFile(hPipe, buf, sizeof(buf), &read_bytes, nullptr) && read_bytes > 0) {
        wubi::ipc::Request req;
        wubi::ipc::Response resp;
        uint32_t client_ver = wubi::ipc::kProtoVersion;
        if (wubi::ipc::deserialize_request(buf, read_bytes, req, &client_ver)) {
            resp = handle_ipc_request(*state, req);
        } else {
            resp.ok = false;
        }
        const auto wire = wubi::ipc::serialize_response(resp, client_ver);
        DWORD written = 0;
        WriteFile(hPipe, wire.data(), static_cast<DWORD>(wire.size()), &written, nullptr);
        FlushFileBuffers(hPipe);
    }
    DisconnectNamedPipe(hPipe);
    CloseHandle(hPipe);
}

void pipe_server_loop(DaemonState* state, const wchar_t* pipe_name) {
    PSECURITY_DESCRIPTOR pSD = nullptr;
    // Allow Everyone (WD), AppContainer (AC, Win11 UWP Notepad/Terminal/Edge), and Low integrity (LW)
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:(A;;GRGW;;;WD)(A;;GRGW;;;AC)S:(ML;;NW;;;LW)",
            SDDL_REVISION_1,
            &pSD,
            nullptr)) {
        ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:(A;;GRGW;;;WD)(A;;GRGW;;;AC)",
            SDDL_REVISION_1,
            &pSD,
            nullptr);
    }

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = pSD;
    sa.bInheritHandle = FALSE;

    while (state->running.load()) {
        HANDLE hPipe = CreateNamedPipeW(
            pipe_name,
            PIPE_ACCESS_DUPLEX,
            PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT,
            PIPE_UNLIMITED_INSTANCES,
            8192,
            8192,
            50,
            pSD ? &sa : nullptr);
        if (hPipe == INVALID_HANDLE_VALUE) {
            Sleep(50);
            continue;
        }

        const BOOL connected = ConnectNamedPipe(hPipe, nullptr)
                                   ? TRUE
                                   : (GetLastError() == ERROR_PIPE_CONNECTED);
        if (!state->running.load()) {
            CloseHandle(hPipe);
            break;
        }
        if (connected) {
            std::thread(serve_pipe_client, hPipe, state).detach();
        } else {
            CloseHandle(hPipe);
        }
    }

    if (pSD) {
        LocalFree(pSD);
    }
}

bool pipe_roundtrip(const wchar_t* pipe_name, const wubi::ipc::Request& req, wubi::ipc::Response& resp) {
    const auto wire_req = wubi::ipc::serialize_request(req);
    uint8_t resp_buf[8192]{};
    DWORD read_bytes = 0;
    const BOOL ok = CallNamedPipeW(
        pipe_name,
        const_cast<uint8_t*>(wire_req.data()),
        static_cast<DWORD>(wire_req.size()),
        resp_buf,
        sizeof(resp_buf),
        &read_bytes,
        2000);
    if (!ok || read_bytes == 0) {
        return false;
    }
    return wubi::ipc::deserialize_response(resp_buf, read_bytes, resp);
}

int run_headless_smoke_test() {
    const auto dict_path = wubi::win::resolve_system_dict_path();
    DaemonState state;
    std::string err;
    if (!state.dict.load(dict_path, &err)) {
        return 2;
    }
    const auto temp_user = std::filesystem::temp_directory_path() / "udon_daemon_smoke_user.txt";
    std::filesystem::remove(temp_user);
    if (!state.user_dict.load(temp_user, state.dict, &err)) {
        return 3;
    }
    state.aux_dict.load_pinyin(wubi::win::resolve_aux_data_path(L"pinyin.txt"), nullptr);
    state.aux_dict.load_emoji(wubi::win::resolve_aux_data_path(L"emoji.txt"), nullptr);
    state.engine = std::make_unique<wubi::WubiEngine>(
        state.dict, state.user_dict, wubi::EngineConfig{}, &state.aux_dict);

    constexpr wchar_t kSmokePipe[] = L"\\\\.\\pipe\\UdonWubi86_SmokeTest_IPC";
    std::thread server(pipe_server_loop, &state, kSmokePipe);
    Sleep(80);

    int step = 0;
    int fail_step = 0;
    auto check_resp = [&](bool cond) {
        ++step;
        if (!cond && fail_step == 0) {
            fail_step = step;
        }
    };

    wubi::ipc::Response resp;
    check_resp(pipe_roundtrip(kSmokePipe, wubi::ipc::Request{wubi::ipc::MsgType::Ping}, resp) && resp.ok);
    check_resp(pipe_roundtrip(kSmokePipe, wubi::ipc::Request{wubi::ipc::MsgType::TipActivated}, resp) && resp.ok);
    check_resp(pipe_roundtrip(kSmokePipe, wubi::ipc::Request{wubi::ipc::MsgType::TipDeactivated}, resp) && resp.ok);

    // Add 哈基米 and 乌冬小助手 via IPC
    {
        wubi::ipc::Request add1;
        add1.type = wubi::ipc::MsgType::AddPhrase;
        add1.str1 = "哈基米";
        check_resp(pipe_roundtrip(kSmokePipe, add1, resp) && resp.ok && resp.info_text == "kaoy");

        wubi::ipc::Request add2;
        add2.type = wubi::ipc::MsgType::AddPhrase;
        add2.str1 = "乌冬小助手";
        check_resp(pipe_roundtrip(kSmokePipe, add2, resp) && resp.ok && resp.info_text == "qtir");
    }

    // Type kaoy -> 哈基米 is #1 candidate
    for (char ch : std::string_view("kaoy")) {
        wubi::ipc::Request kr;
        kr.type = wubi::ipc::MsgType::KeyEvent;
        kr.vk = static_cast<uint32_t>(ch - 'a' + 'A');
        kr.ascii = ch;
        check_resp(pipe_roundtrip(kSmokePipe, kr, resp) && resp.consumed);
    }
    check_resp(resp.preedit == "kaoy" && !resp.candidates.empty() && resp.candidates[0].text == "哈基米");

    // Reset focus
    check_resp(pipe_roundtrip(kSmokePipe, wubi::ipc::Request{wubi::ipc::MsgType::FocusLost}, resp));

    // Type qti -> prefix completion suggests 乌冬小助手 with ~r
    for (char ch : std::string_view("qti")) {
        wubi::ipc::Request kr;
        kr.type = wubi::ipc::MsgType::KeyEvent;
        kr.vk = static_cast<uint32_t>(ch - 'a' + 'A');
        kr.ascii = ch;
        check_resp(pipe_roundtrip(kSmokePipe, kr, resp) && resp.consumed);
    }
    check_resp(resp.preedit == "qti" && !resp.candidates.empty() &&
               resp.candidates[0].text == "乌冬小助手" && resp.candidates[0].code_hint == "~r");

    // Continue with 'r' -> auto-commits 乌冬小助手 on 4th key
    {
        wubi::ipc::Request kr;
        kr.type = wubi::ipc::MsgType::KeyEvent;
        kr.vk = 'R';
        kr.ascii = 'r';
        check_resp(pipe_roundtrip(kSmokePipe, kr, resp) && resp.consumed);
    }
    check_resp(resp.commit_text == "乌冬小助手" && resp.preedit.empty());

    // Verify TogglePunctuation
    {
        check_resp(pipe_roundtrip(kSmokePipe, wubi::ipc::Request{wubi::ipc::MsgType::TogglePunctuation}, resp) &&
                   resp.ok && !resp.chinese_punctuation && resp.status_toast == ".");
        check_resp(pipe_roundtrip(kSmokePipe, wubi::ipc::Request{wubi::ipc::MsgType::TogglePunctuation}, resp) &&
                   resp.ok && resp.chinese_punctuation && resp.status_toast == "。");
    }

    // Verify ResetComposition
    {
        wubi::ipc::Request kr;
        kr.type = wubi::ipc::MsgType::KeyEvent;
        kr.vk = 'A';
        kr.ascii = 'a';
        check_resp(pipe_roundtrip(kSmokePipe, kr, resp) && resp.consumed && resp.preedit == "a");
        check_resp(pipe_roundtrip(kSmokePipe, wubi::ipc::Request{wubi::ipc::MsgType::ResetComposition}, resp) &&
                   resp.ok && resp.preedit.empty());
        std::lock_guard<std::mutex> lk(state.mutex);
        check_resp(!state.engine->has_composition());
    }

    // Verify zwo pinyin lookup -> 我
    {
        for (char ch : std::string_view("zwo")) {
            wubi::ipc::Request kr;
            kr.type = wubi::ipc::MsgType::KeyEvent;
            kr.vk = static_cast<uint32_t>(ch - 'a' + 'A');
            kr.ascii = ch;
            check_resp(pipe_roundtrip(kSmokePipe, kr, resp) && resp.consumed);
        }
        check_resp(resp.preedit == "zwo" && !resp.candidates.empty() && resp.candidates[0].text == "我");
        check_resp(pipe_roundtrip(kSmokePipe, wubi::ipc::Request{wubi::ipc::MsgType::FocusLost}, resp));
    }

    // Verify zv emoji lookup
    {
        for (char ch : std::string_view("zv")) {
            wubi::ipc::Request kr;
            kr.type = wubi::ipc::MsgType::KeyEvent;
            kr.vk = static_cast<uint32_t>(ch - 'a' + 'A');
            kr.ascii = ch;
            check_resp(pipe_roundtrip(kSmokePipe, kr, resp) && resp.consumed);
        }
        check_resp(resp.preedit == "zv" && !resp.candidates.empty());
        check_resp(pipe_roundtrip(kSmokePipe, wubi::ipc::Request{wubi::ipc::MsgType::FocusLost}, resp));
    }

    // Verify inline emoji association via IPC (ajj -> 草 + 🌿)
    {
        for (char ch : std::string_view("ajj")) {
            wubi::ipc::Request kr;
            kr.type = wubi::ipc::MsgType::KeyEvent;
            kr.vk = static_cast<uint32_t>(ch - 'a' + 'A');
            kr.ascii = ch;
            check_resp(pipe_roundtrip(kSmokePipe, kr, resp) && resp.consumed);
        }
        bool has_herb = false;
        for (const auto& c : resp.candidates) {
            if (c.text == "🌿") {
                has_herb = true;
                break;
            }
        }
        check_resp(resp.preedit == "ajj" && !resp.candidates.empty() &&
                   resp.candidates[0].text == "草" && has_herb);
        check_resp(pipe_roundtrip(kSmokePipe, wubi::ipc::Request{wubi::ipc::MsgType::FocusLost}, resp));
    }

    // Verify udsu ranks 状态栏 #1 via IPC
    {
        for (char ch : std::string_view("udsu")) {
            wubi::ipc::Request kr;
            kr.type = wubi::ipc::MsgType::KeyEvent;
            kr.vk = static_cast<uint32_t>(ch - 'a' + 'A');
            kr.ascii = ch;
            check_resp(pipe_roundtrip(kSmokePipe, kr, resp) && resp.consumed);
        }
        check_resp(resp.preedit == "udsu" && !resp.candidates.empty() && resp.candidates[0].text == "状态栏");
        check_resp(pipe_roundtrip(kSmokePipe, wubi::ipc::Request{wubi::ipc::MsgType::FocusLost}, resp));
    }

    // Verify SharedModeWriter / SharedModeReader synchronization (full snapshot + graceful close/reopen)
    {
        constexpr wchar_t kSmokeSharedMode[] = L"Local\\UdonWubi86_SmokeTest_ModeState";
        wubi::ipc::SharedModeWriter writer;
        wubi::ipc::SharedModeReader reader;
        wubi::ipc::SharedModeReader::ModeSnapshot snap;
        check_resp(writer.init(true, false, true, true, 5, kSmokeSharedMode));
        check_resp(reader.read_snapshot(snap, kSmokeSharedMode) &&
                   snap.chinese_mode && !snap.caps_lock && snap.chinese_punct &&
                   snap.smart_num_punct && snap.page_size == 5 && snap.seq == 1);
        writer.update(false, true, false, false, 8);
        check_resp(reader.read_snapshot(snap, kSmokeSharedMode) &&
                   !snap.chinese_mode && snap.caps_lock && !snap.chinese_punct &&
                   !snap.smart_num_punct && snap.page_size == 8 && snap.seq == 2);

        // Simulate daemon exit & restart while client reader still holds old handle
        writer.close();
        check_resp(!reader.read_snapshot(snap, kSmokeSharedMode));
        check_resp(writer.init(false, false, false, false, 7, kSmokeSharedMode));
        check_resp(reader.read_snapshot(snap, kSmokeSharedMode) &&
                   !snap.chinese_mode && !snap.caps_lock && !snap.chinese_punct &&
                   !snap.smart_num_punct && snap.page_size == 7 && snap.seq == 1);
        reader.close();
        writer.close();
    }

    // Verify IPC v2 wire backward compatibility for already-loaded older TSF DLLs
    {
        auto send_v2_raw = [&](const wubi::ipc::Request& req_in, wubi::ipc::Response& resp_out, uint32_t& out_ver) -> bool {
            std::vector<uint8_t> raw = wubi::ipc::serialize_request(req_in);
            // Patch protocol version header from 3 -> 2
            raw[0] = 2;
            raw[1] = 0;
            raw[2] = 0;
            raw[3] = 0;
            uint8_t resp_buf[8192]{};
            DWORD read_bytes = 0;
            if (!CallNamedPipeW(kSmokePipe, raw.data(), static_cast<DWORD>(raw.size()),
                                resp_buf, sizeof(resp_buf), &read_bytes, 2000) ||
                read_bytes < 4) {
                return false;
            }
            out_ver = static_cast<uint32_t>(resp_buf[0]) |
                      (static_cast<uint32_t>(resp_buf[1]) << 8) |
                      (static_cast<uint32_t>(resp_buf[2]) << 16) |
                      (static_cast<uint32_t>(resp_buf[3]) << 24);
            return wubi::ipc::deserialize_response(resp_buf, read_bytes, resp_out);
        };

        uint32_t wire_ver = 0;
        wubi::ipc::Response v2_resp;
        check_resp(send_v2_raw(wubi::ipc::Request{wubi::ipc::MsgType::Ping}, v2_resp, wire_ver) &&
                   wire_ver == 2 && v2_resp.ok);

        wubi::ipc::Request kr;
        kr.type = wubi::ipc::MsgType::KeyEvent;
        kr.vk = 'G';
        kr.ascii = 'g';
        check_resp(send_v2_raw(kr, v2_resp, wire_ver) &&
                   wire_ver == 2 && v2_resp.consumed && v2_resp.preedit == "g");
        check_resp(pipe_roundtrip(kSmokePipe, wubi::ipc::Request{wubi::ipc::MsgType::FocusLost}, resp));
    }

    state.running.store(false);
    // Wake ConnectNamedPipe once so server thread exits cleanly
    wubi::ipc::Response wake;
    pipe_roundtrip(kSmokePipe, wubi::ipc::Request{wubi::ipc::MsgType::Ping}, wake);
    server.join();
    std::filesystem::remove(temp_user);
    return fail_step;
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR lpCmdLine, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    const std::wstring cmd = lpCmdLine ? lpCmdLine : L"";
    if (cmd.find(L"--headless-smoke-test") != std::wstring::npos) {
        return run_headless_smoke_test();
    }

    const bool background_only = cmd.find(L"--background") != std::wstring::npos;
    const bool show_manager_flag = cmd.find(L"--show-manager") != std::wstring::npos;

    HANDLE hMutex = CreateMutexW(nullptr, TRUE, kSingleInstanceMutex);
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (!background_only) {
            HWND existing = FindWindowExW(HWND_MESSAGE, nullptr, L"UdonWubi86_Host", L"UdonWubi86_DaemonHost");
            if (existing) {
                PostMessageW(existing, wubi::win::WM_APP_SHOW_MANAGER, 0, 0);
            }
        }
        if (hMutex) CloseHandle(hMutex);
        return 0;
    }

    const auto dict_path = wubi::win::resolve_system_dict_path();
    DaemonState state;
    std::string err;
    if (!state.dict.load(dict_path, &err)) {
        const std::wstring msg = L"无法加载五笔词库 (" + dict_path.wstring() + L"):\n" +
                                 wubi::win::utf8_to_wide(err);
        MessageBoxW(nullptr, msg.c_str(), L"乌冬五笔86 启动失败", MB_OK | MB_ICONERROR);
        if (hMutex) CloseHandle(hMutex);
        return 1;
    }

    const auto user_path = wubi::win::resolve_user_phrases_path();
    state.user_dict.load(user_path, state.dict, nullptr);
    state.aux_dict.load_pinyin(wubi::win::resolve_aux_data_path(L"pinyin.txt"), nullptr);
    state.aux_dict.load_emoji(wubi::win::resolve_aux_data_path(L"emoji.txt"), nullptr);
    state.aux_dict.load_user_emoji(wubi::win::resolve_user_emoji_path(user_path), nullptr);
    state.emoji_mru_path = wubi::win::resolve_emoji_mru_path();
    state.aux_dict.load_emoji_mru(state.emoji_mru_path);
    state.freq_store.load(wubi::win::resolve_user_freq_path(user_path), nullptr);
    state.engine = std::make_unique<wubi::WubiEngine>(
        state.dict, state.user_dict, wubi::EngineConfig{}, &state.aux_dict);
    state.engine->set_freq_store(&state.freq_store);

    wubi::win::CandidateWindow cand_win;
    if (!cand_win.create(hInst)) {
        MessageBoxW(nullptr, L"无法初始化 Direct2D 候选窗", L"乌冬五笔86", MB_OK | MB_ICONERROR);
        if (hMutex) CloseHandle(hMutex);
        return 1;
    }

    wubi::win::StatusBarWindow status_bar;
    wubi::win::TrayAndManager tray_mgr(
        hInst,
        state.dict,
        state.user_dict,
        state.aux_dict,
        state.freq_store,
        state.emoji_mru_path,
        *state.engine,
        state.mutex,
        cand_win,
        status_bar);
    if (!status_bar.create(hInst, tray_mgr.status_bar_callbacks())) {
        MessageBoxW(nullptr, L"无法初始化悬浮输入法栏", L"乌冬五笔86", MB_OK | MB_ICONERROR);
        if (hMutex) CloseHandle(hMutex);
        return 1;
    }
    if (!tray_mgr.create(!background_only || show_manager_flag)) {
        MessageBoxW(nullptr, L"无法初始化托盘与工作台", L"乌冬五笔86", MB_OK | MB_ICONERROR);
        if (hMutex) CloseHandle(hMutex);
        return 1;
    }
    state.host_hwnd = tray_mgr.host_hwnd();

    std::thread server_thread(pipe_server_loop, &state, wubi::ipc::kPipeName);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        // Handle Enter / Escape smoothly inside QuickAdd window
        HWND fg = GetActiveWindow();
        if (fg && msg.message == WM_KEYDOWN) {
            wchar_t cls[64]{};
            GetClassNameW(fg, cls, 64);
            if (wcscmp(cls, L"UdonWubi86_QuickAdd") == 0) {
                if (msg.wParam == VK_RETURN) {
                    PostMessageW(fg, WM_COMMAND, MAKEWPARAM(5003, BN_CLICKED), 0);
                    continue;
                }
                if (msg.wParam == VK_ESCAPE) {
                    PostMessageW(fg, WM_COMMAND, MAKEWPARAM(5004, BN_CLICKED), 0);
                    continue;
                }
            } else if (wcscmp(cls, L"UdonWubi86_Manager") == 0 && msg.wParam == VK_RETURN) {
                HWND focus = GetFocus();
                const int ctrl_id = focus ? GetDlgCtrlID(focus) : 0;
                if (ctrl_id == 4001 || ctrl_id == 4002) {
                    PostMessageW(fg, WM_COMMAND, MAKEWPARAM(4003, BN_CLICKED), 0);
                    continue;
                }
            }
        }

        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    state.running.store(false);
    wubi::ipc::Response wake;
    pipe_roundtrip(wubi::ipc::kPipeName, wubi::ipc::Request{wubi::ipc::MsgType::Ping}, wake);
    if (server_thread.joinable()) {
        server_thread.join();
    }

    tray_mgr.destroy();
    status_bar.destroy();
    cand_win.destroy();
    if (hMutex) {
        ReleaseMutex(hMutex);
        CloseHandle(hMutex);
    }
    return 0;
}
