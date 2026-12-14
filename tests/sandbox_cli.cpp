#include "wubi/dict_format.hpp"
#include "wubi/encoder.hpp"
#include "wubi/engine.hpp"
#include "wubi/user_dict.hpp"

#include <filesystem>
#include <iostream>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>

namespace {
std::vector<std::string> get_utf8_args(int argc, char** argv) {
    (void)argc;
    (void)argv;
    int wargc = 0;
    LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
    std::vector<std::string> out;
    if (!wargv) return out;
    for (int i = 0; i < wargc; ++i) {
        int needed = WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, nullptr, 0, nullptr, nullptr);
        std::string s(needed > 1 ? static_cast<size_t>(needed - 1) : 0, '\0');
        if (needed > 1) {
            WideCharToMultiByte(CP_UTF8, 0, wargv[i], -1, s.data(), needed, nullptr, nullptr);
        }
        out.push_back(std::move(s));
    }
    LocalFree(wargv);
    return out;
}
} // namespace
#endif

namespace {

std::filesystem::path find_dict_path(const char* argv0) {
    std::filesystem::path exe_dir;
    if (argv0 && *argv0) {
        std::error_code ec;
        exe_dir = std::filesystem::weakly_canonical(argv0, ec).parent_path();
    }
    if (exe_dir.empty()) {
        exe_dir = std::filesystem::current_path();
    }
    const std::filesystem::path cwd = std::filesystem::current_path();
    for (const auto& candidate : {
             exe_dir / "data" / "wubi86.wbdic",
             exe_dir / "wubi86.wbdic",
             exe_dir / ".." / "data" / "wubi86.wbdic",
             cwd / "data" / "wubi86.wbdic",
             cwd / "wubi86.wbdic",
             cwd / ".." / "data" / "wubi86.wbdic",
         }) {
        std::error_code ec;
        if (std::filesystem::exists(candidate, ec)) {
            return candidate;
        }
    }
    return {};
}

void print_usage() {
    std::cout << "MoYun Wubi86 Sandbox CLI\n"
              << "  --encode <phrase>   Compute 86 Wubi code for phrase\n"
              << "  --lookup <code>     Lookup candidates for code\n"
              << "  (no args)           Interactive REPL (:add <phrase>, :quit)\n";
}

} // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
    const auto args = get_utf8_args(argc, argv);
#else
    std::vector<std::string> args(argv, argv + argc);
#endif

    const auto dict_path = find_dict_path(!args.empty() ? args[0].c_str() : nullptr);
    if (dict_path.empty()) {
        std::cerr << "Cannot locate wubi86.wbdic\n";
        return 1;
    }

    wubi::BinaryDict dict;
    std::string err;
    if (!dict.load(dict_path, &err)) {
        std::cerr << "Load failed: " << err << "\n";
        return 1;
    }

    if (args.size() >= 3 && args[1] == "--encode") {
        const auto res = wubi::encode_phrase_86(dict, args[2]);
        if (!res.ok) {
            std::cerr << "Encode error: " << res.error << "\n";
            return 1;
        }
        std::cout << args[2] << " -> " << res.code << "\n";
        return 0;
    }

    if (args.size() >= 3 && args[1] == "--lookup") {
        const auto entries = dict.lookup_exact(args[2]);
        for (size_t i = 0; i < entries.size(); ++i) {
            std::cout << (i + 1) << ". " << dict.get_text(entries[i])
                      << " (weight=" << entries[i].weight << ")\n";
        }
        return 0;
    }

    if (args.size() >= 2 && (args[1] == "-h" || args[1] == "--help")) {
        print_usage();
        return 0;
    }

    wubi::UserDict user_dict;
    const auto temp_user = std::filesystem::temp_directory_path() / "moyun_sandbox_user.txt";
    user_dict.load(temp_user, dict);
    wubi::WubiEngine engine(dict, user_dict);

    std::cout << "墨韵五笔86 CLI 沙盒 (输入编码敲回车测试，:add 词组 添加自定义词组，:quit 退出)\n";
    std::string line;
    while (std::cout << "> " && std::getline(std::cin, line)) {
        line = wubi::trim_ascii_ws(line);
        if (line == ":quit" || line == ":q") {
            break;
        }
        if (line.rfind(":add ", 0) == 0) {
            const auto res = user_dict.add_phrase(line.substr(5), "", dict);
            if (res.ok) {
                std::cout << "已添加: " << line.substr(5) << " -> " << res.final_code << "\n";
            } else {
                std::cout << "添加失败: " << res.error << "\n";
            }
            continue;
        }
        engine.reset_composition();
        std::string committed;
        wubi::KeyAction last;
        for (char ch : line) {
            last = engine.handle_key(static_cast<uint32_t>(ch), ch, false, false, false);
            committed += last.commit_text;
        }
        std::cout << "Committed: [" << committed << "]  Preedit: [" << last.preedit << "]\n";
        for (size_t i = 0; i < last.page_candidates.size(); ++i) {
            std::cout << "  " << (i + 1) << ". " << last.page_candidates[i].text
                      << (last.page_candidates[i].is_user_phrase ? " [自定义]" : "") << "\n";
        }
    }
    return 0;
}
