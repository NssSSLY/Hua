#include "hua/native_backend.hpp"
#include "hua/ast.hpp"
#include "hua/lexer.hpp"
#include "hua/parser.hpp"
#include "hua/sema.hpp"
#include "hua/interpreter.hpp"
#include "hua/module.hpp"
#include "hua/vm.hpp"
#include "hua/archive.hpp"
#include "hua/lsp.hpp"
#include "hua/dap.hpp"
#include "hua/profiler.hpp"
#include "hua/pkg_lock.hpp"
#include "hua/pkg_bind.hpp"
#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <sstream>
#include <string>
#include <vector>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include "release_inputs.hpp"
#include "native_run.hpp"
#elif defined(__linux__)
#include "native_linux.hpp"
#endif
namespace {
void usage(std::ostream& out) {
    out << "Hua language\n"
        << "Usage: hua version\n"
        << "       hua check <file.hua|file.huab>\n"
        << "       hua ast <file.hua>\n"
        << "       hua run <file.hua|file.huab> [--execution-profile default|compiler] [--report-budget] [--profile-cpu] [-- args...]\n"
        << "       hua run --release <file.hua> [-- args...]\n"
        << "       hua interpret <file.hua> [--execution-profile default|compiler] [--report-budget] [-- args...]\n"
        << "       hua bytecode <file.hua|file.huab>\n"
        << "       hua build <file.hua> [-o file.huab]\n"
        << "       hua build --release <file.hua> [-o file.exe]\n"
        << "       hua test <file.hua> [--filter text]\n"
        << "       hua bench <file.hua> [--filter text] [--warmup N] [--samples N] [--iterations N] [--execution-profile default|compiler]\n"
        << "       hua fmt [--check|--write] <file.hua>\n"
        << "       hua pkg <lock|check> [dir]\n"
        << "       hua debug\n"
        << "       hua lsp\n";
}
void write_diagnostic(const hua::Diagnostic& error, const hua::Source* origin, std::ostream& out) {
    if (origin) {
        out << error.render(*origin);
        return;
    }
    out << (error.is_warning() ? "warning[" : "error[") << error.code() << "]: " << error.what() << '\n';
    const auto& span = error.span();
    if (!span.file_id.empty()) out << " --> " << span.file_id << ':' << span.line << ':' << span.column << '\n';
    out << hua::render_source_trace(error.trace());
}
int usage_error() { std::cerr<<"error[E0004]: invalid command arguments\n";usage(std::cerr);return 2; }
// hua test (2026-10-24): runs each top-level @test function of a source file, in
// source order, as the entry of a fresh VM and execution context (module state is
// initialized again for every test). Report on stdout; exit 0 only if all pass.
int run_tests(const std::vector<std::string>& args) {
    std::string filter;
    if(args.size()==5&&args[3]=="--filter")filter=args[4];
    else if(args.size()!=3)return usage_error();
    auto path=std::filesystem::path(std::u8string(args[2].begin(),args[2].end()));
    if(path.extension()!=".hua"){std::cerr<<"error[E0004]: hua test requires a .hua source file\n";return 2;}
    hua::ModuleLoader loader;
    std::vector<std::pair<std::string,hua::SourceSpan>> tests;
    std::unique_ptr<hua::SemanticModel> model;std::unique_ptr<hua::Bytecode> bytecode;
    try{
        const auto& tree=loader.load(path);
        model=std::make_unique<hua::SemanticModel>(hua::SemanticAnalyzer{}.analyze(tree,loader.externals()));
        bytecode=std::make_unique<hua::Bytecode>(hua::BytecodeCompiler{}.compile(tree,*model));
        for(const auto& n:tree.children)if(n->kind==hua::NodeKind::Function&&n->text.find(" @test")!=std::string::npos){
            auto name=hua::declared_name(*n);if(name.find(filter)!=std::string::npos)tests.emplace_back(name,n->span);
        }
    }catch(const hua::Diagnostic& error){
        if(const auto* origin=loader.source(error.span().file_id))std::cerr<<error.render(*origin);
        else std::cerr<<"error["<<error.code()<<"]: "<<error.what()<<'\n';
        return hua::diagnostic_exit_code(error.code());
    }
    std::size_t passed=0,failed=0;
    for(const auto& [name,span]:tests){
        std::string failure;
        try{
            hua::reset_report_state();
            hua::RuntimeContext context;context.input=&std::cin;context.working_directory=std::filesystem::current_path();
            hua::VirtualMachine vm(*model,std::cout,&context);vm.set_entry(name);
            auto result=vm.run(*bytecode);
            if(result.exit_code){failure=result.message;if(failure.rfind("main returned Err: ",0)==0)failure="returned Err: "+failure.substr(19);}
        }catch(const hua::Diagnostic& error){
            failure=error.code()+": "+error.what();
            if(!error.span().file_id.empty())failure+=" ("+error.span().file_id+":"+std::to_string(error.span().line)+":"+std::to_string(error.span().column)+")";
        }catch(const hua::ProgramExit& exit){failure="test called os.exit("+std::to_string(exit.code)+")";}
        std::cout.flush();
        if(failure.empty()){++passed;std::cout<<"PASS "<<name<<'\n';}
        else{++failed;std::cout<<"FAIL "<<name<<": "<<failure<<'\n';}
    }
    std::cout<<passed<<" passed, "<<failed<<" failed\n";
    return failed?1:0;
}

int run_benchmarks(const std::vector<std::string>& args, std::ostream& out) {
    hua::EntryBenchmark options;
    hua::ExecutionOptions execution;
    bool have_profile = false;
    std::string filter;
    bool have_filter = false;
    bool have_warmup = false, have_samples = false, have_iterations = false;
    if (args.size() < 3 || args.size() % 2 == 0) return usage_error();
    for (std::size_t i = 3; i + 1 < args.size(); i += 2) {
        const auto& flag = args[i];
        const auto& value = args[i+1];
        if (flag == "--filter" && !have_filter) {
            have_filter = true;
            filter = value;
            continue;
        }
        if (flag == "--execution-profile" && !have_profile) {
            have_profile = true;
            if (!hua::execution_options({args[0], args[1], args[2], flag, value},execution))
                return usage_error();
            continue;
        }
        unsigned number{};
        const auto [end, error] = std::from_chars(value.data(), value.data()+value.size(), number);
        if (error != std::errc{} || end != value.data()+value.size()) return usage_error();
        if (flag == "--warmup" && !have_warmup && number <= 100) {
            have_warmup = true;
            options.warmup = number;
        } else if (flag == "--samples" && !have_samples && number >= 1 && number <= 100) {
            have_samples = true;
            options.samples = number;
        } else if (flag == "--iterations" && !have_iterations && number >= 1 && number <= 10000) {
            have_iterations = true;
            options.iterations = number;
        } else return usage_error();
    }
    const auto path = std::filesystem::path(std::u8string(args[2].begin(),args[2].end()));
    if (path.extension() != ".hua" || (options.warmup + options.samples) * options.iterations > 100000)
        return usage_error();

    hua::ModuleLoader loader;
    try {
        const auto& tree = loader.load(path);
        std::vector<const hua::Node*> cases;
        for (const auto& node : tree.children) {
            if (node->kind == hua::NodeKind::Function && node->span.file_id == tree.span.file_id &&
                node->text.find(" @bench") != std::string::npos &&
                hua::declared_name(*node).find(filter) != std::string::npos) cases.push_back(node.get());
        }
        const auto model = hua::SemanticAnalyzer{}.analyze(tree, loader.externals());
        if (cases.empty()) {
            std::cerr << "error[E0004]: no matching @bench functions in " << args[2] << '\n';
            return 1;
        }
        const auto program = hua::BytecodeCompiler{}.compile(tree, model);
        bool failed = false;
        for (const auto* node : cases) {
            const auto name = hua::declared_name(*node);
            auto measurements = options;
            measurements.sample_ns.reserve(options.samples);
            hua::reset_report_state();
            hua::RuntimeContext context;
            context.input = &std::cin;
            context.execution_limits = execution.limits;
            context.working_directory = std::filesystem::current_path();
            hua::VirtualMachine vm(model, out, &context);
            vm.set_entry(name);
            try {
                const auto result = vm.run(program, &measurements);
                if (result.exit_code) {
                    std::cerr << "FAIL " << name << '\n';
                    hua::report_entry(result, std::cerr);
                    failed = true;
                    continue;
                }
            } catch (const hua::Diagnostic& failure) {
                std::cerr << "FAIL " << name << '\n';
                write_diagnostic(failure, loader.source(failure.span().file_id), std::cerr);
                failed = true;
                continue;
            } catch (const hua::ProgramExit& exit) {
                std::cerr << "FAIL " << name << ": called os.exit(" << exit.code << ")\n";
                failed = true;
                continue;
            }
            auto& samples = measurements.sample_ns;
            if (samples.size() != options.samples) throw std::logic_error("incomplete benchmark samples");
            std::sort(samples.begin(), samples.end());
            const auto middle = samples.size()/2;
            auto median = samples[middle];
            if (samples.size() % 2 == 0) median = samples[middle-1] + (median-samples[middle-1])/2;
            out << "BENCH " << name << " median_ns/op=" << median/options.iterations
                << " samples=" << options.samples << " iterations=" << options.iterations
                << " warmup=" << options.warmup << " profile=" << execution.profile << '\n';
        }
        return failed ? 1 : 0;
    } catch (const hua::Diagnostic& failure) {
        write_diagnostic(failure, loader.source(failure.span().file_id), std::cerr);
        return hua::diagnostic_exit_code(failure.code());
    }
}

std::filesystem::path formatter_root() {
#ifdef _WIN32
    if (const auto* root = _wgetenv(L"HUA_HOME"); root && *root)
        return std::filesystem::path(root);
    std::wstring binary(32768, L'\0');
    const auto size = GetModuleFileNameW(nullptr, binary.data(), static_cast<DWORD>(binary.size()));
    if (size == 0 || size >= binary.size()) return {};
    binary.resize(size);
    const auto executable = std::filesystem::path(binary);
#elif defined(__linux__)
    if (const auto* root = std::getenv("HUA_HOME"); root && *root)
        return std::filesystem::path(root);
    std::error_code error;
    const auto executable = std::filesystem::read_symlink("/proc/self/exe", error);
    if (error) return {};
#else
    if (const auto* root = std::getenv("HUA_HOME"); root && *root)
        return std::filesystem::path(root);
    const std::filesystem::path executable;
#endif
    if (executable.empty()) return {};
    return executable.parent_path().parent_path();
}

// Both launchers pass a single literal operand. Keep native extension rules
// and validate an archive without invoking its entry point.
int check_file(const std::string& file, std::ostream& output) {
    const auto path = std::filesystem::path(std::u8string(file.begin(), file.end()));
    hua::ModuleLoader loader;
    try {
        if (path.extension() == ".huab") {
            (void)hua::read_huab(path);
        } else {
            std::vector<hua::Diagnostic> errors, warnings;
            if (const auto* tree = loader.load_for_check(path, errors))
                hua::SemanticAnalyzer{}.analyze_for_check(*tree, errors, loader.externals(), &warnings);
            for (const auto& warning : warnings)
                write_diagnostic(warning, loader.source(warning.span().file_id), std::cerr);
            int status = 0;
            for (const auto& error : errors) {
                write_diagnostic(error, loader.source(error.span().file_id), std::cerr);
                status = std::max(status, hua::diagnostic_exit_code(error.code()));
            }
            if (status) return status;
        }
        output << "OK\n";
        return 0;
    } catch (const hua::Diagnostic& error) {
        write_diagnostic(error, loader.source(error.span().file_id), std::cerr);
        return hua::diagnostic_exit_code(error.code());
    }
}

// Both launchers use the same compiler and atomic HUAB writer. A null
// destination requests a derived filename, distinct from an explicit empty path.
int build_archive(const std::string& file, const std::string* destination, std::ostream& output) {
    const auto path = std::filesystem::path(std::u8string(file.begin(), file.end()));
    if (path.extension() == ".huab") return usage_error();
    auto out = path;
    if (destination) {
        out = std::filesystem::path(std::u8string(destination->begin(), destination->end()));
        if (out.extension() != ".huab") return usage_error();
    } else {
        out.replace_extension(".huab");
    }
    hua::ModuleLoader loader;
    try {
        const auto& tree = loader.load(path);
        auto model = hua::SemanticAnalyzer{}.analyze(tree, loader.externals());
        auto bytecode = hua::BytecodeCompiler{}.compile(tree, model);
        if (out.extension() != ".huab") return usage_error();
        hua::write_huab(out, bytecode, model, loader.sources());
        const auto utf8 = out.u8string();
        output << "Built " << std::string(utf8.begin(), utf8.end()) << '\n';
        return 0;
    } catch (const hua::Diagnostic& error) {
        write_diagnostic(error, loader.source(error.span().file_id), std::cerr);
        return hua::diagnostic_exit_code(error.code());
    }
}

int build_release(const std::string& program, const std::string& file,
                  const std::string* destination, std::ostream& output);

int run_formatter(const std::string& program, const std::string& mode,
                  const std::string& file, std::ostream& output);

int cli(const std::vector<std::string>& args, std::ostream& output = std::cout) {
#ifdef _WIN32
    if (args.size() >= 4 && args[1] == "--release-sdk-digests-v2") return hua::release_inputs::grouped_command(args,true);
    if (args.size() >= 4 && args[1] == "--release-sdk-inputs-v2") return hua::release_inputs::grouped_command(args);
    if (args.size() >= 4 && args[1] == "--release-sdk-inputs") return hua::release_inputs::command(args);
#endif
    if(args.size()>=3&&args[1]=="test")return run_tests(args);
    if (args.size() >= 2 && args[1] == "bench") return run_benchmarks(args, output);
#ifndef HUA_CLI_PREVIEW_ARCHIVE
    if (args.size() >= 2 && args[1] == "build") {
        if (args.size() >= 3 && args[2] == "--release") {
            if (args.size() != 4 && !(args.size() == 6 && args[4] == "-o")) return usage_error();
            return build_release(args[0], args[3], args.size() == 6 ? &args[5] : nullptr, output);
        }
        if (args.size() != 3 && !(args.size() == 5 && args[3] == "-o")) return usage_error();
        (void)std::filesystem::current_path();
        return build_archive(args[2], args.size() == 5 ? &args[4] : nullptr, output);
    }
    if (args.size() >= 2 && args[1] == "check") {
        if (args.size() != 3) return usage_error();
        // The old runtime setup required a valid working directory even for
        // absolute paths. The preview already checks it when loading its HUAB.
        (void)std::filesystem::current_path();
        return check_file(args[2], output);
    }
    if (args.size() >= 2 && args[1] == "fmt") {
        if (args.size() != 3 && args.size() != 4) return usage_error();
        const auto mode = args.size() == 3 ? "--stdout" : args[2];
        if (args.size() == 4 && mode != "--check" && mode != "--write") return usage_error();
        return run_formatter(args[0], mode, args.back(), output);
    }
#endif
    if (args.size() == 2 && args[1] == "lsp") return hua::run_lsp();
    if (args.size() == 2 && args[1] == "debug") return hua::run_dap();
    if (args.size() >= 3 && args[1] == "pkg" && args[2] == "bind") {
        std::vector<std::string> bind_args(args.begin() + 3, args.end());
        return hua::pkg_bind_command(bind_args, std::filesystem::path(std::u8string(args[0].begin(), args[0].end())), output, std::cerr);
    }
    if (args.size() >= 3 && args.size() <= 4 && args[1] == "pkg") {
        const auto dir = args.size() == 4
            ? std::filesystem::path(std::u8string(args[3].begin(), args[3].end()))
            : std::filesystem::current_path();
        if (args[2] == "lock") return hua::pkg_lock_command(dir, output, std::cerr);
        if (args[2] == "check") return hua::pkg_check_command(dir, output, std::cerr);
        return usage_error();
    }
    if (args.size() == 2 && (args[1] == "version" || args[1] == "--version")) {
        output << "Hua 0.1.0-dev\nspec 0.1\nabi 1\nbytecode 6\n"; return 0;
    }
    if (args.size() == 2 && (args[1] == "--help" || args[1] == "help")) { usage(output); return 0; }
    if(args.size()==5&&args[1]=="native"&&args[3]=="-o"){
        hua::ModuleLoader native_loader;
        try{
            const auto& tree=native_loader.load(std::filesystem::path(std::u8string(args[2].begin(),args[2].end())));auto model=hua::SemanticAnalyzer{}.analyze(tree,native_loader.externals());
            const auto code=hua::emit_native(tree,model);
            std::ofstream out(std::filesystem::path(std::u8string(args[4].begin(),args[4].end())),std::ios::binary);out<<code;
            if(!out){std::cerr<<"error[E0001]: cannot write "<<args[4]<<char(10);return 1;}
            output<<"Generated "<<args[4]<<char(10);return 0;
        }catch(const hua::NativeUnsupported& u){std::cerr<<"native: unsupported "<<u.what<<" at "<<u.span.file_id<<':'<<u.span.line<<':'<<u.span.column<<char(10);return 2;}
        catch(const hua::Diagnostic& d){std::cerr<<"error["<<d.code()<<"]: "<<d.what()<<char(10);return 1;}
    }
    if(args.size()==3&&args[1]=="typed-ast"){
        hua::ModuleLoader typed_loader;
        try{const auto& tree=typed_loader.load(std::filesystem::path(std::u8string(args[2].begin(),args[2].end())));auto model=hua::SemanticAnalyzer{}.analyze(tree,typed_loader.externals());output<<hua::dump_typed_ast(tree,model);return 0;}
        catch(const hua::Diagnostic& d){std::cerr<<"error["<<d.code()<<"]: "<<d.what()<<char(10);return 1;}
    }
    if (args.size() >= 3 && args[1] == "run" && args[2] == "--release") {
        if (args.size() < 4 || (args.size() > 4 && args[4] != "--")) return usage_error();
#ifdef _WIN32
        const hua::native_run::TemporaryProgram program;
        std::ostringstream receipt;
        const auto destination = hua::native_run::utf8(program.image());
        const auto status = build_release(args[0], args[3], &destination, receipt);
        if (status != 0) return status;
        return hua::native_run::execute(program.image(), args);
#elif defined(__linux__)
        return hua::native_linux::run(args);
#else
        std::cerr << "error[E0004]: native runs require the Windows x64 Hua SDK\n";
        return 2;
#endif
    }
    bool execute=args.size()>=3&&(args[1]=="run"||args[1]=="interpret");
    hua::ExecutionOptions execution;
    bool valid_size=execute?hua::execution_options(args,execution):args.size()==3;
    if (!valid_size || (args[1] != "ast" && args[1] != "run" &&
                        args[1] != "interpret" && args[1] != "bytecode")) return usage_error();
    auto metrics=execution.report?std::make_shared<hua::ExecutionMetrics>():nullptr;
    hua::ExecutionReport budget_report{execution,metrics,std::cerr};
    std::unique_ptr<hua::Source> source;
    hua::ModuleLoader loader;
    std::unique_ptr<hua::BytecodeImage> image;
    try {
        hua::RuntimeContext context;context.input=&std::cin;context.working_directory=std::filesystem::current_path();context.execution_limits=execution.limits;context.execution_metrics=metrics;if(execute)context.arguments.assign(args.begin()+execution.arguments,args.end());
        auto path = std::filesystem::path(std::u8string(args[2].begin(), args[2].end()));
        if(path.extension()==".huab") {
            if(args[1]=="ast" || args[1]=="interpret") { return usage_error(); }
            image=std::make_unique<hua::BytecodeImage>(hua::read_huab(path));
            if(args[1]=="bytecode")output<<hua::disassemble(image->bytecode);
            else {
                std::unique_ptr<hua::CpuProfiler> profiler = execution.profile_cpu ? std::make_unique<hua::CpuProfiler>() : nullptr;
                hua::VirtualMachine vm(image->model, output, &context, profiler.get());
                const int rc = hua::report_entry(vm.run(image->bytecode), std::cerr);
                if (profiler) profiler->render_json(std::cerr);
                return rc;
            }
            return 0;
        }
        if (args[1] != "ast") {
            const auto& tree = loader.load(path);
            auto model = hua::SemanticAnalyzer{}.analyze(tree,loader.externals());
            if (args[1] == "interpret") return hua::report_entry(hua::Interpreter(model, output,&context).run(tree),std::cerr);
            else {
                auto bytecode = hua::BytecodeCompiler{}.compile(tree, model);
                if (args[1] == "bytecode") output << hua::disassemble(bytecode);
                else {
                    std::unique_ptr<hua::CpuProfiler> profiler = execution.profile_cpu ? std::make_unique<hua::CpuProfiler>() : nullptr;
                    hua::VirtualMachine vm(model, output, &context, profiler.get());
                    const int rc = hua::report_entry(vm.run(bytecode), std::cerr);
                    if (profiler) profiler->render_json(std::cerr);
                    return rc;
                }
            }
            return 0;
        }
        std::ifstream input(path, std::ios::binary | std::ios::ate);
        if (!input) { std::cerr << "error[E0001]: cannot read source file: " << args[2] << '\n'; return 1; }
        const auto size = input.tellg();
        if (size < 0 || size > 16 * 1024 * 1024) {
            std::cerr << "error[E0001]: source file is unreadable or exceeds 16 MiB\n"; return 1;
        }
        std::string text(static_cast<std::size_t>(size), '\0');
        input.seekg(0);
        if (!text.empty() && !input.read(text.data(), static_cast<std::streamsize>(text.size()))) {
            std::cerr << "error[E0001]: failed to read complete source file\n"; return 1;
        }
        source = std::make_unique<hua::Source>(args[2], std::move(text));
        hua::Lexer lexer(*source);
        hua::Parser parser(lexer.scan());
        auto ast = parser.parse();
        output << hua::print_ast(*ast);
        return 0;
    } catch (const hua::Diagnostic& error) {
        const auto* origin = loader.source(error.span().file_id);
        if (!origin && image) origin=image->source(error.span().file_id);
        if (!origin && source && source->filename()==error.span().file_id) origin = source.get();
        write_diagnostic(error, origin, std::cerr);
        return hua::diagnostic_exit_code(error.code());
    }
}

int build_release(const std::string& program, const std::string& file,
                  const std::string* destination, std::ostream& output) {
#ifdef _WIN32
    const std::filesystem::path binary_dir = [] {
        std::wstring binary(32768, L'\0');
        const auto size = GetModuleFileNameW(nullptr, binary.data(), static_cast<DWORD>(binary.size()));
        if (size == 0 || size >= binary.size()) throw std::runtime_error("cannot locate Hua executable");
        binary.resize(size);
        return std::filesystem::path(binary).parent_path();
    }();
    const auto sdk = binary_dir.parent_path();
    const auto driver = sdk / "lib" / "compiler" / "release.huab";
    const auto driver_path = driver.u8string();
    const std::string driver_utf8(driver_path.begin(), driver_path.end());
    if (!std::filesystem::is_regular_file(driver)) {
        std::cerr << "error[E0001]: release driver missing from Hua SDK: " << driver_utf8 << '\n';
        return 1;
    }
    const auto sdk_path = sdk.u8string();
    std::vector<std::string> command{program, "run",
        driver_utf8, "--execution-profile", "compiler", "--",
        std::string(sdk_path.begin(), sdk_path.end())};
    command.push_back(file);
    if (destination) command.push_back(*destination);
    return cli(command, output);
#elif defined(__linux__)
    return hua::native_linux::build(file, destination, output);
#else
    std::cerr << "error[E0004]: release builds require the Windows x64 Hua SDK\n";
    return 2;
#endif
}

// Preserve the native path rules (including Windows roots), SDK lookup and
// binary stdout for formatted data. The selected mode is already validated.
int run_formatter(const std::string& program, const std::string& mode,
                  const std::string& file, std::ostream& output) {
    if (std::filesystem::path(std::u8string(file.begin(),file.end())).extension() != ".hua") return usage_error();
    const auto sdk = formatter_root();
    if (!sdk.is_absolute()) {
        std::cerr << "error[E0001]: cannot locate the Hua formatter SDK\n";
        return 1;
    }
    auto source = sdk / "lib/compiler/format.huab";
    if (!std::filesystem::is_regular_file(source)) source = sdk / "src/compiler/format_main.hua";
    if (!std::filesystem::is_regular_file(source)) {
        std::cerr << "error[E0001]: Hua formatter is missing from the SDK\n";
        return 1;
    }
#ifdef _WIN32
    if (mode == "--stdout" && _setmode(_fileno(stdout), _O_BINARY) == -1) {
        std::cerr << "error[E0001]: cannot set binary output for hua fmt\n";
        return 1;
    }
#endif
    const auto utf8 = source.u8string();
    return cli({program, "run", std::string(utf8.begin(), utf8.end()),
        "--execution-profile", "compiler", "--", mode, file}, output);
}

// Only the outer process entry goes through the preview. Internal calls to cli
// (formatter, release driver) and the delegated command run exactly once.
int dispatch(const std::vector<std::string>& args) {
#ifdef HUA_CLI_PREVIEW_ARCHIVE
    if (args.empty()) return usage_error();
    std::vector<std::string> frontend{args[0], "run", HUA_CLI_PREVIEW_ARCHIVE, "--"};
    frontend.insert(frontend.end(), args.begin() + 1, args.end());
    try {
        return cli(frontend);
    } catch (const hua::ProgramExit& exit) {
        // Reserved by selfhost/cli_preview.hua only, never by the user's program.
        switch (exit.code) {
        case 117: return build_archive(args.at(2), nullptr, std::cout);
        case 118: return build_archive(args.at(2), &args.at(4), std::cout);
        case 119: return build_release(args.front(), args.at(3), nullptr, std::cout);
        case 120: return build_release(args.front(), args.at(3), &args.at(5), std::cout);
        case 121: return check_file(args.back(), std::cout);
        case 122: return run_formatter(args.front(), "--stdout", args.back(), std::cout);
        case 123: return run_formatter(args.front(), "--check", args.back(), std::cout);
        case 124: return run_formatter(args.front(), "--write", args.back(), std::cout);
        case 125: break;
        default: throw;
        }
    }
#endif
    return cli(args);
}
}
#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    return hua::command_boundary([&] {
    SetConsoleCP(CP_UTF8);SetConsoleOutputCP(CP_UTF8);
    std::vector<std::string> args;
    for (int i = 0; i < argc; ++i) {
        const int size = WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, nullptr, 0, nullptr, nullptr);
        if (size <= 0) return 2;
        std::string value(static_cast<std::size_t>(size), '\0');
        WideCharToMultiByte(CP_UTF8, 0, argv[i], -1, value.data(), size, nullptr, nullptr);
        value.pop_back(); args.push_back(std::move(value));
    }
    return dispatch(args);
    },std::cerr);
}
#else
int main(int argc, char** argv) { return hua::command_boundary([&]{return dispatch(std::vector<std::string>(argv, argv + argc));},std::cerr); }
#endif
