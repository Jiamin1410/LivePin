#include "livepin/core/utf8.h"

#include <string>

#include "test_harness.h"

namespace {

void TestValidRoundTrips() {
    // Empty string
    {
        auto w = livepin::Utf8ToWideStrict("");
        LP_EXPECT_TRUE(w.ok());
        LP_EXPECT_TRUE(w.value().empty());
        auto u = livepin::WideToUtf8Strict(L"");
        LP_EXPECT_TRUE(u.ok());
        LP_EXPECT_TRUE(u.value().empty());
    }

    // ASCII + CJK + Supplementary Plane Emoji (U+1F4CC 📌 = F0 9F 93 8C <-> D83D DCCC)
    const std::string sample = "LivePin 动态画中画 · 活贴纸 \xF0\x9F\x93\x8C\xF0\x9F\x8E\xAC";
    LP_EXPECT_TRUE(livepin::IsValidUtf8(sample));

    auto wide_res = livepin::Utf8ToWideStrict(sample);
    LP_EXPECT_TRUE(wide_res.ok());

    auto utf8_back = livepin::WideToUtf8Strict(wide_res.value());
    LP_EXPECT_TRUE(utf8_back.ok());
    LP_EXPECT_EQ(utf8_back.value(), sample);

    // Embedded NUL preservation ("abc" = 3, '\0' = 1, "中文" = 6 -> 10 UTF-8 bytes)
    const char raw_with_nul[] = "abc\0中文";
    const std::string with_nul(raw_with_nul, sizeof(raw_with_nul) - 1);
    LP_EXPECT_EQ(with_nul.size(), static_cast<size_t>(10));
    auto wide_nul = livepin::Utf8ToWideStrict(with_nul);
    LP_EXPECT_TRUE(wide_nul.ok());
    LP_EXPECT_EQ(wide_nul.value().size(), static_cast<size_t>(6));
    auto back_nul = livepin::WideToUtf8Strict(wide_nul.value());
    LP_EXPECT_TRUE(back_nul.ok());
    LP_EXPECT_EQ(back_nul.value(), with_nul);
}

void TestMalformedUtf8Rejection() {
    // Overlong 2-byte NUL (C0 80)
    const std::string overlong2("\xC0\x80", 2);
    LP_EXPECT_FALSE(livepin::IsValidUtf8(overlong2));
    LP_EXPECT_FALSE(livepin::Utf8ToWideStrict(overlong2).ok());

    // Overlong 3-byte (E0 80 80)
    const std::string overlong3("\xE0\x80\x80", 3);
    LP_EXPECT_FALSE(livepin::IsValidUtf8(overlong3));
    LP_EXPECT_FALSE(livepin::Utf8ToWideStrict(overlong3).ok());

    // Overlong 4-byte (F0 80 80 80)
    const std::string overlong4("\xF0\x80\x80\x80", 4);
    LP_EXPECT_FALSE(livepin::IsValidUtf8(overlong4));
    LP_EXPECT_FALSE(livepin::Utf8ToWideStrict(overlong4).ok());

    // UTF-8 encoded surrogate U+D800 (ED A0 80)
    const std::string utf8_surrogate("\xED\xA0\x80", 3);
    LP_EXPECT_FALSE(livepin::IsValidUtf8(utf8_surrogate));
    LP_EXPECT_FALSE(livepin::Utf8ToWideStrict(utf8_surrogate).ok());

    // Out-of-range > U+10FFFF (F4 90 80 80)
    const std::string above_max("\xF4\x90\x80\x80", 4);
    LP_EXPECT_FALSE(livepin::IsValidUtf8(above_max));
    LP_EXPECT_FALSE(livepin::Utf8ToWideStrict(above_max).ok());

    // Truncated 3-byte CJK
    const std::string truncated("\xE4\xB8", 2);
    LP_EXPECT_FALSE(livepin::IsValidUtf8(truncated));
    LP_EXPECT_FALSE(livepin::Utf8ToWideStrict(truncated).ok());
}

void TestMalformedWideSurrogatesAndLossyFallback() {
    // Unpaired high surrogate
    const wchar_t lone_high[] = {L'A', static_cast<wchar_t>(0xD83D), L'B', 0};
    LP_EXPECT_FALSE(livepin::WideToUtf8Strict(lone_high).ok());

    // Unpaired low surrogate
    const wchar_t lone_low[] = {static_cast<wchar_t>(0xDCCC), L'Z', 0};
    LP_EXPECT_FALSE(livepin::WideToUtf8Strict(lone_low).ok());

    // Lossy fallback replaces invalid bytes/surrogates with U+FFFD (EF BF BD)
    const std::string lossy_u8 = livepin::WideToUtf8Lossy(lone_high);
    LP_EXPECT_TRUE(livepin::IsValidUtf8(lossy_u8));
    LP_EXPECT_EQ(lossy_u8, std::string("A\xEF\xBF\xBD" "B"));

    const std::wstring lossy_w = livepin::Utf8ToWideLossy(std::string("X\xFF" "Y", 3));
    LP_EXPECT_EQ(lossy_w.size(), static_cast<size_t>(3));
    LP_EXPECT_EQ(static_cast<uint16_t>(lossy_w[1]), static_cast<uint16_t>(0xFFFDu));
}

}  // namespace

int main() {
    TestValidRoundTrips();
    TestMalformedUtf8Rejection();
    TestMalformedWideSurrogatesAndLossyFallback();
    return livepin_test::FinalizeSuite("test_utf8");
}
