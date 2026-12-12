#include "hua/native.h"
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace fs = std::filesystem;

namespace {

constexpr uint32_t TAG_PYOBJ = 1u;
using PyObj = void*;
using PySsize = intptr_t;

struct PyApi {
#ifdef _WIN32
    HMODULE lib{};
#else
    void* lib{};
#endif
    int (*IsInitialized)(){};
    void (*InitializeEx)(int){};
    void* (*SaveThread)(){};
    int (*GILState_Ensure)(){};
    void (*GILState_Release)(int){};
    const char* (*GetVersion)(){};

    void (*IncRef)(PyObj){};
    void (*DecRef)(PyObj){};

    PyObj (*Import_ImportModule)(const char*){};
    PyObj (*Sys_GetObject)(const char*){};

    PyObj (*Object_GetAttrString)(PyObj, const char*){};
    int (*Object_SetAttrString)(PyObj, const char*, PyObj){};
    int (*Object_HasAttrString)(PyObj, const char*){};
    PyObj (*Object_GetItem)(PyObj, PyObj){};
    int (*Object_SetItem)(PyObj, PyObj, PyObj){};
    PySsize (*Object_Length)(PyObj){};
    PyObj (*Object_Call)(PyObj, PyObj, PyObj){};
    PyObj (*Object_Str)(PyObj){};
    int (*Object_IsTrue)(PyObj){};
    PyObj (*Object_Type)(PyObj){};

    PyObj (*Bool_FromLong)(long){};
    PyObj (*Long_FromLongLong)(long long){};
    long long (*Long_AsLongLongAndOverflow)(PyObj, int*){};
    PyObj (*Float_FromDouble)(double){};
    double (*Float_AsDouble)(PyObj){};

    PyObj (*Unicode_FromStringAndSize)(const char*, PySsize){};
    const char* (*Unicode_AsUTF8AndSize)(PyObj, PySsize*){};

    PyObj (*Bytes_FromStringAndSize)(const char*, PySsize){};
    int (*Bytes_AsStringAndSize)(PyObj, char**, PySsize*){};
    PyObj (*Bytes_FromObject)(PyObj){};

    PyObj (*Tuple_New)(PySsize){};
    int (*Tuple_SetItem)(PyObj, PySsize, PyObj){};
    PyObj (*List_New)(PySsize){};
    int (*List_SetItem)(PyObj, PySsize, PyObj){};
    int (*List_Insert)(PyObj, PySsize, PyObj){};
    PyObj (*Dict_New)(){};
    int (*Dict_SetItemString)(PyObj, const char*, PyObj){};
    PyObj (*Object_GetIter)(PyObj){};
    PyObj (*Iter_Next)(PyObj){};

    PyObj (*Err_Occurred)(){};
    void (*Err_Fetch)(PyObj*, PyObj*, PyObj*){};
    void (*Err_NormalizeException)(PyObj*, PyObj*, PyObj*){};
    void (*Err_Clear)(){};
};

struct BridgeState {
    std::mutex mutex;
    bool initialized{};
    std::string loaded_path;
    PyApi py;
    void* saved_thread{};
    PyObj none_obj{};
    PyObj json_loads{};
    PyObj json_dumps{};
    PyObj tb_format_exc{};
    PyObj memoryview_type{};
    std::unordered_set<std::string> added_sys_paths;
};

BridgeState& bridge() {
    static auto* s = new BridgeState();
    return *s;
}

struct GilScope {
    PyApi& py;
    int state{};
    explicit GilScope(PyApi& p) : py(p), state(p.GILState_Ensure()) {}
    ~GilScope() { py.GILState_Release(state); }
};

struct PyRef {
    PyApi& py;
    PyObj p{};
    PyRef(PyApi& api, PyObj obj = nullptr) : py(api), p(obj) {}
    ~PyRef() { if (p) py.DecRef(p); }
    PyRef(const PyRef&) = delete;
    PyRef& operator=(const PyRef&) = delete;
    PyObj release() { auto out = p; p = nullptr; return out; }
};

void destroy_pyobj_handle(void* payload) {
    if (!payload) return;
    auto& b = bridge();
    if (!b.initialized || !b.py.lib) return;
    GilScope gil(b.py);
    b.py.DecRef(payload);
}

template <class Fn>
bool load_sym(PyApi& py, const char* name, Fn& out) {
#ifdef _WIN32
    auto* sym = reinterpret_cast<void*>(GetProcAddress(py.lib, name));
#else
    auto* sym = dlsym(py.lib, name);
#endif
    if (!sym) return false;
    out = reinterpret_cast<Fn>(sym);
    return true;
}

bool bind_all_symbols(PyApi& py, std::string& missing) {
#define BIND_PY_SYM(field, sym_name) \
    if (!load_sym(py, sym_name, py.field)) { missing = sym_name; return false; }
#define BIND_PY(field) BIND_PY_SYM(field, "Py" #field)
    BIND_PY_SYM(IsInitialized, "Py_IsInitialized")
    BIND_PY_SYM(InitializeEx, "Py_InitializeEx")
    BIND_PY_SYM(SaveThread, "PyEval_SaveThread")
    BIND_PY(GILState_Ensure)
    BIND_PY(GILState_Release)
    BIND_PY_SYM(GetVersion, "Py_GetVersion")
    BIND_PY_SYM(IncRef, "Py_IncRef")
    BIND_PY_SYM(DecRef, "Py_DecRef")
    BIND_PY(Import_ImportModule)
    BIND_PY(Sys_GetObject)
    BIND_PY(Object_GetAttrString)
    BIND_PY(Object_SetAttrString)
    BIND_PY(Object_HasAttrString)
    BIND_PY(Object_GetItem)
    BIND_PY(Object_SetItem)
    BIND_PY(Object_Length)
    BIND_PY(Object_Call)
    BIND_PY(Object_Str)
    BIND_PY(Object_IsTrue)
    BIND_PY(Object_Type)
    BIND_PY(Bool_FromLong)
    BIND_PY(Long_FromLongLong)
    BIND_PY(Long_AsLongLongAndOverflow)
    BIND_PY(Float_FromDouble)
    BIND_PY(Float_AsDouble)
    BIND_PY(Unicode_FromStringAndSize)
    BIND_PY(Unicode_AsUTF8AndSize)
    BIND_PY(Bytes_FromStringAndSize)
    BIND_PY(Bytes_AsStringAndSize)
    BIND_PY(Bytes_FromObject)
    BIND_PY(Tuple_New)
    BIND_PY(Tuple_SetItem)
    BIND_PY(List_New)
    BIND_PY(List_SetItem)
    BIND_PY(List_Insert)
    BIND_PY(Dict_New)
    BIND_PY(Dict_SetItemString)
    BIND_PY(Object_GetIter)
    BIND_PY(Iter_Next)
    BIND_PY(Err_Occurred)
    BIND_PY(Err_Fetch)
    BIND_PY(Err_NormalizeException)
    BIND_PY(Err_Clear)
#undef BIND_PY
#undef BIND_PY_SYM
    return true;
}

std::string trim_sv(std::string_view sv) {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n'))
        sv.remove_prefix(1);
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n'))
        sv.remove_suffix(1);
    return std::string(sv);
}

struct VenvDiscovery {
    fs::path base_home;
    std::vector<fs::path> site_packages;
};

void inspect_venv_dir(const fs::path& venv_dir, VenvDiscovery& out) {
    std::error_code ec;
    const auto cfg = venv_dir / "pyvenv.cfg";
    if (!fs::is_regular_file(cfg, ec)) return;
    std::ifstream in(cfg);
    std::string line;
    while (std::getline(in, line)) {
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        auto k = trim_sv(std::string_view(line).substr(0, eq));
        auto v = trim_sv(std::string_view(line).substr(eq + 1));
        if (k == "home" && !v.empty()) {
            out.base_home = fs::path(std::u8string(v.begin(), v.end()));
        }
    }
    const auto win_sp = venv_dir / "Lib" / "site-packages";
    if (fs::is_directory(win_sp, ec)) out.site_packages.push_back(win_sp);
    const auto nix_lib = venv_dir / "lib";
    if (fs::is_directory(nix_lib, ec)) {
        for (const auto& entry : fs::directory_iterator(nix_lib, ec)) {
            const auto sp = entry.path() / "site-packages";
            if (fs::is_directory(sp, ec)) out.site_packages.push_back(sp);
        }
    }
}

std::vector<fs::path> find_python_libraries_in_dir(const fs::path& dir) {
    std::vector<fs::path> candidates;
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return candidates;
#ifdef _WIN32
    for (const char* dll : {"python313.dll", "python312.dll", "python311.dll", "python310.dll", "python39.dll", "python314.dll"}) {
        auto p = dir / dll;
        if (fs::is_regular_file(p, ec)) candidates.push_back(p);
    }
#else
    for (const char* so : {"libpython3.13.so.1.0", "libpython3.12.so.1.0", "libpython3.11.so.1.0",
                           "libpython3.10.so.1.0", "libpython3.12.so", "libpython3.11.so", "libpython3.so"}) {
        for (const auto& sub : {dir, dir / "lib", dir / "lib" / "x86_64-linux-gnu", dir.parent_path() / "lib"}) {
            auto p = sub / so;
            if (fs::is_regular_file(p, ec)) candidates.push_back(p);
        }
    }
#endif
    return candidates;
}

bool discover_and_open_libpython(const std::string& target, PyApi& py, VenvDiscovery& venv, std::string& opened_path, std::string& reason) {
    std::vector<fs::path> lib_candidates;
    std::error_code ec;

    auto add_dir_or_file = [&](const fs::path& p) {
        if (p.empty()) return;
        if (fs::is_regular_file(p, ec)) {
            lib_candidates.push_back(p);
            return;
        }
        if (fs::is_directory(p, ec)) {
            inspect_venv_dir(p, venv);
            if (!venv.base_home.empty()) {
                for (auto& c : find_python_libraries_in_dir(venv.base_home)) lib_candidates.push_back(std::move(c));
                for (auto& c : find_python_libraries_in_dir(venv.base_home.parent_path())) lib_candidates.push_back(std::move(c));
            }
            for (auto& c : find_python_libraries_in_dir(p)) lib_candidates.push_back(std::move(c));
        }
    };

    if (!target.empty()) {
        add_dir_or_file(fs::path(std::u8string(target.begin(), target.end())));
    }
    if (const char* env_dll = std::getenv("HUA_PYTHON_DLL"); env_dll && *env_dll) {
        std::string s(env_dll);
        add_dir_or_file(fs::path(std::u8string(s.begin(), s.end())));
    }
    if (const char* env_venv = std::getenv("VIRTUAL_ENV"); env_venv && *env_venv) {
        std::string s(env_venv);
        add_dir_or_file(fs::path(std::u8string(s.begin(), s.end())));
    }
    if (const char* env_conda = std::getenv("CONDA_PREFIX"); env_conda && *env_conda) {
        std::string s(env_conda);
        add_dir_or_file(fs::path(std::u8string(s.begin(), s.end())));
    }

    // Walk up from current working directory looking for .venv or venv
    auto cwd = fs::current_path(ec);
    for (int depth = 0; !ec && !cwd.empty() && depth < 4; ++depth) {
        if (fs::is_directory(cwd / ".venv", ec)) { add_dir_or_file(cwd / ".venv"); break; }
        if (fs::is_directory(cwd / "venv", ec)) { add_dir_or_file(cwd / "venv"); break; }
        auto parent = cwd.parent_path();
        if (parent == cwd) break;
        cwd = parent;
    }

#ifdef _WIN32
    if (const char* local_app = std::getenv("LOCALAPPDATA"); local_app && *local_app) {
        fs::path py_root = fs::path(local_app) / "Programs" / "Python";
        for (const char* ver : {"Python313", "Python312", "Python311", "Python310", "Python39", "Python314"}) {
            for (auto& c : find_python_libraries_in_dir(py_root / ver)) lib_candidates.push_back(std::move(c));
        }
    }
    if (const char* path_env = std::getenv("PATH"); path_env && *path_env) {
        std::string_view sv(path_env);
        while (!sv.empty()) {
            auto sep = sv.find(';');
            auto part = sv.substr(0, sep);
            if (!part.empty()) {
                fs::path dir(std::u8string(part.begin(), part.end()));
                if (fs::is_regular_file(dir / "python.exe", ec)) {
                    for (auto& c : find_python_libraries_in_dir(dir)) lib_candidates.push_back(std::move(c));
                }
            }
            if (sep == std::string_view::npos) break;
            sv.remove_prefix(sep + 1);
        }
    }
    for (const char* fallback : {"python313.dll", "python312.dll", "python311.dll", "python310.dll"}) {
        lib_candidates.emplace_back(fallback);
    }
#else
    for (const char* fallback : {"libpython3.13.so.1.0", "libpython3.12.so.1.0", "libpython3.11.so.1.0",
                                 "libpython3.10.so.1.0", "libpython3.so"}) {
        lib_candidates.emplace_back(fallback);
    }
#endif

    for (const auto& cand : lib_candidates) {
#ifdef _WIN32
        DWORD flags = cand.is_absolute() ? (LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS) : 0;
        HMODULE h = flags ? LoadLibraryExW(cand.c_str(), nullptr, flags) : LoadLibraryW(cand.c_str());
#else
        void* h = dlopen(cand.c_str(), RTLD_NOW | RTLD_GLOBAL);
#endif
        if (!h) continue;
        py.lib = h;
        std::string missing;
        if (bind_all_symbols(py, missing)) {
            auto u8 = cand.u8string();
            opened_path.assign(u8.begin(), u8.end());
            return true;
        }
#ifdef _WIN32
        FreeLibrary(h);
#else
        dlclose(h);
#endif
        py = PyApi{};
        reason = "missing CPython symbol " + missing;
    }
    if (reason.empty()) reason = "unable to locate CPython 3.9+ shared library (set HUA_PYTHON_DLL or activate a .venv)";
    return false;
}

bool ensure_initialized(const std::string& target, std::string& err_code, std::string& err_msg) {
    auto& b = bridge();
    std::lock_guard<std::mutex> lock(b.mutex);
    if (b.initialized) return true;

    VenvDiscovery venv;
    std::string reason;
    if (!discover_and_open_libpython(target, b.py, venv, b.loaded_path, reason)) {
        err_code = "LibraryNotFound";
        err_msg = reason;
        return false;
    }

    if (!b.py.IsInitialized()) {
        // Pass initsigs=0 so CPython never overwrites Hua's std.signal OS handlers!
        b.py.InitializeEx(0);
    }

    {
        GilScope gil(b.py);
        PyRef builtins(b.py, b.py.Import_ImportModule("builtins"));
        if (!builtins.p) {
            b.py.Err_Clear();
            err_code = "InitError";
            err_msg = "failed to import Python builtins";
            return false;
        }
        b.none_obj = b.py.Object_GetAttrString(builtins.p, "None");
        b.memoryview_type = b.py.Object_GetAttrString(builtins.p, "memoryview");

        PyRef json_mod(b.py, b.py.Import_ImportModule("json"));
        if (json_mod.p) {
            b.json_loads = b.py.Object_GetAttrString(json_mod.p, "loads");
            b.json_dumps = b.py.Object_GetAttrString(json_mod.p, "dumps");
        }
        PyRef tb_mod(b.py, b.py.Import_ImportModule("traceback"));
        if (tb_mod.p) {
            b.tb_format_exc = b.py.Object_GetAttrString(tb_mod.p, "format_exception");
        }
        b.py.Err_Clear();

        // Inject discovered .venv site-packages and cwd into sys.path
        PyObj sys_path = b.py.Sys_GetObject("path");
        if (sys_path) {
            std::error_code ec;
            auto cwd_u8 = fs::current_path(ec).u8string();
            if (!ec) {
                std::string cwd_s(cwd_u8.begin(), cwd_u8.end());
                PyRef p_cwd(b.py, b.py.Unicode_FromStringAndSize(cwd_s.data(), static_cast<PySsize>(cwd_s.size())));
                if (p_cwd.p) b.py.List_Insert(sys_path, 0, p_cwd.p);
            }
            for (const auto& sp : venv.site_packages) {
                auto u8 = sp.u8string();
                std::string s(u8.begin(), u8.end());
                PyRef p_sp(b.py, b.py.Unicode_FromStringAndSize(s.data(), static_cast<PySsize>(s.size())));
                if (p_sp.p) b.py.List_Insert(sys_path, 0, p_sp.p);
            }
            b.py.Err_Clear();
        }
    }

    if (!b.saved_thread) {
        b.saved_thread = b.py.SaveThread();
    }
    b.initialized = true;
    return true;
}

hua_value py_err(const hua_api_v2* api, hua_env env, const char* code, const std::string& msg) {
    return api->err_value(env, "python", code, msg.c_str(), "cpython", 0, 0);
}

hua_value current_py_exception(const hua_api_v2* api, hua_env env, BridgeState& b) {
    auto& py = b.py;
    PyObj t = nullptr, v = nullptr, tb = nullptr;
    py.Err_Fetch(&t, &v, &tb);
    py.Err_NormalizeException(&t, &v, &tb);
    PyRef rt(py, t), rv(py, v), rtb(py, tb);

    std::string exc_name = "PythonError";
    std::string message = "Python exception";

    if (rt.p) {
        PyRef n(py, py.Object_GetAttrString(rt.p, "__name__"));
        if (n.p) {
            PySsize len = 0;
            if (const char* s = py.Unicode_AsUTF8AndSize(n.p, &len); s && len > 0)
                exc_name.assign(s, static_cast<size_t>(len));
        }
        py.Err_Clear();
    }

    if (rv.p) {
        PyRef str_v(py, py.Object_Str(rv.p));
        if (str_v.p) {
            PySsize len = 0;
            if (const char* s = py.Unicode_AsUTF8AndSize(str_v.p, &len); s)
                message.assign(s, static_cast<size_t>(len));
        }
        py.Err_Clear();
    }

    if (b.tb_format_exc && rt.p && rv.p && rtb.p) {
        PyRef args(py, py.Tuple_New(3));
        if (args.p) {
            py.IncRef(rt.p);
            py.IncRef(rv.p);
            py.IncRef(rtb.p);
            py.Tuple_SetItem(args.p, 0, rt.p);
            py.Tuple_SetItem(args.p, 1, rv.p);
            py.Tuple_SetItem(args.p, 2, rtb.p);
            PyRef lines(py, py.Object_Call(b.tb_format_exc, args.p, nullptr));
            if (lines.p) {
                PyRef iter(py, py.Object_GetIter(lines.p));
                if (iter.p) {
                    std::string full_tb;
                    while (PyObj item = py.Iter_Next(iter.p)) {
                        PyRef ri(py, item);
                        PySsize l = 0;
                        if (const char* s = py.Unicode_AsUTF8AndSize(ri.p, &l); s && l > 0)
                            full_tb.append(s, static_cast<size_t>(l));
                    }
                    if (!full_tb.empty()) message = full_tb;
                }
            }
        }
        py.Err_Clear();
    }

    return py_err(api, env, exc_name.c_str(), message);
}

hua_value wrap_pyobj(const hua_api_v2* api, hua_env env, BridgeState& b, PyObj taken_ref) {
    if (!taken_ref) return current_py_exception(api, env, b);
    hua_value h = api->handle_new(env, TAG_PYOBJ, taken_ref, destroy_pyobj_handle);
    if (!h) {
        b.py.DecRef(taken_ref);
        return py_err(api, env, "HandleLimit", "unable to allocate NativeHandle for Python object");
    }
    return api->ok_value(env, h);
}

bool get_pyobj(const hua_api_v2* api, hua_env env, hua_value arg, PyObj& out, hua_value& err_out) {
    void* raw = nullptr;
    int st = api->handle_get(env, arg, TAG_PYOBJ, &raw);
    if (st == HUA_HANDLE_CLOSED) {
        err_out = py_err(api, env, "ClosedHandle", "Python object handle was already released");
        return false;
    }
    if (st != HUA_HANDLE_OK || !raw) {
        err_out = py_err(api, env, "InvalidHandle", "invalid Python object handle");
        return false;
    }
    out = raw;
    return true;
}

bool get_str_arg(const hua_api_v2* api, hua_env env, hua_value arg, std::string& out) {
    const char* p = nullptr;
    size_t n = 0;
    if (!api->as_string(env, arg, &p, &n)) return false;
    out.assign(p ? p : "", n);
    return true;
}

#define REQUIRE_INIT(target_str) \
    do { \
        std::string ec, em; \
        if (!ensure_initialized(target_str, ec, em)) return py_err(api, env, ec.c_str(), em); \
    } while (0)

hua_value fn_init(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {
    std::string target;
    if (!get_str_arg(api, env, args[0], target)) return api->abort_error(env, "expected string");
    REQUIRE_INIT(target);
    auto& b = bridge();
    return api->ok_value(env, api->string(env, b.loaded_path.data(), b.loaded_path.size()));
}

hua_value fn_version(const hua_api_v2* api, hua_env env, const hua_value*, uint32_t) {
    REQUIRE_INIT("");
    auto& b = bridge();
    GilScope gil(b.py);
    const char* v = b.py.GetVersion();
    std::string s = v ? v : "";
    return api->ok_value(env, api->string(env, s.data(), s.size()));
}

// CPython maintains sys.modules. Resolve attributes on each named call so
// setattr, reload and module replacement are visible. Keep both references
// alive under the GIL through argument construction and the call.
hua_value fn_add_path(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {
    std::string path;
    if (!get_str_arg(api, env, args[0], path)) return api->abort_error(env, "expected string");
    REQUIRE_INIT("");
    auto& b = bridge();
    GilScope gil(b.py);
    if (b.added_sys_paths.contains(path)) return api->ok_void(env);
    PyObj sys_path = b.py.Sys_GetObject("path");
    if (!sys_path) return py_err(api, env, "RuntimeError", "sys.path is unavailable");
    PyRef p_str(b.py, b.py.Unicode_FromStringAndSize(path.data(), static_cast<PySsize>(path.size())));
    if (!p_str.p) return current_py_exception(api, env, b);
    if (b.py.List_Insert(sys_path, 0, p_str.p) != 0) return current_py_exception(api, env, b);
    b.added_sys_paths.insert(std::move(path));
    return api->ok_void(env);
}

hua_value fn_import_module(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {
    std::string name;
    if (!get_str_arg(api, env, args[0], name)) return api->abort_error(env, "expected string");
    REQUIRE_INIT("");
    auto& b = bridge();
    GilScope gil(b.py);
    return wrap_pyobj(api, env, b, b.py.Import_ImportModule(name.c_str()));
}

hua_value fn_release(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {
    char err_buf[128]{};
    int st = api->handle_close(env, args[0], TAG_PYOBJ, nullptr, err_buf, sizeof(err_buf));
    if (st != HUA_HANDLE_OK) return py_err(api, env, "InvalidHandle", "failed to close Python handle");
    return api->ok_void(env);
}

hua_value fn_kind_of(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {
    REQUIRE_INIT("");
    auto& b = bridge();
    GilScope gil(b.py);
    PyObj obj = nullptr;
    hua_value err = nullptr;
    if (!get_pyobj(api, env, args[0], obj, err)) return err;
    PyRef tp(b.py, b.py.Object_Type(obj));
    if (!tp.p) return current_py_exception(api, env, b);
    PyRef name(b.py, b.py.Object_GetAttrString(tp.p, "__name__"));
    if (!name.p) return current_py_exception(api, env, b);
    PySsize len = 0;
    const char* s = b.py.Unicode_AsUTF8AndSize(name.p, &len);
    if (!s) return current_py_exception(api, env, b);
    return api->ok_value(env, api->string(env, s, static_cast<size_t>(len)));
}

hua_value fn_from_none(const hua_api_v2* api, hua_env env, const hua_value*, uint32_t) {
    REQUIRE_INIT("");
    auto& b = bridge();
    GilScope gil(b.py);
    b.py.IncRef(b.none_obj);
    return wrap_pyobj(api, env, b, b.none_obj);
}

hua_value fn_from_bool(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {
    int v = 0;
    if (!api->as_bool(env, args[0], &v)) return api->abort_error(env, "expected bool");
    REQUIRE_INIT("");
    auto& b = bridge();
    GilScope gil(b.py);
    return wrap_pyobj(api, env, b, b.py.Bool_FromLong(v ? 1L : 0L));
}

hua_value fn_from_int(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {
    int64_t v = 0;
    if (!api->as_int(env, args[0], &v)) return api->abort_error(env, "expected int");
    REQUIRE_INIT("");
    auto& b = bridge();
    GilScope gil(b.py);
    return wrap_pyobj(api, env, b, b.py.Long_FromLongLong(static_cast<long long>(v)));
}

hua_value fn_from_float(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {
    double v = 0.0;
    if (!api->as_float(env, args[0], &v)) return api->abort_error(env, "expected float");
    REQUIRE_INIT("");
    auto& b = bridge();
    GilScope gil(b.py);
    return wrap_pyobj(api, env, b, b.py.Float_FromDouble(v));
}

hua_value fn_from_string(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {
    const char* p = nullptr;
    size_t n = 0;
    if (!api->as_string(env, args[0], &p, &n)) return api->abort_error(env, "expected string");
    REQUIRE_INIT("");
    auto& b = bridge();
    GilScope gil(b.py);
    return wrap_pyobj(api, env, b, b.py.Unicode_FromStringAndSize(p ? p : "", static_cast<PySsize>(n)));
}

hua_value fn_from_bytes(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {
    const uint8_t* p = nullptr;
    size_t n = 0;
    if (!api->as_bytes(env, args[0], &p, &n)) return api->abort_error(env, "expected Bytes");
    REQUIRE_INIT("");
    auto& b = bridge();
    GilScope gil(b.py);
    return wrap_pyobj(api, env, b, b.py.Bytes_FromStringAndSize(p ? reinterpret_cast<const char*>(p) : "", static_cast<PySsize>(n)));
}

hua_value fn_from_ints(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {
    size_t n = 0;
    if (!api->slice_len(env, args[0], &n)) return api->abort_error(env, "expected []int");
    std::vector<int64_t> bulk;
    bool has_bulk = false;
    if (HUA_API_HAS_BULK_SLICE(api)) {
        bulk.resize(n);
        if (!api->slice_copy_ints(env, args[0], bulk.data(), n, &n))
            return api->abort_error(env, "expected int element");
        has_bulk = true;
    }
    REQUIRE_INIT("");
    auto& b = bridge();
    GilScope gil(b.py);
    PyRef lst(b.py, b.py.List_New(static_cast<PySsize>(n)));
    if (!lst.p) return current_py_exception(api, env, b);
    for (size_t i = 0; i < n; ++i) {
        int64_t val = 0;
        if (has_bulk) {
            val = bulk[i];
        } else {
            hua_value elem = nullptr;
            if (!api->slice_get(env, args[0], i, &elem) || !api->as_int(env, elem, &val))
                return api->abort_error(env, "expected int element");
        }
        PyObj item = b.py.Long_FromLongLong(static_cast<long long>(val));
        if (!item) return current_py_exception(api, env, b);
        b.py.List_SetItem(lst.p, static_cast<PySsize>(i), item);
    }
    return wrap_pyobj(api, env, b, lst.release());
}

hua_value fn_from_floats(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {
    size_t n = 0;
    if (!api->slice_len(env, args[0], &n)) return api->abort_error(env, "expected []float");
    std::vector<double> bulk;
    bool has_bulk = false;
    if (HUA_API_HAS_BULK_SLICE(api)) {
        bulk.resize(n);
        if (!api->slice_copy_floats(env, args[0], bulk.data(), n, &n))
            return api->abort_error(env, "expected float element");
        has_bulk = true;
    }
    REQUIRE_INIT("");
    auto& b = bridge();
    GilScope gil(b.py);
    PyRef lst(b.py, b.py.List_New(static_cast<PySsize>(n)));
    if (!lst.p) return current_py_exception(api, env, b);
    for (size_t i = 0; i < n; ++i) {
        double val = 0.0;
        if (has_bulk) {
            val = bulk[i];
        } else {
            hua_value elem = nullptr;
            if (!api->slice_get(env, args[0], i, &elem) || !api->as_float(env, elem, &val))
                return api->abort_error(env, "expected float element");
        }
        PyObj item = b.py.Float_FromDouble(val);
        if (!item) return current_py_exception(api, env, b);
        b.py.List_SetItem(lst.p, static_cast<PySsize>(i), item);
    }
    return wrap_pyobj(api, env, b, lst.release());
}

hua_value fn_from_strings(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {
    size_t n = 0;
    if (!api->slice_len(env, args[0], &n)) return api->abort_error(env, "expected []string");
    REQUIRE_INIT("");
    auto& b = bridge();
    GilScope gil(b.py);
    PyRef lst(b.py, b.py.List_New(static_cast<PySsize>(n)));
    if (!lst.p) return current_py_exception(api, env, b);
    for (size_t i = 0; i < n; ++i) {
        hua_value elem = nullptr;
        const char* sp = nullptr;
        size_t slen = 0;
        if (!api->slice_get(env, args[0], i, &elem) || !api->as_string(env, elem, &sp, &slen))
            return api->abort_error(env, "expected string element");
        PyObj item = b.py.Unicode_FromStringAndSize(sp ? sp : "", static_cast<PySsize>(slen));
        if (!item) return current_py_exception(api, env, b);
        b.py.List_SetItem(lst.p, static_cast<PySsize>(i), item);
    }
    return wrap_pyobj(api, env, b, lst.release());
}

hua_value fn_from_list(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {
    size_t n = 0;
    if (!api->slice_len(env, args[0], &n)) return api->abort_error(env, "expected []NativeHandle");
    REQUIRE_INIT("");
    auto& b = bridge();
    GilScope gil(b.py);
    PyRef lst(b.py, b.py.List_New(static_cast<PySsize>(n)));
    if (!lst.p) return current_py_exception(api, env, b);
    for (size_t i = 0; i < n; ++i) {
        hua_value elem = nullptr;
        if (!api->slice_get(env, args[0], i, &elem)) return api->abort_error(env, "slice_get failed");
        PyObj obj = nullptr;
        hua_value err = nullptr;
        if (!get_pyobj(api, env, elem, obj, err)) return err;
        b.py.IncRef(obj);
        b.py.List_SetItem(lst.p, static_cast<PySsize>(i), obj);
    }
    return wrap_pyobj(api, env, b, lst.release());
}

hua_value fn_from_dict(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {
    hua_value keys_slice = nullptr;
    if (!api->map_keys_str(env, args[0], &keys_slice)) return api->abort_error(env, "expected map[string]NativeHandle");
    size_t n = 0;
    api->slice_len(env, keys_slice, &n);
    REQUIRE_INIT("");
    auto& b = bridge();
    GilScope gil(b.py);
    PyRef dct(b.py, b.py.Dict_New());
    if (!dct.p) return current_py_exception(api, env, b);
    for (size_t i = 0; i < n; ++i) {
        hua_value k_val = nullptr, v_val = nullptr;
        const char* kp = nullptr;
        size_t klen = 0;
        if (!api->slice_get(env, keys_slice, i, &k_val) || !api->as_string(env, k_val, &kp, &klen))
            return api->abort_error(env, "invalid map key");
        if (!api->map_get_str(env, args[0], kp, klen, &v_val))
            return api->abort_error(env, "missing map entry");
        PyObj obj = nullptr;
        hua_value err = nullptr;
        if (!get_pyobj(api, env, v_val, obj, err)) return err;
        std::string key_str(kp ? kp : "", klen);
        if (b.py.Dict_SetItemString(dct.p, key_str.c_str(), obj) != 0)
            return current_py_exception(api, env, b);
    }
    return wrap_pyobj(api, env, b, dct.release());
}

hua_value fn_from_json_str(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {
    const char* p = nullptr;
    size_t n = 0;
    if (!api->as_string(env, args[0], &p, &n)) return api->abort_error(env, "expected string");
    REQUIRE_INIT("");
    auto& b = bridge();
    GilScope gil(b.py);
    if (!b.json_loads) return py_err(api, env, "RuntimeError", "json.loads unavailable");
    PyRef s(b.py, b.py.Unicode_FromStringAndSize(p ? p : "", static_cast<PySsize>(n)));
    if (!s.p) return current_py_exception(api, env, b);
    PyRef tup(b.py, b.py.Tuple_New(1));
    b.py.Tuple_SetItem(tup.p, 0, s.release());
    return wrap_pyobj(api, env, b, b.py.Object_Call(b.json_loads, tup.p, nullptr));
}

hua_value fn_is_none(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {
    REQUIRE_INIT("");
    auto& b = bridge();
    GilScope gil(b.py);
    PyObj obj = nullptr;
    hua_value err = nullptr;
    if (!get_pyobj(api, env, args[0], obj, err)) return err;
    return api->ok_value(env, api->boolean(env, obj == b.none_obj ? 1 : 0));
}

hua_value fn_to_bool(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {
    REQUIRE_INIT("");
    auto& b = bridge();
    GilScope gil(b.py);
    PyObj obj = nullptr;
    hua_value err = nullptr;
    if (!get_pyobj(api, env, args[0], obj, err)) return err;
    int truth = b.py.Object_IsTrue(obj);
    if (truth < 0) return current_py_exception(api, env, b);
    return api->ok_value(env, api->boolean(env, truth ? 1 : 0));
}

hua_value fn_to_int(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {
    REQUIRE_INIT("");
    auto& b = bridge();
    GilScope gil(b.py);
    PyObj obj = nullptr;
    hua_value err = nullptr;
    if (!get_pyobj(api, env, args[0], obj, err)) return err;
    int overflow = 0;
    long long val = b.py.Long_AsLongLongAndOverflow(obj, &overflow);
    if (overflow != 0) return py_err(api, env, "OverflowError", "Python integer exceeds 64-bit signed int");
    if (val == -1 && b.py.Err_Occurred()) return current_py_exception(api, env, b);
    return api->ok_value(env, api->integer(env, static_cast<int64_t>(val)));
}

hua_value fn_to_float(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {
    REQUIRE_INIT("");
    auto& b = bridge();
    GilScope gil(b.py);
    PyObj obj = nullptr;
    hua_value err = nullptr;
    if (!get_pyobj(api, env, args[0], obj, err)) return err;
    double val = b.py.Float_AsDouble(obj);
    if (val == -1.0 && b.py.Err_Occurred()) return current_py_exception(api, env, b);
    if (!(val == val) || val > 1.7976931348623157e308 || val < -1.7976931348623157e308)
        return py_err(api, env, "ValueError", "Python float is NaN or Infinity");
    return api->ok_value(env, api->floating(env, val));
}

hua_value fn_to_string(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {
    REQUIRE_INIT("");
    auto& b = bridge();
    GilScope gil(b.py);
    PyObj obj = nullptr;
    hua_value err = nullptr;
    if (!get_pyobj(api, env, args[0], obj, err)) return err;
    PySsize len = 0;
    const char* direct = b.py.Unicode_AsUTF8AndSize(obj, &len);
    if (direct) return api->ok_value(env, api->string(env, direct, static_cast<size_t>(len)));
    b.py.Err_Clear();
    PyRef str_obj(b.py, b.py.Object_Str(obj));
    if (!str_obj.p) return current_py_exception(api, env, b);
    const char* s = b.py.Unicode_AsUTF8AndSize(str_obj.p, &len);
    if (!s) return current_py_exception(api, env, b);
    return api->ok_value(env, api->string(env, s, static_cast<size_t>(len)));
}

hua_value fn_to_bytes(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {
    REQUIRE_INIT("");
    auto& b = bridge();
    GilScope gil(b.py);
    PyObj obj = nullptr;
    hua_value err = nullptr;
    if (!get_pyobj(api, env, args[0], obj, err)) return err;

    // Fast path for PyBytes or any Buffer Protocol object (memoryview, bytearray, contiguous numpy.ndarray)
    PyRef as_bytes(b.py, b.py.Bytes_FromObject(obj));
    if (!as_bytes.p && b.memoryview_type) {
        b.py.Err_Clear();
        PyRef tup(b.py, b.py.Tuple_New(1));
        b.py.IncRef(obj);
        b.py.Tuple_SetItem(tup.p, 0, obj);
        PyRef mv(b.py, b.py.Object_Call(b.memoryview_type, tup.p, nullptr));
        if (mv.p) {
            PyRef tobytes_fn(b.py, b.py.Object_GetAttrString(mv.p, "tobytes"));
            if (tobytes_fn.p) {
                PyRef empty(b.py, b.py.Tuple_New(0));
                as_bytes.p = b.py.Object_Call(tobytes_fn.p, empty.p, nullptr);
            }
        }
    }
    if (!as_bytes.p) return current_py_exception(api, env, b);

    char* buf = nullptr;
    PySsize len = 0;
    if (b.py.Bytes_AsStringAndSize(as_bytes.p, &buf, &len) != 0)
        return current_py_exception(api, env, b);

    if (HUA_API_HAS_V2_1(api)) {
        uint8_t* dst = nullptr;
        hua_value out = api->bytes_uninit(env, static_cast<size_t>(len), &dst);
        if (!out) return nullptr;
        if (len > 0 && dst && buf) std::memcpy(dst, buf, static_cast<size_t>(len));
        return api->ok_value(env, out);
    }
    return api->ok_value(env, api->bytes(env, reinterpret_cast<const uint8_t*>(buf), static_cast<size_t>(len)));
}

hua_value fn_to_ints(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {
    REQUIRE_INIT("");
    auto& b = bridge();
    GilScope gil(b.py);
    PyObj obj = nullptr;
    hua_value err = nullptr;
    if (!get_pyobj(api, env, args[0], obj, err)) return err;
    PyRef iter(b.py, b.py.Object_GetIter(obj));
    if (!iter.p) return current_py_exception(api, env, b);
    std::vector<int64_t> items;
    while (PyObj item = b.py.Iter_Next(iter.p)) {
        PyRef ri(b.py, item);
        int overflow = 0;
        long long v = b.py.Long_AsLongLongAndOverflow(ri.p, &overflow);
        if (overflow != 0) return py_err(api, env, "OverflowError", "Python integer in sequence exceeds int64");
        if (v == -1 && b.py.Err_Occurred()) return current_py_exception(api, env, b);
        items.push_back(static_cast<int64_t>(v));
    }
    if (b.py.Err_Occurred()) return current_py_exception(api, env, b);
    return api->ok_value(env, api->slice_ints_new(env, items.data(), items.size()));
}

hua_value fn_to_floats(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {
    REQUIRE_INIT("");
    auto& b = bridge();
    GilScope gil(b.py);
    PyObj obj = nullptr;
    hua_value err = nullptr;
    if (!get_pyobj(api, env, args[0], obj, err)) return err;
    PyRef iter(b.py, b.py.Object_GetIter(obj));
    if (!iter.p) return current_py_exception(api, env, b);
    std::vector<double> items;
    while (PyObj item = b.py.Iter_Next(iter.p)) {
        PyRef ri(b.py, item);
        double v = b.py.Float_AsDouble(ri.p);
        if (v == -1.0 && b.py.Err_Occurred()) return current_py_exception(api, env, b);
        items.push_back(v);
    }
    if (b.py.Err_Occurred()) return current_py_exception(api, env, b);
    return api->ok_value(env, api->slice_floats_new(env, items.data(), items.size()));
}

hua_value fn_to_strings(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {
    REQUIRE_INIT("");
    auto& b = bridge();
    GilScope gil(b.py);
    PyObj obj = nullptr;
    hua_value err = nullptr;
    if (!get_pyobj(api, env, args[0], obj, err)) return err;
    PyRef iter(b.py, b.py.Object_GetIter(obj));
    if (!iter.p) return current_py_exception(api, env, b);
    std::vector<hua_value> items;
    while (PyObj item = b.py.Iter_Next(iter.p)) {
        PyRef ri(b.py, item);
        PySsize len = 0;
        const char* s = b.py.Unicode_AsUTF8AndSize(ri.p, &len);
        if (!s) return current_py_exception(api, env, b);
        items.push_back(api->string(env, s, static_cast<size_t>(len)));
    }
    if (b.py.Err_Occurred()) return current_py_exception(api, env, b);
    return api->ok_value(env, api->slice_new(env, "string", items.data(), items.size()));
}

hua_value fn_to_json_str(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {
    REQUIRE_INIT("");
    auto& b = bridge();
    GilScope gil(b.py);
    if (!b.json_dumps) return py_err(api, env, "RuntimeError", "json.dumps unavailable");
    PyObj obj = nullptr;
    hua_value err = nullptr;
    if (!get_pyobj(api, env, args[0], obj, err)) return err;
    PyRef tup(b.py, b.py.Tuple_New(1));
    b.py.IncRef(obj);
    b.py.Tuple_SetItem(tup.p, 0, obj);
    PyRef kw(b.py, b.py.Dict_New());
    PyRef false_v(b.py, b.py.Bool_FromLong(0));
    b.py.Dict_SetItemString(kw.p, "ensure_ascii", false_v.p);
    b.py.Dict_SetItemString(kw.p, "allow_nan", false_v.p);
    PyRef dumped(b.py, b.py.Object_Call(b.json_dumps, tup.p, kw.p));
    if (!dumped.p) return current_py_exception(api, env, b);
    PySsize len = 0;
    const char* s = b.py.Unicode_AsUTF8AndSize(dumped.p, &len);
    if (!s) return current_py_exception(api, env, b);
    return api->ok_value(env, api->string(env, s, static_cast<size_t>(len)));
}

hua_value fn_getattr(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {
    std::string name;
    if (!get_str_arg(api, env, args[1], name)) return api->abort_error(env, "expected attribute name");
    REQUIRE_INIT("");
    auto& b = bridge();
    GilScope gil(b.py);
    PyObj obj = nullptr;
    hua_value err = nullptr;
    if (!get_pyobj(api, env, args[0], obj, err)) return err;
    return wrap_pyobj(api, env, b, b.py.Object_GetAttrString(obj, name.c_str()));
}

hua_value fn_setattr(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {
    std::string name;
    if (!get_str_arg(api, env, args[1], name)) return api->abort_error(env, "expected attribute name");
    REQUIRE_INIT("");
    auto& b = bridge();
    GilScope gil(b.py);
    PyObj obj = nullptr, val = nullptr;
    hua_value err = nullptr;
    if (!get_pyobj(api, env, args[0], obj, err) || !get_pyobj(api, env, args[2], val, err)) return err;
    if (b.py.Object_SetAttrString(obj, name.c_str(), val) != 0) return current_py_exception(api, env, b);
    return api->ok_void(env);
}

hua_value fn_hasattr(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {
    std::string name;
    if (!get_str_arg(api, env, args[1], name)) return api->abort_error(env, "expected attribute name");
    REQUIRE_INIT("");
    auto& b = bridge();
    GilScope gil(b.py);
    PyObj obj = nullptr;
    hua_value err = nullptr;
    if (!get_pyobj(api, env, args[0], obj, err)) return err;
    int has = b.py.Object_HasAttrString(obj, name.c_str());
    return api->ok_value(env, api->boolean(env, has ? 1 : 0));
}

hua_value fn_getitem(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {
    REQUIRE_INIT("");
    auto& b = bridge();
    GilScope gil(b.py);
    PyObj obj = nullptr, key = nullptr;
    hua_value err = nullptr;
    if (!get_pyobj(api, env, args[0], obj, err) || !get_pyobj(api, env, args[1], key, err)) return err;
    return wrap_pyobj(api, env, b, b.py.Object_GetItem(obj, key));
}

hua_value fn_setitem(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {
    REQUIRE_INIT("");
    auto& b = bridge();
    GilScope gil(b.py);
    PyObj obj = nullptr, key = nullptr, val = nullptr;
    hua_value err = nullptr;
    if (!get_pyobj(api, env, args[0], obj, err) || !get_pyobj(api, env, args[1], key, err) ||
        !get_pyobj(api, env, args[2], val, err))
        return err;
    if (b.py.Object_SetItem(obj, key, val) != 0) return current_py_exception(api, env, b);
    return api->ok_void(env);
}

hua_value fn_length(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {
    REQUIRE_INIT("");
    auto& b = bridge();
    GilScope gil(b.py);
    PyObj obj = nullptr;
    hua_value err = nullptr;
    if (!get_pyobj(api, env, args[0], obj, err)) return err;
    PySsize len = b.py.Object_Length(obj);
    if (len < 0) return current_py_exception(api, env, b);
    return api->ok_value(env, api->integer(env, static_cast<int64_t>(len)));
}

bool build_call_args_locked(const hua_api_v2* api, hua_env env, BridgeState& b,
                            hua_value pos_slice, bool has_kw, hua_value kw_map,
                            PyRef& out_tuple, PyRef& out_kwargs, hua_value& err_out) {
    size_t argc = 0;
    if (!api->slice_len(env, pos_slice, &argc)) {
        err_out = api->abort_error(env, "expected []NativeHandle args");
        return false;
    }
    out_tuple.p = b.py.Tuple_New(static_cast<PySsize>(argc));
    if (!out_tuple.p) {
        err_out = current_py_exception(api, env, b);
        return false;
    }
    for (size_t i = 0; i < argc; ++i) {
        hua_value item = nullptr;
        if (!api->slice_get(env, pos_slice, i, &item)) {
            err_out = api->abort_error(env, "slice_get failed");
            return false;
        }
        PyObj arg_obj = nullptr;
        if (!get_pyobj(api, env, item, arg_obj, err_out)) return false;
        b.py.IncRef(arg_obj);
        b.py.Tuple_SetItem(out_tuple.p, static_cast<PySsize>(i), arg_obj);
    }

    if (has_kw) {
        hua_value keys_slice = nullptr;
        if (!api->map_keys_str(env, kw_map, &keys_slice)) {
            err_out = api->abort_error(env, "expected map[string]NativeHandle kwargs");
            return false;
        }
        size_t kw_count = 0;
        api->slice_len(env, keys_slice, &kw_count);
        if (kw_count > 0) {
            out_kwargs.p = b.py.Dict_New();
            if (!out_kwargs.p) {
                err_out = current_py_exception(api, env, b);
                return false;
            }
            for (size_t i = 0; i < kw_count; ++i) {
                hua_value k_val = nullptr, v_val = nullptr;
                const char* kp = nullptr;
                size_t klen = 0;
                if (!api->slice_get(env, keys_slice, i, &k_val) || !api->as_string(env, k_val, &kp, &klen) ||
                    !api->map_get_str(env, kw_map, kp, klen, &v_val)) {
                    err_out = api->abort_error(env, "invalid kwargs entry");
                    return false;
                }
                PyObj v_obj = nullptr;
                if (!get_pyobj(api, env, v_val, v_obj, err_out)) return false;
                std::string k_str(kp ? kp : "", klen);
                if (b.py.Dict_SetItemString(out_kwargs.p, k_str.c_str(), v_obj) != 0) {
                    err_out = current_py_exception(api, env, b);
                    return false;
                }
            }
        }
    }
    return true;
}

hua_value fn_call(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {
    REQUIRE_INIT("");
    auto& b = bridge();
    GilScope gil(b.py);
    PyObj callable = nullptr;
    hua_value err = nullptr;
    if (!get_pyobj(api, env, args[0], callable, err)) return err;
    PyRef tup(b.py), kw(b.py);
    if (!build_call_args_locked(api, env, b, args[1], false, nullptr, tup, kw, err)) return err;
    return wrap_pyobj(api, env, b, b.py.Object_Call(callable, tup.p, nullptr));
}

hua_value fn_call_kw(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {
    REQUIRE_INIT("");
    auto& b = bridge();
    GilScope gil(b.py);
    PyObj callable = nullptr;
    hua_value err = nullptr;
    if (!get_pyobj(api, env, args[0], callable, err)) return err;
    PyRef tup(b.py), kw(b.py);
    if (!build_call_args_locked(api, env, b, args[1], true, args[2], tup, kw, err)) return err;
    return wrap_pyobj(api, env, b, b.py.Object_Call(callable, tup.p, kw.p));
}

hua_value fn_call_method(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {
    std::string method;
    if (!get_str_arg(api, env, args[1], method)) return api->abort_error(env, "expected method name");
    REQUIRE_INIT("");
    auto& b = bridge();
    GilScope gil(b.py);
    PyObj obj = nullptr;
    hua_value err = nullptr;
    if (!get_pyobj(api, env, args[0], obj, err)) return err;
    PyRef fn(b.py, b.py.Object_GetAttrString(obj, method.c_str()));
    if (!fn.p) return current_py_exception(api, env, b);
    PyRef tup(b.py), kw(b.py);
    if (!build_call_args_locked(api, env, b, args[2], false, nullptr, tup, kw, err)) return err;
    return wrap_pyobj(api, env, b, b.py.Object_Call(fn.p, tup.p, nullptr));
}

hua_value fn_call_method_kw(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {
    std::string method;
    if (!get_str_arg(api, env, args[1], method)) return api->abort_error(env, "expected method name");
    REQUIRE_INIT("");
    auto& b = bridge();
    GilScope gil(b.py);
    PyObj obj = nullptr;
    hua_value err = nullptr;
    if (!get_pyobj(api, env, args[0], obj, err)) return err;
    PyRef fn(b.py, b.py.Object_GetAttrString(obj, method.c_str()));
    if (!fn.p) return current_py_exception(api, env, b);
    PyRef tup(b.py), kw(b.py);
    if (!build_call_args_locked(api, env, b, args[2], true, args[3], tup, kw, err)) return err;
    return wrap_pyobj(api, env, b, b.py.Object_Call(fn.p, tup.p, kw.p));
}

hua_value fn_call_module_fn(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {
    std::string mod_name, fn_name;
    if (!get_str_arg(api, env, args[0], mod_name) || !get_str_arg(api, env, args[1], fn_name))
        return api->abort_error(env, "expected module and function name");
    REQUIRE_INIT("");
    auto& b = bridge();
    GilScope gil(b.py);
    PyRef mod(b.py, b.py.Import_ImportModule(mod_name.c_str()));
    if (!mod.p) return current_py_exception(api, env, b);
    PyRef fn(b.py, b.py.Object_GetAttrString(mod.p, fn_name.c_str()));
    if (!fn.p) return current_py_exception(api, env, b);
    hua_value err = nullptr;
    PyRef tup(b.py), kw(b.py);
    if (!build_call_args_locked(api, env, b, args[2], false, nullptr, tup, kw, err)) return err;
    return wrap_pyobj(api, env, b, b.py.Object_Call(fn.p, tup.p, nullptr));
}

hua_value fn_call_module_fn_kw(const hua_api_v2* api, hua_env env, const hua_value* args, uint32_t) {
    std::string mod_name, fn_name;
    if (!get_str_arg(api, env, args[0], mod_name) || !get_str_arg(api, env, args[1], fn_name))
        return api->abort_error(env, "expected module and function name");
    REQUIRE_INIT("");
    auto& b = bridge();
    GilScope gil(b.py);
    PyRef mod(b.py, b.py.Import_ImportModule(mod_name.c_str()));
    if (!mod.p) return current_py_exception(api, env, b);
    PyRef fn(b.py, b.py.Object_GetAttrString(mod.p, fn_name.c_str()));
    if (!fn.p) return current_py_exception(api, env, b);
    hua_value err = nullptr;
    PyRef tup(b.py), kw(b.py);
    if (!build_call_args_locked(api, env, b, args[2], true, args[3], tup, kw, err)) return err;
    return wrap_pyobj(api, env, b, b.py.Object_Call(fn.p, tup.p, kw.p));
}

const char* const P_STR[] = {"string"};
const char* const P_HANDLE[] = {"NativeHandle"};
const char* const P_BOOL[] = {"bool"};
const char* const P_INT[] = {"int"};
const char* const P_FLOAT[] = {"float"};
const char* const P_BYTES[] = {"Bytes"};
const char* const P_INTS[] = {"[]int"};
const char* const P_FLOATS[] = {"[]float"};
const char* const P_STRS[] = {"[]string"};
const char* const P_HANDLES[] = {"[]NativeHandle"};
const char* const P_DICT[] = {"map[string]NativeHandle"};
const char* const P_H_STR[] = {"NativeHandle", "string"};
const char* const P_H_STR_H[] = {"NativeHandle", "string", "NativeHandle"};
const char* const P_H_H[] = {"NativeHandle", "NativeHandle"};
const char* const P_H_H_H[] = {"NativeHandle", "NativeHandle", "NativeHandle"};
const char* const P_CALL[] = {"NativeHandle", "[]NativeHandle"};
const char* const P_CALL_KW[] = {"NativeHandle", "[]NativeHandle", "map[string]NativeHandle"};
const char* const P_MCALL[] = {"NativeHandle", "string", "[]NativeHandle"};
const char* const P_MCALL_KW[] = {"NativeHandle", "string", "[]NativeHandle", "map[string]NativeHandle"};
const char* const P_MODCALL[] = {"string", "string", "[]NativeHandle"};
const char* const P_MODCALL_KW[] = {"string", "string", "[]NativeHandle", "map[string]NativeHandle"};

const hua_export_v2 EXPORTS[] = {
    {"init", 1, P_STR, "Result<string,std.error.Value>", fn_init},
    {"version", 0, nullptr, "Result<string,std.error.Value>", fn_version},
    {"add_path", 1, P_STR, "Result<void,std.error.Value>", fn_add_path},
    {"import_module", 1, P_STR, "Result<NativeHandle,std.error.Value>", fn_import_module},
    {"release", 1, P_HANDLE, "Result<void,std.error.Value>", fn_release},
    {"kind_of", 1, P_HANDLE, "Result<string,std.error.Value>", fn_kind_of},
    {"from_none", 0, nullptr, "Result<NativeHandle,std.error.Value>", fn_from_none},
    {"from_bool", 1, P_BOOL, "Result<NativeHandle,std.error.Value>", fn_from_bool},
    {"from_int", 1, P_INT, "Result<NativeHandle,std.error.Value>", fn_from_int},
    {"from_float", 1, P_FLOAT, "Result<NativeHandle,std.error.Value>", fn_from_float},
    {"from_string", 1, P_STR, "Result<NativeHandle,std.error.Value>", fn_from_string},
    {"from_bytes", 1, P_BYTES, "Result<NativeHandle,std.error.Value>", fn_from_bytes},
    {"from_ints", 1, P_INTS, "Result<NativeHandle,std.error.Value>", fn_from_ints},
    {"from_floats", 1, P_FLOATS, "Result<NativeHandle,std.error.Value>", fn_from_floats},
    {"from_strings", 1, P_STRS, "Result<NativeHandle,std.error.Value>", fn_from_strings},
    {"from_list", 1, P_HANDLES, "Result<NativeHandle,std.error.Value>", fn_from_list},
    {"from_dict", 1, P_DICT, "Result<NativeHandle,std.error.Value>", fn_from_dict},
    {"from_json_str", 1, P_STR, "Result<NativeHandle,std.error.Value>", fn_from_json_str},
    {"is_none", 1, P_HANDLE, "Result<bool,std.error.Value>", fn_is_none},
    {"to_bool", 1, P_HANDLE, "Result<bool,std.error.Value>", fn_to_bool},
    {"to_int", 1, P_HANDLE, "Result<int,std.error.Value>", fn_to_int},
    {"to_float", 1, P_HANDLE, "Result<float,std.error.Value>", fn_to_float},
    {"to_string", 1, P_HANDLE, "Result<string,std.error.Value>", fn_to_string},
    {"to_bytes", 1, P_HANDLE, "Result<Bytes,std.error.Value>", fn_to_bytes},
    {"to_ints", 1, P_HANDLE, "Result<[]int,std.error.Value>", fn_to_ints},
    {"to_floats", 1, P_HANDLE, "Result<[]float,std.error.Value>", fn_to_floats},
    {"to_strings", 1, P_HANDLE, "Result<[]string,std.error.Value>", fn_to_strings},
    {"to_json_str", 1, P_HANDLE, "Result<string,std.error.Value>", fn_to_json_str},
    {"getattr", 2, P_H_STR, "Result<NativeHandle,std.error.Value>", fn_getattr},
    {"setattr", 3, P_H_STR_H, "Result<void,std.error.Value>", fn_setattr},
    {"hasattr", 2, P_H_STR, "Result<bool,std.error.Value>", fn_hasattr},
    {"getitem", 2, P_H_H, "Result<NativeHandle,std.error.Value>", fn_getitem},
    {"setitem", 3, P_H_H_H, "Result<void,std.error.Value>", fn_setitem},
    {"length", 1, P_HANDLE, "Result<int,std.error.Value>", fn_length},
    {"call", 2, P_CALL, "Result<NativeHandle,std.error.Value>", fn_call},
    {"call_kw", 3, P_CALL_KW, "Result<NativeHandle,std.error.Value>", fn_call_kw},
    {"call_method", 3, P_MCALL, "Result<NativeHandle,std.error.Value>", fn_call_method},
    {"call_method_kw", 4, P_MCALL_KW, "Result<NativeHandle,std.error.Value>", fn_call_method_kw},
    {"call_module_fn", 3, P_MODCALL, "Result<NativeHandle,std.error.Value>", fn_call_module_fn},
    {"call_module_fn_kw", 4, P_MODCALL_KW, "Result<NativeHandle,std.error.Value>", fn_call_module_fn_kw},
};

const hua_module_v2 MODULE_DESC = {
    HUA_NATIVE_ABI_V2,
    sizeof(hua_module_v2),
    static_cast<uint32_t>(sizeof(EXPORTS) / sizeof(EXPORTS[0])),
    EXPORTS,
};

} // namespace

extern "C" HUA_MODULE_EXPORT const hua_module_v2* hua_module_entry_v2(void) {
    return &MODULE_DESC;
}
