#include "hua/json_gen.hpp"
#include "hua/ast.hpp"
#include "hua/module.hpp"
#include "hua/sema.hpp"
#include <algorithm>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace hua {
namespace {

struct FieldSpec {
    std::string name;
    std::string type;
};

struct StructSpec {
    std::string name;
    std::vector<FieldSpec> fields;
};

bool is_user_local_struct(const std::string& name) {
    return !name.empty() && name.find('$') == std::string::npos && name.find('.') == std::string::npos;
}

bool is_optional(std::string_view t, std::string_view& inner) {
    if (t.size() > 1 && t.back() == '?') {
        inner = t.substr(0, t.size() - 1);
        return true;
    }
    return false;
}

bool is_slice(std::string_view t, std::string_view& elem) {
    if (t.size() > 2 && t.substr(0, 2) == "[]") {
        elem = t.substr(2);
        return true;
    }
    return false;
}

bool is_string_map(std::string_view t, std::string_view& val_type) {
    if (t.starts_with("map<string,") && t.back() == '>') {
        val_type = t.substr(11, t.size() - 12);
        return true;
    }
    if (t.starts_with("map[string]")) {
        val_type = t.substr(11);
        return true;
    }
    return false;
}

std::string hua_type_ref(std::string_view t, const std::map<std::string, StructSpec>& known) {
    std::string_view inner;
    if (is_optional(t, inner)) return hua_type_ref(inner, known) + "?";
    if (is_slice(t, inner)) return "[]" + hua_type_ref(inner, known);
    if (is_string_map(t, inner)) return "map[string]" + hua_type_ref(inner, known);
    if (known.count(std::string(t))) return "m." + std::string(t);
    return std::string(t);
}

bool supported_type(std::string_view t, const std::map<std::string, StructSpec>& known) {
    if (t == "int" || t == "float" || t == "bool" || t == "string") return true;
    std::string_view inner;
    if (is_optional(t, inner)) return supported_type(inner, known);
    if (is_slice(t, inner)) return supported_type(inner, known);
    if (is_string_map(t, inner)) return supported_type(inner, known);
    return known.count(std::string(t)) > 0;
}

void emit_to_json_expr(std::ostringstream& os, std::string_view expr, std::string_view type,
                       const std::map<std::string, StructSpec>& known, const std::string& target,
                       const std::string& indent, int depth) {
    std::string_view inner;
    if (type == "int" || type == "float" || type == "bool" || type == "string") {
        os << indent << "let " << target << " = unwrap(json.from(" << expr << "))\n";
        return;
    }
    if (known.count(std::string(type))) {
        os << indent << "let " << target << " = " << type << "_to_json(" << expr << ")\n";
        return;
    }
    if (is_optional(type, inner)) {
        os << indent << "var " << target << " = json.null()\n";
        os << indent << "if " << expr << " != nil {\n";
        std::string tmp = target + "_v" + std::to_string(depth);
        emit_to_json_expr(os, "unwrap(" + std::string(expr) + ")", inner, known, tmp, indent + "    ", depth + 1);
        os << indent << "    " << target << " = " << tmp << "\n";
        os << indent << "}\n";
        return;
    }
    if (is_slice(type, inner)) {
        std::string arr = target + "_arr" + std::to_string(depth);
        std::string idx = "i_" + std::to_string(depth);
        std::string item = target + "_it" + std::to_string(depth);
        os << indent << "let " << arr << "_empty []Json = []\n";
        os << indent << "var " << arr << " = list.from_slice(" << arr << "_empty)\n";
        os << indent << "var " << idx << " = 0\n";
        os << indent << "while " << idx << " < len(" << expr << ") {\n";
        emit_to_json_expr(os, std::string(expr) + "[" + idx + "]", inner, known, item, indent + "    ", depth + 1);
        os << indent << "    unwrap(list.append(" << arr << ", " << item << "))\n";
        os << indent << "    " << idx << " = " << idx << " + 1\n";
        os << indent << "}\n";
        os << indent << "let " << target << " = json.array(list.snapshot(" << arr << "))\n";
        return;
    }
    if (is_string_map(type, inner)) {
        std::string mp = target + "_mp" + std::to_string(depth);
        std::string k = "k_" + std::to_string(depth);
        std::string item = target + "_mv" + std::to_string(depth);
        os << indent << "var " << mp << " = map[string]Json{}\n";
        os << indent << "for " << k << " in " << expr << " {\n";
        emit_to_json_expr(os, "unwrap(" + std::string(expr) + "[" + k + "])", inner, known, item, indent + "    ", depth + 1);
        os << indent << "    " << mp << "[" << k << "] = " << item << "\n";
        os << indent << "}\n";
        os << indent << "let " << target << " = json.object(" << mp << ")\n";
        return;
    }
}

void emit_write_json_stmt(std::ostringstream& os, std::string_view expr, std::string_view type,
                          const std::map<std::string, StructSpec>& known,
                          const std::string& indent, int depth) {
    std::string_view inner;
    if (type == "int") {
        os << indent << "buffer.write_int(buf, " << expr << ")\n";
        return;
    }
    if (type == "float") {
        os << indent << "buffer.write_str(buf, str(" << expr << "))\n";
        return;
    }
    if (type == "bool") {
        os << indent << "if " << expr << " { buffer.write_str(buf, \"true\") } else { buffer.write_str(buf, \"false\") }\n";
        return;
    }
    if (type == "string") {
        os << indent << "buffer.write_str(buf, unwrap(json.encode(" << expr << ")))\n";
        return;
    }
    if (known.count(std::string(type))) {
        os << indent << type << "_write_json(" << expr << ", buf)\n";
        return;
    }
    if (is_optional(type, inner)) {
        os << indent << "if " << expr << " == nil {\n";
        os << indent << "    buffer.write_str(buf, \"null\")\n";
        os << indent << "} else {\n";
        emit_write_json_stmt(os, "unwrap(" + std::string(expr) + ")", inner, known, indent + "    ", depth + 1);
        os << indent << "}\n";
        return;
    }
    if (is_slice(type, inner)) {
        std::string idx = "wi_" + std::to_string(depth);
        os << indent << "buffer.write_str(buf, \"[\")\n";
        os << indent << "var " << idx << " = 0\n";
        os << indent << "while " << idx << " < len(" << expr << ") {\n";
        os << indent << "    if " << idx << " > 0 { buffer.write_str(buf, \",\") }\n";
        emit_write_json_stmt(os, std::string(expr) + "[" + idx + "]", inner, known, indent + "    ", depth + 1);
        os << indent << "    " << idx << " = " << idx << " + 1\n";
        os << indent << "}\n";
        os << indent << "buffer.write_str(buf, \"]\")\n";
        return;
    }
    if (is_string_map(type, inner)) {
        std::string k = "wk_" + std::to_string(depth);
        std::string first = "wf_" + std::to_string(depth);
        os << indent << "buffer.write_str(buf, \"{\")\n";
        os << indent << "var " << first << " = true\n";
        os << indent << "for " << k << " in " << expr << " {\n";
        os << indent << "    if !" << first << " { buffer.write_str(buf, \",\") }\n";
        os << indent << "    " << first << " = false\n";
        os << indent << "    buffer.write_str(buf, unwrap(json.encode(" << k << ")))\n";
        os << indent << "    buffer.write_str(buf, \":\")\n";
        emit_write_json_stmt(os, "unwrap(" + std::string(expr) + "[" + k + "])", inner, known, indent + "    ", depth + 1);
        os << indent << "}\n";
        os << indent << "buffer.write_str(buf, \"}\")\n";
        return;
    }
}

void emit_from_json_stmt(std::ostringstream& os, std::string_view jexpr, std::string_view path_expr,
                         std::string_view type, const std::map<std::string, StructSpec>& known,
                         const std::string& target, const std::string& indent, int depth) {
    std::string_view inner;
    if (type == "int") {
        std::string r = target + "_r";
        os << indent << "let " << r << " = json.as_int(" << jexpr << ")\n";
        os << indent << "if is_err(" << r << ") { return err(gen_err(\"type_mismatch\", \"expected int at \" + " << path_expr << ")) }\n";
        os << indent << "let " << target << " = unwrap(" << r << ")\n";
        return;
    }
    if (type == "float") {
        std::string r = target + "_r";
        os << indent << "let " << r << " = json.as_float(" << jexpr << ")\n";
        os << indent << "if is_err(" << r << ") { return err(gen_err(\"type_mismatch\", \"expected float at \" + " << path_expr << ")) }\n";
        os << indent << "let " << target << " = unwrap(" << r << ")\n";
        return;
    }
    if (type == "bool") {
        std::string r = target + "_r";
        os << indent << "let " << r << " = json.as_bool(" << jexpr << ")\n";
        os << indent << "if is_err(" << r << ") { return err(gen_err(\"type_mismatch\", \"expected bool at \" + " << path_expr << ")) }\n";
        os << indent << "let " << target << " = unwrap(" << r << ")\n";
        return;
    }
    if (type == "string") {
        std::string r = target + "_r";
        os << indent << "let " << r << " = json.as_string(" << jexpr << ")\n";
        os << indent << "if is_err(" << r << ") { return err(gen_err(\"type_mismatch\", \"expected string at \" + " << path_expr << ")) }\n";
        os << indent << "let " << target << " = unwrap(" << r << ")\n";
        return;
    }
    if (known.count(std::string(type))) {
        os << indent << "let " << target << " = " << type << "_from_json_at(" << jexpr << ", " << path_expr << ")?\n";
        return;
    }
    if (is_optional(type, inner)) {
        os << indent << "var " << target << " " << hua_type_ref(type, known) << " = nil\n";
        os << indent << "if !json.is_null(" << jexpr << ") {\n";
        std::string sub = target + "_some" + std::to_string(depth);
        emit_from_json_stmt(os, jexpr, path_expr, inner, known, sub, indent + "    ", depth + 1);
        os << indent << "    " << target << " = " << sub << "\n";
        os << indent << "}\n";
        return;
    }
    if (is_slice(type, inner)) {
        std::string arr = target + "_lst" + std::to_string(depth);
        std::string idx = "di_" + std::to_string(depth);
        std::string n = target + "_n" + std::to_string(depth);
        std::string item = target + "_el" + std::to_string(depth);
        os << indent << "if json.kind(" << jexpr << ") != \"array\" { return err(gen_err(\"type_mismatch\", \"expected array at \" + " << path_expr << ")) }\n";
        os << indent << "let " << arr << "_empty []" << hua_type_ref(inner, known) << " = []\n";
        os << indent << "var " << arr << " = list.from_slice(" << arr << "_empty)\n";
        os << indent << "let " << n << " = unwrap(json.len(" << jexpr << "))\n";
        os << indent << "var " << idx << " = 0\n";
        os << indent << "while " << idx << " < " << n << " {\n";
        emit_from_json_stmt(os, "unwrap(json.at(" + std::string(jexpr) + ", " + idx + "))",
                            std::string(path_expr) + " + \"/\" + str(" + idx + ")",
                            inner, known, item, indent + "    ", depth + 1);
        os << indent << "    unwrap(list.append(" << arr << ", " << item << "))\n";
        os << indent << "    " << idx << " = " << idx << " + 1\n";
        os << indent << "}\n";
        os << indent << "let " << target << " = list.snapshot(" << arr << ")\n";
        return;
    }
    if (is_string_map(type, inner)) {
        std::string ks = target + "_ks" + std::to_string(depth);
        std::string idx = "mi_" + std::to_string(depth);
        std::string key = "mk_" + std::to_string(depth);
        std::string item = target + "_mv" + std::to_string(depth);
        os << indent << "if json.kind(" << jexpr << ") != \"object\" { return err(gen_err(\"type_mismatch\", \"expected object at \" + " << path_expr << ")) }\n";
        os << indent << "var " << target << " = map[string]" << hua_type_ref(inner, known) << "{}\n";
        os << indent << "let " << ks << " = unwrap(json.keys(" << jexpr << "))\n";
        os << indent << "var " << idx << " = 0\n";
        os << indent << "while " << idx << " < len(" << ks << ") {\n";
        os << indent << "    let " << key << " = " << ks << "[" << idx << "]\n";
        emit_from_json_stmt(os, "unwrap(json.get(" + std::string(jexpr) + ", " + key + "))",
                            std::string(path_expr) + " + \"/\" + " + key,
                            inner, known, item, indent + "    ", depth + 1);
        os << indent << "    " << target << "[" << key << "] = " << item << "\n";
        os << indent << "    " << idx << " = " << idx << " + 1\n";
        os << indent << "}\n";
        return;
    }
}

} // namespace

int run_gen_json(const std::filesystem::path& input_file,
                 const std::filesystem::path& output_file,
                 std::ostream& out,
                 std::ostream& err) {
    ModuleLoader loader;
    try {
        const auto& tree = loader.load(input_file);
        const auto model = SemanticAnalyzer{}.analyze(tree, loader.externals());

        std::map<std::string, StructSpec> specs;
        for (const auto& [name, node] : model.structures) {
            if (!node || !is_user_local_struct(name)) continue;
            if (node->kind != NodeKind::Struct) continue;
            // Skip generic templates
            if (node->text.find('<') != std::string::npos) continue;
            StructSpec spec;
            spec.name = name;
            for (const auto& child : node->children) {
                if (child->kind != NodeKind::Field || child->children.empty()) continue;
                std::string ftype;
                auto it = model.types.find(child.get());
                if (it != model.types.end() && !it->second.empty()) ftype = it->second;
                else ftype = type_name(*child->children[0]);
                spec.fields.push_back(FieldSpec{child->text, ftype});
            }
            specs.emplace(name, std::move(spec));
        }

        if (specs.empty()) {
            err << "error[E0001]: no non-generic user structs found in " << input_file.string() << '\n';
            return 1;
        }
        for (const auto& [name, spec] : specs) {
            for (const auto& f : spec.fields) {
                if (!supported_type(f.type, specs)) {
                    err << "error[E0001]: unsupported field type `" << f.type << "` on " << name << "." << f.name << '\n';
                    return 1;
                }
            }
        }

        const std::string module_stem = input_file.stem().string();
        std::ostringstream os;
        os << "# Generated by `hua gen json` from " << input_file.filename().string() << ". Do not edit.\n";
        os << "import std.buffer as buffer\n";
        os << "import std.error as error\n";
        os << "import std.json as json\n";
        os << "import std.list as list\n";
        os << "import " << module_stem << " as m\n\n";
        os << "fn gen_err(code string, msg string) error.Value {\n";
        os << "    return unwrap(error.make(\"json\", code, msg))\n";
        os << "}\n\n";

        for (const auto& [name, spec] : specs) {
            // 1. Type_to_json
            os << "pub fn " << name << "_to_json(v m." << name << ") Json {\n";
            os << "    var obj = map[string]Json{}\n";
            for (const auto& f : spec.fields) {
                emit_to_json_expr(os, "v." + f.name, f.type, specs, "f_" + f.name, "    ", 0);
                os << "    obj[\"" << f.name << "\"] = f_" << f.name << "\n";
            }
            os << "    return json.object(obj)\n";
            os << "}\n\n";

            // 2. Type_write_json (direct-to-Buffer, zero intermediate Json tree)
            os << "pub fn " << name << "_write_json(v m." << name << ", buf mut Buffer) {\n";
            os << "    buffer.write_str(buf, \"{\")\n";
            for (std::size_t i = 0; i < spec.fields.size(); ++i) {
                const auto& f = spec.fields[i];
                if (i > 0) os << "    buffer.write_str(buf, \",\")\n";
                os << "    buffer.write_str(buf, \"\\\"" << f.name << "\\\":\")\n";
                emit_write_json_stmt(os, "v." + f.name, f.type, specs, "    ", 0);
            }
            os << "    buffer.write_str(buf, \"}\")\n";
            os << "}\n\n";

            // 3. Type_from_json_at + Type_from_json
            os << "fn " << name << "_from_json_at(j Json, path string) Result<m." << name << ", error.Value> {\n";
            os << "    if json.kind(j) != \"object\" { return err(gen_err(\"type_mismatch\", \"expected object at \" + path)) }\n";
            for (const auto& f : spec.fields) {
                std::string_view opt_inner;
                const bool is_opt = is_optional(f.type, opt_inner);
                std::string fpath = "path + \"/" + f.name + "\"";
                if (is_opt) {
                    os << "    var f_" << f.name << " " << hua_type_ref(f.type, specs) << " = nil\n";
                    os << "    let raw_" << f.name << " = json.get(j, \"" << f.name << "\")\n";
                    os << "    if is_ok(raw_" << f.name << ") && !json.is_null(unwrap(raw_" << f.name << ")) {\n";
                    emit_from_json_stmt(os, "unwrap(raw_" + f.name + ")", fpath, opt_inner, specs, "v_" + f.name, "        ", 0);
                    os << "        f_" << f.name << " = v_" << f.name << "\n";
                    os << "    }\n";
                } else {
                    os << "    let raw_" << f.name << " = json.get(j, \"" << f.name << "\")\n";
                    os << "    if is_err(raw_" << f.name << ") { return err(gen_err(\"missing_field\", \"missing required field at \" + " << fpath << ")) }\n";
                    emit_from_json_stmt(os, "unwrap(raw_" + f.name + ")", fpath, f.type, specs, "f_" + f.name, "    ", 0);
                }
            }
            os << "    return ok(m." << name << "{";
            for (std::size_t i = 0; i < spec.fields.size(); ++i) {
                if (i > 0) os << ", ";
                os << spec.fields[i].name << ": f_" << spec.fields[i].name;
            }
            os << "})\n";
            os << "}\n\n";

            os << "pub fn " << name << "_from_json(j Json) Result<m." << name << ", error.Value> {\n";
            os << "    return " << name << "_from_json_at(j, \"\")\n";
            os << "}\n\n";
        }

        std::ofstream file(output_file, std::ios::binary | std::ios::trunc);
        if (!file) {
            err << "error[E0001]: cannot write generated file: " << output_file.string() << '\n';
            return 1;
        }
        file << os.str();
        file.close();
        if (!file) {
            err << "error[E0001]: failed writing generated file: " << output_file.string() << '\n';
            return 1;
        }
        out << "Generated " << output_file.string() << " (" << specs.size() << " structs)\n";
        return 0;
    } catch (const Diagnostic& d) {
        err << "error[" << d.code() << "]: " << d.what() << '\n';
        return 1;
    }
}

} // namespace hua
