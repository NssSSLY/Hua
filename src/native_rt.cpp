#include "hua/native_rt.hpp"
#include "task_handoff.hpp"
#include "hua/native_external.hpp"
#include <sstream>
#include <string_view>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#endif

namespace hn {
[[noreturn]] void step_limit_exceeded() {
    hua::runtime_error({}, "execution step limit exceeded (" + std::to_string(current_state().step_limit) + ")", "E4099");
}
[[noreturn]] void depth_limit_exceeded(const SourceSpan& site) {
    hua::runtime_error(site, "function call depth limit exceeded (" + std::to_string(current_state().call_limit) + ")", "E4099");
}
[[noreturn]] void bad_unbox(const char* expected){hua::runtime_error({},"native bridge: library result is not "+std::string(expected),"E8002");}
[[noreturn]] void fail(const SourceSpan& span,const char* message,const char* code){hua::runtime_error(span,message,code);}

#ifdef _WIN32
static Value native_signal_wait(State&,std::vector<Value>,const SourceSpan&);
#endif

Value call_builtin(const char* name, const SourceSpan& span, std::vector<Value> args, const std::vector<bool>& contextual, const char* result_type) {
    auto& running = current_state();
#ifdef _WIN32
    if (running.fiber && std::string_view(name) == "$std$signal$wait")
        return native_signal_wait(running,std::move(args),span);
#endif
    return hua::invoke_builtin(name, args, span, *running.output, contextual, result_type, running.context);
}

static std::filesystem::path executable_bundle_root() {
#ifdef _WIN32
    std::wstring buf(32768, L'\0');
    DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (n > 0 && n < buf.size()) {
        buf.resize(n);
        std::error_code ec;
        auto p = std::filesystem::canonical(std::filesystem::path(buf), ec);
        if (!ec) return p.parent_path();
        return std::filesystem::path(buf).parent_path();
    }
#endif
    return std::filesystem::current_path();
}

static std::unique_ptr<hua::NativeExternalHost>& native_external_registry() {
    static std::unique_ptr<hua::NativeExternalHost> reg;
    return reg;
}

static void reset_native_externals() {
    if (auto& reg = native_external_registry()) {
        reg->reset();
        reg.reset();
    }
}

void register_external_module(const char* id, const char* artifact, std::uint32_t abi_version,
                              std::vector<ExternalExportSpec> exports, const SourceSpan& site) {
    auto& reg = native_external_registry();
    if (!reg) reg = std::make_unique<hua::NativeExternalHost>(executable_bundle_root());
    hua::ExternalModule mod{};
    mod.id = id ? id : "";
    mod.artifact = artifact ? artifact : "";
    mod.kind = hua::ExternalKind::Native;
    mod.abi_version = abi_version;
    mod.span = site;
    for (auto& ex : exports) {
        hua::ExternalExport e;
        e.name = ex.name ? ex.name : "";
        e.linked_name = ex.linked_name ? ex.linked_name : "";
        e.result = ex.result ? ex.result : "void";
        e.parameters = std::move(ex.parameters);
        mod.exports.push_back(std::move(e));
    }
    reg->add(std::move(mod));
}

void init_external_module(const char* id, const SourceSpan& site) {
    auto& reg = native_external_registry();
    if (!reg) hua::runtime_error(site, "external module registry not initialized", "E4001");
    reg->initialize(id ? id : "", site);
}

Value call_external(const char* linked_name, const SourceSpan& site,
                    std::vector<Value> args, const std::vector<bool>& contextual) {
    auto& reg = native_external_registry();
    if (!reg) hua::runtime_error(site, "external module registry not initialized", "E4001");
    return reg->call(linked_name ? linked_name : "", args, contextual, site);
}
static Value resumable_bridge(const BridgeInfo&,const SourceSpan&,std::vector<Value>);
Value call_bridge(const BridgeInfo& site, const SourceSpan& span, std::initializer_list<Value> args) {
    auto& running = current_state();
    if(running.fiber && hua::builtin_may_suspend(site.info,running.context))
        return resumable_bridge(site,span,std::vector<Value>(args));
    return hua::invoke_builtin(site.info, site.name, std::vector<Value>(args), span, *running.output,
                               site.contextual, site.result_type, running.context);
}
Value call_bridge(Bridge& site, const SourceSpan& span, std::initializer_list<Value> args) {
    if (site.busy) return call_bridge(static_cast<const BridgeInfo&>(site), span, args);
    struct Lease {
        Bridge& site;
        ~Lease() { site.args.clear(); site.busy = false; }
    } lease{site};
    site.busy = true;
    site.args.assign(args.begin(), args.end());
    return hua::invoke_builtin(site.info, site.name, site.args, span, *state.output, site.contextual, site.result_type, state.context);
}
void print(const SourceSpan& span, std::vector<Value> args) {
    call_builtin("print", span, std::move(args), {}, "void");
}

static hua::Diagnostic with_trace(const hua::Diagnostic& failure, const State& running) {
    auto reported = failure;
    for (unsigned i = running.depth; i-- > 0;) reported.add_context(*running.sites[i], "called from");
    return reported;
}

#ifdef _WIN32
namespace {
struct FiberThread {
    bool converted = !IsThreadAFiber();
    void* controller = converted ? ConvertThreadToFiberEx(nullptr, FIBER_FLAG_FLOAT_SWITCH) : GetCurrentFiber();
    ~FiberThread() { if (converted && controller) ConvertFiberToThread(); }
};
thread_local FiberThread fiber_thread;

struct BindState {
    State* previous;
    explicit BindState(State& next) : previous(std::exchange(active_task_state, &next)) {}
    ~BindState() { active_task_state = previous; }
};
}

// The fiber only runs generated synchronous C++. Its scheduler coroutine owns
// every wait, so VM tasks and native tasks use the same completion and deadline rules.
class NativeFiber {
    State running;
    TaskBody& body;
    void* fiber{};
    void* controller{};
    DWORD owner{};
    bool completed{};
    std::optional<hua::Routine<Value>> pending;
    Value value;
    std::exception_ptr error;

    static void WINAPI entry(void* raw) noexcept {
        auto& self = *static_cast<NativeFiber*>(raw);
        try {
            try {
                self.value = self.body();
            } catch (const hua::Diagnostic& failure) {
                throw with_trace(failure, self.running);
            }
        } catch (...) {
            self.error = std::current_exception();
        }
        self.completed = true;
        SwitchToFiber(self.controller);
        std::terminate(); // Returning from a Windows fiber callback exits the thread.
    }

public:
    NativeFiber(TaskBody& body, hua::RuntimeContext& context, std::ostream& output, const SourceSpan& site)
        : body(body) {
        running.steps_left = static_cast<std::int64_t>(context.execution_limits.steps);
        running.step_limit = context.execution_limits.steps;
        running.call_limit = context.execution_limits.calls;
        running.context = &context;
        running.output = &output;
        running.fiber = this;
        running.sites[0] = &site;
        running.depth = 1;
        owner = GetCurrentThreadId();
        controller = fiber_thread.controller;
        if (!controller) fail(site, "cannot initialize native Task fiber thread", "E4103");
        // The root executes the program's main body, so honor the stack
        // reserve selected at link time (zero inherits the executable default).
        // Child tasks keep their independent 8 MiB limit, even in SDK tools.
        const SIZE_T reserve = context.in_task ? 8 * 1024 * 1024 : 0;
        fiber = CreateFiberEx(64 * 1024, reserve, FIBER_FLAG_FLOAT_SWITCH, entry, this);
        if (!fiber) fail(site, "cannot allocate native Task stack", "E4099");
    }
    ~NativeFiber() { DeleteFiber(fiber); }

    Value wait(hua::Routine<Value> operation) {
        pending.emplace(std::move(operation));
        SwitchToFiber(controller);
        if (error) std::rethrow_exception(std::exchange(error, {}));
        return std::exchange(value, {});
    }

    hua::Routine<Value> run() {
        for (;;) {
            // Root runs on the entry thread. Each scheduled fiber stays
            // on the worker that created it, including after suspension.
            if (GetCurrentThreadId() != owner) std::terminate();
            {
                BindState bind(running);
                SwitchToFiber(fiber);
            }
            if (completed) break;
            if (!pending) std::terminate();
            try {
                value = co_await std::move(*pending);
            } catch (...) {
                error = std::current_exception();
            }
            pending.reset();
        }
        if (error) std::rethrow_exception(error);
        co_return std::move(value);
    }
};

static hua::Routine<Value> yield_native() {
    co_await hua::Yield{true};
    co_return Value{};
}
#endif

void task_poll(State& running, const SourceSpan& site) {
    hua::cancellation_checkpoint(running.context, site);
#ifdef _WIN32
    if (running.context->in_task && ++running.ticks % 1024 == 0) {
        running.fiber->wait(yield_native());
        hua::cancellation_checkpoint(running.context, site);
    }
#endif
}
void task_loop(State& running) {
    task_poll(running, *running.sites[running.depth - 1]);
}

#ifdef _WIN32
static hua::Routine<Value> execute_native(TaskBody body, hua::RuntimeContext& context, std::ostream& out, SourceSpan site) {
    NativeFiber fiber(body, context, out, site);
    co_return co_await fiber.run();
}

static hua::Routine<Value> execute_child(TaskBody& body, hua::RuntimeContext& child, std::ostream& out, SourceSpan site) {
    hua::TaskRuntime tasks(child, out);
    child.tasks = &tasks;
    Value returned;
    std::exception_ptr error;
    try {
        returned = co_await execute_native(std::move(body), child, out, site);
    } catch (...) {
        error = std::current_exception();
    }
    try {
        co_await tasks.finish_async(bool(error));
    } catch (...) {
        if (!error) error = std::current_exception();
    }
    child.tasks = nullptr;
    if (error) std::rethrow_exception(error);
    co_return returned;
}
#endif

TaskHandle start_move_task(Value source, std::function<Value(Value)> body,
                           const char* type, const SourceSpan& span) {
#ifdef _WIN32
    auto& parent = *current_state().context;
    auto slot = std::make_shared<Value>();
    TaskBody invoke = [slot, body = std::move(body)]() mutable {
        return body(std::move(*slot));
    };
    auto job = [invoke = std::move(invoke), span](hua::RuntimeContext& child, std::ostream& out) mutable {
        return execute_child(invoke, child, out, span);
    };
    auto prepare = [&](hua::RuntimeContext& child) {
        *slot = hua::receive_move(source, parent, child, span);
    };
    return {hua::start_admitted(*parent.tasks, std::move(job), type, span, {}, prepare)};
#else
    fail(span, "native Task requires Windows", "E4103");
#endif
}

TaskHandle start_task(TaskBody body, const char* type, const SourceSpan& span) {
#ifdef _WIN32
    auto job = [body = std::move(body), span](hua::RuntimeContext& child, std::ostream& out) mutable {
        return execute_child(body, child, out, span);
    };
    return {current_state().context->tasks->start_resumable(std::move(job), type, span)};
#else
    fail(span, "native Task requires Windows", "E4103");
#endif
}
Value await_task(const TaskHandle& task, const SourceSpan& span) {
#ifdef _WIN32
    auto& running = current_state();
    Value fast;
    std::vector<Value> args{task.value};
    if (hua::try_invoke_resumable_fast("task_await", args, span, *running.output, {}, "", running.context, fast))
        return fast;
    return running.fiber->wait(running.context->tasks->await_async(task.value, span));
#else
    fail(span, "native Task requires Windows", "E4103");
#endif
}
Value task_wait(const char* name, std::vector<Value> args, const SourceSpan& span) {
#ifdef _WIN32
    auto& running = current_state();
    Value fast;
    if (hua::try_invoke_resumable_fast(name, args, span, *running.output, {}, "void", running.context, fast))
        return fast;
    return running.fiber->wait(hua::invoke_resumable(name, std::move(args), span, *running.output, {}, "void", running.context));
#else
    fail(span, "native Task requires Windows", "E4103");
#endif
}

#ifdef _WIN32
static Value native_signal_wait(State& running,std::vector<Value> args,const SourceSpan& span) {
    Value fast;
    if (hua::try_invoke_resumable_fast("$std$signal$wait", args, span, *running.output, {}, "", running.context, fast))
        return fast;
    return running.fiber->wait(hua::invoke_resumable("$std$signal$wait",std::move(args),span,
                                                     *running.output,{},"",running.context));
}
#endif

static Value resumable_bridge(const BridgeInfo& site,const SourceSpan& span,std::vector<Value> args){
#ifdef _WIN32
    auto& running=current_state();
    Value fast;
    if (hua::try_invoke_resumable_fast(site.name, args, span, *running.output,
                                       site.contextual, site.result_type, running.context, fast))
        return fast;
    return running.fiber->wait(hua::invoke_resumable(site.name,std::move(args),span,*running.output,
                                                     site.contextual,site.result_type,running.context));
#else
    fail(span,"native Task requires Windows","E4103");
#endif
}

void check_global_write(const SourceSpan& span) {
    if (current_state().context->in_task)
        fail(span,"cannot mutate immutable binding or read-only view","E4007");
}

I task_group_begin() {
    return static_cast<I>(current_state().context->tasks->begin_group());
}

void TaskDefers::drain(std::exception_ptr primary) {
    auto& running = current_state();
    auto& context = *running.context;
    struct Restore {
        bool& flag;
        bool previous;
        Restore(bool& flag, bool value) : flag(flag), previous(std::exchange(flag,value)) {}
        ~Restore() { flag=previous; }
    };
    Restore cleanup(context.cleanup,true);
    Restore unwinding(context.unwinding,context.unwinding || bool(primary));
    auto trace = running.sites;
    auto depth = running.depth;
    while (!calls.empty()) {
        auto call = std::move(calls.back());
        calls.pop_back();
        running.depth = base_depth;
        try { call(); }
        catch (...) {
            if (!primary) {
                primary = std::current_exception();
                trace = running.sites;
                depth = running.depth;
            }
        }
    }
    running.sites = trace;
    running.depth = depth;
    if (primary) std::rethrow_exception(primary);
}

int run_main(int argc, char** argv, const SourceSpan& main_site, Value (*body)(), bool tasks) {
    hua::RuntimeContext base;
    base.input = &std::cin;
    base.working_directory = std::filesystem::current_path();
    base.execution_limits = {state.step_limit, state.call_limit, 65536};
#ifdef _WIN32
    // Existing generated entry points use main. Read the wide command line
    // here so both current and previously generated code keep UTF-8 arguments.
    (void)argc;
    (void)argv;
    int wide_count = 0;
    auto free_argv = [](wchar_t** values) { LocalFree(values); };
    std::unique_ptr<wchar_t*, decltype(free_argv)> wide_args(
        CommandLineToArgvW(GetCommandLineW(), &wide_count), free_argv);
    if (!wide_args) {
        std::cerr << "error[E0004]: cannot read process arguments\n";
        return 2;
    }
    for (int i = 1; i < wide_count; ++i) {
        const auto* argument = wide_args.get()[i];
        if (i == 1 && std::wstring_view(argument) == L"--") continue;
        const auto size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, argument, -1, nullptr, 0, nullptr, nullptr);
        if (size <= 0) {
            std::cerr << "error[E0004]: invalid Unicode process argument\n";
            return 2;
        }
        std::string value(static_cast<std::size_t>(size), '\0');
        WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, argument, -1, value.data(), size, nullptr, nullptr);
        value.pop_back();
        base.arguments.push_back(std::move(value));
    }
#else
    for (int i = 1; i < argc; ++i) {
        if (i == 1 && std::string(argv[i]) == "--") continue;
        base.arguments.emplace_back(argv[i]);
    }
#endif
    try {
        struct ExternalCleanupGuard {
            ~ExternalCleanupGuard() { reset_native_externals(); }
        } external_guard;
        Value returned;
        std::exception_ptr error;
        {
            hua::RuntimeContext* context = &base;
            hua::ExecutionScope execution(context, std::cout);
            static const hua::TypeRelations no_relations;
            context->type_relations = &no_relations;
            state.context = context;
            state.output = &std::cout;
            state.sites[0] = &main_site;
            state.depth = 1;
            if (tasks) {
#ifdef _WIN32
                context->task_worker_affine = true;
                native_tasks_enabled = true;
                context->resumable = true;
                try {
                    returned = hua::sync_wait(execute_native(body, *context, std::cout, main_site), *context);
                } catch (...) {
                    error = std::current_exception();
                }
                try {
                    hua::sync_wait(execution.finish_async(bool(error)), *context);
                } catch (...) {
                    if (!error) error = std::current_exception();
                }
#else
                fail(main_site, "native Task requires Windows", "E4103");
#endif
            } else {
                try { returned = body(); } catch (...) { error = std::current_exception(); }
                try { execution.finish(); } catch (...) { if (!error) error = std::current_exception(); }
            }
            state.context = nullptr;
            state.output = nullptr;
            if (error) returned = Value{};
        }
        if (error) std::rethrow_exception(error);
        return hua::report_entry(hua::entry_result(returned,main_site),std::cerr);
    }catch(const hua::ProgramExit& exit){return exit.code;}
    catch(const hua::Diagnostic& failure){
        auto reported = tasks ? failure : with_trace(failure, state);
        const auto& file=reported.span().file_id;std::ifstream input(std::filesystem::path(std::u8string(file.begin(),file.end())),std::ios::binary);
        if(!file.empty()&&input){
            std::ostringstream text;text<<input.rdbuf();hua::Source source(file,text.str());std::cerr<<reported.render(source);
        }else{
            std::cerr<<"error["<<reported.code()<<"]: "<<reported.what()<<'\n';
            if(!file.empty())std::cerr<<" --> "<<file<<':'<<reported.span().line<<':'<<reported.span().column<<'\n';
            std::cerr<<hua::render_source_trace(reported.trace());
        }
        return hua::diagnostic_exit_code(reported.code());
    }catch(const std::exception& failure){std::cerr<<"error[E0002]: internal command failure: "<<failure.what()<<'\n';return 3;}
}
}
