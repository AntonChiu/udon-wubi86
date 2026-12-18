#include "wubi/aux_dict.hpp"
#include "wubi/dict_format.hpp"
#include "wubi/encoder.hpp"
#include "wubi/engine.hpp"
#include "wubi/freq_store.hpp"
#include "wubi/user_dict.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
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
        auto r1 = wubi::encode_phrase_86(dict, "哈基米");
        CHECK(r1.ok && r1.code == "kaoy");

        auto r2 = wubi::encode_phrase_86(dict, "乌冬五笔");
        CHECK(r2.ok && r2.code == "qtgt");

        auto r2b = wubi::encode_phrase_86(dict, "乌冬小助手");
        CHECK(r2b.ok && r2b.code == "qtir");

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

        // Curated modern phrases rank #1 in their 4-code slots
        auto check_top1 = [&](std::string_view code, std::string_view expected) {
            const auto ents = dict.lookup_exact(code);
            return !ents.empty() && dict.get_text(ents[0]) == expected;
        };
        CHECK(check_top1("udsu", "状态栏"));
        CHECK(check_top1("hktf", "点赞"));
        CHECK(check_top1("wwkg", "公众号"));
        CHECK(check_top1("xuaj", "弹幕"));
        CHECK(check_top1("ttgq", "笑死"));
        CHECK(check_top1("rfyn", "提示词"));
        CHECK(check_top1("tmgu", "躺平"));
        CHECK(check_top1("dhby", "破防"));
        CHECK(check_top1("thlt", "算力"));
        const auto iqsa_ents = dict.lookup_exact("iqsa");
        bool has_dark_mode = false;
        for (const auto& e : iqsa_ents) {
            if (dict.get_text(e) == "深色模式") {
                has_dark_mode = true;
                break;
            }
        }
        CHECK(has_dark_mode);
        std::cout << "[PASS] Auto-encoding & curated modern dict ranking (状态栏, 点赞, 公众号, 弹幕, 笑死, 提示词, 躺平, 破防, 算力)\n";
    }

    // 2. Custom phrase workflow + WubiEngine state machine
    const auto temp_user_file = std::filesystem::temp_directory_path() / "udon_wubi86_test_phrases.txt";
    std::filesystem::remove(temp_user_file);

    {
        wubi::UserDict user_dict;
        CHECK(user_dict.load(temp_user_file, dict, &err));

        auto add1 = user_dict.add_phrase("哈基米", "", dict);
        CHECK(add1.ok && add1.final_code == "kaoy");

        auto add2 = user_dict.add_phrase("乌冬小助手", "", dict);
        CHECK(add2.ok && add2.final_code == "qtir");

        auto add3 = user_dict.add_phrase("哈基米", "hm", dict);
        CHECK(add3.ok && add3.final_code == "hm");

        wubi::WubiEngine engine(dict, user_dict);

        // kaoy has "𠵢" in system dict, so "哈基米" must be #1 and "𠵢" #2
        auto act = type_seq(engine, "kaoy");
        CHECK(act.consumed);
        CHECK(act.preedit == "kaoy");
        CHECK(act.page_candidates.size() >= 2);
        CHECK(act.page_candidates[0].text == "哈基米");
        CHECK(act.page_candidates[0].is_user_phrase);
        CHECK(act.page_candidates[1].text == "𠵢");

        // Space commits top candidate ("哈基米")
        auto space_act = engine.handle_key(static_cast<uint32_t>(wubi::KeyCode::Space), ' ', false, false, false);
        CHECK(space_act.consumed && space_act.commit_text == "哈基米" && space_act.preedit.empty());

        // 5th-key auto-commit: kaoy followed by g -> commits "哈基米" and keeps "g"
        type_seq(engine, "kaoy");
        auto fifth = engine.handle_key('G', 'g', false, false, false);
        CHECK(fifth.consumed && fifth.commit_text == "哈基米" && fifth.preedit == "g");
        engine.reset_composition();

        // qtir has no system entry -> 1 unique user phrase -> auto-commits immediately on 4th key 'r'!
        // Also verify 3-code prefix "qti" suggests "乌冬小助手 ~r" before pressing 'r'!
        auto qti = type_seq(engine, "qti");
        CHECK(qti.preedit == "qti" && qti.commit_text.empty());
        CHECK(!qti.page_candidates.empty());
        CHECK(qti.page_candidates[0].text == "乌冬小助手");
        CHECK(qti.page_candidates[0].is_user_phrase);
        CHECK(qti.page_candidates[0].code_hint == "~r");

        auto r_act = engine.handle_key('R', 'r', false, false, false);
        CHECK(r_act.consumed && r_act.commit_text == "乌冬小助手" && r_act.preedit.empty());

        // Space on prefix "qti" commits "乌冬小助手" directly
        type_seq(engine, "qti");
        auto qti_space = engine.handle_key(static_cast<uint32_t>(wubi::KeyCode::Space), ' ', false, false, false);
        CHECK(qti_space.consumed && qti_space.commit_text == "乌冬小助手" && qti_space.preedit.empty());

        // Verify 1st-letter input keeps 1-code JianMa at #1 and lists 2-code completions
        auto g1 = type_seq(engine, "g");
        CHECK(g1.page_candidates.size() >= 2);
        CHECK(g1.page_candidates[0].text == "一" && g1.page_candidates[0].code_hint.empty());
        CHECK(g1.page_candidates[1].code_hint.size() == 2 && g1.page_candidates[1].code_hint[0] == '~');
        engine.reset_composition();

        auto h1 = type_seq(engine, "h");
        CHECK(!h1.page_candidates.empty() && h1.page_candidates[0].code_hint.empty());
        bool found_hm_user = false;
        for (const auto& c : h1.page_candidates) {
            if (c.text == "哈基米" && c.code_hint == "~m" && c.is_user_phrase) {
                found_hm_user = true;
                break;
            }
        }
        CHECK(found_hm_user);
        engine.reset_composition();

        // Verify exact JianMa matches always precede prefix completions (e.g. "kh" exact vs "kh..." prefix)
        auto kh = type_seq(engine, "kh");
        CHECK(!kh.page_candidates.empty() && kh.page_candidates[0].code_hint.empty());
        engine.reset_composition();

        // Verify 3-code prefix "kao" includes "哈基米 ~y"
        auto kao = type_seq(engine, "kao");
        bool found_hajimi_prefix = false;
        for (const auto& c : kao.page_candidates) {
            if (c.text == "哈基米" && c.code_hint == "~y" && c.is_user_phrase) {
                found_hajimi_prefix = true;
                break;
            }
        }
        CHECK(found_hajimi_prefix);
        engine.reset_composition();

        // Custom override code "hm"
        auto hm_act = type_seq(engine, "hm");
        CHECK(hm_act.preedit == "hm");
        CHECK(!hm_act.page_candidates.empty() && hm_act.page_candidates[0].text == "哈基米");
        engine.reset_composition();

        // z wildcard lookup
        auto z_act = type_seq(engine, "kaoz");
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
        type_seq(engine, "kaoy");
        CHECK(engine.should_eat_key('A', 'A', true, false, false, false));
        auto shift_comp = engine.handle_key('A', 'A', true, false, false, false);
        CHECK(shift_comp.consumed && shift_comp.commit_text == "哈基米A" && shift_comp.preedit.empty());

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

        // Toggle back to Chinese mode for extended punctuation, smart digit, focus, paging & aux tests
        auto toggle_back = engine.toggle_mode();
        CHECK(toggle_back.chinese_mode && toggle_back.status_toast == "中");

        // Extended Chinese punctuations
        CHECK(wubi::is_chinese_punct_trigger('^'));
        CHECK(wubi::is_chinese_punct_trigger('_'));
        CHECK(wubi::is_chinese_punct_trigger('~'));
        CHECK(wubi::is_chinese_punct_trigger('`'));
        CHECK(wubi::is_chinese_punct_trigger('$'));
        CHECK(!wubi::is_chinese_punct_trigger('a'));

        CHECK(engine.handle_key('6', '^', true, false, false).commit_text == "……");
        CHECK(engine.handle_key(0xBD, '_', true, false, false).commit_text == "——");
        CHECK(engine.handle_key(0xC0, '~', true, false, false).commit_text == "～");
        CHECK(engine.handle_key(0xC0, '`', false, false, false).commit_text == "·");
        CHECK(engine.handle_key('4', '$', true, false, false).commit_text == "￥");

        // Punctuation mode toggle via Ctrl + . and toggle_punctuation()
        CHECK(engine.is_chinese_punctuation());
        CHECK(engine.should_eat_key(0xBE, 0, false, true, false));
        auto tp1 = engine.handle_key(0xBE, 0, false, true, false);
        CHECK(tp1.consumed && !engine.is_chinese_punctuation() && !tp1.chinese_punctuation && tp1.status_toast == ".");
        CHECK(!engine.should_eat_key(0xBE, '.', false, false, false));
        CHECK(!engine.handle_key(0xBE, '.', false, false, false).consumed);
        CHECK(!engine.handle_key(0xBC, ',', false, false, false).consumed);

        // While composing in English punctuation mode, punctuation commits top candidate + half-width punct
        type_seq(engine, "kaoy");
        auto eng_punct_comp = engine.handle_key(0xBC, ',', false, false, false);
        CHECK(eng_punct_comp.consumed && eng_punct_comp.commit_text == "哈基米,");

        // Ctrl + '.' (by ascii) toggles back to Chinese punctuation
        auto tp2 = engine.handle_key(0, '.', false, true, false);
        CHECK(tp2.consumed && engine.is_chinese_punctuation() && tp2.chinese_punctuation && tp2.status_toast == "。");
        CHECK(engine.handle_key(0xBE, '.', false, false, false).commit_text == "。");

        // Smart number punctuation: 3.14 and 12:30 pass through half-width
        CHECK(!engine.handle_key('3', '3', false, false, false).consumed);
        CHECK(!engine.should_eat_key(0xBE, '.', false, false, false));
        CHECK(!engine.handle_key(0xBE, '.', false, false, false).consumed);
        CHECK(!engine.handle_key('1', '1', false, false, false).consumed);
        CHECK(!engine.handle_key('4', '4', false, false, false).consumed);
        CHECK(!engine.handle_key(' ', ' ', false, false, false).consumed);
        auto normal_dot = engine.handle_key(0xBE, '.', false, false, false);
        CHECK(normal_dot.consumed && normal_dot.commit_text == "。");

        CHECK(!engine.handle_key('1', '1', false, false, false).consumed);
        CHECK(!engine.handle_key('2', '2', false, false, false).consumed);
        // Pure Shift keydown between '2' and ':' must not clear digit context
        CHECK(!engine.handle_key(static_cast<uint32_t>(wubi::KeyCode::Shift), 0, true, false, false).consumed);
        CHECK(!engine.should_eat_key(0xBA, ':', true, false, false));
        CHECK(!engine.handle_key(0xBA, ':', true, false, false).consumed);
        // Explicit after_digit parameter works too
        CHECK(!engine.should_eat_key(0xBA, ':', true, false, false, false, true));
        CHECK(!engine.handle_key(0xBA, ':', true, false, false, false, true).consumed);
        CHECK(!engine.handle_key(' ', ' ', false, false, false).consumed);
        auto normal_colon = engine.handle_key(0xBA, ':', true, false, false);
        CHECK(normal_colon.consumed && normal_colon.commit_text == "：");

        // on_focus_lost resets quote parity, digit context, and composition
        CHECK(engine.handle_key(0xDE, '"', true, false, false).commit_text == "“");
        type_seq(engine, "kaoy");
        CHECK(engine.has_composition());
        engine.on_focus_lost();
        CHECK(!engine.has_composition());
        CHECK(engine.handle_key(0xDE, '"', true, false, false).commit_text == "“");
        CHECK(!engine.handle_key('3', '3', false, false, false).consumed);
        engine.on_focus_lost();
        CHECK(engine.handle_key(0xBE, '.', false, false, false).commit_text == "。");

        // Programmatic flip_page & select_candidate
        auto g_page0 = type_seq(engine, "g");
        CHECK(g_page0.total_pages >= 2);
        CHECK(g_page0.page_index == 0);
        auto g_page1 = engine.flip_page(1);
        CHECK(g_page1.consumed && g_page1.page_index == 1 && !g_page1.page_candidates.empty());
        const std::string expected_p1_c0 = g_page1.page_candidates[0].text;
        CHECK(engine.flip_page(100).page_index == g_page0.total_pages - 1);
        CHECK(engine.flip_page(-100).page_index == 0);
        engine.flip_page(1);
        auto sel_p1 = engine.select_candidate(0);
        CHECK(sel_p1.consumed && sel_p1.commit_text == expected_p1_c0 && !engine.has_composition());

        // toggle_mode while composing commits raw letters and switches to English mode
        type_seq(engine, "se");
        CHECK(engine.has_composition());
        auto shift_raw = engine.toggle_mode();
        CHECK(shift_raw.consumed && !shift_raw.chinese_mode && shift_raw.commit_text == "se" &&
              shift_raw.preedit.empty() && !engine.has_composition());
        auto back_cn = engine.toggle_mode();
        CHECK(back_cn.consumed && back_cn.chinese_mode && back_cn.preedit.empty());

        std::cout << "[PASS] Engine custom phrases, 4-code unique auto-commit, 5th-key auto-commit, Shift/CapsLock, wildcard, smart punct & paging\n";
    }

    // 2b. AuxDict: leading 'z' Pinyin reverse lookup & 'zv' Emoji lookup
    {
        const auto data_dir = dict_path.parent_path();
        const auto pinyin_path = data_dir / "pinyin.txt";
        const auto emoji_path = data_dir / "emoji.txt";

        wubi::AuxDict aux_dict;
        CHECK(aux_dict.load_pinyin(pinyin_path, &err));
        CHECK(aux_dict.load_emoji(emoji_path, &err));
        CHECK(aux_dict.has_pinyin());
        CHECK(aux_dict.has_emoji());

        wubi::UserDict user_dict;
        CHECK(user_dict.load(temp_user_file, dict, &err));
        wubi::WubiEngine engine(dict, user_dict, wubi::EngineConfig{}, &aux_dict);

        // 'z' alone does not auto-commit and shows 'z' preedit
        auto z1 = type_seq(engine, "z");
        CHECK(z1.consumed && z1.preedit == "z" && z1.commit_text.empty());
        engine.reset_composition();

        // 'zwo' -> '我' with stem hint
        auto zwo = type_seq(engine, "zwo");
        CHECK(zwo.consumed && zwo.preedit == "zwo" && zwo.commit_text.empty());
        CHECK(!zwo.page_candidates.empty());
        CHECK(zwo.page_candidates[0].text == "我");
        const auto wo_stem = dict.lookup_stem(U'我');
        CHECK(wo_stem.has_value());
        CHECK(zwo.page_candidates[0].code_hint == "[" + std::string(*wo_stem) + "]");
        CHECK(zwo.page_candidates[0].code_hint == "[trnt]");
        engine.reset_composition();

        // 'zzhong' -> >4 chars does NOT auto-commit, starts with '中' + stem hint
        auto zzhong = type_seq(engine, "zzhong");
        CHECK(zzhong.consumed && zzhong.preedit == "zzhong" && zzhong.commit_text.empty());
        CHECK(!zzhong.page_candidates.empty());
        CHECK(zzhong.page_candidates[0].text == "中");
        const auto zhong_stem = dict.lookup_stem(U'中');
        CHECK(zhong_stem.has_value());
        CHECK(zzhong.page_candidates[0].code_hint == "[" + std::string(*zhong_stem) + "]");
        auto zzhong_commit = engine.handle_key(static_cast<uint32_t>(wubi::KeyCode::Space), ' ', false, false, false);
        CHECK(zzhong_commit.consumed && zzhong_commit.commit_text == "中" && !engine.has_composition());

        // 'zv' triggers 8x5 emoji grid with categories, 2D arrow nav, paging & selection
        CHECK(aux_dict.emoji_categories().size() == 9);
        auto zv = type_seq(engine, "zv");
        CHECK(zv.consumed && zv.preedit == "zv" && zv.commit_text.empty() && zv.is_emoji_grid);
        CHECK(!zv.page_candidates.empty() && zv.emoji_category == 0);

        // Switch to Expressions category (idx 1, 67 emojis -> >= 2 pages of 40)
        auto cat1 = engine.set_emoji_category(1);
        CHECK(cat1.consumed && cat1.is_emoji_grid && cat1.emoji_category == 1);
        CHECK(cat1.page_candidates.size() == 40 && cat1.total_pages >= 2);
        auto down1 = engine.handle_key(static_cast<uint32_t>(wubi::KeyCode::Down), 0, false, false, false);
        CHECK(down1.consumed && down1.highlight_index == 8);
        auto right1 = engine.handle_key(static_cast<uint32_t>(wubi::KeyCode::Right), 0, false, false, false);
        CHECK(right1.consumed && right1.highlight_index == 9);
        auto up1 = engine.handle_key(static_cast<uint32_t>(wubi::KeyCode::Up), 0, false, false, false);
        CHECK(up1.consumed && up1.highlight_index == 1);
        auto left1 = engine.handle_key(static_cast<uint32_t>(wubi::KeyCode::Left), 0, false, false, false);
        CHECK(left1.consumed && left1.highlight_index == 0);

        auto zv_p1 = engine.flip_page(1);
        CHECK(zv_p1.page_index == 1 && !zv_p1.page_candidates.empty());
        const std::string p1_emoji = zv_p1.page_candidates[0].text;
        engine.set_highlight_local(0);
        auto zv_sel = engine.handle_key(static_cast<uint32_t>(wubi::KeyCode::Space), ' ', false, false, false);
        CHECK(zv_sel.consumed && zv_sel.commit_text == p1_emoji && !engine.has_composition());

        // 'zv' cat 0 (热门) has 🍜; cat 6 (美食) has 🍲; Enter commits highlighted emoji cleanly
        CHECK(!zv.page_candidates.empty());
        bool top_has_udon = false;
        for (const auto& c : zv.page_candidates) {
            if (c.text == "🍜") {
                top_has_udon = true;
                break;
            }
        }
        CHECK(top_has_udon);

        type_seq(engine, "zv");
        auto cat_food = engine.set_emoji_category(6);
        bool has_hotpot = false;
        for (const auto& c : cat_food.page_candidates) {
            if (c.text == "🍲") {
                has_hotpot = true;
                break;
            }
        }
        CHECK(has_hotpot);
        auto zv_enter = engine.handle_key(static_cast<uint32_t>(wubi::KeyCode::Return), '\r', false, false, false);
        CHECK(zv_enter.consumed && !zv_enter.commit_text.empty() && !engine.has_composition());

        // 'zvxiao' & 'zvsmile' return matching emojis and Space commits
        auto zvxiao = type_seq(engine, "zvxiao");
        CHECK(zvxiao.consumed && zvxiao.preedit == "zvxiao" && !zvxiao.page_candidates.empty());
        auto zvxiao_space = engine.handle_key(static_cast<uint32_t>(wubi::KeyCode::Space), ' ', false, false, false);
        CHECK(zvxiao_space.consumed && !zvxiao_space.commit_text.empty());

        auto zvsmile = type_seq(engine, "zvsmile");
        CHECK(zvsmile.consumed && zvsmile.preedit == "zvsmile" && !zvsmile.page_candidates.empty());
        engine.reset_composition();

        // Non-leading 'z' wildcard ('kaoz') still uses Wubi wildcard
        auto kaoz = type_seq(engine, "kaoz");
        CHECK(kaoz.consumed && kaoz.preedit == "kaoz" && !kaoz.page_candidates.empty());
        CHECK(!kaoz.page_candidates[0].code_hint.empty() && kaoz.page_candidates[0].code_hint.rfind("kao", 0) == 0);
        engine.reset_composition();

        // Inline word-to-emoji lookup & engine association tests
        {
            const auto e_xiaosi = aux_dict.lookup_emoji_for_word("笑死", 4);
            CHECK(e_xiaosi.size() >= 2 && e_xiaosi[0].text == "😂" && e_xiaosi[1].text == "🤣");

            const auto e_cao = aux_dict.lookup_emoji_for_word("草", 4);
            CHECK(e_cao.size() == 1 && e_cao[0].text == "🌿");

            const auto e_han = aux_dict.lookup_emoji_for_word("汗", 4);
            CHECK(!e_han.empty() && e_han[0].text == "😅");

            const auto e_wuyu = aux_dict.lookup_emoji_for_word("无语", 4);
            CHECK(e_wuyu.size() >= 2 && e_wuyu[0].text == "😅" && e_wuyu[1].text == "😒");

            const auto e_udon = aux_dict.lookup_emoji_for_word("乌冬面", 4);
            CHECK(!e_udon.empty() && e_udon[0].text == "🍜");

            const auto e_xin = aux_dict.lookup_emoji_for_word("新", 4);
            CHECK(e_xin.empty());

            // ttgq now has unique 4-code match "笑死" -> auto-commits when auto_commit_unique_at_4=true
            auto ttgq_auto = type_seq(engine, "ttgq");
            CHECK(ttgq_auto.consumed && ttgq_auto.commit_text == "笑死" && !engine.has_composition());

            // With auto_commit_unique_at_4=false, ttgq shows [笑死, 😂, 🤣] and '2' commits 😂 with committed_emoji=true
            {
                wubi::EngineConfig cfg = engine.config();
                cfg.auto_commit_unique_at_4 = false;
                engine.set_config(cfg);
                auto ttgq = type_seq(engine, "ttgq");
                CHECK(ttgq.consumed && ttgq.preedit == "ttgq");
                CHECK(ttgq.page_candidates.size() == 3);
                CHECK(ttgq.page_candidates[0].text == "笑死" && !ttgq.page_candidates[0].is_emoji_assoc);
                CHECK(ttgq.page_candidates[1].text == "😂" && ttgq.page_candidates[1].is_emoji_assoc &&
                      ttgq.page_candidates[1].code_hint.empty());
                CHECK(ttgq.page_candidates[2].text == "🤣" && ttgq.page_candidates[2].is_emoji_assoc &&
                      ttgq.page_candidates[2].code_hint.empty());
                auto ttgq_pick = engine.handle_key('2', '2', false, false, false);
                CHECK(ttgq_pick.consumed && ttgq_pick.commit_text == "😂" &&
                      ttgq_pick.committed_emoji && !engine.has_composition());
                cfg.auto_commit_unique_at_4 = true;
                engine.set_config(cfg);
            }

            // ajj -> [草, 𢀘, 🌿, ~...], pressing '3' commits 🌿
            auto ajj = type_seq(engine, "ajj");
            CHECK(ajj.consumed && ajj.preedit == "ajj");
            CHECK(ajj.page_candidates.size() >= 4);
            CHECK(ajj.page_candidates[0].text == "草" && !ajj.page_candidates[0].is_emoji_assoc);
            CHECK(ajj.page_candidates[1].text == "𢀘" && !ajj.page_candidates[1].is_emoji_assoc);
            CHECK(ajj.page_candidates[2].text == "🌿" && ajj.page_candidates[2].is_emoji_assoc &&
                  ajj.page_candidates[2].code_hint.empty());
            CHECK(!ajj.page_candidates[3].is_emoji_assoc &&
                  !ajj.page_candidates[3].code_hint.empty() && ajj.page_candidates[3].code_hint[0] == '~');
            auto ajj_pick = engine.handle_key('3', '3', false, false, false);
            CHECK(ajj_pick.consumed && ajj_pick.commit_text == "🌿" && !engine.has_composition());

            // ifh -> [汗, 汁, 😅, ...]
            auto ifh = type_seq(engine, "ifh");
            CHECK(ifh.consumed && ifh.page_candidates.size() >= 3);
            CHECK(ifh.page_candidates[0].text == "汗" && ifh.page_candidates[1].text == "汁");
            CHECK(ifh.page_candidates[2].text == "😅" && ifh.page_candidates[2].is_emoji_assoc);
            engine.reset_composition();

            // fqyg -> [无语, 无证, 无主, 😅, ...]
            auto fqyg = type_seq(engine, "fqyg");
            CHECK(fqyg.consumed && fqyg.page_candidates.size() >= 4);
            CHECK(fqyg.page_candidates[0].text == "无语" && fqyg.page_candidates[1].text == "无证" &&
                  fqyg.page_candidates[2].text == "无主");
            CHECK(fqyg.page_candidates[3].text == "😅" && fqyg.page_candidates[3].is_emoji_assoc);
            engine.reset_composition();

            // 1-code JianMa ('g' -> '一') does not insert emoji associations
            auto g1_assoc = type_seq(engine, "g");
            CHECK(g1_assoc.page_candidates.size() >= 2);
            CHECK(g1_assoc.page_candidates[0].text == "一" && !g1_assoc.page_candidates[0].is_emoji_assoc);
            CHECK(!g1_assoc.page_candidates[1].is_emoji_assoc &&
                  g1_assoc.page_candidates[1].code_hint.size() == 2 &&
                  g1_assoc.page_candidates[1].code_hint[0] == '~');
            engine.reset_composition();

            // 4-code unique auto-commit is preserved even when the unique word has emoji associations
            auto add_unique_emoji = user_dict.add_phrase("笑死", "xvvv", dict);
            CHECK(add_unique_emoji.ok && add_unique_emoji.final_code == "xvvv");
            auto xvvv_auto = type_seq(engine, "xvvv");
            CHECK(xvvv_auto.consumed && xvvv_auto.commit_text == "笑死" && !engine.has_composition());

            // When auto_commit_unique_at_4 is disabled, unique word + associated emojis remain visible
            wubi::EngineConfig cfg = engine.config();
            cfg.auto_commit_unique_at_4 = false;
            engine.set_config(cfg);
            auto xvvv_stay = type_seq(engine, "xvvv");
            CHECK(xvvv_stay.consumed && xvvv_stay.commit_text.empty() && xvvv_stay.preedit == "xvvv");
            CHECK(xvvv_stay.page_candidates.size() == 3);
            CHECK(xvvv_stay.page_candidates[0].text == "笑死" && !xvvv_stay.page_candidates[0].is_emoji_assoc);
            CHECK(xvvv_stay.page_candidates[1].text == "😂" && xvvv_stay.page_candidates[1].is_emoji_assoc);
            CHECK(xvvv_stay.page_candidates[2].text == "🤣" && xvvv_stay.page_candidates[2].is_emoji_assoc);
            engine.reset_composition();

            // Config toggle disables and re-enables inline emoji association
            cfg.auto_commit_unique_at_4 = true;
            cfg.enable_emoji_association = false;
            engine.set_config(cfg);
            auto ajj_off = type_seq(engine, "ajj");
            for (const auto& c : ajj_off.page_candidates) {
                CHECK(!c.is_emoji_assoc);
            }
            engine.reset_composition();
            auto ttgq_off = type_seq(engine, "ttgq");
            for (const auto& c : ttgq_off.page_candidates) {
                CHECK(!c.is_emoji_assoc);
            }
            engine.reset_composition();

            cfg.enable_emoji_association = true;
            engine.set_config(cfg);
            auto ajj_on = type_seq(engine, "ajj");
            CHECK(ajj_on.page_candidates.size() >= 3 && ajj_on.page_candidates[2].text == "🌿" &&
                  ajj_on.page_candidates[2].is_emoji_assoc);
            engine.reset_composition();

            // Expanded emoji & practical symbol coverage
            const auto e_niuma = aux_dict.lookup_emoji_for_word("牛马", 4);
            CHECK(e_niuma.size() >= 2 && e_niuma[0].text == "🐮" && e_niuma[1].text == "🐎");
            const auto e_banzhuan = aux_dict.lookup_emoji_for_word("搬砖", 4);
            CHECK(!e_banzhuan.empty() && e_banzhuan[0].text == "🧱");
            const auto e_tangping = aux_dict.lookup_emoji_for_word("躺平", 4);
            CHECK(!e_tangping.empty() && e_tangping[0].text == "🛏️");
            const auto e_arrow = aux_dict.lookup_emoji_for_word("箭头", 4);
            CHECK(e_arrow.size() >= 2 && e_arrow[0].text == "→" && e_arrow[1].text == "←");
            const auto e_celsius = aux_dict.lookup_emoji_for_word("摄氏度", 4);
            CHECK(!e_celsius.empty() && e_celsius[0].text == "℃");
            CHECK(!aux_dict.lookup_emoji("kulou", 5).empty());
            CHECK(!aux_dict.lookup_emoji("hongbao", 5).empty());

            // Emoji MRU persistence & category 0 deduplication
            const auto temp_mru = std::filesystem::temp_directory_path() / "udon_test_emoji_mru.txt";
            std::filesystem::remove(temp_mru);
            aux_dict.record_emoji_use("🧱");
            aux_dict.record_emoji_use("🤡");
            aux_dict.record_emoji_use("🧱");
            CHECK(aux_dict.save_emoji_mru(temp_mru));
            wubi::AuxDict aux_mru;
            CHECK(aux_mru.load_emoji(emoji_path, &err));
            CHECK(aux_mru.load_emoji_mru(temp_mru));
            CHECK(aux_mru.emoji_mru().size() == 2 && aux_mru.emoji_mru()[0] == "🧱" &&
                  aux_mru.emoji_mru()[1] == "🤡");
            const auto cat0_mru = aux_mru.lookup_emoji_by_category(0, 40);
            CHECK(cat0_mru.size() >= 2 && cat0_mru[0].text == "🧱" && cat0_mru[1].text == "🤡");
            size_t brick_count = 0;
            for (const auto& h : cat0_mru) {
                if (h.text == "🧱") ++brick_count;
            }
            CHECK(brick_count == 1);
            std::filesystem::remove(temp_mru);

            // user_emoji.txt shorthand + TSV + hot reload + priority over system triggers
            const auto temp_uemoji = std::filesystem::temp_directory_path() / "udon_test_user_emoji.txt";
            std::filesystem::remove(temp_uemoji);
            {
                std::ofstream out(temp_uemoji, std::ios::binary);
                out << "掀桌=(╯°□°）╯︵ ┻━┻\n";
                out << "🫠\t融化自定义\trh\t笑死\n";
            }
            CHECK(aux_mru.load_user_emoji(temp_uemoji, &err));
            const auto e_xz = aux_mru.lookup_emoji_for_word("掀桌", 2);
            CHECK(e_xz.size() == 1 && e_xz[0].text == "(╯°□°）╯︵ ┻━┻");
            const auto e_override = aux_mru.lookup_emoji_for_word("笑死", 3);
            CHECK(!e_override.empty() && e_override[0].text == "🫠");
            // Modifying user_emoji.txt (or removing) updates on reload_user_emoji_if_changed
            std::filesystem::remove(temp_uemoji);
            CHECK(aux_mru.reload_user_emoji_if_changed(temp_uemoji));
            CHECK(aux_mru.lookup_emoji_for_word("掀桌", 2).empty());

            // FreqStore + WubiEngine dynamic collision frequency (default OFF for fixed touch-typing order)
            const auto temp_freq = std::filesystem::temp_directory_path() / "udon_test_freq.txt";
            std::filesystem::remove(temp_freq);
            wubi::FreqStore freq_store;
            CHECK(freq_store.load(temp_freq, &err));
            engine.set_freq_store(&freq_store);

            // Default OFF: picking #2 (容器) does NOT record or reorder pwkk
            CHECK(!engine.config().enable_dynamic_freq);
            auto pw_def1 = type_seq(engine, "pwkk");
            CHECK(pw_def1.page_candidates.size() >= 2);
            CHECK(pw_def1.page_candidates[0].text == "窗口" && pw_def1.page_candidates[1].text == "容器");
            auto pick_def = engine.select_candidate(1);
            CHECK(pick_def.consumed && pick_def.commit_text == "容器");
            CHECK(!freq_store.is_dirty());
            auto pw_def2 = type_seq(engine, "pwkk");
            CHECK(pw_def2.page_candidates.size() >= 2);
            CHECK(pw_def2.page_candidates[0].text == "窗口" && pw_def2.page_candidates[1].text == "容器");
            engine.reset_composition();

            // Opt-in ON: pwkk has collision [窗口, 容器, ...] -> pick #2 (容器), then next pwkk ranks 容器 #1
            cfg.enable_dynamic_freq = true;
            engine.set_config(cfg);
            auto pw1 = type_seq(engine, "pwkk");
            CHECK(pw1.page_candidates.size() >= 2);
            CHECK(pw1.page_candidates[0].text == "窗口" && pw1.page_candidates[1].text == "容器");
            auto pick_rq = engine.select_candidate(1);
            CHECK(pick_rq.consumed && pick_rq.commit_text == "容器" && !pick_rq.committed_emoji);
            CHECK(freq_store.is_dirty());
            CHECK(freq_store.save(temp_freq, &err));
            CHECK(!freq_store.is_dirty());

            auto pw2 = type_seq(engine, "pwkk");
            CHECK(pw2.page_candidates.size() >= 2);
            CHECK(pw2.page_candidates[0].text == "容器" && pw2.page_candidates[1].text == "窗口");
            engine.reset_composition();

            // 1-code JianMa ('g') is unaffected by dynamic frequency
            auto g_dyn = type_seq(engine, "g");
            CHECK(!g_dyn.page_candidates.empty() && g_dyn.page_candidates[0].text == "一");
            engine.reset_composition();

            // Disabling enable_dynamic_freq restores original static order
            cfg.enable_dynamic_freq = false;
            engine.set_config(cfg);
            auto pw_off = type_seq(engine, "pwkk");
            CHECK(pw_off.page_candidates.size() >= 2);
            CHECK(pw_off.page_candidates[0].text == "窗口" && pw_off.page_candidates[1].text == "容器");
            engine.reset_composition();

            // FreqStore reload from disk preserves counts
            wubi::FreqStore freq_reloaded;
            CHECK(freq_reloaded.load(temp_freq, &err));
            const auto rq_stat = freq_reloaded.lookup("pwkk", "容器");
            CHECK(rq_stat.has_value() && rq_stat->count == 1);
            engine.set_freq_store(nullptr);
            std::filesystem::remove(temp_freq);
        }

        std::cout << "[PASS] AuxDict leading-z Pinyin reverse lookup, zv Emoji mode, inline Emoji association, MRU, user_emoji & dynamic freq\n";
    }

    // 3. Persistence reload
    {
        wubi::UserDict reloaded;
        CHECK(reloaded.load(temp_user_file, dict, &err));
        const auto kaoy_hits = reloaded.lookup("kaoy");
        CHECK(!kaoy_hits.empty() && kaoy_hits[0].phrase == "哈基米");
        const auto qtir_hits = reloaded.lookup("qtir");
        CHECK(!qtir_hits.empty() && qtir_hits[0].phrase == "乌冬小助手");
        const auto hm_hits = reloaded.lookup("hm");
        CHECK(!hm_hits.empty() && hm_hits[0].phrase == "哈基米" && hm_hits[0].custom_code);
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
