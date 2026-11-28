#pragma once
#include <cstdint>
#include <string>
#include <vector>

enum class DataType { Int, Str, Ptr, Unknown };
enum class MemState { Alive, Moved, Freed, Poisoned };

struct Arg {
    bool is_slot = false;
    bool is_str = false;
    std::string str_val;
    int64_t int_val = 0;
};

struct Instruction {
    int line = 0;
    std::string kind; // "SECTION", "LABEL", "END", "OP", "HELP", "BUNDLE"
    std::string op;
    std::vector<Arg> args;
    std::string dest;
};

struct SlotInfo {
    MemState state = MemState::Alive;
    int last_line = 0;
    DataType type = DataType::Unknown;
    int use_count = 0;
    int bytes = 8;
};
