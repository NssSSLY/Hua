#pragma once
#include "hua/value.hpp"
#include "hua/gc.hpp"
#include "hua/resume.hpp"
#include <exception>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <sstream>
#include <thread>
namespace hua {
struct RuntimeContext;
struct TaskReturn;
struct Cancellation {
    std::atomic<bool> requested{false};
    std::shared_ptr<Cancellation> parent;
    // Shared by a child execution context and its task state, never inherited.
    std::shared_ptr<TaskReturn> handoff;
    bool stopped()const{return requested||(parent&&parent->stopped());}};
struct TaskState {
    std::mutex mutex;std::condition_variable changed;
    bool finished{},observed{},emitted{},canceled_failure{};Value result;std::exception_ptr error;
    std::string result_type,output;
    std::shared_ptr<Cancellation> cancellation;
    std::shared_ptr<ManagedHeap> heap;
    ~TaskState();
};
using TaskResumeJob=std::function<Routine<Value>(RuntimeContext&,std::ostream&)>;
using TaskJob=std::function<Value(RuntimeContext&,std::ostream&)>;
struct TaskRuntime {
    RuntimeContext& context;std::ostream& output;
    std::vector<std::shared_ptr<TaskState>> children;
    std::vector<std::pair<std::size_t,std::size_t>> groups;
    std::size_t next_group{1};
    TaskRuntime(RuntimeContext& c,std::ostream& o);
    ~TaskRuntime();
    Value start(TaskJob job,std::string type,const SourceSpan& span,std::shared_ptr<ManagedHeap> heap={});
    Value start_resumable(TaskResumeJob job,std::string type,const SourceSpan& span,std::shared_ptr<ManagedHeap> heap={});
    Routine<void> finish_async(bool cancel=false);
    Routine<Value> await_async(Value task,SourceSpan span,std::optional<std::chrono::milliseconds> timeout={});
    Routine<void> end_group_async(std::size_t id,SourceSpan span);
    void finish(bool cancel=false);
    Value await(const Value& task,const SourceSpan& span,std::optional<std::chrono::milliseconds> timeout={});
    std::size_t begin_group();void end_group(std::size_t id,const SourceSpan& span);
};
struct ExecutionScope {
    RuntimeContext*& target;RuntimeContext* previous;
    std::unique_ptr<RuntimeContext> context;
    std::shared_ptr<ManagedHeap> heap;
    HeapScope heap_scope;
    std::unique_ptr<TaskRuntime> runtime;
    ExecutionScope(RuntimeContext*&,std::ostream&);
    ~ExecutionScope();
    void finish();
    Routine<void> finish_async(bool cancel=false);
};
void release_task_admission()noexcept;
void enqueue_task(const std::shared_ptr<TaskState>&,TaskResumeJob,RuntimeContext);
Routine<Value> invoke_resumable(std::string name,std::vector<Value> args,SourceSpan,std::ostream&,std::vector<bool> contextual,std::string inferred,RuntimeContext*);
bool try_invoke_resumable_fast(const std::string& name,const std::vector<Value>& args,const SourceSpan&,std::ostream&,const std::vector<bool>& contextual,const std::string& inferred,RuntimeContext*,Value&);
void task_checkpoint(RuntimeContext*,const SourceSpan&);
// task_checkpoint split for the VM hot path: the file pump part is exact (only when a
// resource was ever created), cancellation is polled by the caller every few hundred steps.
void cancellation_checkpoint(RuntimeContext*,const SourceSpan&);
bool file_pump_pending(const RuntimeContext*) noexcept;
// False when invoke_resumable(name,...) would complete without suspending; the VM then
// calls invoke_builtin synchronously and avoids a coroutine frame per builtin call.
bool builtin_may_suspend(const std::string& name,const RuntimeContext*);
Value task_standard(std::string_view operation,const std::vector<Value>& args,const SourceSpan&,RuntimeContext*);
Value task_combine(std::string_view operation,const std::vector<Value>& args,const SourceSpan&,RuntimeContext*);
std::string task_result_type(const Callable&);
}
