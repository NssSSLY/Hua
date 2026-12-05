#include "hua/tasks.hpp"
#include "hua/stdlib.hpp"
#include <iostream>
#include <stdexcept>
int main(){using namespace hua;using namespace std::chrono_literals;
 RuntimeContext context;std::ostringstream output;TaskRuntime runtime(context,output);context.tasks=&runtime;
 std::atomic<unsigned> ready{0};std::atomic<bool> release{false};std::vector<Value> tasks;
 auto owner=std::this_thread::get_id();
 for(unsigned i=0;i<8;++i)tasks.push_back(runtime.start([&,i](RuntimeContext& c,std::ostream&){++ready;while(!release){task_checkpoint(&c,{});std::this_thread::yield();}if(owner==std::this_thread::get_id())throw std::runtime_error("task ran on caller thread");return Value(std::int64_t(i));},"int",{}));
 auto deadline=std::chrono::steady_clock::now()+5s;while(ready<8&&std::chrono::steady_clock::now()<deadline)std::this_thread::sleep_for(1ms);
 if(ready!=8)throw std::runtime_error("workers did not execute concurrently");release=true;
 for(unsigned i=0;i<8;++i)if(as_int(runtime.await(tasks[i],{}),{})!=i)throw std::runtime_error("result order");runtime.finish();tasks.clear();
 auto slow=runtime.start([](RuntimeContext& c,std::ostream&)->Value{for(;;){task_checkpoint(&c,{});std::this_thread::sleep_for(1ms);}},"int",{});
 auto result=runtime.await(slow,{},1ms);if(show(result)!="err(timeout)")throw std::runtime_error("timeout");runtime.finish();slow={};
 context.cancellation=std::make_shared<Cancellation>();auto failed=runtime.start([](RuntimeContext&,std::ostream&)->Value{runtime_error({},"failure","E4004");},"int",{});
 runtime.await(failed,{},1000ms);context.cancellation->requested=true;
 if(show(task_standard("state",{failed},{},&context))!="failed")throw std::runtime_error("completed failure changed status after parent cancellation");runtime.finish();failed={};context.cancellation.reset();
 release=false;for(unsigned i=0;i<64;++i)tasks.push_back(runtime.start([&](RuntimeContext& c,std::ostream&)->Value{while(!release){task_checkpoint(&c,{});std::this_thread::sleep_for(1ms);}return Value(std::int64_t(1));},"int",{}));
 bool limited=false;try{runtime.start([](RuntimeContext&,std::ostream&){return Value(std::int64_t(0));},"int",{});}catch(const Diagnostic& d){limited=d.code()=="E4099";}
 if(!limited)throw std::runtime_error("concurrent task bound");runtime.finish(true);tasks.clear();
 // 2.2a Fail-fast: a failing second task cancels an earlier 2s waiter promptly.
 {
     std::atomic<bool> waiter_entered{false};
     auto gid=runtime.begin_group();
     runtime.start([&](RuntimeContext& c,std::ostream&)->Value{
         waiter_entered=true;
         auto end=std::chrono::steady_clock::now()+2s;
         while(std::chrono::steady_clock::now()<end){task_checkpoint(&c,{});std::this_thread::sleep_for(1ms);}
         return Value(std::int64_t(0));
     },"int",{});
     runtime.start([&](RuntimeContext&,std::ostream&)->Value{
         while(!waiter_entered)std::this_thread::sleep_for(1ms);
         runtime_error({},"boom","E4004");
     },"int",{});
     auto t0=std::chrono::steady_clock::now();
     bool saw_error=false;
     try{runtime.end_group(gid,{});}catch(const Diagnostic& d){saw_error=(d.code()=="E4004");}
     auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-t0).count();
     if(!saw_error)throw std::runtime_error("fail-fast did not propagate E4004");
     if(ms>=800)throw std::runtime_error("fail-fast waited on slow earlier sibling: "+std::to_string(ms)+"ms");
     if(!runtime.children.empty())throw std::runtime_error("end_group did not reclaim group records");
 }
 // 2.2a Record reclamation: >4096 tasks across structured taskgroup scopes succeed
 // while preserving D002-c single-scope 4096 cumulative bound.
 for(int i=0;i<4200;++i){
     auto gid=runtime.begin_group();
     auto handle=runtime.start_resumable([i](RuntimeContext&,std::ostream&)->Routine<Value>{co_return Value(std::int64_t(i));},"int",{});
     if(as_int(runtime.await(handle,{}),{})!=i)throw std::runtime_error("reclamation value mismatch");
     runtime.end_group(gid,{});
 }
 if(!runtime.children.empty())throw std::runtime_error("taskgroup loop left unreclaimed children");
 runtime.finish();
 std::cout<<"Task concurrency barrier, ordering, timeout, fail-fast, reclamation and 64-worker bound OK\n";
}
