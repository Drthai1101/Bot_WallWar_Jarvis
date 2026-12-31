#pragma once

#include "model.h"

enum class StrategyPreset { Auto, Castle, Pond, Wide, Brawl };
enum class OpponentStyle { Unknown, Passive, Expander, Raider };

struct HomeSides {
    int x[2][6]{}, y[2][6]{}, count[2]{};
    int axisX = 0, axisY = 0, width = 0, height = 0;

    void reset(const Board& board);
    int at(int col, int row) const;
};

struct OpponentProfile {
    HomeSides home;
    std::vector<int> observedTurns;
    long long actions = 0, stays = 0, destroys = 0, builds = 0;
    bool crossed[6]{}, raidConfirmed = false;

    void observeActions(int turn, const Action* plan, int count);
    void observe(const GameInfo& game, const Board& before, const Board& after,
                 int beforeTurn, int afterTurn, const Action* plan = nullptr);
    OpponentStyle style(int completedTurn) const;
};

struct StrategyContext {
    int completedTurn = -1;
    int targetTurn = -1;
    StrategyPreset prepared = StrategyPreset::Auto;
    OpponentStyle opponent = OpponentStyle::Unknown;
    const HomeSides* home = nullptr;
    int previousEnemy[6]{};
    int confirmedOwnTurn = 0;
    Action confirmedOwnActions[6]{};
    // Optional local benchmark cap. Zero uses the phase budget.
    int timeLimitMs = 0;
};

struct StrategySelection {
    StrategyPreset requested = StrategyPreset::Auto;
    StrategyPreset effective = StrategyPreset::Auto;
};

struct TurnTelemetry {
    StrategyPreset presetUsed = StrategyPreset::Auto;
    OpponentStyle opponentStyle = OpponentStyle::Unknown;
    const char* phaseName = "unknown";
    int depthReached = 0;
    double elapsedMs = 0;
    int budgetMs = 0;
};

bool setStrategyMode(const std::string& name);
bool setStrategyPreset(const std::string& name);
StrategyPreset getStrategyPreset();
const char* strategyPresetName(StrategyPreset preset);
StrategyPreset prepareAutoStrategy(const GameInfo& game, const Board& board);
StrategyPreset prepareStrategy(const GameInfo& game, const Board& board);
int decisionBudgetMs(const GameInfo& game, int area);
int searchBudgetMs(const GameInfo& game, int area, int targetTurn, int cap = 0);
std::vector<Action> decide(const GameInfo& game, const Board& board,
                           const StrategyContext& context = {},
                           StrategySelection* selection = nullptr,
                           TurnTelemetry* telemetry = nullptr);
