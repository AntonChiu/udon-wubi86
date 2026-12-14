#include "wubi/dict_format.hpp"
#include "wubi/encoder.hpp"
#include "wubi/engine.hpp"
#include "wubi/user_dict.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

namespace {

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            std::cerr << "CHECK FAILED at line " << __LINE__ << ": " << #cond << "\n";  \
            return 1;                                                                    \
        }                                                                                \
    } while (0)

wubi::KeyAction type_seq(wubi::WubiEngine& engine, std::string_view keys) {
    wubi::KeyAction last;
    for (char ch : keys) {
        last = engine.handle_key(static_cast<uint32_t>(ch), ch, false, false, false);
    }
    return last;
}

} // namespace

int main(int argc, char** argv) {
    std::filesystem::path dict_path;
    if (argc >= 2) {
        dict_path = argv[1];
    } else {
        std::filesystem::path exe_dir = std::filesystem::current_path();
        for (const auto& candidate : {
                 exe_dir / "data" / "wubi86.wbdic",
                 exe_dir / "wubi86.wbdic",
                 exe_dir / ".." / "data" / "wubi86.wbdic",
                 exe_dir / ".." / ".." / "data" / "wubi86.wbdic",
             }) {
            if (std::filesystem::exists(candidate)) {
                dict_path = candidate;
                break;
            }
        }
    }

    CHECK(!dict_path.empty());

    wubi::BinaryDict dict;
    std::string err;
    if (!dict.load(dict_path, &err)) {
        std::cerr << "Failed to load dict: " << err << "\n";
        return 1;
    }
    std::cout << "Loaded wbdic: candidates=" << dict.candidate_count()
              << ", stems=" << dict.stem_count() << "\n";

    // 1. Single-char stems & auto-encoding checks
    {
        auto r1 = wubi::encode_phrase_86(dict, "愿力");
        CHECK(r1.ok && r1.code == "drlt");

        auto r2 = wubi::encode_phrase_86(dict, "淘天集团");
        CHECK(r2.ok && r2.code == "igwl");

        auto r3 = wubi::encode_phrase_86(dict, "中国");
        CHECK(r3.ok && r3.code == "khlg");

        auto r4 = wubi::encode_phrase_86(dict, "计算机");
        CHECK(r4.ok && r4.code == "ytsm");

        auto r5 = wubi::encode_phrase_86(dict, "五笔输入法");
        CHECK(r5.ok && r5.code == "gtli");

        auto r6 = wubi::encode_phrase_86(dict, "状态栏");
        CHECK(r6.ok && r6.code == "udsu");

        // Verify built-in enriched default dictionary contains 状态栏 under udsu without UserDict
        const auto udsu_entries = dict.lookup_exact("udsu");
        bool has_zhuangtailan = false;
        for (const auto& e : udsu_entries) {
            if (dict.get_text(e) == "状态栏") {
                has_zhuangtailan = true;
                break;
            }
        }
        CHECK(has_zhuangtailan);
        std::cout << "[PASS] Auto-encoding & enriched default dict (愿力->drlt, 淘天集团->igwl, 状态栏->udsu)\n";
    }

    // 2. Custom phrase workflow + WubiEngine state machine
    const auto temp_user_file = std::filesystem::temp_directory_path() / "udon_wubi86_test_phrases.txt";
    std::filesystem::remove(temp_user_file);

    {
        wubi::UserDict user_dict;
        CHECK(user_dict.load(temp_user_file, dict, &err));

        auto add1 = user_dict.add_phrase("愿力", "", dict);
        CHECK(add1.ok && add1.final_code == "drlt");

        auto add2 = user_dict.add_phrase("淘天集团", "", dict);
        CHECK(add2.ok && add2.final_code == "igwl");

        auto add3 = user_dict.add_phrase("淘天集团", "tt", dict);
        CHECK(add3.ok && add3.final_code == "tt");

        wubi::WubiEngine engine(dict, user_dict);

        // drlt has "原图" in system dict, so "愿力" must be #1 and "原图" #2
        auto act = type_seq(engine, "drlt");
        CHECK(act.consumed);
        CHECK(act.preedit == "drlt");
        CHECK(act.page_candidates.size() >= 2);
        CHECK(act.page_candidates[0].text == "愿力");
        CHECK(act.page_candidates[0].is_user_phrase);
        CHECK(act.page_candidates[1].text == "原图");

        // Space commits top candidate ("愿力")
        auto space_act = engine.handle_key(static_cast<uint32_t>(wubi::KeyCode::Space), ' ', false, false, false);
        CHECK(space_act.consumed && space_act.commit_text == "愿力" && space_act.preedit.empty());

        // 5th-key auto-commit: drlt followed by g -> commits "愿力" and keeps "g"
        type_seq(engine, "drlt");
        auto fifth = engine.handle_key('G', 'g', false, false, false);
        CHECK(fifth.consumed && fifth.commit_text == "愿力" && fifth.preedit == "g");
        engine.reset_composition();

        // igwl has no system entry -> 1 unique user phrase -> auto-commits immediately on 4th key 'l'!
        // Also verify 3-code prefix "igw" suggests "淘天集团 ~l" before pressing 'l'!
        auto igw = type_seq(engine, "igw");
        CHECK(igw.preedit == "igw" && igw.commit_text.empty());
        CHECK(!igw.page_candidates.empty());
        CHECK(igw.page_candidates[0].text == "淘天集团");
        CHECK(igw.page_candidates[0].is_user_phrase);
        CHECK(igw.page_candidates[0].code_hint == "~l");

        auto l_act = engine.handle_key('L', 'l', false, false, false);
        CHECK(l_act.consumed && l_act.commit_text == "淘天集团" && l_act.preedit.empty());

        // Space on prefix "igw" commits "淘天集团" directly
        type_seq(engine, "igw");
        auto igw_space = engine.handle_key(static_cast<uint32_t>(wubi::KeyCode::Space), ' ', false, false, false);
        CHECK(igw_space.consumed && igw_space.commit_text == "淘天集团" && igw_space.preedit.empty());

        // Verify 1st-letter input keeps 1-code JianMa at #1 and lists 2-code completions
        auto g1 = type_seq(engine, "g");
        CHECK(g1.page_candidates.size() >= 2);
        CHECK(g1.page_candidates[0].text == "一" && g1.page_candidates[0].code_hint.empty());
        CHECK(g1.page_candidates[1].code_hint.size() == 2 && g1.page_candidates[1].code_hint[0] == '~');
        engine.reset_composition();

        auto t1 = type_seq(engine, "t");
        CHECK(!t1.page_candidates.empty() && t1.page_candidates[0].code_hint.empty());
        bool found_tt_user = false;
        for (const auto& c : t1.page_candidates) {
            if (c.text == "淘天集团" && c.code_hint == "~t" && c.is_user_phrase) {
                found_tt_user = true;
                break;
            }
        }
        CHECK(found_tt_user);
        engine.reset_composition();

        // Verify exact JianMa matches always precede prefix completions (e.g. "kh" exact vs "kh..." prefix)
        auto kh = type_seq(engine, "kh");
        CHECK(!kh.page_candidates.empty() && kh.page_candidates[0].code_hint.empty());
        engine.reset_composition();

        // Verify 3-code prefix "drl" includes "愿力 ~t"
        auto drl = type_seq(engine, "drl");
        bool found_yuanli_prefix = false;
        for (const auto& c : drl.page_candidates) {
            if (c.text == "愿力" && c.code_hint == "~t" && c.is_user_phrase) {
                found_yuanli_prefix = true;
                break;
            }
        }
        CHECK(found_yuanli_prefix);
        engine.reset_composition();

        // Custom override code "tt"
        auto tt_act = type_seq(engine, "tt");
        CHECK(tt_act.preedit == "tt");
        CHECK(!tt_act.page_candidates.empty() && tt_act.page_candidates[0].text == "淘天集团");
        engine.reset_composition();

        // z wildcard lookup
        auto z_act = type_seq(engine, "drlz");
        CHECK(!z_act.page_candidates.empty());
        CHECK(!z_act.page_candidates[0].code_hint.empty());
        engine.reset_composition();

        // Chinese punctuation & Shift mode toggle
        auto comma = engine.handle_key(0, ',', false, false, false);
        CHECK(comma.consumed && comma.commit_text == "，");

        // Shift + letter when idle passes uppercase through without stealing
        CHECK(!engine.should_eat_key('A', 'A', true, false, false, false));
        auto shift_idle = engine.handle_key('A', 'A', true, false, false, false);
        CHECK(!shift_idle.consumed);

        // Shift + letter while composing commits top candidate + uppercase letter
        type_seq(engine, "drlt");
        CHECK(engine.should_eat_key('A', 'A', true, false, false, false));
        auto shift_comp = engine.handle_key('A', 'A', true, false, false, false);
        CHECK(shift_comp.consumed && shift_comp.commit_text == "愿力A" && shift_comp.preedit.empty());

        // Shift + punctuation maps to Chinese punctuation when CapsLock is off
        auto bang = engine.handle_key('1', '!', true, false, false, false);
        CHECK(bang.consumed && bang.commit_text == "！");

        // CapsLock ON bypasses Chinese composition & punctuation completely
        CHECK(!engine.should_eat_key('D', 'D', false, false, false, true));
        auto caps_d = engine.handle_key('D', 'D', false, false, false, true);
        CHECK(!caps_d.consumed);
        auto caps_comma = engine.handle_key(0, ',', false, false, false, true);
        CHECK(!caps_comma.consumed);

        auto toggle = engine.toggle_mode();
        CHECK(!toggle.chinese_mode && toggle.status_toast == "英");
        auto eng_a = engine.handle_key('A', 'a', false, false, false);
        CHECK(!eng_a.consumed);

        std::cout << "[PASS] Engine custom phrases, 4-code unique auto-commit, 5th-key auto-commit, Shift/CapsLock, wildcard & punctuation\n";
    }

    // 3. Persistence reload
    {
        wubi::UserDict reloaded;
        CHECK(reloaded.load(temp_user_file, dict, &err));
        const auto drlt_hits = reloaded.lookup("drlt");
        CHECK(!drlt_hits.empty() && drlt_hits[0].phrase == "愿力");
        const auto igwl_hits = reloaded.lookup("igwl");
        CHECK(!igwl_hits.empty() && igwl_hits[0].phrase == "淘天集团");
        const auto tt_hits = reloaded.lookup("tt");
        CHECK(!tt_hits.empty() && tt_hits[0].phrase == "淘天集团" && tt_hits[0].custom_code);
        std::filesystem::remove(temp_user_file);
        std::cout << "[PASS] UserDict file persistence & reload\n";
    }

    // 4. Latency benchmark: 100,000 O(1) lookups
    {
        std::vector<std::string> probe_codes;
        probe_codes.reserve(10000);
        for (char c1 = 'a'; c1 <= 'y'; ++c1) {
            for (char c2 = 'a'; c2 <= 'y'; ++c2) {
                for (char c3 = 'a'; c3 <= 'p'; ++c3) {
                    std::string s;
                    s.push_back(c1);
                    s.push_back(c2);
                    s.push_back(c3);
                    probe_codes.push_back(std::move(s));
                    if (probe_codes.size() >= 10000) {
                        break;
                    }
                }
                if (probe_codes.size() >= 10000) {
                    break;
                }
            }
            if (probe_codes.size() >= 10000) {
                break;
            }
        }

        constexpr int kIterations = 100000;
        std::vector<double> samples_ns;
        samples_ns.reserve(1000);

        volatile size_t sink = 0;
        const auto t_start = std::chrono::steady_clock::now();
        for (int i = 0; i < kIterations; ++i) {
            const auto& code = probe_codes[static_cast<size_t>(i) % probe_codes.size()];
            const auto span = dict.lookup_exact(code);
            sink += span.size();
        }
        const auto t_end = std::chrono::steady_clock::now();
        const double total_ns = std::chrono::duration<double, std::nano>(t_end - t_start).count();
        const double avg_ns = total_ns / kIterations;

        // Measure 1,000 batched blocks (100 lookups each) to check P99 safely above clock resolution
        for (int b = 0; b < 1000; ++b) {
            const auto b0 = std::chrono::steady_clock::now();
            for (int j = 0; j < 100; ++j) {
                const auto& code = probe_codes[(b * 100 + j) % probe_codes.size()];
                sink += dict.lookup_exact(code).size();
            }
            const auto b1 = std::chrono::steady_clock::now();
            samples_ns.push_back(std::chrono::duration<double, std::nano>(b1 - b0).count() / 100.0);
        }
        std::sort(samples_ns.begin(), samples_ns.end());
        const double p99_ns = samples_ns[990];

        std::cout << "[BENCH] 100,000 O(1) lookups: avg=" << avg_ns << " ns, P99=" << p99_ns
                  << " ns (sink=" << sink << ")\n";
        CHECK(avg_ns < 1000.0);
        CHECK(p99_ns < 10000.0);

        // Prefix completion benchmark (3-char and 2-char prefixes)
        std::vector<wubi::PrefixHit> p_hits;
        const auto p3_t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < 5000; ++i) {
            dict.lookup_prefix_completions(probe_codes[static_cast<size_t>(i) % probe_codes.size()], 20, p_hits);
            sink += p_hits.size();
        }
        const auto p3_t1 = std::chrono::steady_clock::now();
        const double p3_us = std::chrono::duration<double, std::micro>(p3_t1 - p3_t0).count() / 5000.0;

        const auto p2_t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < 1000; ++i) {
            dict.lookup_prefix_completions("kh", 20, p_hits);
            sink += p_hits.size();
        }
        const auto p2_t1 = std::chrono::steady_clock::now();
        const double p2_us = std::chrono::duration<double, std::micro>(p2_t1 - p2_t0).count() / 1000.0;
        const auto p1_t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < 5000; ++i) {
            dict.lookup_prefix_completions("g", 20, p_hits);
            sink += p_hits.size();
        }
        const auto p1_t1 = std::chrono::steady_clock::now();
        const double p1_us = std::chrono::duration<double, std::micro>(p1_t1 - p1_t0).count() / 5000.0;

        std::cout << "[BENCH] Prefix completion: 1-char avg=" << p1_us << " us, 3-char avg=" << p3_us
                  << " us, 2-char avg=" << p2_us << " us\n";
    }

    std::cout << "ALL CORE TESTS PASSED.\n";
    return 0;
}
