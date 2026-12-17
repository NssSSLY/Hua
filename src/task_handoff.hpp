#pragma once
#include "hua/tasks.hpp"

namespace hua {
// Run on the submitting thread after admission checks and before publication.
// The child gets fresh wrappers; no handle object crosses its heap boundary.
using TaskPrepare = std::function<void(RuntimeContext&)>;
void enqueue_prepared(const std::shared_ptr<TaskState>&, TaskResumeJob, RuntimeContext, const TaskPrepare&);
Value start_admitted(TaskRuntime&, TaskResumeJob, std::string, const SourceSpan&,
                     std::shared_ptr<ManagedHeap>, const TaskPrepare&);
Value move_file(const FileValue&, RuntimeContext&, RuntimeContext&, const SourceSpan&);
Value move_connection(const TcpConnectionValue&, const SourceSpan&);
// The child alone can stage its original operand. Only the submitting
// task can consume it after completion, under the task state mutex.
struct FileScope;
struct TaskReturn {
    std::uint64_t parent{};
    std::weak_ptr<void> original;
    std::weak_ptr<void> source;
    Value parked;
    std::shared_ptr<FileScope> files;
};
Value receive_move(const Value&,RuntimeContext&,RuntimeContext&,const SourceSpan&);
Value give_back(const Value&,const SourceSpan&,RuntimeContext*);
std::shared_ptr<void> borrow_file(const Value&);
}
