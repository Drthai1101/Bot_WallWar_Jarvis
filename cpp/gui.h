// Cửa sổ Win32 GDI dùng chung cho bot online và trình mô phỏng local.
#pragma once

#include <algorithm>
#include <array>
#include <exception>
#include <functional>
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

enum LocalGuiField { LocalMap, LocalBoardSize, LocalTurns, LocalSeconds, LocalRival, LocalPreset, LocalSwap, LocalFieldCount };
using LocalGuiValues = std::array<std::string,LocalFieldCount>;

struct LocalGuiOptions {
    LocalGuiValues initial;
    std::function<void(const LocalGuiValues&)> restart;
    std::function<void(const LocalGuiValues&)> start;
    std::function<void()> pause;
    std::array<std::vector<std::string>,LocalFieldCount> choices{};
};

static const LocalGuiOptions* gLocalOptions = nullptr;
static std::array<HWND,LocalFieldCount> gLocalLabels{};
static std::array<HWND,LocalFieldCount> gLocalFields{};
static HWND gStart = nullptr, gStop = nullptr, gRestart = nullptr;
static int gLocalExtraHeight = 0;
static constexpr int ID_LOCAL_FIRST = 110, ID_RESTART = 120, ID_START = 121, ID_STOP = 122;

static void refreshLocalMetadata() {
    if (!gLocalOptions) return;
    const int selected = (int)SendMessageW(gCombo, CB_GETCURSEL, 0, 0);
    std::array<std::wstring,3> values;
    {
        std::lock_guard<std::mutex> lock(gBot->mu);
        if (selected < 0 || selected >= (int)gBot->games.size()) return;
        const auto& game = *gBot->games[selected];
        values = {std::to_wstring(game.board.width) + L"x" + std::to_wstring(game.board.height),
                  std::to_wstring(game.info.turns), std::to_wstring(game.info.turnSeconds)};
    }
    for (int i = LocalBoardSize; i <= LocalSeconds; ++i) {
        if (gLocalOptions->choices[i].size() != 1) continue;
        HWND field = gLocalFields[i];
        SendMessageW(field, CB_RESETCONTENT, 0, 0);
        SendMessageW(field, CB_ADDSTRING, 0, (LPARAM)values[i-LocalBoardSize].c_str());
        SendMessageW(field, CB_SETCURSEL, 0, 0);
    }
}

static void refreshCombo() {
    std::vector<std::wstring> names;
    {
        std::lock_guard<std::mutex> lock(gBot->mu);
        for (auto& game : gBot->games) names.push_back(gameName(game->info));
    }
    int cur = (int)SendMessageW(gCombo, CB_GETCURSEL, 0, 0);
    if (names != gNames) {
        if (gLocalOptions && cur == (int)gNames.size()-1 && !names.empty())
            cur = (int)names.size()-1;
        gNames = std::move(names);
        SendMessageW(gCombo, CB_RESETCONTENT, 0, 0);
        for (const auto& name : gNames) SendMessageW(gCombo, CB_ADDSTRING, 0, (LPARAM)name.c_str());
    } else if (cur >= 0) return;
    if (!gNames.empty()) {
        if (cur < 0 || cur >= (int)gNames.size()) cur = 0;
        SendMessageW(gCombo, CB_SETCURSEL, cur, 0);
        refreshLocalMetadata();
    }
}

static void drawTeamBreakdown(const GameInfo& info, const Board& b, int team,
                              int& walls, int& terr, int& castles, int& total) {
    walls = terr = castles = 0;
    const int bit = team == 0 ? 1 : 2;
    const int wval = team == 0 ? 1 : 2;
    for (int y = 0; y < b.height; ++y) {
        for (int x = 0; x < b.width; ++x) {
            if (!b.walls.empty() && b.walls[y][x] == wval) ++walls;
            if (!b.territories.empty() && (b.territories[y][x] & bit)) {
                ++terr;
                if (b.structures[y][x] == CASTLE) ++castles;
            }
        }
    }
    total = walls * info.bonusWall + terr * info.bonusTerritory + castles * info.bonusCastle;
}

static void drawSidebar(HDC dc, const GameState& g, RECT panel, HFONT font) {
    HFONT bold = CreateFontW(-15, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0,
                             L"Segoe UI");
    HFONT small = CreateFontW(-13, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0,
                              L"Segoe UI");
    const COLORREF dark = RGB(0x1f, 0x23, 0x28);
    const COLORREF muted = RGB(0x57, 0x60, 0x6a);
    const COLORREF border = RGB(0xd0, 0xd7, 0xde);
    const int px = panel.left, pw = panel.right - panel.left;
    int y = panel.top;

    auto drawCard = [&](int team, const std::wstring& title, const std::wstring& role, COLORREF accent,
                        COLORREF bg) {
        if (y + 110 > panel.bottom) return;
        RECT box{px, y, px + pw, y + 106};
        fillRect(dc, box.left, box.top, box.right, box.bottom, bg);
        HPEN pen = CreatePen(PS_SOLID, 1, border);
        HGDIOBJ ob = SelectObject(dc, GetStockObject(NULL_BRUSH)), op = SelectObject(dc, pen);
        Rectangle(dc, box.left, box.top, box.right, box.bottom);
        SelectObject(dc, ob);
        SelectObject(dc, op);
        DeleteObject(pen);
        fillRect(dc, box.left, box.top, box.left + 6, box.bottom, accent);

        int walls = 0, terr = 0, castles = 0, total = 0;
        drawTeamBreakdown(g.info, g.board, team, walls, terr, castles, total);
        fillRect(dc, box.left + 14, box.top + 11, box.left + 26, box.top + 23, accent);
        drawText(dc, title, RECT{box.left + 32, box.top + 6, box.right - 8, box.top + 28}, accent, bold,
                 DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        drawText(dc, role, RECT{box.left + 14, box.top + 30, box.right - 8, box.top + 50}, muted, small,
                 DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        drawText(dc, widen("Tổng điểm: " + std::to_string(total)),
                 RECT{box.left + 14, box.top + 52, box.right - 8, box.top + 74}, dark, bold,
                 DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        drawText(dc, widen("Tường: " + std::to_string(walls) + "  ·  Đất: " + std::to_string(terr) +
                           "  ·  Lâu đài: " + std::to_string(castles)),
                 RECT{box.left + 14, box.top + 76, box.right - 8, box.top + 98}, dark, small,
                 DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        y += 116;
    };

    std::string oppName = g.info.opponent.empty() ? "Đối thủ" : g.info.opponent;
    std::wstring blueRole = g.info.first ? L"Vai trò: Đi trước (Lượt lẻ)" : L"Vai trò: Đi sau (Lượt chẵn)";
    std::wstring redRole = g.info.first ? L"Vai trò: Đi sau (Lượt chẵn)" : L"Vai trò: Đi trước (Lượt lẻ)";
    drawCard(0, L"ĐỘI XANH — BOT CỦA BẠN", blueRole, MINE, RGB(0xf3, 0xf8, 0xff));
    drawCard(1, widen("ĐỘI ĐỎ — " + oppName), redRole, OPP, RGB(0xff, 0xf5, 0xf6));

    if (y + 135 <= panel.bottom) {
        drawText(dc, L"CHÚ THÍCH BẢN ĐỒ", RECT{px, y + 4, px + pw, y + 24}, dark, bold,
                 DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        y += 28;
        auto legend = [&](COLORREF c, const wchar_t* label) {
            if (y + 20 > panel.bottom) return;
            fillRect(dc, px + 2, y + 3, px + 16, y + 17, c);
            drawText(dc, label, RECT{px + 24, y, px + pw, y + 20}, dark, small,
                     DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            y += 22;
        };
        legend(MINE, L"Xanh: Tường / Thợ của bạn");
        legend(OPP, L"Đỏ: Tường / Thợ đối thủ");
        legend(RGB(0x8e, 0xc5, 0xd6), L"Ao (POND): Xây tường được, cấm đi");
        legend(RGB(0xb8, 0x86, 0x0b), L"Lâu đài (CASTLE): +100đ khi chiếm");
        legend(RGB(0xe3, 0xd3, 0xf5), L"Tím: Lãnh thổ chung cả 2 đội");
    }
    DeleteObject(bold);
    DeleteObject(small);
}

static HWND localControl(HWND parent,const wchar_t* type,const wchar_t* text,DWORD style,int id=0) {
    HWND child=CreateWindowExW(0,type,text,WS_CHILD|WS_VISIBLE|style,0,0,100,24,
                              parent,(HMENU)(INT_PTR)id,GetModuleHandleW(nullptr),nullptr);
    if (child) SendMessageW(child,WM_SETFONT,(WPARAM)gUiFont,TRUE);
    return child;
}

static bool createLocalControls(HWND hwnd) {
    static const wchar_t* labels[] = {L"Map",L"Size",L"Turns",L"Turn s",L"Vs",L"Preset",L"Đổi bên"};
    const std::array<std::vector<const wchar_t*>,LocalFieldCount> choices{{
        {L"all",L"core",L"net",L"spiral",L"sample"},
        {L"auto",L"11",L"13",L"15",L"17",L"21",L"25"},
        {L"auto",L"60",L"90",L"120",L"150",L"200"},
        {L"auto",L"3",L"4",L"6",L"9",L"12",L"15"},
        {L"all",L"passive",L"expander",L"raider",L"mirror",L"random",L"boss"},
        {L"auto",L"castle",L"pond",L"wide",L"brawl"},
        {L"no swap",L"swap"}
    }};
    for (int i=0;i<LocalFieldCount;++i) {
        gLocalLabels[i]=localControl(hwnd,L"STATIC",labels[i],0);
        const auto& custom=gLocalOptions->choices[i];
        bool editable=i==LocalTurns && custom.empty();
        DWORD style=WS_TABSTOP|WS_VSCROLL|(editable ? CBS_DROPDOWN|CBS_AUTOHSCROLL : CBS_DROPDOWNLIST);
        HWND field=gLocalFields[i]=localControl(hwnd,L"COMBOBOX",L"",style,ID_LOCAL_FIRST+i);
        if (!gLocalLabels[i] || !field) return false;
        if (custom.empty()) {
            for (const wchar_t* choice : choices[i]) SendMessageW(field,CB_ADDSTRING,0,(LPARAM)choice);
        } else {
            for (const auto& choice : custom) {
                auto text=widen(choice);
                SendMessageW(field,CB_ADDSTRING,0,(LPARAM)text.c_str());
            }
        }
        auto initial=widen(gLocalOptions->initial[i]);
        LRESULT index=SendMessageW(field,CB_FINDSTRINGEXACT,(WPARAM)-1,(LPARAM)initial.c_str());
        if (index==CB_ERR) index=SendMessageW(field,CB_ADDSTRING,0,(LPARAM)initial.c_str());
        if (index<0) return false;
        SendMessageW(field,CB_SETCURSEL,index,0);
        if (editable) SendMessageW(field,CB_LIMITTEXT,12,0);
        if (custom.size()==1) EnableWindow(field,FALSE);
    }
    gStart=localControl(hwnd,L"BUTTON",L"Bắt đầu",WS_TABSTOP|BS_PUSHBUTTON,ID_START);
    gStop=localControl(hwnd,L"BUTTON",L"Dừng",WS_TABSTOP|BS_PUSHBUTTON,ID_STOP);
    gRestart=localControl(hwnd,L"BUTTON",L"Chạy lại",WS_TABSTOP|BS_PUSHBUTTON,ID_RESTART);
    return gStart!=nullptr && gStop!=nullptr && gRestart!=nullptr;
}

static void layoutLocalControls(HWND hwnd) {
    if (!gLocalOptions) return;
    RECT rc;
    GetClientRect(hwnd,&rc);
    constexpr int gap=6, count=LocalFieldCount+3, rowHeight=47;
    int width=std::max(1,int(rc.right)-16);
    int cols=std::clamp((width+gap)/(96+gap),1,count);
    int item=std::max(1,(width-(cols-1)*gap)/cols);
    MoveWindow(gCombo,8,6,width,300,TRUE);
    for (int i=0;i<count;++i) {
        int x=8+(i%cols)*(item+gap), y=38+(i/cols)*rowHeight;
        if (i<LocalFieldCount) {
            MoveWindow(gLocalLabels[i],x,y,item,16,TRUE);
            MoveWindow(gLocalFields[i],x,y+17,item,180,TRUE);
        } else {
            HWND btn = (i==LocalFieldCount) ? gStart : (i==LocalFieldCount+1 ? gStop : gRestart);
            MoveWindow(btn,x,y+17,item,24,TRUE);
        }
    }
    gLocalExtraHeight=((count+cols-1)/cols)*rowHeight;
}

static void applyLocal(HWND hwnd,bool restart) {
    const auto& callback=restart ? gLocalOptions->restart : gLocalOptions->start;
    if (!callback) return;
    LocalGuiValues values;
    for (int i=0;i<LocalFieldCount;++i) {
        wchar_t buffer[32]{};
        GetWindowTextW(gLocalFields[i],buffer,32);
        for (const wchar_t* c=buffer; *c; ++c)
            values[i].push_back(*c<=127 ? static_cast<char>(*c) : '?');
    }
    try {
        callback(values);
        if (restart) {
            gNames.clear();
            SendMessageW(gCombo,CB_RESETCONTENT,0,0);
        }
        refreshCombo();
        InvalidateRect(hwnd,nullptr,FALSE);
    } catch (const std::exception& e) {
        MessageBoxW(hwnd,widen(e.what()).c_str(),L"Cấu hình local",MB_OK|MB_ICONWARNING);
    }
}

static constexpr int ID_ONLINE_PRESET=130;
static HWND gOnlinePreset=nullptr, gOnlinePresetLabel=nullptr;
static constexpr std::array<StrategyPreset,5> OnlinePresets{
    StrategyPreset::Auto,StrategyPreset::Castle,StrategyPreset::Pond,
    StrategyPreset::Wide,StrategyPreset::Brawl
};

static bool createOnlinePreset(HWND hwnd) {
    gOnlinePresetLabel=localControl(hwnd,L"STATIC",L"Preset",0);
    gOnlinePreset=localControl(hwnd,L"COMBOBOX",L"",
                               WS_TABSTOP|WS_VSCROLL|CBS_DROPDOWNLIST,ID_ONLINE_PRESET);
    if (!gOnlinePresetLabel || !gOnlinePreset) return false;
    int selected=0;
    for (int i=0;i<static_cast<int>(OnlinePresets.size());++i) {
        auto name=widen(strategyPresetName(OnlinePresets[i]));
        if (SendMessageW(gOnlinePreset,CB_ADDSTRING,0,(LPARAM)name.c_str())<0) return false;
        if (OnlinePresets[i]==getStrategyPreset()) selected=i;
    }
    SendMessageW(gOnlinePreset,CB_SETCURSEL,selected,0);
    return true;
}

static void layoutOnlineControls(HWND hwnd) {
    if (!gCombo || !gOnlinePreset) return;
    RECT rc;
    GetClientRect(hwnd,&rc);
    constexpr int margin=8, gap=8, labelWidth=43;
    int presetWidth=std::clamp(int(rc.right)/5,60,120);
    int presetX=std::max(margin+labelWidth+gap*2,int(rc.right)-margin-presetWidth);
    int labelX=presetX-gap-labelWidth;
    MoveWindow(gCombo,margin,6,std::max(1,labelX-gap-margin),300,TRUE);
    MoveWindow(gOnlinePresetLabel,labelX,10,labelWidth,20,TRUE);
    MoveWindow(gOnlinePreset,presetX,6,presetWidth,160,TRUE);
}

static void updateOnlinePreset(HWND hwnd,int index) {
    if (!gOnlinePreset || index<0 || index>=static_cast<int>(OnlinePresets.size())) return;
    std::string name=strategyPresetName(OnlinePresets[index]);
    setStrategyPreset(name);
    SendMessageW(gOnlinePreset,CB_SETCURSEL,index,0);
    {
        std::lock_guard<std::mutex> lock(gBot->mu);
        gBot->msg="Đã chuyển trục: "+name+" (áp dụng từ lượt kế tiếp)";
    }
    InvalidateRect(hwnd,nullptr,FALSE);
}

static bool handleOnlinePresetKey(HWND hwnd,WPARAM key,LPARAM flags) {
    if (!gOnlinePreset) return false;
    int index=-1;
    if (key>='1' && key<='5') index=static_cast<int>(key-'1');
    if (key>=VK_NUMPAD1 && key<=VK_NUMPAD5) index=static_cast<int>(key-VK_NUMPAD1);
    if (index<0) return false;
    if (!(flags & (1L<<30))) updateOnlinePreset(hwnd,index);
    return true;
}

static std::string onlinePresetStatus(const GameState& game) {
    auto requested=getStrategyPreset();
    StrategySelection choice{requested,game.prepared};
    if (game.strategyTurn>0) choice=game.lastStrategy;
    std::string text="Trục hiện tại: ";
    if (choice.requested!=StrategyPreset::Auto) text+=strategyPresetName(choice.requested);
    else if (choice.effective==StrategyPreset::Auto) text+="auto (chờ phân tích)";
    else text+=std::string("auto (")+strategyPresetName(choice.effective)+")";
    if (game.strategyTurn>0 && requested!=choice.requested)
        text+=std::string(" → ")+strategyPresetName(requested)+" từ lượt sau";
    return text;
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
                           g->status + " · Xanh " + std::to_string(sc.first) + " - " + std::to_string(sc.second) +
                           " Đỏ · " + g->log;
        if (!gLocalOptions) info=onlinePresetStatus(*g)+" · "+info;
        drawText(mem, widen(info), RECT{8, 38 + gLocalExtraHeight, cw - 8, 60 + gLocalExtraHeight}, text, gUiFont,
                 DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        RECT boardArea{8,64 + gLocalExtraHeight,cw - 8,ch - 30};
        if (boardArea.bottom>boardArea.top && boardArea.right>boardArea.left) {
            int availW = boardArea.right - boardArea.left;
            int availH = boardArea.bottom - boardArea.top;
            int sidePanelW = std::min(300, availW - availH - 16);
            RECT drawArea = boardArea;
            if (sidePanelW >= 220) {
                drawArea.right = boardArea.right - sidePanelW - 12;
                RECT panel{drawArea.right + 12, boardArea.top, boardArea.right, boardArea.bottom};
                drawSidebar(mem, *g, panel, gUiFont);
            }
            if (gLocalOptions) {
                int saved=SaveDC(mem);
                IntersectClipRect(mem,drawArea.left,drawArea.top,drawArea.right,drawArea.bottom);
                drawBoard(mem,*g,drawArea);
                RestoreDC(mem,saved);
            } else drawBoard(mem,*g,drawArea);
        }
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
            gCombo = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | CBS_DROPDOWNLIST |
                                     (gLocalOptions ? WS_TABSTOP : 0), 8, 6,
                                     380, 300, hwnd, (HMENU)(INT_PTR)ID_COMBO, GetModuleHandleW(nullptr), nullptr);
            SendMessageW(gCombo, WM_SETFONT, (WPARAM)gUiFont, TRUE);
            if (gLocalOptions) {
                if (!createLocalControls(hwnd)) return -1;
                layoutLocalControls(hwnd);
            } else {
                if (!createOnlinePreset(hwnd)) return -1;
                layoutOnlineControls(hwnd);
            }
            refreshCombo();
            SetTimer(hwnd, ID_TIMER, gRefreshMs, nullptr);
            return 0;
        case WM_TIMER:
            refreshCombo();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_COMMAND:
            if (!gLocalOptions && LOWORD(wp)==ID_ONLINE_PRESET && HIWORD(wp)==CBN_SELCHANGE) {
                updateOnlinePreset(hwnd,static_cast<int>(SendMessageW(gOnlinePreset,CB_GETCURSEL,0,0)));
                return 0;
            }
            if (gLocalOptions && HIWORD(wp)==BN_CLICKED) {
                if (LOWORD(wp)==ID_RESTART) { applyLocal(hwnd,true); return 0; }
                if (LOWORD(wp)==ID_START) { applyLocal(hwnd,false); return 0; }
                if (LOWORD(wp)==ID_STOP && gLocalOptions->pause) { gLocalOptions->pause(); return 0; }
            }
            if (LOWORD(wp) == ID_COMBO && HIWORD(wp) == CBN_SELCHANGE) {
                refreshLocalMetadata();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_KEYDOWN: {  // ← / → cũng đổi ván đang xem
            if (!gLocalOptions && handleOnlinePresetKey(hwnd,wp,lp)) return 0;
            int n = (int)gNames.size(), cur = (int)SendMessageW(gCombo, CB_GETCURSEL, 0, 0);
            if (n > 0 && (wp == VK_LEFT || wp == VK_RIGHT)) {
                cur = (cur + (wp == VK_RIGHT ? 1 : n - 1)) % n;
                SendMessageW(gCombo, CB_SETCURSEL, cur, 0);
                refreshLocalMetadata();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        case WM_GETMINMAXINFO:
            if (!gLocalOptions) break;
            reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize=POINT{390,370};
            return 0;
        case WM_SIZE:
            if (gLocalOptions && gCombo) layoutLocalControls(hwnd);
            else layoutOnlineControls(hwnd);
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
            gOnlinePreset = gOnlinePresetLabel = nullptr;
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// Tạo cửa sổ và chạy vòng lặp thông điệp tới khi đóng cửa sổ (gBot phải được gán trước).
static bool run_gui(const wchar_t* title = L"Bot WallWar - C++", UINT refreshMs = 300,
                    const LocalGuiOptions* local = nullptr) {
    gLocalOptions = local;
    gLocalExtraHeight = 0;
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
    if (!hwnd) {
        gLocalOptions=nullptr;
        return false;
    }
    ShowWindow(hwnd, SW_SHOW);
    MSG m;
    BOOL result;
    while ((result = GetMessageW(&m, nullptr, 0, 0)) > 0) {
        // Child controls receive key messages while focused, so intercept the
        // preset keys here as well as in WndProc.
        if (!local && m.message==WM_KEYDOWN && (m.hwnd==hwnd || IsChild(hwnd,m.hwnd)) &&
            handleOnlinePresetKey(hwnd,m.wParam,m.lParam)) continue;
        if (local && IsDialogMessageW(hwnd,&m)) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    gLocalOptions=nullptr;
    gLocalExtraHeight=0;
    gCombo=nullptr;
    return result == 0;
}
