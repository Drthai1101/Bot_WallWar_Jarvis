// Cửa sổ Win32 GDI dùng chung cho bot online và trình mô phỏng local.
#pragma once

#include <algorithm>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "api.h"
#include "bot.h"
#include "model.h"

static const COLORREF MINE = RGB(0x1f, 0x6f, 0xeb), OPP = RGB(0xd1, 0x24, 0x2f);
static Bot* gBot = nullptr;
static HWND gCombo = nullptr;
static std::vector<std::wstring> gNames;
static HFONT gUiFont = nullptr;
static UINT gRefreshMs = 300;
static const int ID_COMBO = 100, ID_TIMER = 1;

static std::wstring gameName(const GameInfo& i) {
    return widen("Ván #" + std::to_string(i.id) + " vs " + i.opponent + (i.first ? " (đi trước)" : ""));
}

static void fillRect(HDC dc, int x0, int y0, int x1, int y1, COLORREF c) {
    HBRUSH br = CreateSolidBrush(c);
    RECT r{x0, y0, x1, y1};
    FillRect(dc, &r, br);
    DeleteObject(br);
}

static void drawText(HDC dc, const std::wstring& s, RECT r, COLORREF c, HFONT f, UINT flags) {
    HGDIOBJ old = SelectObject(dc, f);
    SetTextColor(dc, c);
    SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, s.c_str(), (int)s.size(), &r, flags);
    SelectObject(dc, old);
}

// Lâu đài: hình tháp có răng cưa màu vàng.
static void drawCastle(HDC dc, double x0, double y0, double size) {
    auto P = [&](double fx, double fy) { return POINT{(LONG)(x0 + fx * size), (LONG)(y0 + fy * size)}; };
    POINT pts[] = {P(0.20, 0.82), P(0.20, 0.30), P(0.32, 0.30), P(0.32, 0.40), P(0.44, 0.40), P(0.44, 0.30),
                   P(0.56, 0.30), P(0.56, 0.40), P(0.68, 0.40), P(0.68, 0.30), P(0.80, 0.30), P(0.80, 0.82)};
    HBRUSH br = CreateSolidBrush(RGB(0xb8, 0x86, 0x0b));
    HPEN pen = CreatePen(PS_SOLID, 1, RGB(0x8a, 0x64, 0x08));
    HGDIOBJ ob = SelectObject(dc, br), op = SelectObject(dc, pen);
    Polygon(dc, pts, sizeof(pts) / sizeof(pts[0]));
    SelectObject(dc, GetStockObject(BLACK_BRUSH));
    HBRUSH door = CreateSolidBrush(RGB(0x5a, 0x40, 0x05));
    SelectObject(dc, door);
    POINT d0 = P(0.43, 0.58), d1 = P(0.57, 0.82);
    Rectangle(dc, d0.x, d0.y, d1.x, d1.y);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(br);
    DeleteObject(door);
    DeleteObject(pen);
}

static void drawBoard(HDC dc, const GameState& g, RECT area) {
    const Board& b = g.board;
    int w = b.width, h = b.height;
    if (w <= 0 || h <= 0 || (int)b.structures.size() < h || (int)b.masons.size() < h) return;
    double size = std::max(4.0, std::min((area.right - area.left) / (double)w, (area.bottom - area.top) / (double)h));
    HFONT numFont = CreateFontW(-std::max(6, (int)(size * 0.4)), 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                                CLEARTYPE_QUALITY, 0, L"Segoe UI");
    HPEN grid = CreatePen(PS_SOLID, 1, RGB(0xbb, 0xbb, 0xbb));
    HPEN white2 = CreatePen(PS_SOLID, 2, RGB(255, 255, 255));
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            double x0 = area.left + x * size, y0 = area.top + y * size;
            auto X = [&](double v) { return (int)(x0 + v); };
            auto Y = [&](double v) { return (int)(y0 + v); };
            int t = b.territories.empty() ? 0 : b.territories[y][x];
            COLORREF fill = t == 1 ? RGB(0xcf, 0xe0, 0xfb) : t == 2 ? RGB(0xf8, 0xd0, 0xd3)
                          : t == 3 ? RGB(0xe3, 0xd3, 0xf5) : RGB(255, 255, 255);
            if (b.structures[y][x] == POND) fill = RGB(0x8e, 0xc5, 0xd6);
            HBRUSH br = CreateSolidBrush(fill);
            HGDIOBJ ob = SelectObject(dc, br), op = SelectObject(dc, grid);
            Rectangle(dc, X(0), Y(0), X(size) + 1, Y(size) + 1);
            SelectObject(dc, ob);
            SelectObject(dc, op);
            DeleteObject(br);
            int wall = b.walls.empty() ? 0 : b.walls[y][x];
            if (wall) {
                double p = size * 0.12;
                fillRect(dc, X(p), Y(p), X(size - p), Y(size - p), wall == 1 ? MINE : OPP);
            }
            if (b.structures[y][x] == CASTLE) drawCastle(dc, x0, y0, size);
            int m = b.masons[y][x];
            if (m) {
                double p = size * 0.18;
                HBRUSH mb = CreateSolidBrush(m > 0 ? MINE : OPP);
                HGDIOBJ ob2 = SelectObject(dc, mb), op2 = SelectObject(dc, white2);
                Ellipse(dc, X(p), Y(p), X(size - p), Y(size - p));
                SelectObject(dc, ob2);
                SelectObject(dc, op2);
                DeleteObject(mb);
                RECT r{X(0), Y(0), X(size), Y(size)};
                drawText(dc, std::to_wstring(m > 0 ? m : -m), r, RGB(255, 255, 255), numFont,
                         DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            }
        }
    DeleteObject(numFont);
    DeleteObject(grid);
    DeleteObject(white2);
}

// Cập nhật danh sách ván trong combobox (gọi mỗi 300 ms).
static void refreshCombo() {
    std::vector<std::wstring> names;
    {
        std::lock_guard<std::mutex> lk(gBot->mu);
        for (auto& g : gBot->games) names.push_back(gameName(g->info));
    }
    int cur = (int)SendMessageW(gCombo, CB_GETCURSEL, 0, 0);
    if (names != gNames) {
        gNames = names;
        SendMessageW(gCombo, CB_RESETCONTENT, 0, 0);
        for (auto& n : names) SendMessageW(gCombo, CB_ADDSTRING, 0, (LPARAM)n.c_str());
        if (cur >= (int)names.size()) cur = -1;
        if (cur >= 0) SendMessageW(gCombo, CB_SETCURSEL, cur, 0);
    }
    if (!names.empty() && cur < 0) SendMessageW(gCombo, CB_SETCURSEL, 0, 0);
}

static void paint(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc;
    GetClientRect(hwnd, &rc);
    int cw = rc.right, ch = rc.bottom;
    HDC mem = CreateCompatibleDC(hdc);  // vẽ vào bộ đệm rồi chép ra một lần (không nháy)
    HBITMAP bmp = CreateCompatibleBitmap(hdc, std::max(1, cw), std::max(1, ch));
    HGDIOBJ oldBmp = SelectObject(mem, bmp);
    fillRect(mem, 0, 0, cw, ch, RGB(255, 255, 255));

    int sel = (int)SendMessageW(gCombo, CB_GETCURSEL, 0, 0);
    std::unique_ptr<GameState> g;
    std::string msg;
    {
        std::lock_guard<std::mutex> lk(gBot->mu);
        msg = gBot->msg;
        if (sel >= 0 && sel < (int)gBot->games.size()) g = std::make_unique<GameState>(*gBot->games[sel]);
    }
    const COLORREF text = RGB(0x20, 0x20, 0x20);
    if (g) {
        auto sc = scores(g->info, g->board);
        std::string info = "Lượt " + std::to_string(g->turn) + "/" + std::to_string(g->info.turns) + " · " +
                           g->status + " · Điểm " + std::to_string(sc.first) + " - " + std::to_string(sc.second) +
                           " · " + g->log;
        drawText(mem, widen(info), RECT{8, 38, cw - 8, 60}, text, gUiFont,
                 DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        drawBoard(mem, *g, RECT{8, 64, cw - 8, ch - 30});
    }
    drawText(mem, widen(msg), RECT{8, ch - 26, cw - 8, ch - 4}, text, gUiFont,
             DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

    BitBlt(hdc, 0, 0, cw, ch, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(hwnd, &ps);
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE:
            gUiFont = CreateFontW(-15, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0,
                                  L"Segoe UI");
            gCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | CBS_DROPDOWNLIST, 8, 6,
                                     380, 300, hwnd, (HMENU)(INT_PTR)ID_COMBO, GetModuleHandleW(nullptr), nullptr);
            SendMessageW(gCombo, WM_SETFONT, (WPARAM)gUiFont, TRUE);
            refreshCombo();
            SetTimer(hwnd, ID_TIMER, gRefreshMs, nullptr);
            return 0;
        case WM_TIMER:
            refreshCombo();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_COMMAND:
            if (LOWORD(wp) == ID_COMBO && HIWORD(wp) == CBN_SELCHANGE) InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_KEYDOWN: {  // ← / → cũng đổi ván đang xem
            int n = (int)gNames.size(), cur = (int)SendMessageW(gCombo, CB_GETCURSEL, 0, 0);
            if (n > 0 && (wp == VK_LEFT || wp == VK_RIGHT)) {
                cur = (cur + (wp == VK_RIGHT ? 1 : n - 1)) % n;
                SendMessageW(gCombo, CB_SETCURSEL, cur, 0);
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_SIZE:
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
            paint(hwnd);
            return 0;
        case WM_DESTROY:
            KillTimer(hwnd, ID_TIMER);
            DeleteObject(gUiFont);
            gUiFont = nullptr;
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// Tạo cửa sổ và chạy vòng lặp thông điệp tới khi đóng cửa sổ (gBot phải được gán trước).
static bool run_gui(const wchar_t* title = L"Bot WallWar - C++", UINT refreshMs = 300) {
    gRefreshMs = refreshMs;
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSW wc{};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.lpszClassName = L"BotWallWar";
    RegisterClassW(&wc);
    HWND hwnd = CreateWindowExW(0, L"BotWallWar", title, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                CW_USEDEFAULT, CW_USEDEFAULT, 760, 820, nullptr, nullptr, inst, nullptr);
    if (!hwnd) return false;
    ShowWindow(hwnd, SW_SHOW);
    MSG m;
    BOOL result;
    while ((result = GetMessageW(&m, nullptr, 0, 0)) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return result == 0;
}
