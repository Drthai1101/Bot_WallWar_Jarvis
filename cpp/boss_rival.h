#pragma once

#include <memory>
#include <utility>
#include <vector>

// Per-match adapter. All grids are row-major from the Boss player's perspective.
class BossRival {
public:
    BossRival(int width, int height, int masonCount, int turns, bool goesFirst,
              int wallBonus, int territoryBonus, int castleBonus,
              const std::vector<int>& structures);
    ~BossRival();

    std::vector<std::pair<int,int>> choose(int completedTurn, int budgetMs,
        const std::vector<int>& walls, const std::vector<int>& territories,
        const std::vector<int>& masons);

private:
    struct Session;
    std::unique_ptr<Session> session;
};
