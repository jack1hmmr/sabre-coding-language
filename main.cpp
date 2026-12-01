#include "engine.h"
#include "safety.h"
#include <llvm/IR/LegacyPassManager.h>
#include <llvm/MC/TargetRegistry.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/TargetSelect.h>
#include <llvm/Target/TargetMachine.h>
#include <llvm/Target/TargetOptions.h>
#include <llvm/TargetParser/Host.h>
#include <fstream>

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "Usage: ./my_compiler <file.rasm>, nothing? i promise you clean binary code and you give me... nothing!\n";
        return 1;
    }

    std::ifstream file(argv);
    if (!file) {
        std::cerr << "Error: Could not open file " << argv << " labeled 'dead bird, do not open', so i didnt\n";
        return 1;
    }
    std::stringstream buffer;
    buffer << file.rdbuf();

    // 1. Parse source code
    Engine eng;
    auto prog = eng.parse_code(buffer.str());

    // 2. Run your CFG safety & memory tag checker
    if (!check_safety(prog)) {
        std::cerr << "Build failed due to safety errors, i know this sucks but your not the one typing out 1s and 0s.\n";
        return 1;
    }

    // 3a. Pre-create helper functions and attach labels to the right function
    for (const auto& inst : prog) {
        if (inst.kind == "HELP") {
            eng.emit(inst);
        } else if (inst.kind == "LABEL") {
            eng.blocks[inst.op] = llvm::BasicBlock::Create(eng.ctx, inst.op, eng.current_fn);
        } else if (inst.kind == "END" && inst.op == "EOF" && eng.in_helper) {
            eng.in_helper = false;
            eng.current_fn = eng.main_fn;
        }
    }

    // Reset back to main before emitting instructions
    eng.in_helper = false;
    eng.current_fn = eng.main_fn;
    eng.builder.SetInsertPoint(&eng.main_fn->getEntryBlock());

    // 3b. Emit all instructions from ops.def
    for (const auto& inst : prog) {
        if (inst.kind == "HELP") {
            eng.in_helper = true;
            eng.regs.clear();
            eng.current_fn = eng.mod.getFunction(inst.op);
            eng.builder.SetInsertPoint(&eng.current_fn->getEntryBlock());
            size_t idx = 0;
            for (auto& arg : eng.current_fn->args()) {
                eng.regs[inst.args.at(idx++).str_val] = &arg;
            }
            continue;
        }
        eng.emit(inst);
    }

    // 4. Initialize native CPU target (x86-64 / ARM on Gentoo)
    llvm::InitializeNativeTarget();
    llvm::InitializeNativeTargetAsmPrinter();

    auto triple = llvm::sys::getDefaultTargetTriple();
    eng.mod.setTargetTriple(triple);

    std::string err;
    const auto* target = llvm::TargetRegistry::lookupTarget(triple, err);
    if (!target) {
        std::cerr << "Target error: " << err << "\n";
        return 1;
    }

    auto* machine = target->createTargetMachine(triple, "generic", "", llvm::TargetOptions(), std::nullopt);
    eng.mod.setDataLayout(machine->createDataLayout());

    // 5. Write native machine code to 'out.o'
    std::error_code ec;
    llvm::raw_fd_ostream dest("out.o", ec, llvm::sys::fs::OF_None);
    if (ec) {
        std::cerr << "Could not open out.o: " << ec.message() << " its locked tighter than your moms dm's\n";
        return 1;
    }

    llvm::legacy::PassManager pass;
    machine->addPassesToEmitFile(pass, dest, nullptr, llvm::CodeGenFileType::ObjectFile);
    pass.run(eng.mod);
    dest.flush();

    std::cout << "Compiled successfully -> out.o, honestly man im impressed, this is good stuff. even a computer program that writes in 1s and 0s is congratulating you\n";
    return 0;
}
