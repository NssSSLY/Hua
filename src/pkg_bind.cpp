#include "hua/pkg_bind.hpp"
#include "hua/c_layout.hpp"
#include "hua/json.hpp"
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <unordered_set>

#ifdef _WIN32
#define HUA_POPEN _popen
#define HUA_PCLOSE _pclose
#else
#define HUA_POPEN popen
#define HUA_PCLOSE pclose
#endif

namespace fs = std::filesystem;

namespace hua {
namespace {

std::string to_utf8(const fs::path& p) {
    auto u8 = p.u8string();
    return std::string(u8.begin(), u8.end());
}

fs::path from_utf8(std::string_view s) {
    return fs::path(std::u8string(s.begin(), s.end()));
}

std::string json_escape(std::string_view s) {
    std::string out = "\"";
    constexpr char hex[] = "0123456789abcdef";
    for (unsigned char c : s) {
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else if (c < 32) {
            out += "\\u00";
            out += hex[c >> 4];
            out += hex[c & 15];
        } else {
            out += static_cast<char>(c);
        }
    }
    out += '"';
    return out;
}

bool is_hua_keyword(std::string_view s) {
    static const std::unordered_set<std::string_view> kws = {
        "fn", "pub", "let", "var", "const", "struct", "interface", "enum", "match",
        "if", "else", "while", "for", "in", "by", "break", "continue", "return",
        "import", "as", "mut", "defer", "async", "await", "spawn", "taskgroup",
        "parallel", "simd", "unsafe", "extern", "ref", "ptr", "map", "List",
        "Result", "Bytes", "Buffer", "Json", "NativeHandle", "CStruct", "true", "false", "nil",
        "int", "float", "bool", "string", "void", "self", "type", "len", "str",
        "clone", "has", "delete", "ok", "err", "is_ok", "is_err", "unwrap", "unwrap_err"
    };
    return kws.contains(s);
}

std::string sanitize_ident(std::string_view raw, std::string_view suffix = "_") {
    std::string out;
    for (char c : raw) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')
            out += c;
        else
            out += '_';
    }
    if (out.empty() || (out[0] >= '0' && out[0] <= '9')) out = "v_" + out;
    if (is_hua_keyword(out)) out += std::string(suffix);
    return out;
}

std::string shell_quote(std::string_view arg) {
#ifdef _WIN32
    std::string out = "\"";
    for (char c : arg) {
        if (c == '"') out += "\\\"";
        else out += c;
    }
    out += "\"";
    return out;
#else
    std::string out = "'";
    for (char c : arg) {
        if (c == '\'') out += "'\\''";
        else out += c;
    }
    out += "'";
    return out;
#endif
}

int run_capture(const std::string& cmd, std::string& output) {
#ifdef _WIN32
    std::string wrapped = "\"" + cmd + "\"";
#else
    std::string wrapped = cmd;
#endif
    FILE* pipe = HUA_POPEN(wrapped.c_str(), "r");
    if (!pipe) return -1;
    char buf[8192];
    while (size_t n = std::fread(buf, 1, sizeof(buf), pipe)) {
        output.append(buf, n);
    }
    return HUA_PCLOSE(pipe);
}

const JsonData* extract_json(const Value& v) {
    if (const auto* jv = cget_if<JsonValue>(&v.data)) return jv->data ? jv->data.get() : nullptr;
    if (const auto* rv = cget_if<ResultValue>(&v.data)) {
        if (rv->ok && rv->payload) {
            if (const auto* jv = hua::get_if<JsonValue>(&rv->payload->data)) {
                return jv->data ? jv->data.get() : nullptr;
            }
        }
    }
    return nullptr;
}

const JsonData* j_obj_get(const JsonData* node, const std::string& key) {
    if (!node) return nullptr;
    const auto* obj = std::get_if<JsonData::Object>(&node->data);
    if (!obj) return nullptr;
    auto it = obj->find(key);
    return it == obj->end() ? nullptr : it->second.get();
}

std::string j_str(const JsonData* node, const std::string& key = "") {
    const JsonData* target = key.empty() ? node : j_obj_get(node, key);
    if (!target) return "";
    if (const auto* s = std::get_if<std::string>(&target->data)) return *s;
    return "";
}

bool j_bool(const JsonData* node, const std::string& key, bool def = false) {
    const JsonData* target = j_obj_get(node, key);
    if (!target) return def;
    if (const auto* b = std::get_if<bool>(&target->data)) return *b;
    return def;
}

const JsonData::Array* j_arr(const JsonData* node, const std::string& key = "") {
    const JsonData* target = key.empty() ? node : j_obj_get(node, key);
    if (!target) return nullptr;
    return std::get_if<JsonData::Array>(&target->data);
}

fs::path find_exe_repo_root(const fs::path& exe_path) {
    std::error_code ec;
    fs::path cur = fs::absolute(exe_path, ec).parent_path();
    for (int i = 0; i < 5 && !cur.empty(); ++i) {
        if (fs::is_regular_file(cur / "include" / "hua" / "native.h", ec)) return fs::canonical(cur, ec);
        auto p = cur.parent_path();
        if (p == cur) break;
        cur = p;
    }
    return {};
}

fs::path find_repo_or_sdk_root(const fs::path& exe_path) {
    std::error_code ec;
    if (auto exe_root = find_exe_repo_root(exe_path); !exe_root.empty()) {
        return exe_root;
    }
    if (const char* home = std::getenv("HUA_HOME"); home && *home) {
        fs::path p = from_utf8(home);
        if (fs::is_directory(p, ec)) return fs::canonical(p, ec);
    }
    return fs::current_path(ec);
}

fs::path find_hua_include_dir(const fs::path& root) {
    std::error_code ec;
    std::vector<fs::path> candidates = {root / "include"};
    if (const char* home = std::getenv("HUA_HOME"); home && *home) {
        candidates.push_back(from_utf8(home) / "include");
    }
    candidates.push_back(root / "huaBin" / "include");
    for (const auto& c : candidates) {
        if (fs::is_regular_file(c / "hua" / "native.h", ec)) return fs::canonical(c, ec);
    }
    return root / "include";
}

fs::path find_python_pkg_source(const fs::path& root) {
    std::error_code ec;
    std::vector<fs::path> candidates = {root / "packages" / "python"};
    if (const char* home = std::getenv("HUA_HOME"); home && *home) {
        candidates.push_back(from_utf8(home) / "packages" / "python");
    }
    candidates.push_back(fs::current_path(ec) / "packages" / "python");
    for (const auto& c : candidates) {
        if (fs::is_regular_file(c / "hua.package.json", ec)) return fs::canonical(c, ec);
    }
    return {};
}

fs::path find_clang_cxx(const fs::path& root) {
    std::error_code ec;
#ifdef _WIN32
    const char* bin_name = "clang++.exe";
#else
    const char* bin_name = "clang++";
#endif
    std::vector<fs::path> candidates;
    if (const char* home = std::getenv("HUA_HOME"); home && *home) {
        candidates.push_back(from_utf8(home) / "toolchain" / "bin" / bin_name);
    }
#ifdef _WIN32
    // The portable SDK keeps the target toolchain below its platform name.
    candidates.push_back(root / "toolchain" / "windows-x86_64" / "bin" / bin_name);
#endif
    candidates.push_back(root / "toolchain" / "bin" / bin_name);
    candidates.push_back(root / "huaBin" / "toolchain" / "bin" / bin_name);
    if (fs::is_directory(root / ".tools", ec)) {
        for (const auto& entry : fs::directory_iterator(root / ".tools", ec)) {
            if (entry.is_directory(ec)) {
                auto p = entry.path() / "bin" / bin_name;
                if (fs::is_regular_file(p, ec)) candidates.push_back(p);
            }
        }
    }
    for (const auto& c : candidates) {
        if (fs::is_regular_file(c, ec)) return fs::canonical(c, ec);
    }
    return from_utf8(bin_name);
}

fs::path find_python_exe(const std::string& explicit_py, const std::string& venv_dir) {
    std::error_code ec;
    if (!explicit_py.empty()) return from_utf8(explicit_py);
    auto check_venv = [&](const fs::path& v) -> fs::path {
#ifdef _WIN32
        auto p = v / "Scripts" / "python.exe";
#else
        auto p = v / "bin" / "python";
#endif
        if (fs::is_regular_file(p, ec)) return fs::canonical(p, ec);
        return {};
    };
    if (!venv_dir.empty()) {
        if (auto p = check_venv(from_utf8(venv_dir)); !p.empty()) return p;
    }
    if (const char* ve = std::getenv("VIRTUAL_ENV"); ve && *ve) {
        if (auto p = check_venv(from_utf8(ve)); !p.empty()) return p;
    }
    if (auto p = check_venv(fs::current_path(ec) / ".venv"); !p.empty()) return p;
    if (auto p = check_venv(fs::current_path(ec) / "venv"); !p.empty()) return p;
#ifdef _WIN32
    return from_utf8("python");
#else
    return from_utf8("python3");
#endif
}

// ============================================================================
// PART 1: `hua pkg bind python` (Automatic Python Module/Package Introspector)
// ============================================================================

constexpr const char* PYTHON_INTROSPECTOR_SCRIPT = R"PY(
import importlib, inspect, json, sys, types

mod_name = sys.argv[1]
if len(sys.argv) > 2 and sys.argv[2]:
    sys.path.insert(0, sys.argv[2])

mod = importlib.import_module(mod_name)

def map_ann(ann, known_classes):
    if ann is inspect._empty or ann is None:
        return "py.Object"
    if ann is type(None):
        return "void"
    if ann is bool:
        return "bool"
    if ann is int:
        return "int"
    if ann is float:
        return "float"
    if ann is str:
        return "string"
    if ann in (bytes, bytearray, memoryview):
        return "Bytes"
    origin = getattr(ann, "__origin__", None)
    args = getattr(ann, "__args__", ())
    if origin in (list, tuple) and len(args) == 1:
        if args[0] is int: return "[]int"
        if args[0] is float: return "[]float"
        if args[0] is str: return "[]string"
    name = getattr(ann, "__name__", "")
    if isinstance(ann, str):
        name = ann
    if name in known_classes:
        return "class:" + name
    if name == "bool": return "bool"
    if name == "int": return "int"
    if name == "float": return "float"
    if name == "str": return "string"
    if name in ("bytes", "bytearray", "memoryview"): return "Bytes"
    if name == "None": return "void"
    return "py.Object"

def first_doc(obj):
    d = inspect.getdoc(obj) or ""
    for line in d.splitlines():
        s = line.strip()
        if s:
            return s[:160]
    return ""

def inspect_callable(fn, is_method, known_classes):
    req_params = []
    has_opt_or_kw = False
    has_varargs = False
    ret_type = "py.Object"
    sig_str = ""
    try:
        sig = inspect.signature(fn)
        sig_str = str(sig)
        params = list(sig.parameters.values())
        if is_method and params and params[0].name in ("self", "cls"):
            params = params[1:]
        for p in params:
            if p.kind == inspect.Parameter.VAR_POSITIONAL:
                has_varargs = True
                break
            elif p.kind == inspect.Parameter.VAR_KEYWORD:
                has_opt_or_kw = True
            elif p.kind == inspect.Parameter.KEYWORD_ONLY:
                has_opt_or_kw = True
            elif p.default is not inspect._empty:
                has_opt_or_kw = True
            else:
                req_params.append({
                    "name": p.name,
                    "type": map_ann(p.annotation, known_classes)
                })
        ret_type = map_ann(sig.return_annotation, known_classes)
    except (ValueError, TypeError):
        has_varargs = True
        has_opt_or_kw = True
    return {
        "params": req_params,
        "has_opt_or_kw": has_opt_or_kw,
        "has_varargs": has_varargs,
        "return": ret_type,
        "sig": sig_str,
        "doc": first_doc(fn),
    }

public_names = getattr(mod, "__all__", None)
if public_names is None:
    public_names = [n for n in dir(mod) if not n.startswith("_")]
else:
    public_names = [n for n in public_names if isinstance(n, str) and not n.startswith("_")]

known_classes = set()
for name in public_names:
    try:
        val = getattr(mod, name)
    except Exception:
        continue
    if inspect.isclass(val) and not issubclass(val, BaseException):
        known_classes.add(name)

consts = []
functions = []
classes = []

for name in public_names:
    try:
        val = getattr(mod, name)
    except Exception:
        continue
    if isinstance(val, bool):
        consts.append({"name": name, "type": "bool", "value": "true" if val else "false"})
    elif isinstance(val, int) and not isinstance(val, bool) and -(2**62) <= val <= (2**62):
        consts.append({"name": name, "type": "int", "value": str(val)})
    elif isinstance(val, float) and val == val and abs(val) < 1e300:
        s = repr(val)
        if "." not in s and "e" not in s and "E" not in s:
            s += ".0"
        consts.append({"name": name, "type": "float", "value": s})
    elif isinstance(val, str) and len(val) <= 256:
        consts.append({"name": name, "type": "string", "value": val})
    elif inspect.isclass(val) and name in known_classes:
        ctor = inspect_callable(val, False, known_classes)
        methods = []
        props = []
        for mname, mval in inspect.getmembers(val):
            if mname.startswith("_"):
                continue
            if isinstance(mval, property):
                pret = "py.Object"
                if mval.fget is not None:
                    try:
                        psig = inspect.signature(mval.fget)
                        pret = map_ann(psig.return_annotation, known_classes)
                        if pret == "void":
                            pret = "py.Object"
                    except Exception:
                        pass
                props.append({"name": mname, "doc": first_doc(mval), "return": pret})
            elif inspect.isroutine(mval):
                info = inspect_callable(mval, True, known_classes)
                info["name"] = mname
                methods.append(info)
        classes.append({
            "name": name,
            "doc": first_doc(val),
            "ctor": ctor,
            "methods": methods[:64],
            "props": props[:32],
        })
    elif inspect.isroutine(val):
        info = inspect_callable(val, False, known_classes)
        info["name"] = name
        functions.append(info)

print(json.dumps({
    "module": mod_name,
    "doc": first_doc(mod),
    "consts": consts[:64],
    "functions": functions[:128],
    "classes": classes[:32],
}, ensure_ascii=False))
)PY";

std::string py_param_to_hua_type(const std::string& t) {
    if (t.starts_with("class:")) return sanitize_ident(t.substr(6), "_Type");
    return t;
}

std::string py_arg_to_obj_expr(const std::string& var_name, const std::string& t) {
    if (t == "py.Object") return var_name;
    if (t.starts_with("class:")) return var_name + ".obj";
    if (t == "bool") return "py.from_bool(" + var_name + ")?";
    if (t == "int") return "py.from_int(" + var_name + ")?";
    if (t == "float") return "py.from_float(" + var_name + ")?";
    if (t == "string") return "py.from_string(" + var_name + ")?";
    if (t == "Bytes") return "py.from_bytes(" + var_name + ")?";
    if (t == "[]int") return "py.from_ints(" + var_name + ")?";
    if (t == "[]float") return "py.from_floats(" + var_name + ")?";
    if (t == "[]string") return "py.from_strings(" + var_name + ")?";
    return var_name;
}

std::string py_ret_convert_stmt(const std::string& res_var, const std::string& t) {
    if (t == "void") return "    return ok()\n";
    if (t == "py.Object") return "    return ok(" + res_var + ")\n";
    if (t.starts_with("class:")) {
        auto cls = sanitize_ident(t.substr(6), "_Type");
        return "    return ok(" + cls + "{obj: " + res_var + "})\n";
    }
    if (t == "bool") return "    return " + res_var + ".to_bool()\n";
    if (t == "int") return "    return " + res_var + ".to_int()\n";
    if (t == "float") return "    return " + res_var + ".to_float()\n";
    if (t == "string") return "    return " + res_var + ".to_string()\n";
    if (t == "Bytes") return "    return " + res_var + ".to_bytes()\n";
    if (t == "[]int") return "    return " + res_var + ".to_ints()\n";
    if (t == "[]float") return "    return " + res_var + ".to_floats()\n";
    if (t == "[]string") return "    return " + res_var + ".to_strings()\n";
    return "    return ok(" + res_var + ")\n";
}

void emit_py_callable_wrappers(std::ostringstream& hua,
                               const JsonData* fn_node,
                               const std::string& hua_fn_prefix,
                               bool use_module_cache,
                               const std::string& py_module_name,
                               bool need_env_setup,
                               const std::string& py_target_expr,
                               const std::string& py_method_name,
                               bool is_ctor,
                               const std::string& ctor_class_name,
                               std::set<std::string>& used_names) {
    std::string doc = j_str(fn_node, "doc");
    std::string sig = j_str(fn_node, "sig");
    bool has_opt = j_bool(fn_node, "has_opt_or_kw");
    bool has_varargs = j_bool(fn_node, "has_varargs");
    std::string ret_raw = is_ctor ? ("class:" + ctor_class_name) : j_str(fn_node, "return");
    std::string hua_ret = py_param_to_hua_type(ret_raw);

    std::string base_name = hua_fn_prefix;
    if (!used_names.insert(base_name).second) return;

    const auto* params = j_arr(fn_node, "params");
    std::vector<std::pair<std::string, std::string>> p_list;
    std::set<std::string> param_seen;
    if (params) {
        int idx = 0;
        for (const auto& p : *params) {
            std::string pname = sanitize_ident(j_str(p.get(), "name"), "_arg");
            if (pname == "self" || !param_seen.insert(pname).second)
                pname += "_" + std::to_string(++idx);
            p_list.emplace_back(pname, j_str(p.get(), "type"));
        }
    }

    auto emit_doc = [&](const std::string& extra) {
        if (!doc.empty() || !sig.empty()) {
            hua << "## Python: " << py_method_name << sig;
            if (!doc.empty()) hua << " - " << doc;
            if (!extra.empty()) hua << " (" << extra << ")";
            hua << "\n";
        }
    };

    const bool owns_ret_handle = (ret_raw == "py.Object" || ret_raw.starts_with("class:"));
    auto emit_finish_return = [&](const std::string& call_expr) {
        if (owns_ret_handle) {
            hua << "    let res = " << call_expr << "?\n";
            hua << py_ret_convert_stmt("res", ret_raw);
        } else if (ret_raw == "void") {
            hua << "    let res = " << call_expr << "?\n";
            hua << "    _res.ignore(res.close())\n";
            hua << "    return ok()\n";
        } else {
            hua << "    let res = " << call_expr << "?\n";
            // Extract primitive/slice/Bytes and immediately release temporary PyObject handle
            std::string conv = ".to_string()";
            if (ret_raw == "bool") conv = ".to_bool()";
            else if (ret_raw == "int") conv = ".to_int()";
            else if (ret_raw == "float") conv = ".to_float()";
            else if (ret_raw == "string") conv = ".to_string()";
            else if (ret_raw == "Bytes") conv = ".to_bytes()";
            else if (ret_raw == "[]int") conv = ".to_ints()";
            else if (ret_raw == "[]float") conv = ".to_floats()";
            else if (ret_raw == "[]string") conv = ".to_strings()";
            hua << "    let out = res" << conv << "\n";
            hua << "    _res.ignore(res.close())\n";
            hua << "    return out\n";
        }
    };

    if (has_varargs && p_list.empty()) {
        // Variadic positional signature: fn(args []py.Object)
        emit_doc("variadic");
        hua << "pub fn " << base_name << "(args []py.Object) Result<" << hua_ret << ", error.Value> {\n";
        if (use_module_cache) {
            if (need_env_setup) hua << "    ensure_env()?\n";
            emit_finish_return("py.call_module_fn(" + json_escape(py_module_name) + ", " + json_escape(py_method_name) + ", args)");
        } else {
            hua << "    let target = " << py_target_expr << "\n";
            emit_finish_return("target.call_method(" + json_escape(py_method_name) + ", args)");
        }
        hua << "}\n\n";
        if (has_opt && used_names.insert(base_name + "_kw").second) {
            hua << "pub fn " << base_name << "_kw(args []py.Object, kwargs map[string]py.Object) Result<" << hua_ret << ", error.Value> {\n";
            if (use_module_cache) {
                if (need_env_setup) hua << "    ensure_env()?\n";
                emit_finish_return("py.call_module_fn_kw(" + json_escape(py_module_name) + ", " + json_escape(py_method_name) + ", args, kwargs)");
            } else {
                hua << "    let target = " << py_target_expr << "\n";
                emit_finish_return("target.call_method_kw(" + json_escape(py_method_name) + ", args, kwargs)");
            }
            hua << "}\n\n";
        }
        return;
    }

    auto emit_body = [&](bool with_kwargs) {
        if (use_module_cache) {
            if (need_env_setup) hua << "    ensure_env()?\n";
        } else {
            hua << "    let target = " << py_target_expr << "\n";
        }
        std::vector<std::string> arg_exprs;
        std::vector<std::string> temp_vars;
        for (size_t i = 0; i < p_list.size(); ++i) {
            const auto& [pname, ptype] = p_list[i];
            if (ptype == "py.Object") {
                arg_exprs.push_back(pname);
            } else if (ptype.starts_with("class:")) {
                arg_exprs.push_back(pname + ".obj");
            } else {
                std::string tv = "_py_a" + std::to_string(i);
                hua << "    let " << tv << " = " << py_arg_to_obj_expr(pname, ptype) << "\n";
                arg_exprs.push_back(tv);
                temp_vars.push_back(tv);
            }
        }
        std::string args_slice_expr = "_PY_EMPTY_ARGS";
        if (!arg_exprs.empty()) {
            args_slice_expr = "[";
            for (size_t i = 0; i < arg_exprs.size(); ++i) {
                if (i) args_slice_expr += ", ";
                args_slice_expr += arg_exprs[i];
            }
            args_slice_expr += "]";
        }
        std::string raw_call;
        if (use_module_cache) {
            raw_call = std::string(with_kwargs ? "py.call_module_fn_kw(" : "py.call_module_fn(") +
                json_escape(py_module_name) + ", " + json_escape(py_method_name) + ", " + args_slice_expr +
                (with_kwargs ? ", kwargs)" : ")");
        } else {
            raw_call = std::string(with_kwargs ? "target.call_method_kw(" : "target.call_method(") +
                json_escape(py_method_name) + ", " + args_slice_expr +
                (with_kwargs ? ", kwargs)" : ")");
        }
        if (temp_vars.empty()) {
            emit_finish_return(raw_call);
        } else {
            hua << "    let _call_res = " << raw_call << "\n";
            for (const auto& tv : temp_vars) {
                hua << "    _res.ignore(" << tv << ".close())\n";
            }
            emit_finish_return("_call_res");
        }
    };

    // Standard typed signature
    emit_doc("");
    hua << "pub fn " << base_name << "(";
    for (size_t i = 0; i < p_list.size(); ++i) {
        if (i) hua << ", ";
        hua << p_list[i].first << " " << py_param_to_hua_type(p_list[i].second);
    }
    hua << ") Result<" << hua_ret << ", error.Value> {\n";
    emit_body(false);
    hua << "}\n\n";

    if (has_opt && used_names.insert(base_name + "_kw").second) {
        emit_doc("with keyword arguments");
        hua << "pub fn " << base_name << "_kw(";
        for (size_t i = 0; i < p_list.size(); ++i) {
            hua << p_list[i].first << " " << py_param_to_hua_type(p_list[i].second) << ", ";
        }
        hua << "kwargs map[string]py.Object) Result<" << hua_ret << ", error.Value> {\n";
        emit_body(true);
        hua << "}\n\n";
    }
}

int bind_python_package(const std::string& py_module,
                        const std::string& pkg_name_in,
                        const fs::path& out_dir,
                        const std::string& venv_dir,
                        const std::string& explicit_py,
                        const std::string& extra_sys_path,
                        const fs::path& root,
                        std::ostream& out,
                        std::ostream& err) {
    std::error_code ec;
    fs::path py_exe = find_python_exe(explicit_py, venv_dir);
    std::string pkg_name = pkg_name_in.empty() ? sanitize_ident(py_module, "_pkg") : sanitize_ident(pkg_name_in, "_pkg");
    fs::create_directories(out_dir, ec);

    fs::path temp_script = fs::temp_directory_path(ec) / ("hua_py_probe_" + pkg_name + ".py");
    {
        std::ofstream sf(temp_script, std::ios::binary);
        sf << PYTHON_INTROSPECTOR_SCRIPT;
    }

    std::string cmd = shell_quote(to_utf8(py_exe)) + " " + shell_quote(to_utf8(temp_script)) + " " + shell_quote(py_module);
    if (!extra_sys_path.empty()) cmd += " " + shell_quote(extra_sys_path);
    std::string probe_json;
    int rc = run_capture(cmd, probe_json);
    fs::remove(temp_script, ec);
    if (rc != 0 || probe_json.empty()) {
        err << "error[E7005]: failed to introspect Python module `" << py_module << "` via `" << to_utf8(py_exe) << "`\n";
        return 1;
    }

    Value parsed_val;
    try {
        parsed_val = json_decode(probe_json);
    } catch (const std::exception& ex) {
        err << "error[E7005]: invalid introspection JSON from Python: " << ex.what() << "\n";
        return 1;
    }
    const JsonData* meta = extract_json(parsed_val);
    if (!meta) {
        err << "error[E7005]: empty introspection JSON\n";
        return 1;
    }

    // Ensure `packages/python` runtime dependency is reachable from `out_dir`
    fs::path abs_py = find_python_pkg_source(root);
    std::string py_dep_rel = "../python";
    fs::path abs_out = fs::canonical(out_dir, ec);
    if (!ec && !abs_py.empty()) {
        fs::path sibling_py = abs_out.parent_path() / "python";
        if (abs_out.parent_path() != abs_py.parent_path()) {
            // Prefer shared sibling `../python` inside `<project>/packages/python` so multiple
            // bound Python modules share one runtime package cleanly in `hua.lock`.
            fs::path target_py = (to_utf8(abs_out.parent_path().filename()) == "packages")
                ? sibling_py
                : (out_dir / "vendor" / "python");
            fs::create_directories(target_py, ec);
            for (const char* fname : {"hua.package.json", "package.hua", "python_native.huam", "python_native.dll", "python_native.so"}) {
                if (fs::is_regular_file(abs_py / fname, ec)) {
                    fs::copy_file(abs_py / fname, target_py / fname, fs::copy_options::overwrite_existing, ec);
                }
            }
            py_dep_rel = (target_py == sibling_py) ? "../python" : "vendor/python";
        }
    }

    // Generate `package.hua`
    std::ostringstream hua;
    hua << "#**\n";
    hua << "Auto-generated Hua package binding for Python module `" << py_module << "`.\n";
    if (auto mdoc = j_str(meta, "doc"); !mdoc.empty()) hua << mdoc << "\n";
    hua << "Generated by `hua pkg bind python`.\n";
    hua << "**#\n\n";
    hua << "import python as py\n";
    hua << "import std.error as error\n";
    hua << "import std.list as list\n";
    hua << "import std.result as _res\n\n";

    hua << "let _PY_EMPTY_ARGS = list.snapshot(List<py.Object>{})\n\n";

    const bool need_env_setup = !venv_dir.empty() || !extra_sys_path.empty();
    if (need_env_setup) {
        hua << "fn ensure_env() Result<void, error.Value> {\n";
        if (!venv_dir.empty()) {
            hua << "    let _ = py.init(" << json_escape(venv_dir) << ")?\n";
        }
        if (!extra_sys_path.empty()) {
            hua << "    py.add_path(" << json_escape(extra_sys_path) << ")?\n";
        }
        hua << "    return ok()\n";
        hua << "}\n\n";
    }

    hua << "pub fn raw_module() Result<py.Object, error.Value> {\n";
    if (need_env_setup) {
        hua << "    ensure_env()?\n";
    }
    hua << "    return py.import_module(" << json_escape(py_module) << ")\n";
    hua << "}\n\n";

    std::set<std::string> top_names = {"raw_module", "ensure_env"};

    if (const auto* consts = j_arr(meta, "consts")) {
        for (const auto& c : *consts) {
            std::string cname = sanitize_ident(j_str(c.get(), "name"), "_const");
            if (!top_names.insert(cname).second) continue;
            std::string ctype = j_str(c.get(), "type");
            std::string cval = j_str(c.get(), "value");
            if (ctype == "string") cval = json_escape(cval);
            hua << "pub const " << cname << " " << ctype << " = " << cval << "\n";
        }
        if (!consts->empty()) hua << "\n";
    }

    if (const auto* classes = j_arr(meta, "classes")) {
        for (const auto& cls_ptr : *classes) {
            const JsonData* cls = cls_ptr.get();
            std::string orig_cls = j_str(cls, "name");
            std::string hua_cls = sanitize_ident(orig_cls, "_Type");
            if (!top_names.insert(hua_cls).second) continue;

            if (auto cdoc = j_str(cls, "doc"); !cdoc.empty()) {
                hua << "## Python class `" << orig_cls << "` - " << cdoc << "\n";
            }
            hua << "pub struct " << hua_cls << " {\n    obj py.Object\n}\n\n";
            hua << "pub fn " << hua_cls << ".raw_object() py.Object { return self.obj }\n";
            hua << "pub fn " << hua_cls << ".close() Result<void, error.Value> { return self.obj.close() }\n";
            hua << "pub fn " << hua_cls << ".to_string() Result<string, error.Value> { return self.obj.to_string() }\n\n";

            if (const JsonData* ctor = j_obj_get(cls, "ctor")) {
                emit_py_callable_wrappers(hua, ctor, "new_" + hua_cls, true, py_module, need_env_setup, "", orig_cls, true, hua_cls, top_names);
            }

            std::set<std::string> method_names = {"raw_object", "close", "to_string"};
            if (const auto* methods = j_arr(cls, "methods")) {
                for (const auto& m_ptr : *methods) {
                    std::string orig_m = j_str(m_ptr.get(), "name");
                    std::string hua_m = sanitize_ident(orig_m, "_fn");
                    if (!method_names.insert(hua_m).second) continue;
                    std::set<std::string> local_used;
                    emit_py_callable_wrappers(hua, m_ptr.get(), hua_cls + "." + hua_m, false, py_module, false, "self.obj", orig_m, false, "", local_used);
                }
            }
            if (const auto* props = j_arr(cls, "props")) {
                for (const auto& p_ptr : *props) {
                    std::string orig_p = j_str(p_ptr.get(), "name");
                    std::string hua_p = sanitize_ident(orig_p, "_prop");
                    if (!method_names.insert(hua_p).second) continue;
                    std::string pret = j_str(p_ptr.get(), "return");
                    if (pret.empty()) pret = "py.Object";
                    hua << "pub fn " << hua_cls << "." << hua_p << "() Result<" << py_param_to_hua_type(pret) << ", error.Value> {\n";
                    if (pret == "py.Object" || pret.starts_with("class:")) {
                        hua << "    let res = self.obj.attr(" << json_escape(orig_p) << ")?\n";
                        hua << py_ret_convert_stmt("res", pret);
                    } else {
                        hua << "    let res = self.obj.attr(" << json_escape(orig_p) << ")?\n";
                        std::string conv = ".to_string()";
                        if (pret == "bool") conv = ".to_bool()";
                        else if (pret == "int") conv = ".to_int()";
                        else if (pret == "float") conv = ".to_float()";
                        else if (pret == "Bytes") conv = ".to_bytes()";
                        else if (pret == "[]int") conv = ".to_ints()";
                        else if (pret == "[]float") conv = ".to_floats()";
                        else if (pret == "[]string") conv = ".to_strings()";
                        hua << "    let out = res" << conv << "\n";
                        hua << "    _res.ignore(res.close())\n";
                        hua << "    return out\n";
                    }
                    hua << "}\n\n";
                }
            }
        }
    }

    if (const auto* funcs = j_arr(meta, "functions")) {
        for (const auto& f_ptr : *funcs) {
            std::string orig_f = j_str(f_ptr.get(), "name");
            std::string hua_f = sanitize_ident(orig_f, "_fn");
            emit_py_callable_wrappers(hua, f_ptr.get(), hua_f, true, py_module, need_env_setup, "", orig_f, false, "", top_names);
        }
    }

    {
        std::ofstream pf(out_dir / "package.hua", std::ios::binary);
        pf << hua.str();
    }
    {
        std::ofstream mf(out_dir / "hua.package.json", std::ios::binary);
        mf << "{\n"
           << "  \"schema\": \"hua.package.v1\",\n"
           << "  \"name\": " << json_escape(pkg_name) << ",\n"
           << "  \"version\": \"0.1.0\",\n"
           << "  \"deps\": {\n"
           << "    \"python\": " << json_escape(py_dep_rel) << "\n"
           << "  }\n"
           << "}\n";
    }
    {
        std::ofstream bf(out_dir / "hua.bind.json", std::ios::binary);
        bf << "{\n"
           << "  \"schema\": \"hua.bind.v1\",\n"
           << "  \"kind\": \"python\",\n"
           << "  \"module\": " << json_escape(py_module) << ",\n"
           << "  \"package\": " << json_escape(pkg_name) << ",\n"
           << "  \"python\": " << json_escape(explicit_py) << ",\n"
           << "  \"venv\": " << json_escape(venv_dir) << ",\n"
           << "  \"sys_path\": " << json_escape(extra_sys_path) << "\n"
           << "}\n";
    }

    const auto n_consts = j_arr(meta, "consts") ? j_arr(meta, "consts")->size() : 0;
    const auto n_funcs = j_arr(meta, "functions") ? j_arr(meta, "functions")->size() : 0;
    const auto n_classes = j_arr(meta, "classes") ? j_arr(meta, "classes")->size() : 0;
    out << "Bound Python module `" << py_module << "` -> Hua package `" << pkg_name << "` at " << to_utf8(out_dir)
        << " (" << n_classes << " classes, " << n_funcs << " functions, " << n_consts << " constants)\n";
    return 0;
}

// ============================================================================
// PART 2: `hua pkg bind cpp` (Clang AST JSON C/C++ Header Binder & Builder)
// ============================================================================

std::string stream_filter_clang_ast(const std::string& cmd, const std::string& header_basename, int& exit_code) {
#ifdef _WIN32
    std::string wrapped = "\"" + cmd + "\"";
#else
    std::string wrapped = cmd;
#endif
    FILE* pipe = HUA_POPEN(wrapped.c_str(), "r");
    if (!pipe) {
        exit_code = -1;
        return {};
    }

    std::string kept = "[";
    bool first_kept = true;

    bool in_str = false;
    bool esc = false;
    int brace_depth = 0;

    bool in_top_obj = false;
    bool decided = false;
    bool keep_obj = false;
    std::string cur_obj;
    std::string current_file;

    auto evaluate_probe = [&](const std::string& probe) {
        // Update current_file if Clang emitted `"file": "..."` in this declaration's loc
        auto fpos = probe.find("\"file\": \"");
        if (fpos != std::string::npos) {
            fpos += 9;
            std::string parsed_file;
            for (size_t i = fpos; i < probe.size(); ++i) {
                if (probe[i] == '\\' && i + 1 < probe.size()) {
                    parsed_file += probe[++i];
                } else if (probe[i] == '"') {
                    break;
                } else {
                    parsed_file += probe[i];
                }
            }
            current_file = parsed_file;
        }
        if (probe.find("\"name\": \"std\"") != std::string::npos ||
            probe.find("\"name\": \"__gnu_cxx\"") != std::string::npos ||
            probe.find("\"name\": \"__cxxabiv1\"") != std::string::npos) {
            return false;
        }
        return current_file.find(header_basename) != std::string::npos;
    };

    char buf[65536];
    while (size_t n = std::fread(buf, 1, sizeof(buf), pipe)) {
        for (size_t i = 0; i < n; ++i) {
            char c = buf[i];
            if (in_top_obj && (!decided || keep_obj)) {
                cur_obj += c;
            }
            if (in_str) {
                if (esc) esc = false;
                else if (c == '\\') esc = true;
                else if (c == '"') in_str = false;
                continue;
            }
            if (c == '"') {
                in_str = true;
                continue;
            }
            if (c == '{') {
                ++brace_depth;
                if (brace_depth == 2) {
                    in_top_obj = true;
                    decided = false;
                    keep_obj = false;
                    cur_obj = "{";
                }
            } else if (c == '}') {
                if (brace_depth == 2 && in_top_obj) {
                    if (!decided) {
                        keep_obj = evaluate_probe(cur_obj);
                        decided = true;
                    }
                    if (keep_obj) {
                        if (!first_kept) kept += ",";
                        first_kept = false;
                        kept += cur_obj;
                    }
                    cur_obj.clear();
                    in_top_obj = false;
                }
                --brace_depth;
            }
            if (in_top_obj && !decided && cur_obj.size() >= 1200) {
                keep_obj = evaluate_probe(cur_obj);
                decided = true;
                if (!keep_obj) {
                    std::string().swap(cur_obj);
                }
            }
        }
    }
    exit_code = HUA_PCLOSE(pipe);
    kept += "]";
    return kept;
}

struct CppPodStruct {
    std::string qual_name;
    std::string short_name;
    std::string hua_name;
    std::vector<std::pair<std::string, std::string>> fields; // (field_name, hua_type)
    std::shared_ptr<const CStructLayout> layout;
};

struct MappedType {
    bool valid{};
    std::string hua_type;     // In package.hua (e.g., "int", "string", "Bytes", "[]int", "Counter", "Rect")
    std::string huam_type;    // In _native.huam (e.g., "int", "string", "Bytes", "[]int", "NativeHandle", "CStruct")
    std::string cpp_storage;  // Local C++ type (e.g., "int64_t", "std::string", "crypto_ext::Rect")
    std::string class_name;   // Non-empty if mapped to a bound C++ class handle
    bool is_const_cstr{};
    bool is_cstruct{};
    bool is_const_ptr_cstruct{};
    std::uint64_t cstruct_hash{};
};

std::string clean_qual_type(std::string t) {
    // Strip leading/trailing whitespace, `const `, `&`, `&&`
    auto trim = [](std::string& s) {
        while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
        while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
    };
    trim(t);
    if (t.ends_with("&&")) { t.erase(t.size() - 2); trim(t); }
    else if (t.ends_with("&")) { t.pop_back(); trim(t); }
    if (t.starts_with("const ")) { t.erase(0, 6); trim(t); }
    if (t.ends_with(" const")) { t.erase(t.size() - 6); trim(t); }
    if (t.starts_with("struct ")) { t.erase(0, 7); trim(t); }
    if (t.starts_with("class ")) { t.erase(0, 6); trim(t); }
    return t;
}

std::string map_cpp_pod_field_type(std::string raw,
                                   const std::map<std::string, CppPodStruct>& pod_structs) {
    auto trim = [](std::string& s) {
        while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
        while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
    };
    trim(raw);
    if (raw.find('*') != std::string::npos || raw.find('&') != std::string::npos) return "";

    // Extract fixed array dimensions e.g. `uint8_t[4]` or `float [2][3]`
    std::string arr_prefix;
    while (raw.ends_with(']')) {
        auto open = raw.rfind('[');
        if (open == std::string::npos) return "";
        std::string num_s = raw.substr(open + 1, raw.size() - open - 2);
        trim(num_s);
        std::size_t n = 0;
        auto [endp, ec] = std::from_chars(num_s.data(), num_s.data() + num_s.size(), n);
        if (ec != std::errc{} || endp != num_s.data() + num_s.size() || n == 0 || n > 64) return "";
        arr_prefix = "[" + std::to_string(n) + "]" + arr_prefix;
        raw.erase(open);
        trim(raw);
    }

    std::string base = clean_qual_type(raw);
    std::string mapped;
    if (base == "bool" || base == "_Bool") mapped = "bool";
    else if (base == "int8_t" || base == "std::int8_t" || base == "signed char" || base == "char") mapped = "i8";
    else if (base == "uint8_t" || base == "std::uint8_t" || base == "unsigned char") mapped = "u8";
    else if (base == "int16_t" || base == "std::int16_t" || base == "short" || base == "short int") mapped = "i16";
    else if (base == "uint16_t" || base == "std::uint16_t" || base == "unsigned short" || base == "unsigned short int") mapped = "u16";
    else if (base == "int32_t" || base == "std::int32_t" || base == "int") mapped = "i32";
    else if (base == "uint32_t" || base == "std::uint32_t" || base == "unsigned int" || base == "unsigned") mapped = "u32";
    else if (base == "long" || base == "long int") mapped = (sizeof(long) == 4) ? "i32" : "i64";
    else if (base == "unsigned long" || base == "unsigned long int") mapped = (sizeof(unsigned long) == 4) ? "u32" : "u64";
    else if (base == "int64_t" || base == "std::int64_t" || base == "long long" || base == "long long int" || base == "ptrdiff_t" || base == "std::ptrdiff_t") mapped = "i64";
    else if (base == "uint64_t" || base == "std::uint64_t" || base == "unsigned long long" || base == "unsigned long long int" || base == "size_t" || base == "std::size_t") mapped = "u64";
    else if (base == "float") mapped = "f32";
    else if (base == "double") mapped = "f64";
    else {
        for (const auto& [qual, pod] : pod_structs) {
            if (base == qual || base == pod.short_name) {
                mapped = pod.hua_name;
                break;
            }
        }
    }
    if (mapped.empty()) return "";
    return arr_prefix + mapped;
}

std::string hua_zero_expr_for_pod_type(const std::string& t,
                                       const std::map<std::string, CppPodStruct>& pod_by_hua_name) {
    if (t.starts_with('[') && !t.starts_with("[]")) {
        auto close = t.find(']');
        std::size_t n = 0;
        std::from_chars(t.data() + 1, t.data() + close, n);
        std::string inner_zero = hua_zero_expr_for_pod_type(t.substr(close + 1), pod_by_hua_name);
        std::string out = "[";
        for (std::size_t i = 0; i < n; ++i) {
            if (i) out += ", ";
            out += inner_zero;
        }
        out += "]";
        return out;
    }
    if (t == "bool") return "false";
    if (t == "int") return "0";
    if (t == "float") return "0.0";
    if (t == "f32" || t == "f64") return t + "(0.0)";
    if (t == "i8" || t == "i16" || t == "i32" || t == "i64" ||
        t == "u8" || t == "u16" || t == "u32" || t == "u64" ||
        t == "byte" || t == "isize" || t == "usize") {
        return t + "(0)";
    }
    if (pod_by_hua_name.contains(t)) {
        return "_zero_" + t + "()";
    }
    return "0";
}

MappedType map_cpp_type(const std::string& raw_qual,
                        const std::map<std::string, uint32_t>& class_tags,
                        const std::map<std::string, CppPodStruct>& pod_structs,
                        bool allow_void,
                        bool is_param) {
    std::string t = clean_qual_type(raw_qual);
    if (allow_void && t == "void") return {true, "void", "void", "void", "", false};
    if (t == "bool" || t == "_Bool") return {true, "bool", "bool", "bool", "", false};
    if (t == "int" || t == "short" || t == "long" || t == "long long" ||
        t == "unsigned int" || t == "unsigned short" || t == "unsigned long" || t == "unsigned" ||
        t == "int8_t" || t == "int16_t" || t == "int32_t" || t == "int64_t" ||
        t == "uint8_t" || t == "uint16_t" || t == "uint32_t" || t == "size_t" || t == "ptrdiff_t" ||
        t == "std::int64_t" || t == "std::int32_t" || t == "std::size_t") {
        return {true, "int", "int", t, "", false};
    }
    if (t == "float" || t == "double") {
        return {true, "float", "float", t, "", false};
    }
    if (t == "const char *" || t == "const char*" || t == "char *") {
        return {true, "string", "string", "std::string", "", true};
    }
    if (t.find("basic_string<char") != std::string::npos || t == "std::string" || t == "string" ||
        t.find("basic_string_view<char") != std::string::npos || t == "std::string_view") {
        return {true, "string", "string", "std::string", "", false};
    }
    if (t.find("vector<uint8_t") != std::string::npos || t.find("vector<unsigned char") != std::string::npos ||
        t.find("vector<std::uint8_t") != std::string::npos) {
        return {true, "Bytes", "Bytes", "std::vector<uint8_t>", "", false};
    }
    if (t.find("vector<int64_t") != std::string::npos || t.find("vector<long long") != std::string::npos ||
        t.find("vector<std::int64_t") != std::string::npos || t.find("vector<int,") != std::string::npos ||
        t == "std::vector<int>" || t == "std::vector<int64_t>") {
        std::string elem = (t.find("int,") != std::string::npos || t == "std::vector<int>") ? "int" : "int64_t";
        return {true, "[]int", "[]int", "std::vector<" + elem + ">", "", false};
    }
    if (t.find("vector<double") != std::string::npos || t.find("vector<float") != std::string::npos) {
        std::string elem = (t.find("float") != std::string::npos) ? "float" : "double";
        return {true, "[]float", "[]float", "std::vector<" + elem + ">", "", false};
    }
    if (t.find("vector<std::string") != std::string::npos || t.find("vector<std::__1::basic_string<char") != std::string::npos ||
        t.find("vector<std::__cxx11::basic_string<char") != std::string::npos) {
        return {true, "[]string", "[]string", "std::vector<std::string>", "", false};
    }

    // Check POD `@repr(C)` value struct (by value, const&, &&, or input `const T*`)
    bool is_ptr = false;
    std::string pod_cand = t;
    if (pod_cand.ends_with("*")) {
        is_ptr = true;
        pod_cand.pop_back();
        pod_cand = clean_qual_type(pod_cand);
    }
    const bool raw_is_const_ptr = is_ptr && is_param &&
        (raw_qual.find("const ") != std::string::npos || raw_qual.find(" const*") != std::string::npos || raw_qual.find(" const *") != std::string::npos);
    if (!is_ptr || raw_is_const_ptr) {
        for (const auto& [qual, pod] : pod_structs) {
            if (pod_cand == qual || pod_cand == pod.short_name) {
                MappedType mt;
                mt.valid = true;
                mt.hua_type = pod.hua_name;
                mt.huam_type = "CStruct";
                mt.cpp_storage = pod.qual_name;
                mt.is_cstruct = true;
                mt.is_const_ptr_cstruct = raw_is_const_ptr;
                mt.cstruct_hash = pod.layout ? pod.layout->layout_hash : 0;
                return mt;
            }
        }
    }

    // Check pointer or value/ref to a bound C++ class
    std::string pointee = t;
    if (pointee.ends_with("*")) {
        pointee.pop_back();
        pointee = clean_qual_type(pointee);
    }
    for (const auto& [cls_qual, _] : class_tags) {
        auto pos = cls_qual.rfind("::");
        std::string short_cls = pos == std::string::npos ? cls_qual : cls_qual.substr(pos + 2);
        if (pointee == cls_qual || pointee == short_cls) {
            return {true, sanitize_ident(short_cls, "_Type"), "NativeHandle", cls_qual + "*", short_cls, false};
        }
    }
    return {};
}

std::string extract_return_qual_type(const std::string& fn_qual_type) {
    // Clang formats function types as `RetType (Param1, Param2) const`
    int paren_depth = 0;
    size_t param_open = std::string::npos;
    for (size_t i = fn_qual_type.size(); i-- > 0;) {
        if (fn_qual_type[i] == ')') ++paren_depth;
        else if (fn_qual_type[i] == '(') {
            --paren_depth;
            if (paren_depth == 0) {
                param_open = i;
                break;
            }
        }
    }
    if (param_open == std::string::npos) return fn_qual_type;
    return clean_qual_type(fn_qual_type.substr(0, param_open));
}

struct CppParam {
    std::string name;
    MappedType type;
    std::string raw_qual;
};

struct CppFunc {
    std::string hua_name;
    std::string huam_name;
    std::string cpp_call_target;
    bool is_ctor{};
    bool is_method{};
    bool is_static_method{};
    std::string owner_class_qual;
    std::string owner_class_short;
    uint32_t owner_tag{};
    std::vector<CppParam> params;
    MappedType ret;
};

struct CppConst {
    std::string name;
    std::string cpp_expr;
};

struct CppClassInfo {
    std::string qual_name;
    std::string short_name;
    uint32_t tag{};
};

void collect_cpp_decls(const JsonData* node,
                       const std::string& ns_prefix,
                       const std::string& filter_ns,
                       std::vector<CppClassInfo>& classes,
                       std::map<std::string, uint32_t>& class_tags,
                       std::vector<const JsonData*>& class_nodes,
                       std::vector<std::pair<std::string, const JsonData*>>& func_nodes,
                       std::vector<CppConst>& consts) {
    std::string kind = j_str(node, "kind");
    if (j_bool(node, "isImplicit")) return;

    if (kind == "NamespaceDecl") {
        std::string ns_name = j_str(node, "name");
        if (ns_name.empty()) return;
        std::string next_ns = ns_prefix.empty() ? ns_name : (ns_prefix + "::" + ns_name);
        if (const auto* inner = j_arr(node, "inner")) {
            for (const auto& c : *inner)
                collect_cpp_decls(c.get(), next_ns, filter_ns, classes, class_tags, class_nodes, func_nodes, consts);
        }
        return;
    }

    if (!filter_ns.empty() && ns_prefix != filter_ns) return;

    if (kind == "EnumDecl") {
        std::string ename = j_str(node, "name");
        bool scoped = j_str(node, "scopedEnumTag") == "class" || j_str(node, "scopedEnumTag") == "struct";
        if (const auto* inner = j_arr(node, "inner")) {
            for (const auto& ec : *inner) {
                if (j_str(ec.get(), "kind") != "EnumConstantDecl") continue;
                std::string iname = j_str(ec.get(), "name");
                std::string hua_cname = ename.empty() ? iname : (ename + "_" + iname);
                std::string cpp_ref = ns_prefix.empty() ? "" : (ns_prefix + "::");
                if (scoped && !ename.empty()) cpp_ref += ename + "::" + iname;
                else cpp_ref += iname;
                consts.push_back({sanitize_ident(hua_cname, "_CONST"), "static_cast<int64_t>(" + cpp_ref + ")"});
            }
        }
        return;
    }

    if (kind == "CXXRecordDecl" || kind == "RecordDecl") {
        if (!j_bool(node, "completeDefinition")) return;
        std::string cname = j_str(node, "name");
        if (cname.empty() || cname.starts_with("_")) return;
        std::string qual = ns_prefix.empty() ? cname : (ns_prefix + "::" + cname);
        if (!class_tags.contains(qual)) {
            uint32_t tag = static_cast<uint32_t>(classes.size() + 1);
            class_tags[qual] = tag;
            classes.push_back({qual, cname, tag});
            class_nodes.push_back(node);
        }
        return;
    }

    if (kind == "FunctionDecl") {
        std::string fname = j_str(node, "name");
        if (fname.empty() || fname.starts_with("_") || fname.starts_with("operator")) return;
        func_nodes.emplace_back(ns_prefix, node);
    }
}

void emit_cpp_arg_unpack(std::ostringstream& cpp, size_t arg_idx, const CppParam& p,
                         const std::string& domain, const std::map<std::string, uint32_t>& class_tags) {
    std::string vname = "arg_" + std::to_string(arg_idx);
    if (p.type.huam_type == "bool") {
        cpp << "        int raw_" << vname << " = 0;\n"
            << "        if (!api->as_bool(env, args[" << arg_idx << "], &raw_" << vname << ")) return api->abort_error(env, \"expected bool\");\n"
            << "        bool " << vname << " = (raw_" << vname << " != 0);\n";
    } else if (p.type.huam_type == "int") {
        cpp << "        int64_t raw_" << vname << " = 0;\n"
            << "        if (!api->as_int(env, args[" << arg_idx << "], &raw_" << vname << ")) return api->abort_error(env, \"expected int\");\n"
            << "        auto " << vname << " = static_cast<" << p.type.cpp_storage << ">(raw_" << vname << ");\n";
    } else if (p.type.huam_type == "float") {
        cpp << "        double raw_" << vname << " = 0.0;\n"
            << "        if (!api->as_float(env, args[" << arg_idx << "], &raw_" << vname << ")) return api->abort_error(env, \"expected float\");\n"
            << "        auto " << vname << " = static_cast<" << p.type.cpp_storage << ">(raw_" << vname << ");\n";
    } else if (p.type.huam_type == "string") {
        cpp << "        const char* ptr_" << vname << " = nullptr; size_t len_" << vname << " = 0;\n"
            << "        if (!api->as_string(env, args[" << arg_idx << "], &ptr_" << vname << ", &len_" << vname << ")) return api->abort_error(env, \"expected string\");\n"
            << "        std::string str_" << vname << "(ptr_" << vname << " ? ptr_" << vname << " : \"\", len_" << vname << ");\n";
        if (p.type.is_const_cstr) {
            cpp << "        const char* " << vname << " = str_" << vname << ".c_str();\n";
        } else {
            cpp << "        const std::string& " << vname << " = str_" << vname << ";\n";
        }
    } else if (p.type.huam_type == "Bytes") {
        cpp << "        const uint8_t* ptr_" << vname << " = nullptr; size_t len_" << vname << " = 0;\n"
            << "        if (!api->as_bytes(env, args[" << arg_idx << "], &ptr_" << vname << ", &len_" << vname << ")) return api->abort_error(env, \"expected Bytes\");\n"
            << "        std::vector<uint8_t> " << vname << "(ptr_" << vname << ", ptr_" << vname << " + len_" << vname << ");\n";
    } else if (p.type.huam_type == "[]int") {
        cpp << "        size_t n_" << vname << " = 0;\n"
            << "        if (!api->slice_len(env, args[" << arg_idx << "], &n_" << vname << ")) return api->abort_error(env, \"expected []int\");\n";
        if (p.type.cpp_storage == "std::vector<int64_t>") {
            cpp << "        std::vector<int64_t> " << vname << "(n_" << vname << ");\n"
                << "        if (n_" << vname << " > 0) {\n"
                << "            if (HUA_API_HAS_BULK_SLICE(api)) {\n"
                << "                if (!api->slice_copy_ints(env, args[" << arg_idx << "], " << vname << ".data(), n_" << vname << ", &n_" << vname << ")) return api->abort_error(env, \"expected int\");\n"
                << "            } else {\n"
                << "                for (size_t i = 0; i < n_" << vname << "; ++i) {\n"
                << "                    hua_value el = nullptr; int64_t iv = 0;\n"
                << "                    if (!api->slice_get(env, args[" << arg_idx << "], i, &el) || !api->as_int(env, el, &iv)) return api->abort_error(env, \"expected int\");\n"
                << "                    " << vname << "[i] = iv;\n"
                << "                }\n"
                << "            }\n"
                << "        }\n";
        } else {
            cpp << "        " << p.type.cpp_storage << " " << vname << "(n_" << vname << ");\n"
                << "        if (n_" << vname << " > 0) {\n"
                << "            if (HUA_API_HAS_BULK_SLICE(api)) {\n"
                << "                std::vector<int64_t> tmp_" << vname << "(n_" << vname << ");\n"
                << "                if (!api->slice_copy_ints(env, args[" << arg_idx << "], tmp_" << vname << ".data(), n_" << vname << ", &n_" << vname << ")) return api->abort_error(env, \"expected int\");\n"
                << "                for (size_t i = 0; i < n_" << vname << "; ++i) " << vname << "[i] = static_cast<" << p.type.cpp_storage << "::value_type>(tmp_" << vname << "[i]);\n"
                << "            } else {\n"
                << "                for (size_t i = 0; i < n_" << vname << "; ++i) {\n"
                << "                    hua_value el = nullptr; int64_t iv = 0;\n"
                << "                    if (!api->slice_get(env, args[" << arg_idx << "], i, &el) || !api->as_int(env, el, &iv)) return api->abort_error(env, \"expected int\");\n"
                << "                    " << vname << "[i] = static_cast<" << p.type.cpp_storage << "::value_type>(iv);\n"
                << "                }\n"
                << "            }\n"
                << "        }\n";
        }
    } else if (p.type.huam_type == "[]float") {
        cpp << "        size_t n_" << vname << " = 0;\n"
            << "        if (!api->slice_len(env, args[" << arg_idx << "], &n_" << vname << ")) return api->abort_error(env, \"expected []float\");\n";
        if (p.type.cpp_storage == "std::vector<double>") {
            cpp << "        std::vector<double> " << vname << "(n_" << vname << ");\n"
                << "        if (n_" << vname << " > 0) {\n"
                << "            if (HUA_API_HAS_BULK_SLICE(api)) {\n"
                << "                if (!api->slice_copy_floats(env, args[" << arg_idx << "], " << vname << ".data(), n_" << vname << ", &n_" << vname << ")) return api->abort_error(env, \"expected float\");\n"
                << "            } else {\n"
                << "                for (size_t i = 0; i < n_" << vname << "; ++i) {\n"
                << "                    hua_value el = nullptr; double dv = 0.0;\n"
                << "                    if (!api->slice_get(env, args[" << arg_idx << "], i, &el) || !api->as_float(env, el, &dv)) return api->abort_error(env, \"expected float\");\n"
                << "                    " << vname << "[i] = dv;\n"
                << "                }\n"
                << "            }\n"
                << "        }\n";
        } else {
            cpp << "        " << p.type.cpp_storage << " " << vname << "(n_" << vname << ");\n"
                << "        if (n_" << vname << " > 0) {\n"
                << "            if (HUA_API_HAS_BULK_SLICE(api)) {\n"
                << "                std::vector<double> tmp_" << vname << "(n_" << vname << ");\n"
                << "                if (!api->slice_copy_floats(env, args[" << arg_idx << "], tmp_" << vname << ".data(), n_" << vname << ", &n_" << vname << ")) return api->abort_error(env, \"expected float\");\n"
                << "                for (size_t i = 0; i < n_" << vname << "; ++i) " << vname << "[i] = static_cast<" << p.type.cpp_storage << "::value_type>(tmp_" << vname << "[i]);\n"
                << "            } else {\n"
                << "                for (size_t i = 0; i < n_" << vname << "; ++i) {\n"
                << "                    hua_value el = nullptr; double dv = 0.0;\n"
                << "                    if (!api->slice_get(env, args[" << arg_idx << "], i, &el) || !api->as_float(env, el, &dv)) return api->abort_error(env, \"expected float\");\n"
                << "                    " << vname << "[i] = static_cast<" << p.type.cpp_storage << "::value_type>(dv);\n"
                << "                }\n"
                << "            }\n"
                << "        }\n";
        }
    } else if (p.type.huam_type == "[]string") {
        cpp << "        size_t n_" << vname << " = 0;\n"
            << "        if (!api->slice_len(env, args[" << arg_idx << "], &n_" << vname << ")) return api->abort_error(env, \"expected []string\");\n"
            << "        std::vector<std::string> " << vname << "; " << vname << ".reserve(n_" << vname << ");\n"
            << "        for (size_t i = 0; i < n_" << vname << "; ++i) {\n"
            << "            hua_value el = nullptr; const char* sp = nullptr; size_t sl = 0;\n"
            << "            if (!api->slice_get(env, args[" << arg_idx << "], i, &el) || !api->as_string(env, el, &sp, &sl)) return api->abort_error(env, \"expected string\");\n"
            << "            " << vname << ".emplace_back(sp ? sp : \"\", sl);\n"
            << "        }\n";
    } else if (p.type.huam_type == "CStruct") {
        cpp << "        " << p.type.cpp_storage << " val_" << vname << "{};\n"
            << "        if (!HUA_API_HAS_CSTRUCT(api) || !api->cstruct_read(env, args[" << arg_idx << "], "
            << p.type.cstruct_hash << "ULL, &val_" << vname << ", sizeof(val_" << vname << ")))\n"
            << "            return api->abort_error(env, \"@repr(C) struct layout mismatch\");\n";
        if (p.type.is_const_ptr_cstruct) {
            cpp << "        const auto* " << vname << " = &val_" << vname << ";\n";
        } else {
            cpp << "        auto& " << vname << " = val_" << vname << ";\n";
        }
    } else if (p.type.huam_type == "NativeHandle") {
        uint32_t tag = 1;
        for (const auto& [k, v] : class_tags) {
            if (k == p.type.class_name || k.ends_with("::" + p.type.class_name)) { tag = v; break; }
        }
        bool pass_by_ptr = p.raw_qual.find('*') != std::string::npos;
        std::string cls_type = p.type.cpp_storage; // `QualClass*`
        cpp << "        void* raw_ptr_" << vname << " = nullptr;\n"
            << "        int st_" << vname << " = api->handle_get(env, args[" << arg_idx << "], " << tag << "u, &raw_ptr_" << vname << ");\n"
            << "        if (st_" << vname << " != HUA_HANDLE_OK || !raw_ptr_" << vname << ")\n"
            << "            return api->err_value(env, " << json_escape(domain) << ", \"ClosedOrInvalidHandle\", \"C++ object handle is closed or invalid\", \"c++\", 0, 0);\n";
        if (pass_by_ptr) {
            cpp << "        auto " << vname << " = static_cast<" << cls_type << ">(raw_ptr_" << vname << ");\n";
        } else {
            cpp << "        auto& " << vname << " = *static_cast<" << cls_type << ">(raw_ptr_" << vname << ");\n";
        }
    }
}

void emit_cpp_return_pack(std::ostringstream& cpp, const MappedType& ret, const std::string& call_expr,
                          const std::map<std::string, uint32_t>& class_tags) {
    if (ret.huam_type == "void") {
        cpp << "        " << call_expr << ";\n"
            << "        return api->ok_void(env);\n";
    } else if (ret.huam_type == "bool") {
        cpp << "        bool res = static_cast<bool>(" << call_expr << ");\n"
            << "        return api->ok_value(env, api->boolean(env, res ? 1 : 0));\n";
    } else if (ret.huam_type == "int") {
        cpp << "        int64_t res = static_cast<int64_t>(" << call_expr << ");\n"
            << "        return api->ok_value(env, api->integer(env, res));\n";
    } else if (ret.huam_type == "float") {
        cpp << "        double res = static_cast<double>(" << call_expr << ");\n"
            << "        return api->ok_value(env, api->floating(env, res));\n";
    } else if (ret.huam_type == "string") {
        cpp << "        std::string res(" << call_expr << ");\n"
            << "        return api->ok_value(env, api->string(env, res.data(), res.size()));\n";
    } else if (ret.huam_type == "Bytes") {
        cpp << "        auto res = " << call_expr << ";\n"
            << "        uint8_t* dst = nullptr;\n"
            << "        hua_value out = api->bytes_uninit(env, res.size(), &dst);\n"
            << "        if (!out) return nullptr;\n"
            << "        if (!res.empty() && dst) std::memcpy(dst, res.data(), res.size());\n"
            << "        return api->ok_value(env, out);\n";
    } else if (ret.huam_type == "[]int") {
        cpp << "        auto res = " << call_expr << ";\n"
            << "        std::vector<int64_t> tmp; tmp.reserve(res.size());\n"
            << "        for (const auto& item : res) tmp.push_back(static_cast<int64_t>(item));\n"
            << "        return api->ok_value(env, api->slice_ints_new(env, tmp.data(), tmp.size()));\n";
    } else if (ret.huam_type == "[]float") {
        cpp << "        auto res = " << call_expr << ";\n"
            << "        std::vector<double> tmp; tmp.reserve(res.size());\n"
            << "        for (const auto& item : res) tmp.push_back(static_cast<double>(item));\n"
            << "        return api->ok_value(env, api->slice_floats_new(env, tmp.data(), tmp.size()));\n";
    } else if (ret.huam_type == "[]string") {
        cpp << "        auto res = " << call_expr << ";\n"
            << "        std::vector<hua_value> tmp; tmp.reserve(res.size());\n"
            << "        for (const auto& item : res) tmp.push_back(api->string(env, item.data(), item.size()));\n"
            << "        return api->ok_value(env, api->slice_new(env, \"string\", tmp.data(), tmp.size()));\n";
    } else if (ret.huam_type == "CStruct") {
        cpp << "        " << ret.cpp_storage << " res = " << call_expr << ";\n"
            << "        if (!HUA_API_HAS_CSTRUCT(api)) return api->abort_error(env, \"host lacks @repr(C) cstruct ABI\");\n"
            << "        return api->ok_value(env, api->cstruct_new(env, " << ret.cstruct_hash << "ULL, &res, sizeof(res)));\n";
    } else if (ret.huam_type == "NativeHandle") {
        uint32_t tag = 1;
        for (const auto& [k, v] : class_tags) {
            if (k == ret.class_name || k.ends_with("::" + ret.class_name)) { tag = v; break; }
        }
        cpp << "        auto* ptr = " << call_expr << ";\n"
            << "        if (!ptr) return api->err_value(env, \"cpp\", \"NullPointer\", \"C++ function returned nullptr\", \"c++\", 0, 0);\n"
            << "        return api->ok_value(env, api->handle_new(env, " << tag << "u, ptr, dtor_tag_" << tag << "));\n";
    }
}

int bind_cpp_package(const fs::path& header_in,
                     const std::string& pkg_name_in,
                     const fs::path& out_dir,
                     const std::vector<std::string>& libs,
                     const std::vector<std::string>& include_dirs,
                     const std::vector<std::string>& extra_sources,
                     const std::string& filter_ns,
                     const fs::path& root,
                     std::ostream& out,
                     std::ostream& err) {
    std::error_code ec;
    if (!fs::is_regular_file(header_in, ec)) {
        err << "error[E7005]: C/C++ header not found: " << to_utf8(header_in) << "\n";
        return 1;
    }
    fs::path abs_header = fs::canonical(header_in, ec);
    std::string pkg_name = pkg_name_in.empty()
        ? sanitize_ident(to_utf8(abs_header.stem()), "_pkg")
        : sanitize_ident(pkg_name_in, "_pkg");

    fs::path clang = find_clang_cxx(root);
    fs::path hua_inc = find_hua_include_dir(root);

    std::string ast_cmd = shell_quote(to_utf8(clang)) +
        " -x c++ -std=c++20 -Xclang -skip-function-bodies -Xclang -ast-dump=json -fsyntax-only";
    for (const auto& inc : include_dirs) {
        ast_cmd += " -I" + shell_quote(inc);
    }
    ast_cmd += " -I" + shell_quote(to_utf8(abs_header.parent_path()));
    ast_cmd += " " + shell_quote(to_utf8(abs_header));

    int ast_rc = 0;
    std::string filtered_json = stream_filter_clang_ast(ast_cmd, to_utf8(abs_header.filename()), ast_rc);
    if (ast_rc != 0) {
        err << "error[E7005]: Clang failed to parse C/C++ header `" << to_utf8(abs_header) << "`\n";
        return 1;
    }

    Value ast_val;
    try {
        ast_val = json_decode(filtered_json);
    } catch (const std::exception& ex) {
        err << "error[E7005]: failed to decode filtered Clang AST JSON: " << ex.what() << "\n";
        return 1;
    }
    const JsonData* ast_root = extract_json(ast_val);
    const auto* top_arr = ast_root ? j_arr(ast_root) : nullptr;
    if (!top_arr) {
        err << "error[E7005]: empty Clang AST array\n";
        return 1;
    }

    std::vector<CppClassInfo> all_records;
    std::map<std::string, uint32_t> record_seen;
    std::vector<const JsonData*> all_record_nodes;
    std::vector<std::pair<std::string, const JsonData*>> func_nodes;
    std::vector<CppConst> consts;

    for (const auto& item : *top_arr) {
        collect_cpp_decls(item.get(), "", filter_ns, all_records, record_seen, all_record_nodes, func_nodes, consts);
    }

    // Partition collected records into POD `@repr(C)` value structs vs opaque `NativeHandle` classes.
    std::vector<CppPodStruct> pod_list;
    std::map<std::string, CppPodStruct> pod_structs;
    std::map<std::string, CppPodStruct> pod_by_hua_name;
    std::vector<CppClassInfo> classes;
    std::map<std::string, uint32_t> class_tags;
    std::vector<const JsonData*> class_nodes;

    auto try_classify_pod = [&](const CppClassInfo& rec, const JsonData* cnode, CppPodStruct& out_pod) -> bool {
        if (j_str(cnode, "tagUsed") == "union") return false;
        if (const auto* bases = j_arr(cnode, "bases"); bases && !bases->empty()) return false;
        std::string cur_access = (j_str(cnode, "tagUsed") == "struct") ? "public" : "private";
        const auto* inner = j_arr(cnode, "inner");
        if (!inner) return false;

        std::vector<std::pair<std::string, std::string>> fields;
        std::set<std::string> seen_fnames;
        for (const auto& m_ptr : *inner) {
            const JsonData* m = m_ptr.get();
            std::string mkind = j_str(m, "kind");
            if (mkind == "AccessSpecDecl") {
                cur_access = j_str(m, "access");
                continue;
            }
            if (j_bool(m, "isImplicit")) continue;
            if (mkind == "CXXConstructorDecl" || mkind == "CXXDestructorDecl" || mkind == "CXXMethodDecl" ||
                mkind == "FunctionTemplateDecl" || mkind == "FriendDecl") {
                return false;
            }
            if (mkind == "FieldDecl") {
                if (cur_access != "public" || j_bool(m, "isBitfield")) return false;
                std::string fname = sanitize_ident(j_str(m, "name"), "_f");
                if (fname.empty() || !seen_fnames.insert(fname).second) return false;
                const JsonData* tnode = j_obj_get(m, "type");
                std::string qt = j_str(tnode, "qualType");
                std::string mapped = map_cpp_pod_field_type(qt, pod_structs);
                if (mapped.empty()) {
                    std::string dqt = j_str(tnode, "desugaredQualType");
                    if (!dqt.empty()) mapped = map_cpp_pod_field_type(dqt, pod_structs);
                }
                if (mapped.empty()) return false;
                fields.emplace_back(fname, mapped);
            }
        }
        if (fields.empty()) return false;

        std::string h_name = sanitize_ident(rec.short_name, "_Struct");
        auto lookup_cb = +[](const std::string& tname, void* ud) -> const CStructLayout* {
            const auto* mp = static_cast<const std::map<std::string, CppPodStruct>*>(ud);
            auto it = mp->find(tname);
            return (it != mp->end() && it->second.layout) ? it->second.layout.get() : nullptr;
        };
        auto layout = compute_c_struct_layout(h_name, fields, lookup_cb, &pod_by_hua_name, nullptr);
        if (!layout) return false;

        out_pod.qual_name = rec.qual_name;
        out_pod.short_name = rec.short_name;
        out_pod.hua_name = h_name;
        out_pod.fields = std::move(fields);
        out_pod.layout = std::move(layout);
        return true;
    };

    for (size_t ri = 0; ri < all_records.size(); ++ri) {
        CppPodStruct pod;
        if (try_classify_pod(all_records[ri], all_record_nodes[ri], pod)) {
            pod_by_hua_name[pod.hua_name] = pod;
            pod_structs[pod.qual_name] = pod;
            pod_list.push_back(std::move(pod));
        } else {
            uint32_t tag = static_cast<uint32_t>(classes.size() + 1);
            class_tags[all_records[ri].qual_name] = tag;
            classes.push_back({all_records[ri].qual_name, all_records[ri].short_name, tag});
            class_nodes.push_back(all_record_nodes[ri]);
        }
    }

    std::vector<CppFunc> bound_funcs;
    std::set<std::string> huam_names;
    std::map<std::string, int> overload_counts;

    auto unique_name = [&](const std::string& base) {
        int& cnt = overload_counts[base];
        ++cnt;
        return cnt == 1 ? base : (base + "_" + std::to_string(cnt));
    };

    auto parse_params = [&](const JsonData* fn_node, std::vector<CppParam>& out_params) -> bool {
        if (const auto* inner = j_arr(fn_node, "inner")) {
            int idx = 0;
            for (const auto& child : *inner) {
                if (j_str(child.get(), "kind") != "ParmVarDecl") continue;
                std::string p_raw = j_str(j_obj_get(child.get(), "type"), "qualType");
                auto mapped = map_cpp_type(p_raw, class_tags, pod_structs, false, true);
                if (!mapped.valid) return false;
                std::string pname = j_str(child.get(), "name");
                if (pname.empty()) pname = "arg" + std::to_string(idx);
                pname = sanitize_ident(pname, "_arg");
                ++idx;
                out_params.push_back({pname, mapped, p_raw});
            }
        }
        return true;
    };

    // Extract constructors and methods for each C++ class
    for (size_t ci = 0; ci < classes.size(); ++ci) {
        const auto& cinfo = classes[ci];
        const JsonData* cnode = class_nodes[ci];
        std::string cur_access = (j_str(cnode, "tagUsed") == "struct") ? "public" : "private";
        bool has_explicit_ctor = false;

        if (const auto* inner = j_arr(cnode, "inner")) {
            for (const auto& member_ptr : *inner) {
                const JsonData* m = member_ptr.get();
                std::string mkind = j_str(m, "kind");
                if (mkind == "AccessSpecDecl") {
                    cur_access = j_str(m, "access");
                    continue;
                }
                if (j_bool(m, "isImplicit")) continue;
                if (mkind == "CXXConstructorDecl") has_explicit_ctor = true;
                if (cur_access != "public") continue;

                if (mkind == "CXXConstructorDecl") {
                    std::vector<CppParam> params;
                    if (!parse_params(m, params)) continue;
                    std::string h_name = unique_name("new_" + sanitize_ident(cinfo.short_name, "_Type"));
                    std::string hm_name = sanitize_ident("ctor_" + h_name, "_fn");
                    huam_names.insert(hm_name);
                    MappedType ret{true, sanitize_ident(cinfo.short_name, "_Type"), "NativeHandle", cinfo.qual_name + "*", cinfo.short_name, false};
                    bound_funcs.push_back({h_name, hm_name, "new " + cinfo.qual_name, true, false, false,
                                           cinfo.qual_name, cinfo.short_name, cinfo.tag, std::move(params), ret});
                } else if (mkind == "CXXMethodDecl") {
                    std::string mname = j_str(m, "name");
                    if (mname.empty() || mname.starts_with("_") || mname.starts_with("operator")) continue;
                    bool is_static = (j_str(m, "storageClass") == "static");
                    std::string fn_qt = j_str(j_obj_get(m, "type"), "qualType");
                    auto ret = map_cpp_type(extract_return_qual_type(fn_qt), class_tags, pod_structs, true, false);
                    if (!ret.valid) continue;
                    std::vector<CppParam> params;
                    if (!parse_params(m, params)) continue;
                    std::string clean_m = sanitize_ident(mname, "_fn");
                    if (clean_m == "close") clean_m = "close_method";
                    if (is_static) {
                        std::string h_name = unique_name(sanitize_ident(cinfo.short_name + "_" + mname, "_fn"));
                        std::string hm_name = "static_" + h_name;
                        huam_names.insert(hm_name);
                        bound_funcs.push_back({h_name, hm_name, cinfo.qual_name + "::" + mname, false, false, true,
                                               cinfo.qual_name, cinfo.short_name, cinfo.tag, std::move(params), ret});
                    } else {
                        std::string h_name = unique_name(sanitize_ident(cinfo.short_name, "_Type") + "." + clean_m);
                        // Extract actual method suffix after `.`
                        auto dot = h_name.find('.');
                        std::string method_ident = h_name.substr(dot + 1);
                        std::string hm_name = sanitize_ident("m_" + cinfo.short_name + "_" + method_ident, "_fn");
                        huam_names.insert(hm_name);
                        bound_funcs.push_back({h_name, hm_name, mname, false, true, false,
                                               cinfo.qual_name, cinfo.short_name, cinfo.tag, std::move(params), ret});
                    }
                }
            }
        }
        if (!has_explicit_ctor) {
            std::string h_name = unique_name("new_" + sanitize_ident(cinfo.short_name, "_Type"));
            std::string hm_name = sanitize_ident("ctor_" + h_name, "_fn");
            huam_names.insert(hm_name);
            MappedType ret{true, sanitize_ident(cinfo.short_name, "_Type"), "NativeHandle", cinfo.qual_name + "*", cinfo.short_name, false};
            bound_funcs.push_back({h_name, hm_name, "new " + cinfo.qual_name, true, false, false,
                                   cinfo.qual_name, cinfo.short_name, cinfo.tag, {}, ret});
        }
    }

    // Extract free / namespace functions
    for (const auto& [ns, fnode] : func_nodes) {
        std::string fname = j_str(fnode, "name");
        std::string fn_qt = j_str(j_obj_get(fnode, "type"), "qualType");
        auto ret = map_cpp_type(extract_return_qual_type(fn_qt), class_tags, pod_structs, true, false);
        if (!ret.valid) continue;
        std::vector<CppParam> params;
        if (!parse_params(fnode, params)) continue;
        std::string h_name = unique_name(sanitize_ident(fname, "_fn"));
        std::string hm_name = "fn_" + h_name;
        huam_names.insert(hm_name);
        std::string qual_call = ns.empty() ? fname : (ns + "::" + fname);
        bound_funcs.push_back({h_name, hm_name, qual_call, false, false, false, "", "", 0, std::move(params), ret});
    }

    fs::create_directories(out_dir, ec);

    // Copy header into out_dir/include/ or reference relative path cleanly
    std::string header_include = to_utf8(abs_header);
    std::replace(header_include.begin(), header_include.end(), '\\', '/');

    // 1. Emit `<pkg>_native.huam`
    std::ostringstream huam;
    huam << "HUA_NATIVE 2\n";
    for (const auto& cinfo : classes) {
        huam << "pub fn close_tag_" << cinfo.tag << "(h NativeHandle) Result<void, std.error.Value> {}\n";
    }
    for (const auto& cs : consts) {
        huam << "pub fn const_" << cs.name << "() Result<int, std.error.Value> {}\n";
    }
    for (const auto& fn : bound_funcs) {
        huam << "pub fn " << fn.huam_name << "(";
        bool first = true;
        if (fn.is_method) {
            huam << "self_h NativeHandle";
            first = false;
        }
        for (size_t i = 0; i < fn.params.size(); ++i) {
            if (!first) huam << ", ";
            first = false;
            huam << "p" << i << " " << fn.params[i].type.huam_type;
        }
        huam << ") Result<" << fn.ret.huam_type << ", std.error.Value> {}\n";
    }

    // 2. Emit `<pkg>_bridge.cpp`
    std::ostringstream cpp;
    cpp << "// Auto-generated C++ Native ABI v2.2 bridge for `" << pkg_name << "`.\n"
        << "#include \"hua/native.h\"\n"
        << "#include " << json_escape(header_include) << "\n"
        << "#include <cstdint>\n#include <cstring>\n#include <exception>\n#include <string>\n#include <vector>\n\n"
        << "namespace {\n";

    for (const auto& pod : pod_list) {
        cpp << "static_assert(sizeof(" << pod.qual_name << ") == " << pod.layout->size
            << " && alignof(" << pod.qual_name << ") == " << pod.layout->align
            << ", \"Hua @repr(C) layout mismatch for " << pod.qual_name << "\");\n";
    }

    for (const auto& cinfo : classes) {
        cpp << "void dtor_tag_" << cinfo.tag << "(void* p) { delete static_cast<" << cinfo.qual_name << "*>(p); }\n"
            << "hua_value wrap_close_tag_" << cinfo.tag << "(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {\n"
            << "    char err_buf[128]{};\n"
            << "    int st = api->handle_close(env, args[0], " << cinfo.tag << "u, nullptr, err_buf, sizeof(err_buf));\n"
            << "    if (st != HUA_HANDLE_OK) return api->err_value(env, " << json_escape(pkg_name) << ", \"InvalidHandle\", \"failed to close C++ handle\", \"c++\", 0, 0);\n"
            << "    return api->ok_void(env);\n"
            << "}\n";
    }

    for (const auto& cs : consts) {
        cpp << "hua_value wrap_const_" << cs.name << "(const hua_api_v2* api, hua_env env, const hua_value*, uint32_t) {\n"
            << "    return api->ok_value(env, api->integer(env, " << cs.cpp_expr << "));\n"
            << "}\n";
    }

    for (const auto& fn : bound_funcs) {
        cpp << "hua_value wrap_" << fn.huam_name << "(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {\n"
            << "    (void)args;\n"
            << "    try {\n";
        size_t offset = 0;
        if (fn.is_method) {
            cpp << "        void* self_raw = nullptr;\n"
                << "        if (api->handle_get(env, args[0], " << fn.owner_tag << "u, &self_raw) != HUA_HANDLE_OK || !self_raw)\n"
                << "            return api->err_value(env, " << json_escape(pkg_name) << ", \"ClosedOrInvalidHandle\", \"C++ instance handle is closed or invalid\", \"c++\", 0, 0);\n"
                << "        auto* self_ptr = static_cast<" << fn.owner_class_qual << "*>(self_raw);\n";
            offset = 1;
        }
        for (size_t i = 0; i < fn.params.size(); ++i) {
            emit_cpp_arg_unpack(cpp, i + offset, fn.params[i], pkg_name, class_tags);
        }
        std::string arg_list;
        for (size_t i = 0; i < fn.params.size(); ++i) {
            if (i) arg_list += ", ";
            arg_list += "arg_" + std::to_string(i + offset);
        }
        std::string call_expr;
        if (fn.is_method) call_expr = "self_ptr->" + fn.cpp_call_target + "(" + arg_list + ")";
        else call_expr = fn.cpp_call_target + "(" + arg_list + ")";
        emit_cpp_return_pack(cpp, fn.ret, call_expr, class_tags);
        cpp << "    } catch (const std::exception& ex) {\n"
            << "        return api->err_value(env, " << json_escape(pkg_name) << ", \"CppException\", ex.what(), \"c++\", 0, 0);\n"
            << "    } catch (...) {\n"
            << "        return api->err_value(env, " << json_escape(pkg_name) << ", \"CppException\", \"unknown C++ exception\", \"c++\", 0, 0);\n"
            << "    }\n"
            << "}\n";
    }

    // Export descriptor table
    int sig_idx = 0;
    std::ostringstream exp_rows;
    const char* p_handle_arr = "P_SINGLE_HANDLE";
    if (!classes.empty()) {
        cpp << "const char* const " << p_handle_arr << "[] = {\"NativeHandle\"};\n";
    }
    for (const auto& cinfo : classes) {
        exp_rows << "    {\"close_tag_" << cinfo.tag << "\", 1, " << p_handle_arr << ", \"Result<void,std.error.Value>\", wrap_close_tag_" << cinfo.tag << "},\n";
    }
    for (const auto& cs : consts) {
        exp_rows << "    {\"const_" << cs.name << "\", 0, nullptr, \"Result<int,std.error.Value>\", wrap_const_" << cs.name << "},\n";
    }
    for (const auto& fn : bound_funcs) {
        std::vector<std::string> ptypes;
        if (fn.is_method) ptypes.push_back("NativeHandle");
        for (const auto& p : fn.params) ptypes.push_back(p.type.huam_type);
        std::string arr_name = "nullptr";
        if (!ptypes.empty()) {
            arr_name = "PSIG_" + std::to_string(++sig_idx);
            cpp << "const char* const " << arr_name << "[] = {";
            for (size_t i = 0; i < ptypes.size(); ++i) {
                if (i) cpp << ", ";
                cpp << json_escape(ptypes[i]);
            }
            cpp << "};\n";
        }
        exp_rows << "    {" << json_escape(fn.huam_name) << ", " << ptypes.size() << ", " << arr_name
                 << ", " << json_escape("Result<" + fn.ret.huam_type + ",std.error.Value>")
                 << ", wrap_" << fn.huam_name << "},\n";
    }

    cpp << "const hua_export_v2 EXPORTS[] = {\n" << exp_rows.str() << "};\n"
        << "const hua_module_v2 MODULE_DESC = {\n"
        << "    HUA_NATIVE_ABI_V2,\n"
        << "    sizeof(hua_module_v2),\n"
        << "    static_cast<uint32_t>(sizeof(EXPORTS) / sizeof(EXPORTS[0])),\n"
        << "    EXPORTS,\n"
        << "};\n"
        << "} // namespace\n\n"
        << "extern \"C\" HUA_MODULE_EXPORT const hua_module_v2* hua_module_entry_v2(void) {\n"
        << "    return &MODULE_DESC;\n"
        << "}\n";

    // 3. Emit `package.hua`
    std::string native_mod = pkg_name + "_native";
    std::ostringstream hua;
    hua << "#**\n"
        << "Auto-generated Hua package binding for C/C++ header `" << to_utf8(abs_header.filename()) << "`.\n"
        << "Generated by `hua pkg bind cpp`.\n"
        << "**#\n\n"
        << "import " << native_mod << " as native\n"
        << "import std.error as error\n\n";

    for (const auto& pod : pod_list) {
        hua << "@repr(C)\n"
            << "pub struct " << pod.hua_name << " {\n";
        for (const auto& [fname, ftype] : pod.fields) {
            hua << "    " << fname << " " << ftype << "\n";
        }
        hua << "}\n\n"
            << "fn _zero_" << pod.hua_name << "() " << pod.hua_name << " {\n"
            << "    return " << pod.hua_name << "{";
        for (size_t fi = 0; fi < pod.fields.size(); ++fi) {
            if (fi) hua << ", ";
            hua << pod.fields[fi].first << ": " << hua_zero_expr_for_pod_type(pod.fields[fi].second, pod_by_hua_name);
        }
        hua << "}\n}\n\n";
    }

    for (const auto& cinfo : classes) {
        std::string h_cls = sanitize_ident(cinfo.short_name, "_Type");
        hua << "pub struct " << h_cls << " {\n    raw NativeHandle\n}\n\n"
            << "pub fn " << h_cls << ".close() Result<void, error.Value> {\n"
            << "    return native.close_tag_" << cinfo.tag << "(self.raw)\n"
            << "}\n\n";
    }

    for (const auto& cs : consts) {
        hua << "pub fn " << cs.name << "() Result<int, error.Value> {\n"
            << "    return native.const_" << cs.name << "()\n"
            << "}\n\n";
    }

    for (const auto& fn : bound_funcs) {
        hua << "pub fn " << fn.hua_name << "(";
        std::set<std::string> seen;
        for (size_t i = 0; i < fn.params.size(); ++i) {
            if (i) hua << ", ";
            std::string pn = fn.params[i].name;
            if (!seen.insert(pn).second) pn += "_" + std::to_string(i);
            hua << pn << " " << fn.params[i].type.hua_type;
        }
        hua << ") Result<" << fn.ret.hua_type << ", error.Value> {\n";

        std::string call = "native." + fn.huam_name + "(";
        bool first = true;
        if (fn.is_method) {
            call += "self.raw";
            first = false;
        }
        seen.clear();
        for (size_t i = 0; i < fn.params.size(); ++i) {
            if (!first) call += ", ";
            first = false;
            std::string pn = fn.params[i].name;
            if (!seen.insert(pn).second) pn += "_" + std::to_string(i);
            if (fn.params[i].type.is_cstruct) call += "cstruct_pack(" + pn + ")";
            else if (!fn.params[i].type.class_name.empty()) call += pn + ".raw";
            else call += pn;
        }
        call += ")";

        if (fn.ret.is_cstruct) {
            hua << "    let raw_cs = " << call << "?\n"
                << "    return cstruct_unpack(_zero_" << fn.ret.hua_type << "(), raw_cs)\n";
        } else if (!fn.ret.class_name.empty()) {
            hua << "    let h = " << call << "?\n"
                << "    return ok(" << fn.ret.hua_type << "{raw: h})\n";
        } else {
            hua << "    return " << call << "\n";
        }
        hua << "}\n\n";
    }

    fs::path bridge_cpp_path = out_dir / (pkg_name + "_bridge.cpp");
    fs::path huam_path = out_dir / (native_mod + ".huam");
#ifdef _WIN32
    std::string lib_file = native_mod + ".dll";
#else
    std::string lib_file = native_mod + ".so";
#endif
    fs::path dylib_path = out_dir / lib_file;

    { std::ofstream f(huam_path, std::ios::binary); f << huam.str(); }
    { std::ofstream f(bridge_cpp_path, std::ios::binary); f << cpp.str(); }
    { std::ofstream f(out_dir / "package.hua", std::ios::binary); f << hua.str(); }

    // 4. Compile `<pkg>_native.dll` / `.so` automatically
    std::string build_cmd = shell_quote(to_utf8(clang)) + " -std=c++20 -O2 -shared";
#ifdef _WIN32
    build_cmd += " -static";
#else
    build_cmd += " -fPIC";
#endif
    build_cmd += " -I" + shell_quote(to_utf8(hua_inc));
    build_cmd += " -I" + shell_quote(to_utf8(abs_header.parent_path()));
    for (const auto& inc : include_dirs) build_cmd += " -I" + shell_quote(inc);
    build_cmd += " " + shell_quote(to_utf8(bridge_cpp_path));
    for (const auto& src : extra_sources) build_cmd += " " + shell_quote(src);
    for (const auto& lib : libs) {
        if (fs::is_regular_file(from_utf8(lib), ec)) build_cmd += " " + shell_quote(lib);
        else build_cmd += " -l" + shell_quote(lib);
    }
    build_cmd += " -o " + shell_quote(to_utf8(dylib_path)) + " 2>&1";

    std::string build_log;
    int brc = run_capture(build_cmd, build_log);
    if (brc != 0) {
        err << "error[E7005]: failed to compile generated C++ bridge `" << to_utf8(bridge_cpp_path) << "`:\n" << build_log << "\n";
        return 1;
    }

    {
        std::ofstream mf(out_dir / "hua.package.json", std::ios::binary);
        mf << "{\n"
           << "  \"schema\": \"hua.package.v1\",\n"
           << "  \"name\": " << json_escape(pkg_name) << ",\n"
           << "  \"version\": \"0.1.0\",\n"
           << "  \"native_libs\": {\n"
           << "    \"windows-x86_64\": [" << json_escape(native_mod + ".dll") << "],\n"
           << "    \"linux-x86_64\": [" << json_escape(native_mod + ".so") << "]\n"
           << "  }\n"
           << "}\n";
    }
    {
        std::ofstream bf(out_dir / "hua.bind.json", std::ios::binary);
        bf << "{\n"
           << "  \"schema\": \"hua.bind.v1\",\n"
           << "  \"kind\": \"cpp\",\n"
           << "  \"header\": " << json_escape(header_include) << ",\n"
           << "  \"package\": " << json_escape(pkg_name) << ",\n"
           << "  \"namespace\": " << json_escape(filter_ns) << ",\n"
           << "  \"libs\": [";
        for (size_t i = 0; i < libs.size(); ++i) { if (i) bf << ", "; bf << json_escape(libs[i]); }
        bf << "],\n  \"includes\": [";
        for (size_t i = 0; i < include_dirs.size(); ++i) { if (i) bf << ", "; bf << json_escape(include_dirs[i]); }
        bf << "],\n  \"sources\": [";
        for (size_t i = 0; i < extra_sources.size(); ++i) { if (i) bf << ", "; bf << json_escape(extra_sources[i]); }
        bf << "]\n}\n";
    }

    out << "Bound C/C++ header `" << to_utf8(abs_header.filename()) << "` -> Hua package `" << pkg_name
        << "` at " << to_utf8(out_dir) << " (" << classes.size() << " classes, "
        << bound_funcs.size() << " functions/methods, " << consts.size() << " enum constants)\n";
    return 0;
}

int refresh_binding(const fs::path& dir, const fs::path& root, std::ostream& out, std::ostream& err) {
    std::error_code ec;
    fs::path bind_file = dir / "hua.bind.json";
    if (!fs::is_regular_file(bind_file, ec)) {
        err << "error[E7005]: missing hua.bind.json in " << to_utf8(dir) << "\n";
        return 1;
    }
    std::ifstream in(bind_file, std::ios::binary);
    std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    Value val = json_decode(content);
    const JsonData* cfg = extract_json(val);
    std::string kind = j_str(cfg, "kind");
    if (kind == "python") {
        return bind_python_package(j_str(cfg, "module"), j_str(cfg, "package"), dir,
                                   j_str(cfg, "venv"), j_str(cfg, "python"), j_str(cfg, "sys_path"), root, out, err);
    }
    if (kind == "cpp") {
        auto read_str_list = [&](const char* key) {
            std::vector<std::string> res;
            if (const auto* arr = j_arr(cfg, key))
                for (const auto& item : *arr) res.push_back(j_str(item.get()));
            return res;
        };
        return bind_cpp_package(from_utf8(j_str(cfg, "header")), j_str(cfg, "package"), dir,
                                read_str_list("libs"), read_str_list("includes"),
                                read_str_list("sources"), j_str(cfg, "namespace"), root, out, err);
    }
    err << "error[E7005]: unknown bind kind `" << kind << "` in hua.bind.json\n";
    return 1;
}

int update_project_manifest_deps(const fs::path& project_dir,
                                 const std::vector<std::pair<std::string, fs::path>>& new_deps,
                                 std::ostream& out,
                                 std::ostream& err) {
    std::error_code ec;
    fs::path canon_proj = fs::weakly_canonical(project_dir, ec);
    if (ec || canon_proj.empty()) {
        err << "error[E7005]: cannot resolve project directory: " << to_utf8(project_dir) << "\n";
        return 1;
    }
    fs::create_directories(canon_proj, ec);
    fs::path manifest_path = canon_proj / "hua.package.json";

    std::string schema = "hua.package.v1";
    std::string name = sanitize_ident(to_utf8(canon_proj.filename()), "app");
    if (name == "std") name = "app";
    std::string version = "0.1.0";
    std::map<std::string, std::string> deps;
    std::map<std::string, std::vector<std::string>> native_libs;

    if (fs::is_regular_file(manifest_path, ec)) {
        std::ifstream in(manifest_path, std::ios::binary);
        std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        Value decoded = json_decode(content);
        const JsonData* root_cfg = extract_json(decoded);
        if (!root_cfg || !std::holds_alternative<JsonData::Object>(root_cfg->data)) {
            err << "error[E7005]: invalid JSON in existing " << to_utf8(manifest_path) << "\n";
            return 1;
        }
        if (auto s = j_str(root_cfg, "schema"); !s.empty()) schema = s;
        if (auto n = j_str(root_cfg, "name"); !n.empty()) name = n;
        if (auto v = j_str(root_cfg, "version"); !v.empty()) version = v;
        for (const char* dkey : {"deps", "dependencies"}) {
            if (const JsonData* dnode = j_obj_get(root_cfg, dkey)) {
                if (const auto* dobj = std::get_if<JsonData::Object>(&dnode->data)) {
                    for (const auto& [k, v] : *dobj) {
                        if (auto ps = j_str(v.get()); !ps.empty()) deps[k] = ps;
                    }
                }
            }
        }
        if (const JsonData* lnode = j_obj_get(root_cfg, "native_libs")) {
            if (const auto* lobj = std::get_if<JsonData::Object>(&lnode->data)) {
                for (const auto& [plat, arr_node] : *lobj) {
                    if (const auto* arr = j_arr(arr_node.get())) {
                        std::vector<std::string> items;
                        for (const auto& item : *arr) {
                            if (auto s = j_str(item.get()); !s.empty()) items.push_back(s);
                        }
                        native_libs[plat] = std::move(items);
                    }
                }
            }
        }
    }

    for (const auto& [dep_name, dep_dir] : new_deps) {
        if (name == dep_name) name += "_app";
        fs::path canon_dep = fs::weakly_canonical(dep_dir, ec);
        if (ec || canon_dep.empty()) {
            err << "error[E7005]: cannot resolve bound package path: " << to_utf8(dep_dir) << "\n";
            return 1;
        }
        fs::path rel = canon_dep.lexically_relative(canon_proj);
        auto rel_u8 = rel.generic_u8string();
        std::string rel_s(rel_u8.begin(), rel_u8.end());
        while (rel_s.size() > 1 && rel_s.back() == '/') rel_s.pop_back();
        if (rel_s.empty() || rel_s == "." || rel_s.find(':') != std::string::npos || rel_s.front() == '/') {
            err << "error[E7005]: cannot express `" << to_utf8(canon_dep) << "` as a relative slash path from `"
                << to_utf8(canon_proj) << "`\n";
            return 1;
        }
        deps[dep_name] = rel_s;
    }

    std::ostringstream mf;
    mf << "{\n"
       << "  \"schema\": " << json_escape(schema) << ",\n"
       << "  \"name\": " << json_escape(name) << ",\n"
       << "  \"version\": " << json_escape(version);
    if (!deps.empty()) {
        mf << ",\n  \"deps\": {\n";
        size_t idx = 0;
        for (const auto& [k, v] : deps) {
            mf << "    " << json_escape(k) << ": " << json_escape(v)
               << (++idx < deps.size() ? "," : "") << "\n";
        }
        mf << "  }";
    }
    if (!native_libs.empty()) {
        mf << ",\n  \"native_libs\": {\n";
        size_t pidx = 0;
        for (const auto& [plat, items] : native_libs) {
            mf << "    " << json_escape(plat) << ": [";
            for (size_t i = 0; i < items.size(); ++i) {
                if (i) mf << ", ";
                mf << json_escape(items[i]);
            }
            mf << "]" << (++pidx < native_libs.size() ? "," : "") << "\n";
        }
        mf << "  }";
    }
    mf << "\n}\n";

    fs::path tmp_path = canon_proj / "hua.package.json.tmp";
    {
        std::ofstream tf(tmp_path, std::ios::binary | std::ios::trunc);
        tf << mf.str();
        tf.flush();
        if (!tf) {
            err << "error[E7005]: failed to write " << to_utf8(tmp_path) << "\n";
            return 1;
        }
    }
    fs::rename(tmp_path, manifest_path, ec);
    if (ec) {
        ec.clear();
        fs::copy_file(tmp_path, manifest_path, fs::copy_options::overwrite_existing, ec);
        fs::remove(tmp_path, ec);
        if (ec) {
            err << "error[E7005]: failed to update " << to_utf8(manifest_path) << "\n";
            return 1;
        }
    }
    out << "Updated `" << to_utf8(manifest_path) << "` with dependency";
    for (const auto& [dep_name, _] : new_deps) out << " `" << dep_name << "`";
    out << "\n";
    return 0;
}

} // namespace

int pkg_bind_command(const std::vector<std::string>& args,
                     const fs::path& exe_path,
                     std::ostream& out,
                     std::ostream& err) {
    if (args.empty()) {
        err << "usage:\n"
            << "  hua pkg bind python <module> [-o <dir>] [--name <pkg>] [--venv <dir>] [--sys-path <dir>] [--add] [--project <dir>]\n"
            << "  hua pkg bind cpp <header.h/.hpp> [-o <dir>] [--name <pkg>] [--lib <lib>] [-I <inc>] [--source <src.cpp>] [--namespace <ns>] [--add] [--project <dir>]\n"
            << "  hua pkg bind --refresh [<dir>]\n";
        return 1;
    }
    fs::path root = find_repo_or_sdk_root(exe_path);

    if (args[0] == "--refresh") {
        fs::path dir = args.size() >= 2 ? from_utf8(args[1]) : fs::current_path();
        return refresh_binding(dir, root, out, err);
    }

    std::string mode = args[0];
    if ((mode != "python" && mode != "cpp") || args.size() < 2) {
        err << "error[E7005]: expected `hua pkg bind python <module>` or `hua pkg bind cpp <header>`\n";
        return 1;
    }

    std::string target = args[1];
    std::string pkg_name;
    fs::path out_dir;
    fs::path project_dir = fs::current_path();
    bool auto_add = false;
    std::string venv_dir, py_exe, extra_sys_path, filter_ns;
    std::vector<std::string> libs, includes, sources;

    for (size_t i = 2; i < args.size(); ++i) {
        const auto& a = args[i];
        auto next_val = [&]() -> std::string {
            return (i + 1 < args.size()) ? args[++i] : "";
        };
        if (a == "-o" || a == "--out") out_dir = from_utf8(next_val());
        else if (a == "--name") pkg_name = next_val();
        else if (a == "--add") auto_add = true;
        else if (a == "--project") project_dir = from_utf8(next_val());
        else if (a == "--venv") venv_dir = next_val();
        else if (a == "--python") py_exe = next_val();
        else if (a == "--sys-path") extra_sys_path = next_val();
        else if (a == "--namespace") filter_ns = next_val();
        else if (a == "--lib" || a == "-l") libs.push_back(next_val());
        else if (a == "--source") sources.push_back(next_val());
        else if (a == "-I" || a == "--include") includes.push_back(next_val());
        else if (a.starts_with("-I") && a.size() > 2) includes.push_back(a.substr(2));
        else if (a.starts_with("-l") && a.size() > 2) libs.push_back(a.substr(2));
        else {
            err << "error[E7005]: unrecognized `hua pkg bind` option: " << a << "\n";
            return 1;
        }
    }

    if (mode == "python") {
        std::string def_name = pkg_name.empty() ? ("py_" + sanitize_ident(target)) : sanitize_ident(pkg_name);
        std::string final_name = pkg_name.empty() ? def_name : sanitize_ident(pkg_name, "_pkg");
        if (out_dir.empty()) out_dir = project_dir / "packages" / final_name;
        int rc = bind_python_package(target, final_name, out_dir, venv_dir, py_exe, extra_sys_path, root, out, err);
        if (rc != 0 || !auto_add) return rc;
        std::vector<std::pair<std::string, fs::path>> add_list = {{final_name, out_dir}};
        std::error_code ec;
        fs::path sibling_py = out_dir.parent_path() / "python";
        fs::path vendor_py = out_dir / "vendor" / "python";
        if (fs::is_regular_file(sibling_py / "hua.package.json", ec)) {
            add_list.emplace_back("python", sibling_py);
        } else if (fs::is_regular_file(vendor_py / "hua.package.json", ec)) {
            add_list.emplace_back("python", vendor_py);
        } else if (auto src_py = find_python_pkg_source(root); !src_py.empty()) {
            add_list.emplace_back("python", src_py);
        }
        return update_project_manifest_deps(project_dir, add_list, out, err);
    } else {
        fs::path hp = from_utf8(target);
        std::string def_name = pkg_name.empty() ? sanitize_ident(to_utf8(hp.stem())) : sanitize_ident(pkg_name);
        if (out_dir.empty()) out_dir = project_dir / "packages" / def_name;
        int rc = bind_cpp_package(hp, def_name, out_dir, libs, includes, sources, filter_ns, root, out, err);
        if (rc != 0 || !auto_add) return rc;
        return update_project_manifest_deps(project_dir, {{def_name, out_dir}}, out, err);
    }
}

} // namespace hua
