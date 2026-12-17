// Build-time only. No installed SDK, Python or previous Hua compiler required.
#include "hua/archive.hpp"
#include "hua/module.hpp"
#include "hua/sema.hpp"
#include <fstream>
#include <iostream>
#include <iterator>

int main() {
    try {
        hua::ModuleLoader loader;
        const auto& tree = loader.load("cli_main.hua");
        auto model = hua::SemanticAnalyzer{}.analyze(tree, loader.externals());
        auto program = hua::BytecodeCompiler{}.compile(tree, model);
        hua::write_huab("cli.huab", program, model, loader.sources());
        hua::read_huab("cli.huab");
        std::ifstream input("cli.huab", std::ios::binary);
        std::ofstream output("cli_image.inc", std::ios::trunc);
        if (!input || !output) return 1;
        unsigned column = 0;
        for (int b; (b = input.get()) != EOF; ) {
            output << b << ',';
            if (++column % 24 == 0) output << '\n';
        }
        output.close();
        return input.bad() || !output || column == 0;
    } catch (const std::exception& error) {
        std::cerr << "Cannot build Hua CLI: " << error.what() << '\n';
        return 1;
    }
}
