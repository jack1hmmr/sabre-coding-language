#pragma once
#include "types.h"
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <map>
#include <sstream>

struct Engine {
    llvm::LLVMContext ctx;
    llvm::Module mod;
    llvm::IRBuilder<> builder;
    llvm::Function* main_fn = nullptr;
    llvm::Function* current_fn = nullptr;
    bool in_helper = false;

    std::map<std::string, llvm::Value*> regs;
    std::map<std::string, llvm::Value*> globals;
    std::map<std::string, llvm::BasicBlock*> blocks;
    std::vector<llvm::Value*> borrow_stack;

    // Bundle (Struct) tracking
    std::map<std::string, llvm::StructType*> bundle_types;
    std::map<std::string, std::map<std::string, int>> bundle_fields;
    std::string active_bundle;
    std::vector<std::pair<std::string, int64_t>> pending_fields;

    Engine() : mod("custom_lang", ctx), builder(ctx) {
        auto* fn_type = llvm::FunctionType::get(builder.getInt64Ty(), false);
        main_fn = llvm::Function::Create(fn_type, llvm::Function::ExternalLinkage, "main", mod);
        current_fn = main_fn;
        auto* entry = llvm::BasicBlock::Create(ctx, "entry", main_fn);
        builder.SetInsertPoint(entry);
    }

    // Automatically loads 'player.hp' if a dot is present, or reads normal slot
    llvm::Value* val(const Arg& a) {
        if (a.is_slot) {
            size_t dot = a.str_val.find('.');
            if (dot != std::string::npos) {
                std::string b_name = a.str_val.substr(0, dot);
                std::string f_name = a.str_val.substr(dot + 1);
                auto* st_type = bundle_types.at(b_name);
                int idx = bundle_fields.at(b_name).at(f_name);
                llvm::Value* base_ptr = regs.contains(b_name) ? regs.at(b_name) : globals.at(b_name);
                auto* ptr = builder.CreateStructGEP(st_type, base_ptr, idx, f_name);
                return builder.CreateLoad(builder.getInt64Ty(), ptr, f_name);
            }
            if (regs.contains(a.str_val)) return regs.at(a.str_val);
            return globals.at(a.str_val);
        }
        if (a.is_str) return builder.CreateGlobalStringPtr(a.str_val);
        return builder.getInt64(a.int_val);
    }

    // Automatically writes into 'player.hp' if a dot is present, or saves normal slot
    void save(const std::string& dest, llvm::Value* v) {
        if (dest.empty()) return;
        size_t dot = dest.find('.');
        if (dot != std::string::npos) {
            std::string b_name = dest.substr(0, dot);
            std::string f_name = dest.substr(dot + 1);
            auto* st_type = bundle_types.at(b_name);
            int idx = bundle_fields.at(b_name).at(f_name);
            llvm::Value* base_ptr = regs.contains(b_name) ? regs.at(b_name) : globals.at(b_name);
            auto* ptr = builder.CreateStructGEP(st_type, base_ptr, idx, f_name);
            builder.CreateStore(v, ptr);
            return;
        }
        if (!in_helper && current_fn == main_fn) globals[dest] = v;
        regs[dest] = v;
    }
    std::vector<Instruction> parse_code(const std::string& source) {
        std::vector<Instruction> prog;
        std::istringstream stream(source);
        std::string raw_line;
        int line_num = 0;

        while (std::getline(stream, raw_line)) {
            line_num++;
            size_t comment = raw_line.find(';');
            if (comment != std::string::npos) raw_line = raw_line.substr(0, comment);

            std::string clean;
            bool in_quotes = false;
            for (char c : raw_line) {
                if (c == '"') in_quotes = !in_quotes;
                if (!in_quotes && (c == ',' || c == '[' || c == ']')) {
                    clean += ' '; clean += c; clean += ' ';
                } else {
                    clean += c;
                }
            }

            std::istringstream words(clean);
            std::vector<std::string> toks;
            std::string w;
            while (words >> w) {
                if (w != ",") toks.push_back(w);
            }
            if (toks.empty()) continue;

            Instruction inst;
            inst.line = line_num;
            std::string first = toks.at(0);

            if (first == "bundle") {
                inst.kind = "BUNDLE";
                inst.op = toks.at(1);
                if (inst.op.back() == ':') inst.op.pop_back();
            } else if (first == "help") {
                inst.kind = "HELP";
                inst.op = toks.at(1);
                if (inst.op.back() == ':') inst.op.pop_back();
                for (size_t i = 2; i < toks.size(); ++i) {
                    std::string t = toks.at(i);
                    if (t == "[" || t == "]" || t == ":") continue;
                    if (t.back() == ':') t.pop_back();
                    Arg a; a.is_slot = true; a.str_val = t;
                    inst.args.push_back(a);
                }
            } else if (first.front() == '.') {
                inst.kind = "SECTION";
                inst.op = first;
            } else if (first.back() == ':') {
                first.pop_back();
                inst.kind = "LABEL";
                inst.op = first;
            } else if (first == "EOF" || first == "EOB") {
                inst.kind = "END";
                inst.op = first;
            } else if (first.find('.') != std::string::npos && toks.size() == 2) {
                inst.kind = "OP";
                inst.op = "set";
                inst.dest = first;
                Arg a;
                if (isdigit(toks.at(1).front()) || (toks.at(1).front() == '-' && toks.at(1).size() > 1)) {
                    a.int_val = std::stoll(toks.at(1));
                } else {
                    a.is_slot = true;
                    a.str_val = toks.at(1);
                }
                inst.args.push_back(a);
            } else {
                inst.kind = "OP";
                inst.op = first;
                for (size_t i = 1; i < toks.size(); ++i) {
                    std::string t = toks.at(i);
                    if (t == "[" || t == "]") continue;
                    if (t == "to" && i + 1 < toks.size()) {
                        inst.dest = toks.at(i + 1);
                        break;
                    }
                    Arg a;
                    if (t.front() == '"') {
                        a.is_str = true;
                        a.str_val = t.substr(1, t.size() - 2);
                    } else if (isdigit(t.front()) || (t.front() == '-' && t.size() > 1)) {
                        a.int_val = std::stoll(t);
                    } else {
                        a.is_slot = true;
                        a.str_val = t;
                    }
                    inst.args.push_back(a);
                }
            }
            prog.push_back(inst);
        }
        return prog;
    }

    void emit(const Instruction& inst) {
        if (inst.kind == "BUNDLE") {
            active_bundle = inst.op;
            pending_fields.clear();
            return;
        }

        if (!active_bundle.empty() && inst.kind == "OP") {
            int64_t init_val = inst.args.empty() ? 0 : inst.args.at(0).int_val;
            pending_fields.push_back({inst.op, init_val});
            return;
        }

        if (inst.kind == "HELP") {
            in_helper = true;
            regs.clear();
            std::vector<llvm::Type*> param_types(inst.args.size(), builder.getInt64Ty());
            auto* fn_type = llvm::FunctionType::get(builder.getInt64Ty(), param_types, false);
            current_fn = llvm::Function::Create(fn_type, llvm::Function::ExternalLinkage, inst.op, mod);
            auto* entry = llvm::BasicBlock::Create(ctx, "entry", current_fn);
            builder.SetInsertPoint(entry);
            size_t idx = 0;
            for (auto& arg : current_fn->args()) {
                std::string param_name = inst.args.at(idx++).str_val;
                arg.setName(param_name);
                regs[param_name] = &arg;
            }
            return;
        }

        if (inst.kind == "LABEL") {
            auto* bb = blocks.at(inst.op);
            builder.CreateBr(bb);
            builder.SetInsertPoint(bb);
            return;
        }

        if (inst.kind == "END") {
            if (inst.op == "EOB" && !active_bundle.empty()) {
                std::vector<llvm::Type*> field_types(pending_fields.size(), builder.getInt64Ty());
                auto* st_type = llvm::StructType::create(ctx, field_types, active_bundle);
                bundle_types[active_bundle] = st_type;

                auto* alloc = builder.CreateAlloca(st_type, nullptr, active_bundle);
                for (size_t i = 0; i < pending_fields.size(); ++i) {
                    bundle_fields[active_bundle][pending_fields[i].first] = i;
                    auto* ptr = builder.CreateStructGEP(st_type, alloc, i, pending_fields[i].first);
                    builder.CreateStore(builder.getInt64(pending_fields[i].second), ptr);
                }
                save(active_bundle, alloc);
                active_bundle.clear();
                return;
            }
            if (inst.op == "EOB" && !borrow_stack.empty()) {
                builder.CreateFree(borrow_stack.back());
                borrow_stack.pop_back();
            }
            if (inst.op == "EOF" && in_helper) {
                in_helper = false;
                current_fn = main_fn;
                regs = globals;
                builder.SetInsertPoint(&main_fn->back());
            }
            return;
        }

        if (inst.kind != "OP") return;

        Engine& eng = *this;
        const std::string& op = inst.op;

        #include "ops.def"
    }
};
