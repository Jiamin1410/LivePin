#include "livepin/core/json_config.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <string>

#include "livepin/core/i18n.h"
#include "livepin/core/utf8.h"
#include "test_harness.h"

namespace {

void TestRfc8259JsonParser() {
    // UTF-8 BOM + escapes + surrogate pair (\uD83D\uDCCC -> 📌) + nested structures
    const std::string doc =
        "\xEF\xBB\xBF{\n"
        "  \"title\": \"LivePin \\u4E2D\\u6587 \\uD83D\\uDCCC\",\n"
        "  \"enabled\": true,\n"
        "  \"ratio\": -12.5e2,\n"
        "  \"empty_val\": null,\n"
        "  \"items\": [1, 2, 3]\n"
        "}";

    auto res = livepin::ParseJson(doc);
    LP_EXPECT_TRUE(res.ok());
    const auto& root = res.value();
    LP_EXPECT_TRUE(root.IsObject());
    LP_EXPECT_EQ(root.Find("title")->AsString(), std::string("LivePin 中文 \xF0\x9F\x93\x8C"));
    LP_EXPECT_EQ(root.Find("enabled")->AsBool(), true);
    LP_EXPECT_NEAR(root.Find("ratio")->AsNumber(), -1250.0, 1e-6);
    LP_EXPECT_TRUE(root.Find("empty_val")->IsNull());
    LP_EXPECT_EQ(root.Find("items")->AsArray().size(), static_cast<size_t>(3));
    LP_EXPECT_EQ(root.Find("items")->AsArray()[2].AsInt64(), 3);

    // Invalid JSON inputs must be rejected cleanly
    LP_EXPECT_FALSE(livepin::ParseJson("").ok());
    LP_EXPECT_FALSE(livepin::ParseJson("{\"a\": 01}").ok());          // leading zero
    LP_EXPECT_FALSE(livepin::ParseJson("{\"a\": 1,}").ok());          // trailing comma
    LP_EXPECT_FALSE(livepin::ParseJson("{\"a\": \"\\uD83D\"}").ok()); // lone surrogate
    LP_EXPECT_FALSE(livepin::ParseJson("{\"a\": true} trailing").ok());
}

void TestHotkeyChordParser() {
    auto r1 = livepin::ParseHotkeyChord(" ctrl + shift + a ");
    LP_EXPECT_TRUE(r1.ok());
    LP_EXPECT_EQ(r1.value().modifiers, static_cast<uint32_t>(livepin::kHotkeyModCtrl | livepin::kHotkeyModShift));
    LP_EXPECT_EQ(r1.value().virtual_key, static_cast<uint32_t>('A'));
    LP_EXPECT_EQ(livepin::FormatHotkeyChord(r1.value()), std::string("Ctrl+Shift+A"));

    auto r2 = livepin::ParseHotkeyChord("Alt+2");
    LP_EXPECT_TRUE(r2.ok());
    LP_EXPECT_EQ(livepin::FormatHotkeyChord(r2.value()), std::string("Alt+2"));

    auto r3 = livepin::ParseHotkeyChord("Win+F12");
    LP_EXPECT_TRUE(r3.ok());
    LP_EXPECT_EQ(livepin::FormatHotkeyChord(r3.value()), std::string("Win+F12"));

    // Reject invalid chords
    LP_EXPECT_FALSE(livepin::ParseHotkeyChord("").ok());
    LP_EXPECT_FALSE(livepin::ParseHotkeyChord("Ctrl+Shift").ok());
    LP_EXPECT_FALSE(livepin::ParseHotkeyChord("Ctrl+A+B").ok());
    LP_EXPECT_FALSE(livepin::ParseHotkeyChord("Alt+UnknownKey").ok());
}

void TestAtomicConfigPersistenceWithUnicodePath() {
    wchar_t temp_dir[MAX_PATH]{};
    const DWORD len = ::GetTempPathW(MAX_PATH, temp_dir);
    LP_EXPECT_TRUE(len > 0 && len < MAX_PATH);

    const std::wstring sub_dir = std::wstring(temp_dir) + L"LivePin_测试配置_" +
                                 std::to_wstring(::GetCurrentProcessId());
    ::CreateDirectoryW(sub_dir.c_str(), nullptr);

    const std::wstring cfg_wpath = sub_dir + L"\\设置_config.json";
    const std::string cfg_u8path = livepin::WideToUtf8Lossy(cfg_wpath);

    livepin::AppConfig cfg = livepin::AppConfig::WithDefaults();
    cfg.start_with_windows = true;
    cfg.ui_language = "en-US";
    cfg.log_level = "debug";
    cfg.gif.target_fps = 24;
    cfg.pip.default_opacity_percent = 85;
    cfg.translation.model_name = "deepseek-chat";
    cfg.hotkeys.live_pip = livepin::ParseHotkeyChord("Ctrl+Alt+P").value();

    const livepin::Status save_st = livepin::SaveAppConfigToFileAtomic(cfg_u8path, cfg);
    LP_EXPECT_TRUE(save_st.ok());

    auto loaded_res = livepin::LoadAppConfigFromFile(cfg_u8path);
    LP_EXPECT_TRUE(loaded_res.ok());
    const auto& loaded = loaded_res.value();

    LP_EXPECT_EQ(loaded.start_with_windows, true);
    LP_EXPECT_EQ(loaded.ui_language, std::string("en-US"));
    LP_EXPECT_EQ(loaded.log_level, std::string("debug"));
    LP_EXPECT_EQ(loaded.gif.target_fps, 24);
    LP_EXPECT_EQ(loaded.pip.default_opacity_percent, 85);
    LP_EXPECT_EQ(loaded.translation.model_name, std::string("deepseek-chat"));
    LP_EXPECT_EQ(loaded.hotkeys.live_pip, cfg.hotkeys.live_pip);
    LP_EXPECT_EQ(livepin::FormatHotkeyChord(loaded.hotkeys.toggle_hide_all), std::string("Alt+4"));

    ::DeleteFileW(cfg_wpath.c_str());
    ::RemoveDirectoryW(sub_dir.c_str());
}

void TestUiLanguageSwitching() {
    LP_EXPECT_EQ(livepin::ParseUiLanguage("en-US"), livepin::UiLanguage::kEnUs);
    LP_EXPECT_EQ(livepin::ParseUiLanguage("EN"), livepin::UiLanguage::kEnUs);
    LP_EXPECT_EQ(livepin::ParseUiLanguage(" en-gb "), livepin::UiLanguage::kEnUs);
    LP_EXPECT_EQ(livepin::ParseUiLanguage("zh-CN"), livepin::UiLanguage::kZhCn);
    LP_EXPECT_EQ(livepin::ParseUiLanguage("unknown"), livepin::UiLanguage::kZhCn);
    LP_EXPECT_EQ(std::string(livepin::UiLanguageToCode(livepin::UiLanguage::kZhCn)), std::string("zh-CN"));
    LP_EXPECT_EQ(std::string(livepin::UiLanguageToCode(livepin::UiLanguage::kEnUs)), std::string("en-US"));

    livepin::SetUiLanguage(livepin::UiLanguage::kEnUs);
    LP_EXPECT_TRUE(livepin::IsEnglishUi());
    LP_EXPECT_EQ(std::wstring(livepin::Tr(L"中文", L"English")), std::wstring(L"English"));
    LP_EXPECT_EQ(std::string(livepin::TrUtf8("贴纸", "Sticky")), std::string("Sticky"));

    livepin::SetUiLanguage(livepin::UiLanguage::kZhCn);
    LP_EXPECT_FALSE(livepin::IsEnglishUi());
    LP_EXPECT_EQ(std::wstring(livepin::Tr(L"中文", L"English")), std::wstring(L"中文"));
    LP_EXPECT_EQ(std::string(livepin::TrUtf8("贴纸", "Sticky")), std::string("贴纸"));
}

}  // namespace

int main() {
    TestRfc8259JsonParser();
    TestHotkeyChordParser();
    TestAtomicConfigPersistenceWithUnicodePath();
    TestUiLanguageSwitching();
    return livepin_test::FinalizeSuite("test_json_config");
}
