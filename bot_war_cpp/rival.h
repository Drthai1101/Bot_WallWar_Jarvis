// Đối thủ luyện tập: chuyên khai thác điểm yếu của engine chính (engine.h). Không dùng khi thi đấu.
// Được phép dùng lại mọi thứ trong sim.h / engine.h. Chỉ cần giữ nguyên chữ ký choose().
#pragma once

#include "engine.h"

namespace rv {
using namespace ww;

class Rival {
public:
    // Chọn hành động cho đội 0 (luôn là "mình"), s.toMove() == 0. Phải xong trong khoảng ms mili giây, một luồng.
    std::vector<Action> choose(const Map& m, const State& s, int ms, uint64_t seed) {
        EngineConfig c;
        c.ms = ms, c.seed = seed;
        return base.choose(m, s, c);
    }

private:
    Engine base;
};

}  // namespace rv
