// Không cần sửa file này: kiểu dữ liệu (GameInfo, Board, Action), hằng số hành động/hướng,
// và các hàm tiện ích my_masons (vị trí thợ của mình), scores (tính điểm).
#pragma once

#include <map>
#include <string>
#include <utility>
#include <vector>

enum { STAY = 0, MOVE = 1, BUILD = 2, DESTROY = 3 };
// dir 0..8 -> (dx, dy): 0 không, 1 ↖, 2 ↑, 3 ↗, 4 →, 5 ↘, 6 ↓, 7 ↙, 8 ←
inline constexpr int DX[9] = {0, -1, 0, 1, 1, 1, 0, -1, -1};
inline constexpr int DY[9] = {0, -1, -1, -1, 0, 1, 1, 1, 0};
enum { POND = 1, CASTLE = 2 };  // board.structures[y][x]

typedef std::vector<std::vector<int>> Grid;

// Trạng thái sân theo góc nhìn của đội mình.
struct Board {
    int width = 0, height = 0, mason = 0;
    Grid structures;   // 0 đất thường, 1 ao, 2 lâu đài
    Grid masons;       // +k thợ k của mình, -k thợ k của đối thủ, 0 trống
    Grid walls;        // 0 không có, 1 tường của mình, 2 tường đối thủ (rỗng nếu server chưa gửi)
    Grid territories;  // bitmask 1 của mình, 2 của đối thủ, 3 của cả hai (rỗng nếu server chưa gửi)
};

// Thông tin ván từ GET /matches.
struct GameInfo {
    long long id = 0;
    int turns = 0, turnSeconds = 0;
    int bonusWall = 0, bonusTerritory = 0, bonusCastle = 0;
    bool first = false;
    std::string opponent;
};

struct Action { int type, dir; };

// Vị trí (x, y) của thợ 1..n của mình.
inline std::vector<std::pair<int, int>> my_masons(const Board& board) {
    std::map<int, std::pair<int, int>> pos;
    for (int y = 0; y < (int)board.masons.size(); y++)
        for (int x = 0; x < (int)board.masons[y].size(); x++)
            if (board.masons[y][x] > 0) pos[board.masons[y][x]] = {x, y};
    std::vector<std::pair<int, int>> res;
    for (auto& kv : pos) res.push_back(kv.second);
    return res;
}

// (điểm mình, điểm đối thủ) theo cách tính của đề.
inline std::pair<int, int> scores(const GameInfo& game, const Board& board) {
    int res[2] = {0, 0};
    for (int k = 0; k < 2; k++) {
        int wallV = k + 1, bit = k + 1, s = 0;
        for (int y = 0; y < board.height; y++)
            for (int x = 0; x < board.width; x++) {
                if (!board.walls.empty() && board.walls[y][x] == wallV) s += game.bonusWall;
                if (!board.territories.empty() && (board.territories[y][x] & bit))
                    s += game.bonusTerritory + (board.structures[y][x] == CASTLE ? game.bonusCastle : 0);
            }
        res[k] = s;
    }
    return {res[0], res[1]};
}
