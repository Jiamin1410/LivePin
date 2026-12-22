#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "livepin/core/sticky_model.h"
#include "livepin/core/utf8.h"
#include "livepin/platform/raii_handles.h"
#include "livepin/platform/win32_dpi.h"
#include "livepin/sticky/ocr_engine.h"
#include "test_harness.h"

namespace {

struct TextItem {
    int x = 0;
    int y = 0;
    const wchar_t* font = L"Microsoft YaHei UI";
    int font_h = 16;
    int weight = FW_NORMAL;
    COLORREF fg = RGB(20, 20, 20);
    std::wstring text;
    bool draw_icon = false;
    COLORREF icon_col = RGB(0, 120, 215);
};

struct HighlightBox {
    RECT rc{};
    COLORREF col = RGB(255, 255, 0);
};

struct OcrScenario {
    const char* name = "";
    int width = 400;
    int height = 200;
    COLORREF bg = RGB(255, 255, 255);
    bool draw_grid = false;
    bool draw_outer_box = false;
    COLORREF grid_col = RGB(200, 200, 200);
    std::vector<HighlightBox> highlights;
    std::vector<TextItem> items;
    std::string expected_utf8;
    double min_accuracy = 0.0;  // Enforced gate in [0.0, 1.0]
};

std::vector<uint8_t> RenderScenarioBitmap(const OcrScenario& sc) {
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = sc.width;
    bi.bmiHeader.biHeight = -sc.height;  // top-down BGRA
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    livepin::UniqueMemoryDc dc(::CreateCompatibleDC(nullptr));
    livepin::UniqueBitmap bmp(::CreateDIBSection(dc.Get(), &bi, DIB_RGB_COLORS, &bits, nullptr, 0));
    HGDIOBJ old_bmp = ::SelectObject(dc.Get(), bmp.Get());

    RECT full{0, 0, sc.width, sc.height};
    livepin::UniqueBrush bg_brush(::CreateSolidBrush(sc.bg));
    ::FillRect(dc.Get(), &full, bg_brush.Get());

    for (const auto& hb : sc.highlights) {
        livepin::UniqueBrush hbr(::CreateSolidBrush(hb.col));
        ::FillRect(dc.Get(), &hb.rc, hbr.Get());
    }
    if (sc.draw_outer_box) {
        livepin::UniquePen pen(::CreatePen(PS_SOLID, 2, RGB(20, 20, 20)));
        HGDIOBJ old_pen = ::SelectObject(dc.Get(), pen.Get());
        HGDIOBJ old_br = ::SelectObject(dc.Get(), ::GetStockObject(NULL_BRUSH));
        ::Rectangle(dc.Get(), 8, 34, sc.width - 8, sc.height - 6);
        ::SelectObject(dc.Get(), old_br);
        ::SelectObject(dc.Get(), old_pen);
    }

    if (sc.draw_grid) {
        livepin::UniquePen pen(::CreatePen(PS_SOLID, 1, sc.grid_col));
        HGDIOBJ old_pen = ::SelectObject(dc.Get(), pen.Get());
        for (int y = 10; y < sc.height - 5; y += 30) {
            ::MoveToEx(dc.Get(), 10, y, nullptr);
            ::LineTo(dc.Get(), sc.width - 10, y);
        }
        for (int x = 10; x < sc.width - 5; x += 105) {
            ::MoveToEx(dc.Get(), x, 10, nullptr);
            ::LineTo(dc.Get(), x, sc.height - 15);
        }
        ::SelectObject(dc.Get(), old_pen);
    }

    ::SetBkMode(dc.Get(), TRANSPARENT);
    for (const auto& item : sc.items) {
        if (item.draw_icon) {
            RECT irc{item.x - 22, item.y + 2, item.x - 6, item.y + item.font_h - 2};
            livepin::UniqueBrush ibr(::CreateSolidBrush(item.icon_col));
            ::FillRect(dc.Get(), &irc, ibr.Get());
        }
        livepin::UniqueFont f(::CreateFontW(
            -item.font_h, 0, 0, 0, item.weight, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH, item.font));
        HGDIOBJ old_f = ::SelectObject(dc.Get(), f.Get());
        ::SetTextColor(dc.Get(), item.fg);
        ::TextOutW(dc.Get(), item.x, item.y, item.text.c_str(), static_cast<int>(item.text.size()));
        ::SelectObject(dc.Get(), old_f);
    }
    ::GdiFlush();

    std::vector<uint8_t> out(static_cast<size_t>(sc.width) * static_cast<size_t>(sc.height) * 4u);
    std::memcpy(out.data(), bits, out.size());
    for (size_t i = 3; i < out.size(); i += 4) out[i] = 255u;

    ::SelectObject(dc.Get(), old_bmp);
    return out;
}

std::vector<uint32_t> DecodeNormalizedCodepoints(const std::string& s) {
    std::vector<uint32_t> cps;
    const size_t n = s.size();
    size_t i = 0;
    while (i < n) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        uint32_t cp = c;
        size_t len = 1;
        if ((c & 0x80u) == 0u) {
            cp = c;
            len = 1;
        } else if ((c & 0xE0u) == 0xC0u && i + 1 < n) {
            cp = ((c & 0x1Fu) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3Fu);
            len = 2;
        } else if ((c & 0xF0u) == 0xE0u && i + 2 < n) {
            cp = ((c & 0x0Fu) << 12) |
                 ((static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 6) |
                 (static_cast<unsigned char>(s[i + 2]) & 0x3Fu);
            len = 3;
        } else if ((c & 0xF8u) == 0xF0u && i + 3 < n) {
            cp = ((c & 0x07u) << 18) |
                 ((static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 12) |
                 ((static_cast<unsigned char>(s[i + 2]) & 0x3Fu) << 6) |
                 (static_cast<unsigned char>(s[i + 3]) & 0x3Fu);
            len = 4;
        }
        i += len;
        if (cp == '\r' || cp == '\n' || cp == '\t' || cp == ' ') continue;
        cps.push_back(cp);
    }
    return cps;
}

double ComputeCharAccuracy(const std::string& expected, const std::string& actual) {
    const auto a = DecodeNormalizedCodepoints(expected);
    const auto b = DecodeNormalizedCodepoints(actual);
    if (a.empty() && b.empty()) return 1.0;
    if (a.empty() || b.empty()) return 0.0;

    const size_t m = a.size();
    const size_t n = b.size();
    std::vector<size_t> prev(n + 1), cur(n + 1);
    for (size_t j = 0; j <= n; ++j) prev[j] = j;
    for (size_t i = 1; i <= m; ++i) {
        cur[0] = i;
        for (size_t j = 1; j <= n; ++j) {
            const size_t cost = (a[i - 1] == b[j - 1]) ? 0u : 1u;
            cur[j] = std::min({prev[j] + 1u, cur[j - 1] + 1u, prev[j - 1] + cost});
        }
        std::swap(prev, cur);
    }
    const size_t dist = prev[n];
    const size_t denom = std::max(m, n);
    return std::max(0.0, 1.0 - static_cast<double>(dist) / static_cast<double>(denom));
}

std::string FlattenSingleLine(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (c == '\r') continue;
        if (c == '\n') {
            out += " | ";
        } else {
            out.push_back(c);
        }
    }
    return out;
}

std::vector<OcrScenario> BuildScenarios() {
    std::vector<OcrScenario> list;

    // 1. Explorer Narrow Sidebar (14px YaHei UI + icons + CN/EN/drive letters)
    {
        OcrScenario s{};
        s.name = "01_Explorer_Sidebar_14px";
        s.width = 210;
        s.height = 290;
        s.bg = RGB(248, 249, 250);
        s.items = {
            {44, 14, L"Microsoft YaHei UI", 15, FW_NORMAL, RGB(24, 24, 24), L"\u4E3B\u6587\u4EF6\u5939", true, RGB(180, 140, 100)},
            {44, 42, L"Microsoft YaHei UI", 15, FW_NORMAL, RGB(24, 24, 24), L"\u56FE\u5E93", true, RGB(0, 120, 215)},
            {44, 70, L"Microsoft YaHei UI", 15, FW_NORMAL, RGB(24, 24, 24), L"\u684C\u9762", true, RGB(0, 150, 200)},
            {44, 98, L"Microsoft YaHei UI", 15, FW_NORMAL, RGB(24, 24, 24), L"\u4E0B\u8F7D", true, RGB(20, 160, 120)},
            {44, 126, L"Microsoft YaHei UI", 15, FW_NORMAL, RGB(24, 24, 24), L"\u6587\u6863", true, RGB(120, 130, 150)},
            {44, 154, L"Microsoft YaHei UI", 15, FW_NORMAL, RGB(24, 24, 24), L"ProjectDocs", true, RGB(220, 180, 50)},
            {44, 182, L"Microsoft YaHei UI", 15, FW_NORMAL, RGB(24, 24, 24), L"workspace", true, RGB(220, 180, 50)},
            {44, 210, L"Microsoft YaHei UI", 15, FW_NORMAL, RGB(24, 24, 24), L"\u6B64\u7535\u8111", true, RGB(0, 120, 215)},
            {44, 238, L"Microsoft YaHei UI", 15, FW_NORMAL, RGB(24, 24, 24), L"System (C:)", true, RGB(90, 110, 130)},
            {44, 264, L"Microsoft YaHei UI", 15, FW_NORMAL, RGB(24, 24, 24), L"Data (D:)", true, RGB(90, 110, 130)}
        };
        s.expected_utf8 = "主文件夹 图库 桌面 下载 文档 ProjectDocs workspace 此电脑 System (C:) Data (D:)";
        s.min_accuracy = 0.85;
        list.push_back(std::move(s));
    }

    // 2. Dark Mode Code Editor (VS Code Dark+ #1E1E1E, 15px Consolas, syntax colors)
    {
        OcrScenario s{};
        s.name = "02_DarkMode_Code_15px";
        s.width = 480;
        s.height = 140;
        s.bg = RGB(30, 30, 30);
        s.items = {
            {16, 16, L"Consolas", 15, FW_NORMAL, RGB(86, 156, 214), L"int main(int argc, char** argv) {"},
            {32, 44, L"Consolas", 15, FW_NORMAL, RGB(212, 212, 212), L"const char* app = \"LivePin v0.5\";"},
            {32, 72, L"Consolas", 15, FW_NORMAL, RGB(156, 220, 254), L"int max_mb = 25;"},
            {16, 100, L"Consolas", 15, FW_NORMAL, RGB(212, 212, 212), L"return 0; }"}
        };
        s.expected_utf8 = "int main(int argc, char** argv) { const char* app = \"LivePin v0.5\"; int max_mb = 25; return 0; }";
        s.min_accuracy = 0.85;
        list.push_back(std::move(s));
    }

    // 3. WeChat Green Bubble (Small 15px Chinese + numbers + time on #95EC69)
    {
        OcrScenario s{};
        s.name = "03_WeChat_GreenBubble_15px";
        s.width = 420;
        s.height = 96;
        s.bg = RGB(149, 236, 105);
        s.items = {
            {14, 16, L"Microsoft YaHei UI", 16, FW_NORMAL, RGB(18, 18, 18), L"\u660E\u5929\u4E0A\u534810:30\u5F00\u4F1A\u8BA8\u8BBA\u7248\u672C\u53D1\u5E03\u4E8B\u5B9C\uFF0C"},
            {14, 48, L"Microsoft YaHei UI", 16, FW_NORMAL, RGB(18, 18, 18), L"\u8BF7\u63D0\u524D\u51C6\u5907\u6D4B\u8BD5\u62A5\u544A\u548C\u6027\u80FD\u6570\u636E\u3002"}
        };
        s.expected_utf8 = "明天上午10:30开会讨论版本发布事宜，请提前准备测试报告和性能数据。";
        s.min_accuracy = 0.90;
        list.push_back(std::move(s));
    }

    // 4. Tightly Cropped Single Line (1px margin touching all borders!)
    {
        OcrScenario s{};
        s.name = "04_TightCrop_BorderTouch";
        s.width = 250;
        s.height = 24;
        s.bg = RGB(255, 255, 255);
        s.items = {
            {2, 2, L"Microsoft YaHei UI", 17, FW_NORMAL, RGB(20, 20, 20), L"\u786E\u8BA4\u63D0\u4EA4\u8BA2\u5355 \x00A5" L"1,299.00"}
        };
        s.expected_utf8 = "确认提交订单 ¥1,299.00";
        s.min_accuracy = 0.85;
        list.push_back(std::move(s));
    }

    // 5. Low-Contrast Muted Light UI Text (#767676 on #F3F3F3)
    {
        OcrScenario s{};
        s.name = "05_LowContrast_LightUI";
        s.width = 360;
        s.height = 84;
        s.bg = RGB(243, 243, 243);
        s.items = {
            {14, 14, L"Microsoft YaHei UI", 15, FW_NORMAL, RGB(118, 118, 118), L"\u66F4\u65B0\u65F6\u95F4\uFF1A2026-12-22 12:30"},
            {14, 44, L"Microsoft YaHei UI", 15, FW_NORMAL, RGB(118, 118, 118), L"Status: Connected (12ms)"}
        };
        s.expected_utf8 = "更新时间：2026-12-22 12:30 Status: Connected (12ms)";
        s.min_accuracy = 0.85;
        list.push_back(std::move(s));
    }

    // 6. Low-Contrast Dark Slate UI (#94A3B8 on #1E293B)
    {
        OcrScenario s{};
        s.name = "06_DarkSlate_MutedUI";
        s.width = 380;
        s.height = 84;
        s.bg = RGB(30, 41, 59);
        s.items = {
            {14, 14, L"Microsoft YaHei UI", 15, FW_NORMAL, RGB(148, 163, 184), L"\u5F53\u524D\u5185\u5B58\u5360\u7528\uFF1A1.93 MB"},
            {14, 44, L"Microsoft YaHei UI", 15, FW_NORMAL, RGB(226, 232, 240), L"\u79BB\u7EBFOCR\u5F15\u64CE\u5DF2\u5C31\u7EEA"}
        };
        s.expected_utf8 = "当前内存占用：1.93 MB 离线OCR引擎已就绪";
        s.min_accuracy = 0.85;
        list.push_back(std::move(s));
    }

    // 7. Bordered Financial / Data Table (Dense digits, decimals, negatives, %)
    {
        OcrScenario s{};
        s.name = "07_DataTable_Grid_14px";
        s.width = 440;
        s.height = 115;
        s.bg = RGB(255, 255, 255);
        s.draw_grid = true;
        s.grid_col = RGB(180, 180, 180);
        s.items = {
            {18, 16, L"Microsoft YaHei UI", 15, FW_BOLD, RGB(20, 20, 20), L"\u9879\u76EE"},
            {124, 16, L"Microsoft YaHei UI", 15, FW_BOLD, RGB(20, 20, 20), L"\u9884\u7B97"},
            {228, 16, L"Microsoft YaHei UI", 15, FW_BOLD, RGB(20, 20, 20), L"\u5B9E\u9645"},
            {334, 16, L"Microsoft YaHei UI", 15, FW_BOLD, RGB(20, 20, 20), L"\u5DEE\u5F02"},
            {18, 46, L"Microsoft YaHei UI", 15, FW_NORMAL, RGB(20, 20, 20), L"\u7814\u53D1\u8D39\u7528"},
            {124, 46, L"Microsoft YaHei UI", 15, FW_NORMAL, RGB(20, 20, 20), L"128,500"},
            {228, 46, L"Microsoft YaHei UI", 15, FW_NORMAL, RGB(20, 20, 20), L"124,066"},
            {334, 46, L"Microsoft YaHei UI", 15, FW_NORMAL, RGB(20, 20, 20), L"-3.45%"},
            {18, 76, L"Microsoft YaHei UI", 15, FW_NORMAL, RGB(20, 20, 20), L"\u4E91\u670D\u52A1\u5668"},
            {124, 76, L"Microsoft YaHei UI", 15, FW_NORMAL, RGB(20, 20, 20), L"45,000"},
            {228, 76, L"Microsoft YaHei UI", 15, FW_NORMAL, RGB(20, 20, 20), L"46,800"},
            {334, 76, L"Microsoft YaHei UI", 15, FW_NORMAL, RGB(20, 20, 20), L"+4.00%"}
        };
        s.expected_utf8 = "项目 预算 实际 差异 研发费用 128,500 124,066 -3.45% 云服务器 45,000 46,800 +4.00%";
        s.min_accuracy = 0.85;
        list.push_back(std::move(s));
    }

    // 8. Tiny Status Bar Text (12px small UI font)
    {
        OcrScenario s{};
        s.name = "08_TinyStatusBar_12px";
        s.width = 360;
        s.height = 40;
        s.bg = RGB(240, 240, 240);
        s.items = {
            {12, 12, L"Microsoft YaHei UI", 12, FW_NORMAL, RGB(32, 32, 32), L"UTF-8   CRLF   Ln 42, Col 18   \u7F29\u653E 150%"}
        };
        s.expected_utf8 = "UTF-8 CRLF Ln 42, Col 18 缩放 150%";
        s.min_accuracy = 0.80;
        list.push_back(std::move(s));
    }

    // 9. Pure English Technical Paragraph (Segoe UI 15px, mixed case, punctuation)
    {
        OcrScenario s{};
        s.name = "09_English_Tech_15px";
        s.width = 480;
        s.height = 88;
        s.bg = RGB(255, 255, 255);
        s.items = {
            {16, 16, L"Segoe UI", 16, FW_NORMAL, RGB(20, 20, 20), L"Hello World! LivePin uses Direct2D and WinHTTP."},
            {16, 46, L"Segoe UI", 16, FW_NORMAL, RGB(20, 20, 20), L"Download release v0.5 from https://example.com/api"}
        };
        s.expected_utf8 = "Hello World! LivePin uses Direct2D and WinHTTP. Download release v0.5 from https://example.com/api";
        s.min_accuracy = 0.90;
        list.push_back(std::move(s));
    }

    // 10. Colored High-Saturation Banner (White text on #0078D4 blue)
    {
        OcrScenario s{};
        s.name = "10_BlueBanner_WhiteText";
        s.width = 360;
        s.height = 84;
        s.bg = RGB(0, 120, 212);
        s.items = {
            {18, 16, L"Microsoft YaHei UI", 16, FW_BOLD, RGB(255, 255, 255), L"\u7ACB\u5373\u4E0B\u8F7D\u6700\u65B0\u7248\u5B89\u88C5\u5305"},
            {18, 48, L"Microsoft YaHei UI", 15, FW_NORMAL, RGB(240, 248, 255), L"Export to Excel / Markdown"}
        };
        s.expected_utf8 = "立即下载最新版安装包 Export to Excel / Markdown";
        s.min_accuracy = 0.90;
        list.push_back(std::move(s));
    }

    // 11. Pure Black Terminal / PowerShell Log (14px Consolas green/white on #0C0C0C)
    {
        OcrScenario s{};
        s.name = "11_DarkTerminal_Log_14px";
        s.width = 460;
        s.height = 84;
        s.bg = RGB(12, 12, 12);
        s.items = {
            {14, 16, L"Consolas", 15, FW_NORMAL, RGB(78, 201, 176), L"[PASS] test_sticky_runtime (37 assertions)"},
            {14, 46, L"Consolas", 15, FW_NORMAL, RGB(230, 230, 230), L"RUNNING PID=71516 PrivateMB=1.93"}
        };
        s.expected_utf8 = "[PASS] test_sticky_runtime (37 assertions) RUNNING PID=71516 PrivateMB=1.93";
        s.min_accuracy = 0.90;
        list.push_back(std::move(s));
    }

    // 12. Mixed Chinese/English Article Paragraph (16px YaHei UI with CJK punctuation)
    {
        OcrScenario s{};
        s.name = "12_MixedArticle_16px";
        s.width = 480;
        s.height = 96;
        s.bg = RGB(255, 255, 255);
        s.items = {
            {16, 16, L"Microsoft YaHei UI", 16, FW_NORMAL, RGB(28, 28, 28), L"LivePin \u662F\u4E00\u6B3E\u539F\u751F\u9AD8\u6027\u80FD\u684C\u9762\u6548\u7387\u5DE5\u5177\uFF0C"},
            {16, 48, L"Microsoft YaHei UI", 16, FW_NORMAL, RGB(28, 28, 28), L"\u652F\u6301\u5C40\u90E8\u753B\u4E2D\u753B\u3001\u6781\u901F\u5F55 GIF \u4E0E\u79BB\u7EBF\u8BC6\u5B57\u7FFB\u8BD1\u3002"}
        };
        s.expected_utf8 = "LivePin是一款原生高性能桌面效率工具，支持局部画中画、极速录GIF与离线识字翻译。";
        s.min_accuracy = 0.90;
        list.push_back(std::move(s));
    }

    // 13. Excel Bank Form (Yellow highlights + SimSun/YaHei + Red asterisks + outer black border)
    {
        OcrScenario s{};
        s.name = "13_Excel_BankForm_Yellow";
        s.width = 640;
        s.height = 246;
        s.bg = RGB(255, 255, 255);
        s.draw_outer_box = true;
        s.highlights = {
            {{190, 44, 610, 74}, RGB(255, 255, 0)},
            {{190, 82, 610, 112}, RGB(255, 255, 0)},
            {{190, 122, 610, 152}, RGB(255, 255, 0)},
            {{190, 162, 610, 192}, RGB(255, 255, 0)},
            {{190, 202, 610, 232}, RGB(255, 255, 0)}
        };
        s.items = {
            {12, 10, L"Microsoft YaHei UI", 16, FW_BOLD, RGB(0, 0, 0), L"Bank Information \u94F6\u884C\u4FE1\u606F"},
            {14, 52, L"Microsoft YaHei UI", 15, FW_NORMAL, RGB(0, 0, 0), L"\u5F00\u6237\u540D Beneficiary"},
            {196, 52, L"SimSun", 15, FW_NORMAL, RGB(0, 0, 0), L"\u5F20\u4E09\u4E30"},
            {14, 90, L"Microsoft YaHei UI", 15, FW_NORMAL, RGB(0, 0, 0), L"\u94F6\u884C\u5361\u53F7 Bank Account No"},
            {196, 90, L"Microsoft YaHei UI", 15, FW_NORMAL, RGB(0, 0, 0), L"622200000"},
            {14, 126, L"Microsoft YaHei UI", 15, FW_NORMAL, RGB(0, 0, 0), L"\u94F6\u884C\u5206\u884C\u652F\u884C\u540D\u79F0"},
            {14, 144, L"Microsoft YaHei UI", 14, FW_NORMAL, RGB(0, 0, 0), L"Bank Branch Name"},
            {196, 130, L"SimSun", 15, FW_NORMAL, RGB(0, 0, 0), L"\u793A\u4F8B\u94F6\u884C\u6D4B\u8BD5\u5E02\u4E2D\u5FC3\u5927\u9053\u652F\u884C"},
            {14, 166, L"Microsoft YaHei UI", 15, FW_NORMAL, RGB(0, 0, 0), L"\u94F6\u884C\u884C\u53F7"},
            {14, 184, L"Microsoft YaHei UI", 14, FW_NORMAL, RGB(0, 0, 0), L"Bank Key"},
            {196, 170, L"Microsoft YaHei UI", 15, FW_NORMAL, RGB(0, 0, 0), L"10001"},
            {14, 210, L"Microsoft YaHei UI", 15, FW_NORMAL, RGB(0, 0, 0), L"\u540C\u57CE\uFF0851\uFF09\u6216\u5F02\u5730\uFF0852\uFF09"},
            {196, 210, L"Microsoft YaHei UI", 15, FW_NORMAL, RGB(0, 0, 0), L"52"}
        };
        s.expected_utf8 = "Bank Information 银行信息 开户名 Beneficiary 张三丰 银行卡号 Bank Account No 622200000 银行分行支行名称 示例银行测试市中心大道支行 Bank Branch Name 银行行号 10001 Bank Key 同城（51）或异地（52） 52";
        s.min_accuracy = 0.92;
        list.push_back(std::move(s));
    }

    // 14. Dense SimSun (宋体) 14px Chinese Office Document
    {
        OcrScenario s{};
        s.name = "14_SimSun_Office_14px";
        s.width = 480;
        s.height = 92;
        s.bg = RGB(255, 255, 255);
        s.items = {
            {16, 16, L"SimSun", 14, FW_NORMAL, RGB(15, 15, 15), L"\u7B2C\u4E00\u6761\uFF1A\u94F6\u884C\u8D26\u6237\u53D8\u66F4\u9700\u63D0\u524D\u4E09\u4E2A\u5DE5\u4F5C\u65E5\u63D0\u4EA4\u4E66\u9762\u7533\u8BF7\u3002"},
            {16, 48, L"SimSun", 14, FW_NORMAL, RGB(15, 15, 15), L"\u7B2C\u4E8C\u6761\uFF1A\u8D22\u52A1\u90E8\u5BA1\u6838\u901A\u8FC7\u540E\u4E8E\u6B21\u670815\u65E5\u524D\u5B8C\u6210\u7ED3\u7B97\u3002"}
        };
        s.expected_utf8 = "第一条：银行账户变更需提前三个工作日提交书面申请。第二条：财务部审核通过后于次月15日前完成结算。";
        s.min_accuracy = 0.92;
        list.push_back(std::move(s));
    }

    // 15. Red Error Alert & Blue Hyperlink Text
    {
        OcrScenario s{};
        s.name = "15_Colored_Links_Errors";
        s.width = 460;
        s.height = 88;
        s.bg = RGB(255, 255, 255);
        s.items = {
            {16, 16, L"Microsoft YaHei UI", 15, FW_NORMAL, RGB(217, 48, 37), L"\u9519\u8BEF\uFF1A\u9A8C\u8BC1\u7801\u5DF2\u8FC7\u671F\uFF0C\u8BF7\u91CD\u65B0\u83B7\u53D6 (ERR_401)"},
            {16, 48, L"Microsoft YaHei UI", 15, FW_NORMAL, RGB(26, 115, 232), L"\u67E5\u770B\u8BE6\u7EC6\u6587\u6863 https://docs.livepin.dev/ocr"}
        };
        s.expected_utf8 = "错误：验证码已过期，请重新获取 (ERR_401) 查看详细文档 https://docs.livepin.dev/ocr";
        s.min_accuracy = 0.92;
        list.push_back(std::move(s));
    }

    // 16. Invoice / Tax ID / Mixed Currency Receipt
    {
        OcrScenario s{};
        s.name = "16_Invoice_TaxID_Digits";
        s.width = 460;
        s.height = 96;
        s.bg = RGB(252, 252, 250);
        s.items = {
            {16, 14, L"Microsoft YaHei UI", 15, FW_NORMAL, RGB(30, 30, 30), L"\u7EB3\u7A0E\u4EBA\u8BC6\u522B\u53F7\uFF1A91440101MA59K8X27B"},
            {16, 42, L"Microsoft YaHei UI", 15, FW_NORMAL, RGB(30, 30, 30), L"\u53D1\u7968\u53F7\u7801\uFF1A244420000018934561"},
            {16, 70, L"Microsoft YaHei UI", 15, FW_BOLD, RGB(30, 30, 30), L"\u4EF7\u7A0E\u5408\u8BA1\uFF1A8,640.50\u5143"}
        };
        s.expected_utf8 = "纳税人识别号：91440101MA59K8X27B 发票号码：244420000018934561 价税合计：8,640.50元";
        s.min_accuracy = 0.92;
        list.push_back(std::move(s));
    }

    // 17. Mixed Bold Heading & Body Web UI Card (Light Gray Card)
    {
        OcrScenario s{};
        s.name = "17_WebCard_MixedWeight";
        s.width = 460;
        s.height = 92;
        s.bg = RGB(241, 245, 249);
        s.items = {
            {16, 14, L"Microsoft YaHei UI", 18, FW_BOLD, RGB(15, 23, 42), L"\u7CFB\u7EDF\u66F4\u65B0\u65E5\u5FD7 Release v0.5"},
            {16, 48, L"Microsoft YaHei UI", 14, FW_NORMAL, RGB(51, 65, 85), L"\u65B0\u589E\u79BB\u7EBFPP-OCRv4\u5F15\u64CE\uFF0C\u652F\u6301\u8868\u683C\u8FD8\u539F\u4E0E\u539F\u5730\u7FFB\u8BD1\u3002"}
        };
        s.expected_utf8 = "系统更新日志 Release v0.5 新增离线PP-OCRv4引擎，支持表格还原与原地翻译。";
        s.min_accuracy = 0.92;
        list.push_back(std::move(s));
    }

    // 18. Dense JSON API Payload (Consolas 14px Dark Background)
    {
        OcrScenario s{};
        s.name = "18_DarkJSON_Payload_14px";
        s.width = 460;
        s.height = 88;
        s.bg = RGB(24, 24, 27);
        s.items = {
            {14, 16, L"Consolas", 14, FW_NORMAL, RGB(206, 145, 120), L"{\"status\":\"ok\",\"code\":200,\"latency_ms\":89}"},
            {14, 46, L"Consolas", 14, FW_NORMAL, RGB(156, 220, 254), L"{\"engine\":\"PP-OCRv4\",\"lang\":\"zh-CN\"}"}
        };
        s.expected_utf8 = "{\"status\":\"ok\",\"code\":200,\"latency_ms\":89} {\"engine\":\"PP-OCRv4\",\"lang\":\"zh-CN\"}";
        s.min_accuracy = 0.90;
        list.push_back(std::move(s));
    }

    return list;
}

}  // namespace

int main(int argc, char** argv) {
    livepin::EnablePerMonitorDpiAwarenessV2();
    livepin::OcrEngineManager mgr;

    // Optional manual real-screenshot verification: test_ocr_accuracy.exe --raw <bgra_file> <w> <h>
    if (argc == 5 && std::strcmp(argv[1], "--raw") == 0) {
        const int32_t rw = std::atoi(argv[3]);
        const int32_t rh = std::atoi(argv[4]);
        FILE* fp = std::fopen(argv[2], "rb");
        if (fp != nullptr && rw > 0 && rh > 0) {
            std::vector<uint8_t> buf(static_cast<size_t>(rw) * static_cast<size_t>(rh) * 4u);
            const size_t got = std::fread(buf.data(), 1, buf.size(), fp);
            std::fclose(fp);
            if (got == buf.size()) {
                auto res = mgr.Recognize(buf.data(), rw, rh, rw * 4);
                if (res.ok()) {
                    const auto& doc = res.value();
                    std::printf("[REAL-IMAGE] Engine=%s | %.1f ms | lines=%u\n",
                                doc.engine_name.c_str(), doc.elapsed_ms, static_cast<unsigned>(doc.lines.size()));
                    for (size_t i = 0; i < doc.lines.size(); ++i) {
                        std::printf("  L%02u (conf=%.2f): %s\n",
                                    static_cast<unsigned>(i + 1), doc.lines[i].confidence, doc.lines[i].text.c_str());
                    }
                    mgr.Unload();
                    return 0;
                }
            }
        }
        return 1;
    }

    const auto scenarios = BuildScenarios();

    double sum_acc = 0.0;
    double sum_ms = 0.0;
    std::printf("=== LivePin OCR Accuracy Benchmark (%u Desktop Scenarios) ===\n",
                static_cast<unsigned>(scenarios.size()));

    for (const auto& sc : scenarios) {
        const auto pixels = RenderScenarioBitmap(sc);
        auto res = mgr.Recognize(pixels.data(), sc.width, sc.height, sc.width * 4);
        LP_EXPECT_TRUE(res.ok());
        if (!res.ok()) {
            std::printf("  [ERR ] %-28s | %s\n", sc.name, res.status().message.c_str());
            continue;
        }
        const auto& doc = res.value();
        // Verify bounding boxes stay in original image coordinates
        for (const auto& line : doc.lines) {
            LP_EXPECT_TRUE(line.bounds.x >= 0);
            LP_EXPECT_TRUE(line.bounds.y >= 0);
            LP_EXPECT_TRUE(line.bounds.Right() <= sc.width + 2);
            LP_EXPECT_TRUE(line.bounds.Bottom() <= sc.height + 2);
        }

        const std::string full = livepin::FormatSmartFullText(doc);
        const double acc = ComputeCharAccuracy(sc.expected_utf8, full);
        sum_acc += acc;
        sum_ms += doc.elapsed_ms;

        std::printf("  [%s] %-28s | acc=%5.1f%% | %5.1f ms | got=\"%s\"\n",
                    (acc >= sc.min_accuracy) ? "PASS" : "LOW ",
                    sc.name, acc * 100.0, doc.elapsed_ms,
                    FlattenSingleLine(full).c_str());
        if (acc < 0.999) {
            std::printf("         expected=\"%s\"\n", sc.expected_utf8.c_str());
        }
        LP_EXPECT_TRUE(acc >= sc.min_accuracy);
    }

    const double avg_acc = sum_acc / static_cast<double>(scenarios.size());
    const double avg_ms = sum_ms / static_cast<double>(scenarios.size());
    std::printf("=== Summary: Avg Accuracy = %.2f%% | Avg Latency = %.1f ms ===\n",
                avg_acc * 100.0, avg_ms);
    LP_EXPECT_TRUE(avg_acc >= 0.92);

    mgr.Unload();
    return livepin_test::FinalizeSuite("test_ocr_accuracy");
}
