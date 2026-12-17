#include "task_handoff.hpp"
#include "hua/tasks.hpp"
#include "hua/file.hpp"
#include "hua/stream.hpp"
#include "hua/stdlib.hpp"
#include "hua/runtime.hpp"
#include <exception>
#include <algorithm>
namespace hua {
namespace {
std::atomic<unsigned> running{0};
std::shared_ptr<TaskState> task_state(const Value& v,const SourceSpan& s){auto t=hua::get_if<TaskValue>(&v.data);if(!t||!t->data)runtime_error(s,"expected Task<T>","E4003");return t->data;}
std::chrono::milliseconds duration(const Value& v,const SourceSpan& s){auto ms=as_int(v,s);if(ms<0||ms>86400000)runtime_error(s,"duration must be 0..86400000 milliseconds","E4103");return std::chrono::milliseconds(ms);}
std::string failure(std::exception_ptr error){try{std::rethrow_exception(error);}catch(const Diagnostic& e){return e.code()+": "+e.what();}catch(const std::exception& e){return e.what();}catch(...){return "task failed";}}
bool observed(const std::shared_ptr<TaskState>& state){std::lock_guard lock(state->mutex);return state->observed;}

}
namespace {
std::weak_ptr<void> resource_id(const Value& v) {
    if(auto f=cget_if<FileValue>(&v.data))return f->data;
    if(auto t=cget_if<TcpConnectionValue>(&v.data))return t->data;
    return {};
}
bool same_resource(const std::weak_ptr<void>& a,const std::weak_ptr<void>& b) {
    return !a.owner_before(b)&&!b.owner_before(a);
}
Value transfer(const Value& v,RuntimeContext& from,RuntimeContext& to,const SourceSpan& span) {
    if(auto f=cget_if<FileValue>(&v.data))return move_file(*f,from,to,span);
    if(auto t=cget_if<TcpConnectionValue>(&v.data))return move_connection(*t,span);
    runtime_error(span,"expected owned File or TCP Connection","E4104");
}
Value returned(Value v,const std::string& type) {
    return Value(ResultValue{true,type=="void"?nullptr:result_box(std::move(v)),type,"std.error.Value",true,false});
}
Value take_return(const std::shared_ptr<TaskState>& state,bool file,RuntimeContext& parent,const SourceSpan& span) {
    const std::string type=file?"std.file.File":"std.tcp.Connection";
    auto fail=[&](std::string code) {
        return stream_error_result({"task",code,"resource return unavailable","",{}},type,
                                   file?"std.task.take_file":"std.task.take_connection");
    };
    std::lock_guard lock(state->mutex);
    if(!state->finished||!state->observed)return fail("not_joined");
    auto& slot=state->cancellation->handoff;
    if(!slot||state->error||state->cancellation->requested)return fail("not_returned");
    if(slot->parent!=parent.task_id)return fail("wrong_owner");
    if(file?!holds<FileValue>(slot->parked.data):!holds<TcpConnectionValue>(slot->parked.data))
        return fail("not_returned");
    RuntimeContext escrow;
    escrow.files=slot->files;
    if(escrow.files)escrow.task_id=escrow.files->owner;
    Value fresh;
    try{fresh=transfer(slot->parked,escrow,parent,span);}
    catch(const Diagnostic& e){
        if(e.code()=="E4099")return fail("quota_exceeded");
        throw;
    }
    // A chain of loans may be unwound, one direct parent at a time.
    if(parent.cancellation){
        auto& outer=parent.cancellation->handoff;
        if(outer&&same_resource(outer->original,slot->source))outer->original=resource_id(fresh);
    }
    slot.reset();
    return returned(std::move(fresh),type);
}
}
Value receive_move(const Value& input,RuntimeContext& parent,RuntimeContext& child,const SourceSpan& span) {
    auto slot=std::make_shared<TaskReturn>();
    slot->parent=parent.task_id;
    slot->source=resource_id(input);
    HeapScope heap(*child.heap);
    auto fresh=transfer(input,parent,child,span);
    slot->original=resource_id(fresh);
    child.cancellation->handoff=std::move(slot);
    return fresh;
}
Value give_back(const Value& input,const SourceSpan& span,RuntimeContext* child) {
    auto fail=[](std::string code){
        return stream_error_result({"task",code,"cannot return this resource","",{}},"void","give_back");
    };
    if(!child||!child->in_task||!child->cancellation)return fail("wrong_owner");
    auto slot=child->cancellation->handoff;
    if(!slot||!same_resource(slot->original,resource_id(input)))return fail("wrong_owner");
    if(child->cancellation->stopped())return fail("canceled");
    RuntimeContext escrow;
    if(holds<FileValue>(input.data))prepare_file_scope(escrow,child->files->root);
    try{slot->parked=transfer(input,*child,escrow,span);}
    catch(const Diagnostic& e){
        if(e.code()=="E4099")return fail("quota_exceeded");
        if(e.code()=="E4104")return fail("unavailable");
        throw;
    }
    slot->files=std::move(escrow.files);
    slot->original.reset();
    return returned({},"void");
}
TaskRuntime::TaskRuntime(RuntimeContext& c,std::ostream& o):context(c),output(o){if(!context.heap)context.heap=std::make_shared<ManagedHeap>(context.execution_limits.collection_interval);}
TaskState::~TaskState(){result={};if(heap)heap->collect();}
void release_task_admission()noexcept{--running;}
TaskRuntime::~TaskRuntime(){try{finish(true);}catch(...) {}}
void cancellation_checkpoint(RuntimeContext* c,const SourceSpan& s){if(c&&!c->cleanup&&c->cancellation&&c->cancellation->stopped())runtime_error(s,"task canceled","E4101");}
bool file_pump_pending(const RuntimeContext* c) noexcept{return c&&(!c->resumable||!c->in_task)&&c->files&&c->files->created->load(std::memory_order_acquire);}
bool builtin_may_suspend(const std::string& name,const RuntimeContext* c){
    return builtin_may_suspend(builtin_info(name),c);
}
void task_checkpoint(RuntimeContext* c,const SourceSpan& s){if(!c||!c->resumable||!c->in_task)file_checkpoint(c);if(c&&!c->cleanup&&c->cancellation&&c->cancellation->stopped())runtime_error(s,"task canceled","E4101");}
Value TaskRuntime::start(TaskJob job,std::string type,const SourceSpan& span,std::shared_ptr<ManagedHeap> heap){
    TaskResumeJob resumable=[job=std::move(job)](RuntimeContext& child,std::ostream& out)->Routine<Value>{
        auto h=child.heap;
        co_return co_await Blocking([&child,&out,job,h]{
            HeapScope scope(*h);TypeRelations empty;TypeRelationScope relation(child.type_relations?*child.type_relations:empty);
            auto c=child;c.resumable=false;return job(c,out);
        });
    };
    return start_resumable(std::move(resumable),std::move(type),span,std::move(heap));
}
Value TaskRuntime::start_resumable(TaskResumeJob job,std::string type,const SourceSpan& span,std::shared_ptr<ManagedHeap> heap){
    return start_admitted(*this,std::move(job),std::move(type),span,std::move(heap),{});
}
Value start_admitted(TaskRuntime& runtime,TaskResumeJob job,std::string type,const SourceSpan& span,
                     std::shared_ptr<ManagedHeap> heap,const TaskPrepare& prepare) {
    auto& context=runtime.context;
    auto& children=runtime.children;
    task_checkpoint(&context,span);
    if(children.size()>=4096)runtime_error(span,"task creation limit exceeded (4096 per scope)","E4099");
    prepare_file_scope(context);
    auto child=context;
    child.task_id=next_file_task_id();child.files=std::make_shared<FileScope>(child.task_id,context.files->root);
    auto old=running.fetch_add(1);if(old>=64){--running;runtime_error(span,"concurrent task limit exceeded (64)","E4099");}
    struct Admission {bool transferred{};~Admission(){if(!transferred)--running;}} admission;
    auto state=std::make_shared<TaskState>();state->heap=heap?std::move(heap):std::make_shared<ManagedHeap>(context.execution_limits.collection_interval);
    state->result_type=std::move(type);state->cancellation=std::make_shared<Cancellation>();state->cancellation->parent=context.cleanup?nullptr:context.cancellation;
    child.tasks=nullptr;child.cancellation=state->cancellation;child.in_task=true;child.resumable=true;child.cleanup=false;child.input=nullptr;
    children.push_back(state);
    try {
        enqueue_prepared(state,std::move(job),std::move(child),prepare);
        admission.transferred=true;
    } catch(...) {
        children.pop_back();
        throw;
    }
    return Value(TaskValue{state});
}
namespace {
enum class TaskResult { copy, discard };

// Result copying can diagnose invalid data. Prove the common shapes safe
// without constructing copies; leave the full copier in charge of other shapes.
bool can_discard_result(const Value& value, unsigned depth = 0) {
    if (depth > 128) return false;
    if (value_kind(value) <= 4 || holds<NumericValue>(value.data)) return true;
    auto safe = [depth](const Value& item) { return can_discard_result(item, depth + 1); };
    if (auto list = cget_if<ListValue>(&value.data)) {
        if (list->data->stores_ints()) return depth < 128 || list->data->ints.empty();
        return std::all_of(list->data->values.begin(), list->data->values.end(), safe);
    }
    if (auto map = cget_if<MapValue>(&value.data))
        return std::all_of(map->data->entries.begin(), map->data->entries.end(),
                           [&](const auto& entry) { return safe(entry.second); });
    if (auto slice = cget_if<SliceValue>(&value.data)) {
        if (slice->fixed || slice->packed || !slice->storage ||
            slice->start > slice->storage->size() ||
            slice->length > slice->storage->size() - slice->start) return false;
        const auto& items = *slice->storage;
        for (std::size_t i = 0; i < slice->length; ++i)
            if (!safe(items[slice->start + i])) return false;
        return true;
    }
    if (auto result = cget_if<ResultValue>(&value.data))
        return !result->payload || safe(*result->payload);
    return false;
}

Routine<Value> wait_task(TaskRuntime& runtime, Value value, SourceSpan span,
                         TaskResult delivery, std::optional<std::chrono::milliseconds> timeout = {}) {
    auto& context = runtime.context;
    auto state=task_state(value,span);auto deadline=timeout?Clock::now()+*timeout:Clock::time_point::max();
    bool timed_out=false,canceled=false;
    auto done=[state]{std::lock_guard lock(state->mutex);return state->finished;};
    while(!done()){
        if(!context.cleanup&&context.cancellation&&context.cancellation->stopped()){canceled=true;state->cancellation->requested=true;break;}
        if(Clock::now()>=deadline){timed_out=true;state->cancellation->requested=true;break;}
        co_await Suspend{[&context,done]{return done()||(!context.cleanup&&context.cancellation&&context.cancellation->stopped());},deadline};
    }
    notify_task_scheduler();
    // A soft deadline requests cancellation, then waits for cleanup and confirmed native completion.
    if(!done())co_await Suspend{done};
    bool emit=false;
    {std::lock_guard lock(state->mutex);state->observed=true;emit=!std::exchange(state->emitted,true);}
    if(emit)runtime.output<<state->output;
    if(canceled)runtime_error(span,"task canceled while awaiting a dependency","E4101");
    if(timed_out)co_return standard_result(Value(std::string("timeout")),false,state->result_type);
    if(state->error){if(timeout)co_return standard_result(Value(failure(state->error)),false,state->result_type);std::rethrow_exception(state->error);}
    // The awaiter takes a deep copy into its own heap, one awaiter at a time: nothing but
    // this copy ever reads a finished task's result.
    Value result;
    {
        std::lock_guard lock(state->mutex);
        if (delivery == TaskResult::copy || !can_discard_result(state->result))
            result = copy_value(state->result, true);
    }
    if (delivery == TaskResult::discard) co_return Value{};
    co_return timeout ? standard_result(std::move(result), true, state->result_type) : result;
}
Routine<void> settle_children_async(TaskRuntime& runtime, std::size_t start,
                                    SourceSpan span, bool cancel_all, bool rethrow,
                                    bool honor_parent_cancel) {
    auto& children = runtime.children;
    auto& context = runtime.context;
    const std::size_t end = children.size();
    bool parent_canceled = honor_parent_cancel && context.cancellation && context.cancellation->stopped();
    bool broadcast = cancel_all || context.unwinding || parent_canceled;
    bool canceled_sent = false;
    auto trigger_cancel = [&] {
        if (canceled_sent) return;
        canceled_sent = true;
        for (std::size_t i = start; i < end; ++i)
            children[i]->cancellation->requested = true;
        notify_task_scheduler();
    };
    if (broadcast) trigger_cancel();

    for (;;) {
        bool any_running = false;
        std::size_t finished_count = 0;
        for (std::size_t i = start; i < end; ++i) {
            std::lock_guard lock(children[i]->mutex);
            if (!children[i]->finished) {
                any_running = true;
            } else {
                ++finished_count;
                if (!broadcast && !children[i]->observed && children[i]->error)
                    broadcast = true;
            }
        }
        if (broadcast) trigger_cancel();
        if (!any_running) break;
        const std::size_t snapshot_finished = finished_count;
        co_await Suspend{[&children, &context, start, end, snapshot_finished, broadcast, honor_parent_cancel] {
            if (!broadcast && honor_parent_cancel && context.cancellation && context.cancellation->stopped())
                return true;
            std::size_t now_finished = 0;
            for (std::size_t i = start; i < end; ++i) {
                std::lock_guard lock(children[i]->mutex);
                if (children[i]->finished) ++now_finished;
            }
            return now_finished > snapshot_finished;
        }};
        if (!broadcast && honor_parent_cancel && context.cancellation && context.cancellation->stopped()) {
            parent_canceled = true;
            broadcast = true;
            trigger_cancel();
        }
    }

    std::exception_ptr root_error;
    std::exception_ptr cancel_error;
    for (std::size_t i = start; i < end; ++i) {
        bool is_canceled_failure = false;
        {
            std::lock_guard lock(children[i]->mutex);
            is_canceled_failure = children[i]->canceled_failure;
            children[i]->cancellation->handoff.reset(); // unclaimed at scope exit
        }
        try {
            if (!observed(children[i]))
                co_await wait_task(runtime, Value(TaskValue{children[i]}), span, TaskResult::discard);
        } catch (...) {
            if (is_canceled_failure) {
                if (!cancel_error) cancel_error = std::current_exception();
            } else {
                if (!root_error) root_error = std::current_exception();
            }
        }
    }
    auto first = root_error ? root_error : cancel_error;
    if (first && rethrow) std::rethrow_exception(first);
    if (parent_canceled && rethrow)
        runtime_error(span, "task canceled while awaiting a dependency", "E4101");
}
}

Routine<Value> TaskRuntime::await_async(Value value, SourceSpan span,
                                       std::optional<std::chrono::milliseconds> timeout) {
    return wait_task(*this, std::move(value), std::move(span), TaskResult::copy, timeout);
}
Value TaskRuntime::await(const Value& value,const SourceSpan& span,std::optional<std::chrono::milliseconds> timeout){return sync_wait(await_async(value,span,timeout),context);}
Routine<void> TaskRuntime::finish_async(bool cancel){
    bool old=context.cleanup;context.cleanup=true;
    std::exception_ptr first;
    try{co_await settle_children_async(*this,0,{},cancel,!cancel,false);}catch(...){first=std::current_exception();}
    context.cleanup=old;children.clear();groups.clear();
    if(first&&!cancel)std::rethrow_exception(first);
}
std::size_t TaskRuntime::begin_group(){auto id=next_group++;groups.emplace_back(id,children.size());return id;}
Routine<void> TaskRuntime::end_group_async(std::size_t id,SourceSpan span){
    if(groups.empty()||groups.back().first!=id)runtime_error(span,"invalid taskgroup scope","E4103");
    auto start=groups.back().second;groups.pop_back();
    std::exception_ptr first;
    try{co_await settle_children_async(*this,start,span,false,true,true);}catch(...){first=std::current_exception();}
    if(children.size()>=start)children.resize(start);
    if(first)std::rethrow_exception(first);
}
void TaskRuntime::finish(bool cancel){sync_wait(finish_async(cancel),context);}
void TaskRuntime::end_group(std::size_t id,const SourceSpan& span){sync_wait(end_group_async(id,span),context);}
ExecutionScope::ExecutionScope(RuntimeContext*& pointer,std::ostream& out):target(pointer),previous(pointer),context(std::make_unique<RuntimeContext>(pointer?*pointer:RuntimeContext{})),heap(context->heap?context->heap:std::make_shared<ManagedHeap>(context->execution_limits.collection_interval)),heap_scope(*heap){if(!context->in_task){context->task_id=next_file_task_id();context->files.reset();}prepare_file_scope(*context);runtime=std::make_unique<TaskRuntime>(*context,out);context->heap=heap;context->tasks=runtime.get();target=context.get();}
ExecutionScope::~ExecutionScope(){runtime.reset();try{heap->collect();finish_file_scope(context.get());}catch(...){}target=previous;}
void ExecutionScope::finish(){try{runtime->finish();}catch(...){finish_file_scope(context.get());throw;}finish_file_scope(context.get());}
Routine<void> ExecutionScope::finish_async(bool cancel){
    std::exception_ptr error;try{co_await runtime->finish_async(cancel);}catch(...){error=std::current_exception();}
    if(context->files->usage().used[std::size_t(resources::Metric::handles)])co_await Blocking([this]{finish_file_scope(context.get());return Value{};});else finish_file_scope(context.get());
    if(error)std::rethrow_exception(error);
}
std::string task_result_type(const Callable& callable){if(!callable.function)return "";for(const auto& child:callable.function->children)if(child->kind==NodeKind::ReturnTypes)return child->children.size()==1?type_name(*child->children[0]):"";return "void";}
Value task_standard(std::string_view op,const std::vector<Value>& args,const SourceSpan& span,RuntimeContext* c){
    if(!c||!c->tasks)runtime_error(span,"task runtime is unavailable","E4103");
    if(op=="sleep"||op=="yield"){
        auto until=std::chrono::steady_clock::now()+(op=="sleep"?duration(args[0],span):std::chrono::milliseconds(0));
        do{task_checkpoint(c,span);if(op=="yield")std::this_thread::yield();else if(std::chrono::steady_clock::now()<until)std::this_thread::sleep_for(std::min(std::chrono::milliseconds(2),std::chrono::duration_cast<std::chrono::milliseconds>(until-std::chrono::steady_clock::now())));}while(std::chrono::steady_clock::now()<until);
        return {};
    }
    if(op=="worker_id"){std::ostringstream s;s<<std::this_thread::get_id();return Value(s.str());}
    if(op=="all"||op=="race")return task_combine(op,args,span,c);
    auto state=task_state(args[0],span);
    if(op=="take_file"||op=="take_connection")return take_return(state,op=="take_file",*c,span);
    if(op=="cancel"){std::lock_guard lock(state->mutex);if(state->finished)return Value(false);state->cancellation->requested=true;state->changed.notify_all();notify_task_scheduler();return Value(true);}
    if(op=="done"){std::lock_guard lock(state->mutex);return Value(state->finished);}
    if(op=="state"){std::lock_guard lock(state->mutex);return Value(std::string(!state->finished?(state->cancellation->stopped()?"canceling":"running"):state->error?(state->canceled_failure?"canceled":"failed"):"completed"));}
    if(op=="timeout")return c->tasks->await(args[0],span,duration(args[1],span));
    runtime_error(span,"unknown task operation","E4103");
}
Value task_combine(std::string_view op,const std::vector<Value>& args,const SourceSpan& span,RuntimeContext* c){
    auto left=task_state(args[0],span),right=task_state(args[1],span);auto type=left->result_type;
    TaskResumeJob job=[args,op=std::string(op),span,type](RuntimeContext& child,std::ostream& out)->Routine<Value>{
        TaskRuntime runtime(child,out);child.tasks=&runtime;Value result;std::exception_ptr error;
        try{
            if(op=="all"){
                auto left_s=task_state(args[0],span),right_s=task_state(args[1],span);
                // Completion is monotonic. Never hold two task locks at once:
                // all(a,a) aliases, and all(a,b) / all(b,a) may run concurrently.
                enum class Status { pending, success, failed };
                auto status=[](const auto& state) {
                    std::lock_guard lock(state->mutex);
                    if (!state->finished) return Status::pending;
                    return state->error ? Status::failed : Status::success;
                };
                auto combined=[&] {
                    auto l=status(left_s);
                    if (left_s==right_s || l==Status::failed) return l;
                    auto r=status(right_s);
                    return r==Status::success ? l : r;
                };
                while(combined()==Status::pending){
                    task_checkpoint(&child,span);
                    co_await Suspend{[&child,combined]{return combined()!=Status::pending ||
                        (child.cancellation&&child.cancellation->stopped());}};
                }
                if (combined()==Status::failed) {
                    left_s->cancellation->requested=true;
                    right_s->cancellation->requested=true;
                    notify_task_scheduler();
                }
                auto values=managed<std::vector<Value>>();
                values->push_back(co_await runtime.await_async(args[0],span));
                values->push_back(co_await runtime.await_async(args[1],span));
                result=Value(SliceValue{values,0,2,true,type});
            }
            else{
                auto done=[args,span]{for(const auto& v:args){auto s=task_state(v,span);std::lock_guard lock(s->mutex);if(s->finished)return true;}return false;};
                while(!done()){task_checkpoint(&child,span);co_await Suspend{[&child,done]{return done()||(child.cancellation&&child.cancellation->stopped());}};}
                std::size_t winner=0;{auto s=task_state(args[0],span);std::lock_guard lock(s->mutex);if(!s->finished)winner=1;}
                task_state(args[1-winner],span)->cancellation->requested=true;notify_task_scheduler();
                result=co_await runtime.await_async(args[winner],span);
            }
        }catch(...){error=std::current_exception();}
        child.cleanup=true;
        if(error||op=="race"){for(const auto& v:args)task_state(v,span)->cancellation->requested=true;notify_task_scheduler();}
        for(const auto& v:args)try{co_await wait_task(runtime, v, span, TaskResult::discard);}catch(...){if(!error&&op=="all")error=std::current_exception();}
        // If the failing right task canceled its left sibling, keep the
        // original failure, not the cancellation observed first by await.
        if (error && op=="all" && !(child.cancellation && child.cancellation->stopped())) {
            for (const auto& v : args) {
                auto state=task_state(v,span);
                std::lock_guard lock(state->mutex);
                if (state->finished && state->error && !state->canceled_failure) {
                    error=state->error;
                    break;
                }
            }
        }
        child.tasks=nullptr;if(error)std::rethrow_exception(error);co_return result;
    };
    return c->tasks->start_resumable(std::move(job),op=="all"?"[]"+type:type,span);
}
bool try_invoke_resumable_fast(const std::string& name,const std::vector<Value>& args,
                               const SourceSpan& span,std::ostream& out,
                               const std::vector<bool>& contextual,const std::string& inferred,
                               RuntimeContext* c,Value& result) {
    if (name == "task_await") {
        if (!c || !c->tasks) return false;
        auto state = task_state(args.at(0), span);
        std::exception_ptr error;
        bool emit = false;
        {
            std::lock_guard lock(state->mutex);
            if (!state->finished) return false;
            state->observed = true;
            emit = !std::exchange(state->emitted, true);
            error = state->error;
            if (!error) result = copy_value(state->result, true);
        }
        if (emit) c->tasks->output << state->output;
        if (error) std::rethrow_exception(error);
        return true;
    }
    auto f = standard_function(name);
    if (f && f->module == "signal" && f->name == "wait") {
        if (!try_signal_wait_fast(*f, args, span, c, result)) return false;
        result = record_failure_source(std::move(result), span);
        return true;
    }
    if (f && f->module == "dns") {
        if (!try_dns_fast(*f, args, span, c, result)) return false;
        result = record_failure_source(std::move(result), span);
        return true;
    }
    if (f && f->module == "task" && f->name == "timeout") {
        if (!c || !c->tasks) return false;
        (void)duration(args.at(1), span);
        auto state = task_state(args.at(0), span);
        std::exception_ptr error;
        Value copied;
        bool emit = false;
        {
            std::lock_guard lock(state->mutex);
            if (!state->finished) return false;
            state->observed = true;
            emit = !std::exchange(state->emitted, true);
            error = state->error;
            if (!error) copied = copy_value(state->result, true);
        }
        if (emit) c->tasks->output << state->output;
        if (error) result = standard_result(Value(failure(error)), false, state->result_type);
        else result = standard_result(std::move(copied), true, state->result_type);
        return true;
    }
    if (!builtin_may_suspend(name, c)) {
        result = invoke_builtin(name, args, span, out, contextual, inferred, c);
        return true;
    }
    return false;
}

Routine<Value> invoke_resumable(std::string name,std::vector<Value> args,SourceSpan span,std::ostream& out,std::vector<bool> contextual,std::string inferred,RuntimeContext* c){
    if(name=="task_await")co_return co_await c->tasks->await_async(args.at(0),span);
    if(name=="task_group_end"){co_await c->tasks->end_group_async(static_cast<std::size_t>(as_int(args.at(0),span)),span);co_return Value{};}
    auto f=standard_function(name);
    if(f&&f->module=="signal"&&f->name=="wait")
        co_return record_failure_source(co_await signal_wait(*f,args,span,c),span);
    if(f&&f->module=="dns")
        co_return record_failure_source(co_await dns_invoke_async(*f,args,span,c),span);
    if(f&&f->module=="task"){
        if(f->name=="timeout")co_return co_await c->tasks->await_async(args.at(0),span,duration(args.at(1),span));
        if(f->name=="yield"){task_checkpoint(c,span);co_await Yield{true};task_checkpoint(c,span);co_return Value{};}
        if(f->name=="sleep"){
            auto until=Clock::now()+duration(args.at(0),span);task_checkpoint(c,span);
            co_await Suspend{[c]{return !c->cleanup&&c->cancellation&&c->cancellation->stopped();},until};
            task_checkpoint(c,span);co_return Value{};
        }
    }
    if(c&&c->in_task&&f&&f->module=="gc"&&f->name=="collect"){
        auto result=invoke_builtin(name,args,span,out,contextual,inferred,c);
        if(c->files&&c->files->usage().used[std::size_t(resources::Metric::handles)])
            co_await Blocking([c]{file_checkpoint(c);return Value{};});
        co_return result;
    }
#ifdef _WIN32
    if(c&&c->in_task&&f&&f->module=="file"&&(f->name=="read"||f->name=="write"||f->since==29)&&file_has_completion(args)){
        task_checkpoint(c,span);
        auto result=co_await invoke_completion_file(*f,args,span,c);
        task_checkpoint(c,span);
        co_return result;
    }
#endif
    // Blocking adapters never call Hua/user code. Their heap remains exclusively owned while parked.
    if(c&&c->in_task&&f&&blocking_standard(*f)){
        auto heap=c->heap;co_return co_await Blocking([=,&out]{HeapScope scope(*heap);TypeRelations empty;TypeRelationScope relations(c->type_relations?*c->type_relations:empty);task_checkpoint(c,span);file_checkpoint(c);auto result=invoke_builtin(name,args,span,out,contextual,inferred,c);file_checkpoint(c);return result;});
    }
    co_return invoke_builtin(name,args,span,out,contextual,inferred,c);
}
}
