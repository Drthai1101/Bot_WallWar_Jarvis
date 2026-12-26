// Không cần sửa file này: khai báo hàm decide (định nghĩa nằm trong strategy.cpp).
#pragma once

#include <vector>

#include "model.h"

// Trả về danh sách hành động, phần tử thứ i dành cho thợ số i+1 của đội mình.
std::vector<Action> decide(const GameInfo& game, const Board& board);
