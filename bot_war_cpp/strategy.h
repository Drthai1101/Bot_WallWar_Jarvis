// Giao tiếp giữa vòng chơi (bot.h) và chiến thuật (strategy.cpp).
#pragma once

#include <string>
#include <vector>

#include "model.h"

// Hành động của một lượt đã xong, lấy từ "logs" của server.
struct TurnLog {
    int turn = 0;
    std::vector<Action> actions;
    std::vector<bool> ok;
};

// Trả về hành động cho lượt kế tiếp CỦA MÌNH, phần tử i dành cho thợ số i+1.
//   turn     : số lượt đã xong (đúng như server trả về)
//   ms       : thời gian được phép nghĩ
//   lead     : điểm đang dẫn từ ván trước của cùng trận (âm nếu đang thua)
//   note     : nhận mô tả ngắn để ghi log
// Nếu đang là lượt địch, hàm tự đoán nước của địch trước rồi mới tính (bản gửi dự phòng).
std::vector<Action> decide(const GameInfo& game, const Board& board, int turn, int ms, int lead, std::string* note);

// So bộ mô phỏng với server: áp dụng các lượt vừa xong lên trạng thái cũ rồi đối chiếu sân.
// Trả về mô tả chỗ lệch, rỗng nếu khớp (hoặc chưa đủ dữ liệu để so).
std::string verify_rules(const GameInfo& game, const Board& board, int turn, const std::vector<TurnLog>& logs);
