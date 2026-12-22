#include "livepin/app/recent_captures_window.h"

#include <imm.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <string>

#include "livepin/core/i18n.h"
#include "livepin/core/utf8.h"
#include "livepin/platform/win32_dpi.h"

namespace livepin {
namespace {

constexpr wchar_t kRecentWndClass[] = L"LivePin.RecentCapturesWindow.v1";

// Restrained Light-Slate + Cobalt Blue palette (unified with SettingsWindow)
constexpr COLORREF kColCanvas = RGB(248, 250, 252);     // #F8FAFC
constexpr COLORREF kColCard = RGB(255, 255, 255);       // #FFFFFF
constexpr COLORREF kColThumbBg = RGB(241, 245, 249);    // #F1F5F9
constexpr COLORREF kColBorder = RGB(226, 232, 240);     // #E2E8F0
constexpr COLORREF kColBtnBorder = RGB(203, 213, 225);  // #CBD5E1
constexpr COLORREF kColAccent = RGB(37, 99, 235);       // #2563EB
constexpr COLORREF kColAccentDark = RGB(29, 78, 216);   // #1D4ED8
constexpr COLORREF kColAccentSoft = RGB(239, 246, 255); // #EFF6FF
constexpr COLORREF kColInk = RGB(15, 23, 42);           // #0F172A
constexpr COLORREF kColMuted = RGB(100, 116, 139);      // #64748B
constexpr COLORREF kColDangerBg = RGB(254, 242, 242);   // #FEF2F2
constexpr COLORREF kColDangerTxt = RGB(185, 28, 28);    // #B91C1C

constexpr int kClientW = 540;
constexpr int kClientH = 468;
constexpr int kHeaderH = 60;
constexpr int kCardH = 88;
constexpr int kCardGap = 10;
constexpr int kListPadTop = 12;
constexpr int kListPadBot = 14;

}  // namespace

RecentCapturesWindow::~RecentCapturesWindow() noexcept {
    Close();
}

void RecentCapturesWindow::ReleaseThemeResources() noexcept {
    ui_font_.Reset();
    bold_font_.Reset();
    title_font_.Reset();
    small_font_.Reset();
    buttons_.clear();
    thumbs_.clear();
    hover_thumb_id_ = 0;
    preview_capture_id_ = 0;
}

Status RecentCapturesWindow::EnsureWindowClassRegistered(HINSTANCE hinstance) noexcept {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &RecentCapturesWindow::WndProc;
    wc.hInstance = hinstance;
    wc.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kRecentWndClass;
    if (::RegisterClassExW(&wc) == 0 && ::GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return Status::Error(ErrorCode::kSystemApiFailure, "Failed to register RecentCapturesWindow class", ::GetLastError());
    }
    return Status::Ok();
}

int RecentCapturesWindow::S(int dip) const noexcept {
    return static_cast<int>(std::lround(static_cast<double>(dip) * DpiScaleFactor(dpi_)));
}

Status RecentCapturesWindow::Show(
    HINSTANCE hinstance,
    HWND owner_hwnd,
    const RecentCaptureStore* store,
    ActionCallback on_action) {
    store_ = store;
    on_action_ = std::move(on_action);

    if (IsOpen()) {
        Refresh();
        ::ShowWindow(hwnd_.Get(), SW_RESTORE);
        ::SetForegroundWindow(hwnd_.Get());
        return Status::Ok();
    }
    if (Status cls = EnsureWindowClassRegistered(hinstance); !cls.ok()) {
        return cls;
    }

    hinstance_ = hinstance;
    scroll_y_ = 0;
    hover_btn_idx_ = -1;
    hover_thumb_id_ = 0;
    preview_capture_id_ = 0;

    const auto monitors = EnumerateDisplayMonitors();
    POINT cur{};
    ::GetCursorPos(&cur);
    const int mi = FindMonitorIndexForRect(PhysicalRect{cur.x, cur.y, 1, 1}, monitors.data(), monitors.size());
    dpi_ = (mi >= 0) ? monitors[static_cast<size_t>(mi)].dpi_x : QuerySystemDpi();
    const PhysicalRect wa = (mi >= 0) ? monitors[static_cast<size_t>(mi)].work_area : PhysicalRect{0, 0, 1280, 800};

    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    const DWORD ex_style = WS_EX_DLGMODALFRAME;
    RECT rc{0, 0, S(kClientW), S(kClientH)};
    ::AdjustWindowRectEx(&rc, style, FALSE, ex_style);
    const int win_w = rc.right - rc.left;
    const int win_h = rc.bottom - rc.top;
    const int win_x = wa.x + std::max(0, (wa.width - win_w) / 2);
    const int win_y = wa.y + std::max(0, (wa.height - win_h) / 2);

    ui_font_.Reset(::CreateFontW(
        -S(13), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI"));
    bold_font_.Reset(::CreateFontW(
        -S(13), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI"));
    title_font_.Reset(::CreateFontW(
        -S(16), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI"));
    small_font_.Reset(::CreateFontW(
        -S(11), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI"));

    HWND hwnd = ::CreateWindowExW(
        ex_style, kRecentWndClass,
        Tr(L"LivePin \u6700\u8FD1\u622A\u56FE\uFF08\u4EC5\u5185\u5B58\uFF09", L"LivePin Recent Captures (RAM Only)"),
        style,
        win_x, win_y, win_w, win_h, owner_hwnd, nullptr, hinstance_, this);
    if (hwnd == nullptr) {
        ReleaseThemeResources();
        return Status::Error(ErrorCode::kSystemApiFailure, "Failed to create RecentCapturesWindow", ::GetLastError());
    }
    hwnd_.Reset(hwnd);
    ::ImmAssociateContext(hwnd, nullptr);

    RebuildHitButtons();
    ::ShowWindow(hwnd, SW_SHOW);
    ::SetForegroundWindow(hwnd);
    return Status::Ok();
}

void RecentCapturesWindow::Refresh() noexcept {
    if (!IsOpen()) return;
    ::SetWindowTextW(
        hwnd_.Get(),
        Tr(L"LivePin \u6700\u8FD1\u622A\u56FE\uFF08\u4EC5\u5185\u5B58\uFF09", L"LivePin Recent Captures (RAM Only)"));
    if (preview_capture_id_ != 0 && (store_ == nullptr || store_->FindById(preview_capture_id_) == nullptr)) {
        preview_capture_id_ = 0;
    }
    ClampScroll();
    RebuildHitButtons();
    ::InvalidateRect(hwnd_.Get(), nullptr, FALSE);
}

void RecentCapturesWindow::Close() noexcept {
    if (hwnd_.IsValid()) {
        ::DestroyWindow(hwnd_.Get());
        hwnd_.Release();
    }
    ReleaseThemeResources();
}

int RecentCapturesWindow::MaxScrollPx() const noexcept {
    if (store_ == nullptr || store_->Empty() || !hwnd_.IsValid()) return 0;
    RECT cl{};
    ::GetClientRect(hwnd_.Get(), &cl);
    const int view_h = std::max(1, static_cast<int>(cl.bottom - cl.top) - S(kHeaderH));
    const int count = static_cast<int>(store_->Count());
    const int content_h = S(kListPadTop + kListPadBot) + count * S(kCardH) + std::max(0, count - 1) * S(kCardGap);
    return std::max(0, content_h - view_h);
}

void RecentCapturesWindow::ClampScroll() noexcept {
    scroll_y_ = std::clamp(scroll_y_, 0, MaxScrollPx());
}

void RecentCapturesWindow::RebuildHitButtons() noexcept {
    buttons_.clear();
    thumbs_.clear();
    if (!hwnd_.IsValid()) return;
    RECT cl{};
    ::GetClientRect(hwnd_.Get(), &cl);
    const int cw = static_cast<int>(cl.right - cl.left);
    const int ch = static_cast<int>(cl.bottom - cl.top);

    // Lightbox preview mode buttons
    if (preview_capture_id_ != 0 && store_ != nullptr && store_->FindById(preview_capture_id_) != nullptr) {
        buttons_.push_back(HitButton{
            0, RecentCaptureAction::kClosePreview,
            RECT{cw - S(104), S(12), cw - S(16), S(38)},
            false, Tr(L"\u8FD4\u56DE\u5217\u8868", L"Back")});

        const int btn_w = S(76);
        const int btn_h = S(30);
        const int gap = S(10);
        const int total_w = btn_w * 3 + gap * 2;
        const int start_x = (cw - total_w) / 2;
        const int by = ch - S(42);
        buttons_.push_back(HitButton{
            preview_capture_id_, RecentCaptureAction::kCopy,
            RECT{start_x, by, start_x + btn_w, by + btn_h},
            true, Tr(L"\u590D\u5236", L"Copy")});
        buttons_.push_back(HitButton{
            preview_capture_id_, RecentCaptureAction::kPinSticky,
            RECT{start_x + btn_w + gap, by, start_x + btn_w * 2 + gap, by + btn_h},
            false, Tr(L"\u7F6E\u9876", L"Pin")});
        buttons_.push_back(HitButton{
            preview_capture_id_, RecentCaptureAction::kSavePng,
            RECT{start_x + (btn_w + gap) * 2, by, start_x + btn_w * 3 + gap * 2, by + btn_h},
            false, Tr(L"\u4FDD\u5B58 PNG", L"Save PNG")});
        return;
    }

    // Header "清空全部" button (when non-empty)
    if (store_ != nullptr && !store_->Empty()) {
        HitButton clr{};
        clr.capture_id = 0;
        clr.action = RecentCaptureAction::kClearAll;
        clr.rect = RECT{cw - S(94), S(16), cw - S(16), S(44)};
        clr.primary = false;
        clr.label = Tr(L"\u6E05\u7A7A\u5168\u90E8", L"Clear All");
        buttons_.push_back(clr);
    }

    if (store_ == nullptr || store_->Empty()) return;

    const int header_px = S(kHeaderH);
    const int card_left = S(16);
    const int card_h = S(kCardH);
    const int gap = S(kCardGap);
    const int card_right = cw - S(16);
    const int thumb_w = S(124);
    const int thumb_h = S(68);
    const int btn_w = S(54);
    const int btn_h = S(26);
    const int btn_gap = S(6);

    int y = header_px + S(kListPadTop) - scroll_y_;
    for (const auto& item : store_->Items()) {
        if (y + card_h > header_px && y < static_cast<int>(cl.bottom)) {
            const int tx = card_left + S(10);
            const int ty = y + (card_h - thumb_h) / 2;
            thumbs_.push_back(ThumbHit{item.id, RECT{tx, ty, tx + thumb_w, ty + thumb_h}});

            const int by = y + (card_h - btn_h) / 2;
            const int bx_save = card_right - S(12) - btn_w;
            const int bx_pin = bx_save - btn_gap - btn_w;
            const int bx_copy = bx_pin - btn_gap - btn_w;

            buttons_.push_back(HitButton{item.id, RecentCaptureAction::kCopy, RECT{bx_copy, by, bx_copy + btn_w, by + btn_h}, true, Tr(L"\u590D\u5236", L"Copy")});
            buttons_.push_back(HitButton{item.id, RecentCaptureAction::kPinSticky, RECT{bx_pin, by, bx_pin + btn_w, by + btn_h}, false, Tr(L"\u7F6E\u9876", L"Pin")});
            buttons_.push_back(HitButton{item.id, RecentCaptureAction::kSavePng, RECT{bx_save, by, bx_save + btn_w, by + btn_h}, false, Tr(L"\u4FDD\u5B58", L"Save")});
        }
        y += card_h + gap;
    }
}

int RecentCapturesWindow::HitTestButton(POINT pt) const noexcept {
    const int header_px = S(kHeaderH);
    for (size_t i = 0; i < buttons_.size(); ++i) {
        const auto& b = buttons_[i];
        if (preview_capture_id_ == 0 && b.action != RecentCaptureAction::kClearAll && pt.y < header_px) {
            continue;
        }
        if (pt.x >= b.rect.left && pt.x < b.rect.right && pt.y >= b.rect.top && pt.y < b.rect.bottom) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

uint32_t RecentCapturesWindow::HitTestThumb(POINT pt) const noexcept {
    if (preview_capture_id_ != 0) return 0;
    const int header_px = S(kHeaderH);
    if (pt.y < header_px) return 0;
    for (const auto& t : thumbs_) {
        if (pt.x >= t.rect.left && pt.x < t.rect.right && pt.y >= t.rect.top && pt.y < t.rect.bottom) {
            return t.capture_id;
        }
    }
    return 0;
}

void RecentCapturesWindow::StepPreviewItem(int delta) noexcept {
    if (preview_capture_id_ == 0 || store_ == nullptr || store_->Empty()) return;
    const auto& items = store_->Items();
    for (size_t i = 0; i < items.size(); ++i) {
        if (items[i].id == preview_capture_id_) {
            const int next = std::clamp(static_cast<int>(i) + delta, 0, static_cast<int>(items.size()) - 1);
            if (items[static_cast<size_t>(next)].id != preview_capture_id_) {
                preview_capture_id_ = items[static_cast<size_t>(next)].id;
                hover_btn_idx_ = -1;
                RebuildHitButtons();
                ::InvalidateRect(hwnd_.Get(), nullptr, FALSE);
            }
            return;
        }
    }
}

void RecentCapturesWindow::Paint(HDC hdc) noexcept {
    RECT cl{};
    ::GetClientRect(hwnd_.Get(), &cl);
    const int cw = std::max(1, static_cast<int>(cl.right - cl.left));
    const int ch = std::max(1, static_cast<int>(cl.bottom - cl.top));

    // Flicker-free offscreen double-buffer
    UniqueMemoryDc mem_dc(::CreateCompatibleDC(hdc));
    UniqueBitmap mem_bmp(::CreateCompatibleBitmap(hdc, cw, ch));
    if (!mem_dc.IsValid() || !mem_bmp.IsValid()) return;
    HGDIOBJ old_bmp = ::SelectObject(mem_dc.Get(), mem_bmp.Get());
    HDC g = mem_dc.Get();

    UniqueBrush canvas_br(::CreateSolidBrush(kColCanvas));
    UniqueBrush card_br(::CreateSolidBrush(kColCard));
    UniqueBrush thumb_br(::CreateSolidBrush(kColThumbBg));
    UniqueBrush accent_br(::CreateSolidBrush(kColAccent));
    UniqueBrush accent_dark_br(::CreateSolidBrush(kColAccentDark));
    UniqueBrush accent_soft_br(::CreateSolidBrush(kColAccentSoft));
    UniqueBrush danger_br(::CreateSolidBrush(kColDangerBg));
    UniquePen border_pen(::CreatePen(PS_SOLID, 1, kColBorder));
    UniquePen btn_pen(::CreatePen(PS_SOLID, 1, kColBtnBorder));

    ::FillRect(g, &cl, canvas_br.Get());

    const int header_px = S(kHeaderH);
    ::SetBkMode(g, TRANSPARENT);

    if (preview_capture_id_ != 0 && store_ != nullptr && store_->FindById(preview_capture_id_) != nullptr) {
        PaintPreviewOverlay(g, cw, ch);
        ::BitBlt(hdc, 0, 0, cw, ch, g, 0, 0, SRCCOPY);
        ::SelectObject(mem_dc.Get(), old_bmp);
        return;
    }

    // 1. Scrollable list area (clipped strictly below header)
    const int save_state = ::SaveDC(g);
    ::IntersectClipRect(g, 0, header_px, cw, ch);

    if (store_ == nullptr || store_->Empty()) {
        HGDIOBJ of = ::SelectObject(g, ui_font_.Get());
        ::SetTextColor(g, kColMuted);
        RECT empty_rc{S(24), header_px + S(120), cw - S(24), ch - S(40)};
        ::DrawTextW(
            g,
            Tr(L"\u6682\u65E0\u6700\u8FD1\u622A\u56FE\n\n\u6846\u9009\u590D\u5236\u3001\u4FDD\u5B58\u3001\u7F6E\u9876\u8D34\u7EB8\u6216\u753B\u4E2D\u753B\u53D6\u5E27\u540E\uFF0C\u5C06\u81EA\u52A8\u4FDD\u5B58\u5728\u5185\u5B58\u4E2D\u4F9B\u968F\u65F6\u6062\u590D\u3002",
               L"No recent captures yet.\n\nRegion copies, saves, sticky captures, and PiP snapshots are stored strictly in RAM for quick recovery."),
            -1, &empty_rc, DT_CENTER | DT_WORDBREAK);
        ::SelectObject(g, of);
    } else {
        const int card_left = S(16);
        const int card_right = cw - S(16);
        const int card_h = S(kCardH);
        const int gap = S(kCardGap);
        const int thumb_w = S(124);
        const int thumb_h = S(68);
        int y = header_px + S(kListPadTop) - scroll_y_;

        for (const auto& item : store_->Items()) {
            if (y + card_h > header_px && y < ch) {
                HGDIOBJ ob = ::SelectObject(g, card_br.Get());
                HGDIOBJ op = ::SelectObject(g, border_pen.Get());
                ::RoundRect(g, card_left, y, card_right, y + card_h, S(8), S(8));

                // Thumbnail frame
                const int tx = card_left + S(10);
                const int ty = y + (card_h - thumb_h) / 2;
                RECT trc{tx, ty, tx + thumb_w, ty + thumb_h};
                ::FillRect(g, &trc, thumb_br.Get());

                if (!item.bgra_pixels.empty() && item.width > 0 && item.height > 0) {
                    const double scale = std::min(
                        static_cast<double>(thumb_w - 2) / static_cast<double>(item.width),
                        static_cast<double>(thumb_h - 2) / static_cast<double>(item.height));
                    const int dw = std::max(1, static_cast<int>(std::lround(static_cast<double>(item.width) * scale)));
                    const int dh = std::max(1, static_cast<int>(std::lround(static_cast<double>(item.height) * scale)));
                    const int dx = tx + (thumb_w - dw) / 2;
                    const int dy = ty + (thumb_h - dh) / 2;

                    BITMAPINFO bmi{};
                    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                    bmi.bmiHeader.biWidth = item.width;
                    bmi.bmiHeader.biHeight = -item.height;
                    bmi.bmiHeader.biPlanes = 1;
                    bmi.bmiHeader.biBitCount = 32;
                    bmi.bmiHeader.biCompression = BI_RGB;
                    ::SetStretchBltMode(g, HALFTONE);
                    ::SetBrushOrgEx(g, 0, 0, nullptr);
                    ::StretchDIBits(
                        g, dx, dy, dw, dh,
                        0, 0, item.width, item.height,
                        item.bgra_pixels.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
                }
                if (item.id == hover_thumb_id_) {
                    UniquePen hl_pen(::CreatePen(PS_SOLID, std::max(2, S(2)), kColAccent));
                    HGDIOBJ old_p = ::SelectObject(g, hl_pen.Get());
                    HGDIOBJ old_b = ::SelectObject(g, ::GetStockObject(NULL_BRUSH));
                    ::Rectangle(g, trc.left, trc.top, trc.right, trc.bottom);
                    ::SelectObject(g, old_b);
                    ::SelectObject(g, old_p);
                } else {
                    ::FrameRect(g, &trc, reinterpret_cast<HBRUSH>(::GetStockObject(LTGRAY_BRUSH)));
                }

                // Metadata column
                const int mx = tx + thumb_w + S(12);
                const int m_right = card_right - S(196);
                HGDIOBJ of = ::SelectObject(g, bold_font_.Get());
                ::SetTextColor(g, kColInk);
                wchar_t dim_buf[64]{};
                std::swprintf(dim_buf, 64, L"%d \u00D7 %d px", static_cast<int>(item.width), static_cast<int>(item.height));
                RECT r1{mx, y + S(18), m_right, y + S(38)};
                ::DrawTextW(g, dim_buf, -1, &r1, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

                ::SelectObject(g, small_font_.Get());
                ::SetTextColor(g, kColMuted);
                const std::wstring meta = Utf8ToWideLossy(item.timestamp_utf8 + "  \xC2\xB7  " + item.source_tag_utf8);
                RECT r2{mx, y + S(42), m_right, y + S(62)};
                ::DrawTextW(g, meta.c_str(), -1, &r2, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

                ::SelectObject(g, of);
                ::SelectObject(g, op);
                ::SelectObject(g, ob);
            }
            y += card_h + gap;
        }

        // Draw per-card action buttons
        for (size_t i = 0; i < buttons_.size(); ++i) {
            const auto& b = buttons_[i];
            if (b.action == RecentCaptureAction::kClearAll) continue;
            const bool hovered = (static_cast<int>(i) == hover_btn_idx_);
            HBRUSH bg = b.primary
                ? (hovered ? accent_dark_br.Get() : accent_br.Get())
                : (hovered ? accent_soft_br.Get() : card_br.Get());
            HPEN pen = b.primary ? nullptr : btn_pen.Get();
            HGDIOBJ ob = ::SelectObject(g, bg);
            HGDIOBJ op = ::SelectObject(g, pen != nullptr ? static_cast<HGDIOBJ>(pen) : ::GetStockObject(NULL_PEN));
            ::RoundRect(g, b.rect.left, b.rect.top, b.rect.right, b.rect.bottom, S(5), S(5));
            ::SelectObject(g, op);
            ::SelectObject(g, ob);

            HGDIOBJ of = ::SelectObject(g, b.primary ? bold_font_.Get() : ui_font_.Get());
            ::SetTextColor(g, b.primary ? RGB(255, 255, 255) : (hovered ? kColAccentDark : kColInk));
            RECT tr = b.rect;
            ::DrawTextW(g, b.label, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            ::SelectObject(g, of);
        }
    }
    ::RestoreDC(g, save_state);

    // 2. Crisp white header band with 3px cobalt top accent bar
    RECT hdr{0, 0, cw, header_px};
    ::FillRect(g, &hdr, card_br.Get());
    RECT top_bar{0, 0, cw, S(3)};
    ::FillRect(g, &top_bar, accent_br.Get());
    HGDIOBJ op = ::SelectObject(g, border_pen.Get());
    ::MoveToEx(g, 0, header_px - 1, nullptr);
    ::LineTo(g, cw, header_px - 1);
    ::SelectObject(g, op);

    HGDIOBJ of = ::SelectObject(g, title_font_.Get());
    ::SetTextColor(g, kColInk);
    RECT title_rc{S(18), S(10), cw - S(110), S(34)};
    ::DrawTextW(g, Tr(L"\u6700\u8FD1\u622A\u56FE", L"Recent Captures"), -1, &title_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    ::SelectObject(g, small_font_.Get());
    ::SetTextColor(g, kColMuted);
    wchar_t sub[96]{};
    const size_t cnt = (store_ != nullptr) ? store_->Count() : 0u;
    const double mb = (store_ != nullptr) ? (static_cast<double>(store_->TotalBytes()) / (1024.0 * 1024.0)) : 0.0;
    std::swprintf(sub, 96,
                  Tr(L"\u4EC5\u5185\u5B58\u4FDD\u5B58\uFF0C\u9000\u51FA\u5373\u6E05\u7A7A  \u00B7  %u / 10 \u5F20 (%.1f MB)",
                     L"RAM only, wiped on exit  \u00B7  %u / 10 (%.1f MB)"),
                  static_cast<unsigned>(cnt), mb);
    RECT sub_rc{S(18), S(35), cw - S(110), S(54)};
    ::DrawTextW(g, sub, -1, &sub_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    // Header Clear button
    for (size_t i = 0; i < buttons_.size(); ++i) {
        const auto& b = buttons_[i];
        if (b.action != RecentCaptureAction::kClearAll) continue;
        const bool hovered = (static_cast<int>(i) == hover_btn_idx_);
        HGDIOBJ ob = ::SelectObject(g, hovered ? danger_br.Get() : card_br.Get());
        HGDIOBJ hp = ::SelectObject(g, btn_pen.Get());
        ::RoundRect(g, b.rect.left, b.rect.top, b.rect.right, b.rect.bottom, S(6), S(6));
        ::SelectObject(g, hp);
        ::SelectObject(g, ob);
        ::SelectObject(g, ui_font_.Get());
        ::SetTextColor(g, hovered ? kColDangerTxt : kColMuted);
        RECT tr = b.rect;
        ::DrawTextW(g, b.label, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    ::SelectObject(g, of);

    ::BitBlt(hdc, 0, 0, cw, ch, g, 0, 0, SRCCOPY);
    ::SelectObject(mem_dc.Get(), old_bmp);
}

void RecentCapturesWindow::PaintPreviewOverlay(HDC g, int cw, int ch) noexcept {
    const RecentCaptureItem* item = (store_ != nullptr) ? store_->FindById(preview_capture_id_) : nullptr;
    if (item == nullptr) return;

    // Dark slate backdrop for crisp high-contrast image inspection
    RECT full{0, 0, cw, ch};
    UniqueBrush dark_bg(::CreateSolidBrush(RGB(15, 23, 42)));
    UniqueBrush bar_bg(::CreateSolidBrush(RGB(30, 41, 59)));
    UniqueBrush accent_br(::CreateSolidBrush(kColAccent));
    UniqueBrush accent_dark_br(::CreateSolidBrush(kColAccentDark));
    UniqueBrush btn_idle(::CreateSolidBrush(RGB(51, 65, 85)));
    UniqueBrush btn_hover(::CreateSolidBrush(RGB(71, 85, 105)));
    ::FillRect(g, &full, dark_bg.Get());

    // Top info band
    const int top_h = S(50);
    const int bot_h = S(56);
    RECT top_rc{0, 0, cw, top_h};
    ::FillRect(g, &top_rc, bar_bg.Get());
    RECT bot_rc{0, ch - bot_h, cw, ch};
    ::FillRect(g, &bot_rc, bar_bg.Get());

    HGDIOBJ of = ::SelectObject(g, bold_font_.Get());
    ::SetTextColor(g, RGB(241, 245, 249));
    wchar_t info[128]{};
    const std::wstring meta = Utf8ToWideLossy(item->timestamp_utf8 + " \xC2\xB7 " + item->source_tag_utf8);
    std::swprintf(
        info, 128,
        Tr(L"%d \u00D7 %d px   %ls   \uFF08\u2190/\u2192 \u5207\u6362\uFF0C\u70B9\u51FB\u7A7A\u767D\u6216 Esc \u8FD4\u56DE\uFF09",
           L"%d \u00D7 %d px   %ls   (\u2190/\u2192 browse, click or Esc to return)"),
        static_cast<int>(item->width), static_cast<int>(item->height), meta.c_str());
    RECT info_rc{S(16), 0, cw - S(116), top_h};
    ::DrawTextW(g, info, -1, &info_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    // Enlarged aspect-preserving image centered in viewport
    const int pad = S(14);
    const int avail_w = std::max(1, cw - pad * 2);
    const int avail_h = std::max(1, ch - top_h - bot_h - pad * 2);
    if (!item->bgra_pixels.empty() && item->width > 0 && item->height > 0) {
        const double fit = std::min(
            static_cast<double>(avail_w) / static_cast<double>(item->width),
            static_cast<double>(avail_h) / static_cast<double>(item->height));
        // Allow up to 2.5x zoom for small captures so details are effortless to read
        const double scale = std::min(fit, 2.5);
        const int dw = std::max(1, static_cast<int>(std::lround(static_cast<double>(item->width) * scale)));
        const int dh = std::max(1, static_cast<int>(std::lround(static_cast<double>(item->height) * scale)));
        const int dx = pad + (avail_w - dw) / 2;
        const int dy = top_h + pad + (avail_h - dh) / 2;

        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = item->width;
        bmi.bmiHeader.biHeight = -item->height;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        ::SetStretchBltMode(g, HALFTONE);
        ::SetBrushOrgEx(g, 0, 0, nullptr);
        ::StretchDIBits(
            g, dx, dy, dw, dh,
            0, 0, item->width, item->height,
            item->bgra_pixels.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);

        RECT img_bdr{dx - 1, dy - 1, dx + dw + 1, dy + dh + 1};
        UniqueBrush frame_br(::CreateSolidBrush(RGB(71, 85, 105)));
        ::FrameRect(g, &img_bdr, frame_br.Get());
    }

    // Draw preview buttons (Return + Copy / Pin / Save)
    for (size_t i = 0; i < buttons_.size(); ++i) {
        const auto& b = buttons_[i];
        const bool hovered = (static_cast<int>(i) == hover_btn_idx_);
        HBRUSH bg = b.primary
            ? (hovered ? accent_dark_br.Get() : accent_br.Get())
            : (hovered ? btn_hover.Get() : btn_idle.Get());
        HGDIOBJ ob = ::SelectObject(g, bg);
        HGDIOBJ op = ::SelectObject(g, ::GetStockObject(NULL_PEN));
        ::RoundRect(g, b.rect.left, b.rect.top, b.rect.right, b.rect.bottom, S(6), S(6));
        ::SelectObject(g, op);
        ::SelectObject(g, ob);

        ::SelectObject(g, b.primary ? bold_font_.Get() : ui_font_.Get());
        ::SetTextColor(g, RGB(248, 250, 252));
        RECT tr = b.rect;
        ::DrawTextW(g, b.label, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    ::SelectObject(g, of);
}

LRESULT CALLBACK RecentCapturesWindow::WndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept {
    RecentCapturesWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lparam);
        self = static_cast<RecentCapturesWindow*>(cs->lpCreateParams);
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<RecentCapturesWindow*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    return (self != nullptr) ? self->HandleMessage(hwnd, msg, wparam, lparam)
                             : ::DefWindowProcW(hwnd, msg, wparam, lparam);
}

LRESULT RecentCapturesWindow::HandleMessage(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) noexcept {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = ::BeginPaint(hwnd, &ps);
            Paint(hdc);
            ::EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_MOUSEMOVE: {
            POINT pt{static_cast<int16_t>(LOWORD(lparam)), static_cast<int16_t>(HIWORD(lparam))};
            const int hit = HitTestButton(pt);
            const uint32_t thit = (hit >= 0) ? 0u : HitTestThumb(pt);
            if (hit != hover_btn_idx_ || thit != hover_thumb_id_) {
                hover_btn_idx_ = hit;
                hover_thumb_id_ = thit;
                ::InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }

        case WM_SETCURSOR:
            if (LOWORD(lparam) == HTCLIENT) {
                ::SetCursor(::LoadCursorW(nullptr, (hover_btn_idx_ >= 0 || hover_thumb_id_ != 0) ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            break;

        case WM_LBUTTONUP: {
            POINT pt{static_cast<int16_t>(LOWORD(lparam)), static_cast<int16_t>(HIWORD(lparam))};
            const int hit = HitTestButton(pt);
            if (hit >= 0 && static_cast<size_t>(hit) < buttons_.size()) {
                const uint32_t cid = buttons_[static_cast<size_t>(hit)].capture_id;
                const RecentCaptureAction act = buttons_[static_cast<size_t>(hit)].action;
                if (act == RecentCaptureAction::kClosePreview) {
                    preview_capture_id_ = 0;
                    hover_btn_idx_ = -1;
                    Refresh();
                    return 0;
                }
                if (on_action_) {
                    on_action_(cid, act);
                }
                Refresh();
                return 0;
            }
            if (preview_capture_id_ != 0) {
                // Clicking anywhere on preview image/backdrop returns cleanly to the list
                preview_capture_id_ = 0;
                hover_btn_idx_ = -1;
                Refresh();
                return 0;
            }
            const uint32_t thit = HitTestThumb(pt);
            if (thit != 0) {
                preview_capture_id_ = thit;
                hover_btn_idx_ = -1;
                hover_thumb_id_ = 0;
                Refresh();
            }
            return 0;
        }

        case WM_MOUSEWHEEL: {
            if (preview_capture_id_ != 0) {
                const int delta = GET_WHEEL_DELTA_WPARAM(wparam);
                StepPreviewItem(delta > 0 ? -1 : 1);
                return 0;
            }
            const int delta = GET_WHEEL_DELTA_WPARAM(wparam);
            const int step = S(48);
            scroll_y_ -= (delta / WHEEL_DELTA) * step;
            ClampScroll();
            RebuildHitButtons();
            ::InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        case WM_KEYDOWN:
            if (wparam == VK_ESCAPE) {
                if (preview_capture_id_ != 0) {
                    preview_capture_id_ = 0;
                    hover_btn_idx_ = -1;
                    Refresh();
                    return 0;
                }
                ::DestroyWindow(hwnd);
                return 0;
            }
            if (preview_capture_id_ != 0 && (wparam == VK_LEFT || wparam == VK_UP)) {
                StepPreviewItem(-1);
                return 0;
            }
            if (preview_capture_id_ != 0 && (wparam == VK_RIGHT || wparam == VK_DOWN)) {
                StepPreviewItem(1);
                return 0;
            }
            break;

        case WM_CLOSE:
            ::DestroyWindow(hwnd);
            return 0;

        case WM_NCDESTROY:
            hwnd_.Release();
            ReleaseThemeResources();
            break;

        default:
            break;
    }
    return ::DefWindowProcW(hwnd, msg, wparam, lparam);
}

}  // namespace livepin
