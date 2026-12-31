// Không cần sửa file này: luật nước đi - valid_actions (mọi hành động hợp lệ của 1 thợ)
// và random_action (chọn ngẫu nhiên 1 hành động hợp lệ). Dùng được trong strategy.cpp.
#pragma once

#include <random>
#include <set>
#include <utility>
#include <vector>

#include "model.h"

typedef std::set<std::pair<int, int>> CellSet;  // tập ô (x, y)

// Bộ sinh số ngẫu nhiên dùng chung cho cả chương trình, khởi tạo 1 lần.
inline std::mt19937& rng() {
    static std::mt19937 r{std::random_device{}()};
    return r;
}

// Mọi hành động HỢP LỆ theo luật của thợ đứng ở (x, y).
//
// Kết quả luôn có STAY. Lưu ý: phá cả tường của chính mình cũng hợp lệ (nhưng thường vô ích).
inline std::vector<Action> valid_actions(const Board& b, int x, int y) {
    const Grid &st = b.structures, &masons = b.masons;
    auto wall = [&](int cx, int cy) { return b.walls.empty() ? 0 : b.walls[cy][cx]; };
    std::vector<Action> acts{{STAY, 0}};
    for (int d = 1; d <= 8; d++) {
        int nx = x + DX[d], ny = y + DY[d];
        if (!(0 <= nx && nx < b.width && 0 <= ny && ny < b.height)) continue;  // ra ngoài sân
        // Di chuyển: không vào ao, tường đối thủ, ô có thợ
        if (st[ny][nx] != POND && wall(nx, ny) != 2 && masons[ny][nx] == 0) acts.push_back({MOVE, d});
        if (d % 2 == 0) {  // chỉ 4 hướng kề cạnh (2, 4, 6, 8) mới xây/phá được
            // Xây: không lên lâu đài, ô đã có tường, ô có thợ
            if (st[ny][nx] != CASTLE && wall(nx, ny) == 0 && masons[ny][nx] == 0) acts.push_back({BUILD, d});
            // Phá: ô phải đang có tường
            if (wall(nx, ny) != 0) acts.push_back({DESTROY, d});
        }
    }
    return acts;
}

// Chọn ngẫu nhiên 1 hành động hợp lệ cho thợ ở (x, y).
//
// Bỏ qua: Đứng yên (chỉ dùng khi không còn gì khác), phá tường của chính mình,
// và đi vào ô trong `reserved` (ô thợ khác của mình đã chọn đi vào lượt này).
inline Action random_action(const Board& b, int x, int y, const CellSet& reserved = CellSet()) {
    std::vector<Action> cands;
    for (const Action& a : valid_actions(b, x, y)) {
        int nx = x + DX[a.dir], ny = y + DY[a.dir];
        if (a.type == STAY) continue;
        if (a.type == DESTROY && b.walls[ny][nx] == 1) continue;
        if (a.type == MOVE && reserved.count({nx, ny})) continue;
        cands.push_back(a);
    }
    if (cands.empty()) return {STAY, 0};
    return cands[std::uniform_int_distribution<size_t>(0, cands.size() - 1)(rng())];
}
