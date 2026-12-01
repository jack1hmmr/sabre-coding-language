#pragma once
#include "types.h"
#include <iostream>
#include <map>
#include <set>

enum class CfgState { Alive, Moved, Freed, MaybeDead, Poisoned };

struct CfgSlot {
    CfgState state = CfgState::Alive;
    int last_line = 0;
    DataType type = DataType::Unknown;
    int use_count = 0;
    int bytes = 8;
};

struct SafetyBlock {
    std::string name;
    std::vector<Instruction> insts;
    std::vector<std::string> next;
};

inline bool check_safety(const std::vector<Instruction>& prog) {
    bool ok = true;
    std::map<std::string, CfgSlot> global_slots;
    std::map<std::string, int> total_uses;

    auto check_block = [&](const SafetyBlock& blk, std::map<std::string, CfgSlot>& slots, std::string& section) {
        std::string active_bundle;

        for (const auto& inst : blk.insts) {
            if (inst.kind == "SECTION") {
                section = inst.op;
                continue;
            }
            if (inst.kind == "BUNDLE") {
                active_bundle = inst.op;
                slots[active_bundle] = CfgSlot{CfgState::Alive, inst.line, DataType::Ptr, 0, 0};
                continue;
            }
            if (!active_bundle.empty()) {
                if (inst.kind == "END" && inst.op == "EOB") active_bundle.clear();
                else slots[active_bundle].bytes += 8;
                continue;
            }
            if (inst.kind != "OP") continue;

            if (section == ".bss" && inst.op != "resb") {
                std::cerr << "Error line " << inst.line << ": Only 'resb' is allowed inside .bss, you gotta change that or your .bss section will just become bs!\n";
                ok = false;
            }
            if (section == ".data" && inst.op != "set") {
                std::cerr << "Error line " << inst.line << ": Only 'set' constants are allowed inside .data, please set your expectations accordingly!\n";
                ok = false;
            }
            if (section == ".text" && inst.op == "resb") {
                std::cerr << "Error line " << inst.line << ": 'resb' belongs in .bss, just move it there and we will be back in bssisness\n";
                ok = false;
            }

            bool poisoned = false;
            DataType line_type = DataType::Unknown;

            for (size_t i = 0; i < inst.args.size(); ++i) {
                const auto& a = inst.args.at(i);

                if (!a.is_slot) {
                    DataType t = a.is_str ? DataType::Str : DataType::Int;
                    if (line_type != DataType::Unknown && line_type != t) {
                        std::cerr << "Error line " << inst.line << ": Cannot mix Int and Str, They're very different, and frankly, they aren't each other's type\n";
                        ok = false; poisoned = true;
                    }
                    line_type = t;
                    continue;
                }

                if (inst.op.front() == 'j' && i == inst.args.size() - 1) continue;
                if (inst.op == "call" && i == 0) continue;

                size_t dot = a.str_val.find('.');
                bool is_field = (dot != std::string::npos);
                std::string base_name = is_field ? a.str_val.substr(0, dot) : a.str_val;

                auto it = slots.find(base_name);
                if (it == slots.end()) {
                    std::cerr << "Error line " << inst.line << ": Unknown slot/couldn't find slot: '" << base_name << "'... I checked everywhere, man, you're just out of luck (and slots). Idk what to tell ya.\n";
                    ok = false; poisoned = true; continue;
                }
                if (it->second.state == CfgState::Poisoned) {
                    poisoned = true; continue;
                }
                if (it->second.state == CfgState::MaybeDead) {
                    std::cerr << "Error line " << inst.line << ": '" << base_name
                              << "' might already be moved/freed in another branch or loop pass (last touched on line " << it->second.last_line << ") maybe try turning it on and off again\n";
                    ok = false; poisoned = true; continue;
                }
                if (it->second.state != CfgState::Alive) {
                    std::cerr << "Error line " << inst.line << ": '" << base_name
                              << "' was already moved/freed on line " << it->second.last_line << " (sticky notes are a great way to track these things, but since you're a programmer, i can cover the expense)\n";
                    ok = false; poisoned = true; continue;
                }
                if ((inst.op == "wrb" || inst.op == "rdb") && i == 0 && it->second.type == DataType::Ptr) {
                    it->second.use_count++;
                    total_uses[base_name]++;
                    continue;
                }

                DataType arg_type = is_field ? DataType::Int : it->second.type;
                if (line_type != DataType::Unknown && line_type != arg_type) {
                    std::cerr << "Error line " << inst.line << ": Type mismatch on '" << a.str_val << "' no matter how hard i try i can not just get them to get along\n";
                    ok = false; poisoned = true;
                }

                line_type = arg_type;
                it->second.use_count++;
                total_uses[base_name]++;
            }

            if ((inst.op == "mov" || inst.op == "free") && !inst.args.empty() && inst.args.at(0).is_slot) {
                auto it = slots.find(inst.args.at(0).str_val);
                if (it != slots.end()) {
                    it->second.state = (inst.op == "free") ? CfgState::Freed : CfgState::Moved;
                    it->second.last_line = inst.line;
                }
            }

            if (!inst.dest.empty()) {
                size_t dot = inst.dest.find('.');
                if (dot != std::string::npos) {
                    std::string base_name = inst.dest.substr(0, dot);
                    auto it = slots.find(base_name);
                    if (it == slots.end()) {
                        std::cerr << "Error line " << inst.line << ": Unknown/couldn't find slot: '" << base_name << "' i even checked under the couch cushions, no luck\n";
                        ok = false;
                    } else if (it->second.state != CfgState::Alive) {
                        std::cerr << "Error line " << inst.line << ": '" << base_name
                                  << "' was already moved/freed on line " << it->second.last_line << " i cant keep track for you man.\n";
                        ok = false;
                    } else {
                        it->second.use_count++;
                        total_uses[base_name]++;
                    }
                } else {
                    DataType dest_type = (inst.op == "resb" || inst.op == "brw") ? DataType::Ptr : line_type;
                    int size = ((inst.op == "resb" || inst.op == "brw") && !inst.args.empty()) ? inst.args.at(0).int_val : 8;
                    slots[inst.dest] = CfgSlot{
                        poisoned ? CfgState::Poisoned : CfgState::Alive,
                        inst.line, dest_type, 0, size
                    };
                    total_uses.try_emplace(inst.dest, 0);
                }
            }
        }
    };

    std::vector<std::pair<std::string, std::vector<Instruction>>> functions;
    std::vector<Instruction> main_insts;
    std::vector<Instruction> cur_help;
    std::string cur_help_name;
    bool in_help = false;

    for (const auto& inst : prog) {
        if (inst.kind == "HELP") {
            in_help = true;
            cur_help.clear();
            cur_help.push_back(inst);
            cur_help_name = inst.op;
        } else if (in_help) {
            cur_help.push_back(inst);
            if (inst.kind == "END" && inst.op == "EOF") {
                functions.push_back({cur_help_name, cur_help});
                in_help = false;
            }
        } else {
            main_insts.push_back(inst);
        }
    }
    functions.insert(functions.begin(), {"main", main_insts});
    for (const auto& [fn_name, fn_insts] : functions) {
        std::map<std::string, SafetyBlock> cfg;
        std::vector<std::string> block_order;
        SafetyBlock cur{"entry", {}, {}};
        int auto_id = 0;

        for (const auto& inst : fn_insts) {
            if (inst.kind == "LABEL") {
                if (!cur.insts.empty() || cur.name == "entry") {
                    cur.next.push_back(inst.op);
                    cfg[cur.name] = cur;
                    block_order.push_back(cur.name);
                }
                cur = SafetyBlock{inst.op, {}, {}};
            } else if (inst.kind == "OP" && inst.op.front() == 'j') {
                cur.insts.push_back(inst);
                std::string target = inst.args.back().str_val;
                cur.next.push_back(target);

                if (inst.op != "jmp") {
                    std::string fallthrough = "fall_" + std::to_string(++auto_id);
                    cur.next.push_back(fallthrough);
                    cfg[cur.name] = cur;
                    block_order.push_back(cur.name);
                    cur = SafetyBlock{fallthrough, {}, {}};
                } else {
                    cfg[cur.name] = cur;
                    block_order.push_back(cur.name);
                    cur = SafetyBlock{"dead_" + std::to_string(++auto_id), {}, {}};
                }
            } else if (inst.kind == "OP" && inst.op == "ret") {
                cur.insts.push_back(inst);
                cfg[cur.name] = cur;
                block_order.push_back(cur.name);
                cur = SafetyBlock{"post_ret_" + std::to_string(++auto_id), {}, {}};
            } else {
                cur.insts.push_back(inst);
            }
        }

        if (!cur.insts.empty() || cur.name == "entry") {
            cfg[cur.name] = cur;
            block_order.push_back(cur.name);
        }

        std::map<std::string, std::map<std::string, CfgSlot>> block_in_states;
        std::map<std::string, int> visit_count;
        std::string section = ".text";

        std::map<std::string, CfgSlot> start_slots = (fn_name == "main") ? std::map<std::string, CfgSlot>{} : global_slots;
        if (!fn_insts.empty() && fn_insts.front().kind == "HELP") {
            for (const auto& param : fn_insts.front().args) {
                start_slots[param.str_val] = CfgSlot{CfgState::Alive, fn_insts.front().line, DataType::Int, 0, 8};
            }
        }

        std::vector<std::string> worklist = {"entry"};
        block_in_states["entry"] = start_slots;

        while (!worklist.empty()) {
            std::string bname = worklist.back();
            worklist.pop_back();
            if (!cfg.contains(bname)) continue;

            if (visit_count[bname] >= 2) continue;
            visit_count[bname]++;

            auto state = block_in_states[bname];
            check_block(cfg[bname], state, section);

            if (fn_name == "main") {
                for (const auto& [k, v] : state) global_slots[k] = v;
            }

            for (const auto& succ : cfg[bname].next) {
                if (!block_in_states.contains(succ)) {
                    block_in_states[succ] = state;
                    worklist.push_back(succ);
                } else {
                    bool changed = false;
                    for (auto& [var, slot] : state) {
                        if (!block_in_states[succ].contains(var)) {
                            block_in_states[succ][var] = slot;
                            changed = true;
                        } else {
                            CfgState prev = block_in_states[succ][var].state;
                            if (prev != slot.state && prev != CfgState::Poisoned && slot.state != CfgState::Poisoned) {
                                block_in_states[succ][var].state = CfgState::MaybeDead;
                                changed = true;
                            }
                        }
                    }
                    if (changed || visit_count[succ] < 2) {
                        worklist.push_back(succ);
                    }
                }
            }
        }
    }

    for (const auto& [name, info] : global_slots) {
        if (info.state == CfgState::Alive && total_uses[name] == 0) {
            std::cout << "Warning: '" << name << "' (" << info.bytes
                      << " bytes) on line " << info.last_line << " was never used (auto-freed) fix it, you cant let others fix your problems.\n";
        }
    }

    return ok;
}
