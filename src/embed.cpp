#include "hua/embed.h"
#include "hua/archive.hpp"
#include "hua/bytecode.hpp"
#include "hua/module.hpp"
#include "hua/sema.hpp"
#include "hua/vm.hpp"
#include <cstring>
#include <filesystem>
#include <memory>
#include <sstream>
#include <string>

struct HuaVm {
    hua::ExecutionLimits limits{};
    std::unique_ptr<hua::BytecodeImage> huab_image;
    std::unique_ptr<hua::ModuleLoader> loader;
    std::unique_ptr<hua::SemanticModel> source_model;
    std::unique_ptr<hua::Bytecode> source_bytecode;
    std::string last_error;
    std::uint64_t last_steps{};
};

extern "C" {

HuaVm* hua_vm_create(void) {
    try {
        return new HuaVm();
    } catch (...) {
        return nullptr;
    }
}

void hua_vm_destroy(HuaVm* vm) {
    delete vm;
}

void hua_vm_set_budget(HuaVm* vm, std::uint64_t max_steps, std::uint32_t max_calls) {
    if (!vm) return;
    if (max_steps > 0) vm->limits.steps = max_steps;
    if (max_calls > 0) vm->limits.calls = max_calls;
}

int hua_vm_load_huab_file(HuaVm* vm, const char* path) {
    if (!vm || !path) return 2;
    vm->last_error.clear();
    vm->huab_image.reset();
    vm->source_bytecode.reset();
    vm->source_model.reset();
    vm->loader.reset();
    try {
        const std::string p(path);
        vm->huab_image = std::make_unique<hua::BytecodeImage>(
            hua::read_huab(std::filesystem::path(std::u8string(p.begin(), p.end()))));
        return 0;
    } catch (const hua::Diagnostic& d) {
        vm->last_error = "error[" + d.code() + "]: " + d.what();
        return 1;
    } catch (const std::exception& e) {
        vm->last_error = e.what();
        return 1;
    } catch (...) {
        vm->last_error = "unknown error loading .huab";
        return 1;
    }
}

int hua_vm_load_source_file(HuaVm* vm, const char* path) {
    if (!vm || !path) return 2;
    vm->last_error.clear();
    vm->huab_image.reset();
    vm->source_bytecode.reset();
    vm->source_model.reset();
    vm->loader.reset();
    try {
        const std::string p(path);
        auto loader = std::make_unique<hua::ModuleLoader>();
        const auto& tree = loader->load(std::filesystem::path(std::u8string(p.begin(), p.end())));
        auto model = std::make_unique<hua::SemanticModel>(hua::SemanticAnalyzer{}.analyze(tree, loader->externals()));
        auto bytecode = std::make_unique<hua::Bytecode>(hua::BytecodeCompiler{}.compile(tree, *model));
        vm->loader = std::move(loader);
        vm->source_model = std::move(model);
        vm->source_bytecode = std::move(bytecode);
        return 0;
    } catch (const hua::Diagnostic& d) {
        vm->last_error = "error[" + d.code() + "]: " + d.what();
        return 1;
    } catch (const std::exception& e) {
        vm->last_error = e.what();
        return 1;
    } catch (...) {
        vm->last_error = "unknown error loading .hua source";
        return 1;
    }
}

int hua_vm_run_main(HuaVm* vm, char* out_buf, std::size_t out_cap, std::size_t* out_len) {
    if (!vm) return 2;
    vm->last_error.clear();
    vm->last_steps = 0;
    const hua::SemanticModel* model = nullptr;
    const hua::Bytecode* bytecode = nullptr;
    if (vm->huab_image) {
        model = &vm->huab_image->model;
        bytecode = &vm->huab_image->bytecode;
    } else if (vm->source_model && vm->source_bytecode) {
        model = vm->source_model.get();
        bytecode = vm->source_bytecode.get();
    } else {
        vm->last_error = "no Hua program loaded";
        return 2;
    }
    std::ostringstream out;
    auto metrics = std::make_shared<hua::ExecutionMetrics>();
    try {
        hua::RuntimeContext ctx;
        ctx.working_directory = std::filesystem::current_path();
        ctx.execution_limits = vm->limits;
        ctx.execution_metrics = metrics;
        hua::VirtualMachine machine(*model, out, &ctx);
        const auto res = machine.run(*bytecode);
        vm->last_steps = metrics->steps.load();
        const std::string text = out.str();
        if (out_len) *out_len = text.size();
        if (out_buf && out_cap > 0) {
            const std::size_t copy_n = std::min(text.size(), out_cap - 1);
            if (copy_n) std::memcpy(out_buf, text.data(), copy_n);
            out_buf[copy_n] = '\0';
        }
        if (res.exit_code != 0) {
            vm->last_error = res.message;
            return res.exit_code;
        }
        return 0;
    } catch (const hua::Diagnostic& d) {
        vm->last_steps = metrics->steps.load();
        vm->last_error = "error[" + d.code() + "]: " + d.what();
        return 1;
    } catch (const std::exception& e) {
        vm->last_steps = metrics->steps.load();
        vm->last_error = e.what();
        return 1;
    } catch (...) {
        vm->last_steps = metrics->steps.load();
        vm->last_error = "unknown VM runtime error";
        return 1;
    }
}

const char* hua_vm_last_error(const HuaVm* vm) {
    return vm ? vm->last_error.c_str() : "";
}

std::uint64_t hua_vm_last_steps(const HuaVm* vm) {
    return vm ? vm->last_steps : 0;
}

} // extern "C"
