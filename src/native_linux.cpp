#include "native_linux.hpp"
#include "hua/native_backend.hpp"
#include "hua/module.hpp"
#include "hua/source.hpp"
#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <spawn.h>
#include <sstream>
#include <system_error>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;
namespace hua::native_linux {
namespace {
namespace fs = std::filesystem;

class TemporaryDirectory {
public:
    explicit TemporaryDirectory(const fs::path& parent) {
        auto pattern = (parent / "hua-native-XXXXXX").string();
        if (!mkdtemp(pattern.data())) throw std::system_error(errno, std::generic_category(), "reserve native build directory");
        path = pattern;
    }
    ~TemporaryDirectory() {
        std::error_code ignored;
        fs::remove(path / "program.cpp", ignored);
        fs::remove(path / "program", ignored);
        fs::remove(path, ignored);
    }
    TemporaryDirectory(const TemporaryDirectory&) = delete;
    TemporaryDirectory& operator=(const TemporaryDirectory&) = delete;
    fs::path path;
};

int launch(std::vector<std::string> args) {
    std::vector<char*> argv;
    for (auto& arg : args) argv.push_back(arg.data());
    argv.push_back(nullptr);
    pid_t pid{};
    const int error = posix_spawnp(&pid, argv[0], nullptr, nullptr, argv.data(), environ);
    if (error) throw std::system_error(error, std::generic_category(), args.front());
    int status{};
    while (waitpid(pid, &status, 0) == -1)
        if (errno != EINTR) throw std::system_error(errno, std::generic_category(), "wait for native process");
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

int compile(const fs::path& input, const fs::path& destination, std::ostream& output) {
    const auto sdk = fs::canonical("/proc/self/exe").parent_path().parent_path();
    const auto libraries = sdk / "lib";
    const auto wasmtime = libraries / "libwasmtime.a";
    if (!fs::is_regular_file(libraries / "libhua_semantics.a")) {
        std::cerr << "error[E0001]: native release requires an installed Linux Hua SDK\n";
        return 1;
    }
#ifdef HUA_HAVE_WASMTIME
    if (!fs::is_regular_file(wasmtime)) {
        std::cerr << "error[E0001]: native release requires static libwasmtime.a in the Linux Hua SDK\n";
        return 1;
    }
#endif
    const auto target = fs::absolute(destination).lexically_normal();
    std::error_code equivalence_error;
    if (fs::equivalent(input, target, equivalence_error) || fs::absolute(input).lexically_normal() == target) {
        std::cerr << "error[E0004]: native output must be different from the input source\n";
        return 2;
    }
    ModuleLoader loader;
    try {
        const auto& ast = loader.load(input);
        const auto model = SemanticAnalyzer{}.analyze(ast, loader.externals());
        const auto generated = emit_native(ast, model);
        TemporaryDirectory stage(target.parent_path());
        const auto cpp = stage.path / "program.cpp";
        const auto program = stage.path / "program";
        {
            std::ofstream file(cpp, std::ios::binary);
            file << generated;
            file.close();
            if (!file) throw std::runtime_error("could not write generated native source");
        }
        const auto* configured = std::getenv("HUA_CXX");
        std::vector<std::string> command{configured && *configured ? configured : "clang++",
            "-std=c++20", "-O2", "-DNDEBUG", "-I", (sdk / "include").string(), cpp.string(),
            (libraries / "libhua_semantics.a").string(), (libraries / "libhua_frontend.a").string()};
#ifdef HUA_HAVE_WASMTIME
        command.push_back(wasmtime.string());
#endif
        command.insert(command.end(), {"-pthread", "-ldl", "-lm", "-o", program.string()});
#ifdef HUA_HAVE_CURL
        command.push_back("-lcurl");
#endif
        const auto status = launch(std::move(command));
        if (status) return status;
        fs::rename(program, target);
        output << "Built " << destination.string() << '\n';
        return 0;
    } catch (const Diagnostic& error) {
        if (const auto* source = loader.source(error.span().file_id))
            std::cerr << error.render(*source);
        else
            std::cerr << "error[" << error.code() << "]: " << error.what() << '\n';
        return 1;
    } catch (const NativeUnsupported& error) {
        std::cerr << "native: unsupported " << error.what << " at " << error.span.file_id << ':'
                  << error.span.line << ':' << error.span.column << '\n';
        return 2;
    }
}
}

int build(const std::string& file, const std::string* destination, std::ostream& output) {
    const fs::path input(file);
    auto target = input;
    if (destination) target = *destination;
    else target.replace_extension();
    return compile(input, target, output);
}

int run(const std::vector<std::string>& args) {
    TemporaryDirectory stage(fs::temp_directory_path());
    const auto program = stage.path / "program";
    std::ostringstream receipt;
    const auto status = compile(args[3], program, receipt);
    if (status) return status;
    std::vector<std::string> command{program.string(), "--"};
    if (args.size() > 5) command.insert(command.end(), args.begin() + 5, args.end());
    return launch(std::move(command));
}
}
