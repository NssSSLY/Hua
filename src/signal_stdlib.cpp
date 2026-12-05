#include "hua/resume.hpp"
#include "hua/stream.hpp"
#include "hua/tasks.hpp"
#include <algorithm>
#include <array>
#include <cerrno>
#include <condition_variable>
#include <csignal>
#include <mutex>
#include <system_error>
#include <thread>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#elif defined(__linux__)
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#endif

namespace hua {
namespace {
constexpr std::array<std::string_view,6> names{
    "SIGBREAK","SIGHUP","SIGINT","SIGTERM","SIGUSR1","SIGUSR2"};
constexpr unsigned bit(unsigned id) { return 1u << id; }
#ifdef _WIN32
constexpr unsigned supported_mask = bit(0) | bit(2) | bit(3);
#elif defined(__linux__)
constexpr unsigned supported_mask = bit(1) | bit(2) | bit(3) | bit(4) | bit(5);
constexpr std::array<int,6> numbers{0,SIGHUP,SIGINT,SIGTERM,SIGUSR1,SIGUSR2};
#else
constexpr unsigned supported_mask = 0;
#endif

struct Subscription {
    unsigned mask{};
    bool closed{};
    std::array<unsigned,64> queue{};
    unsigned head{}, size{}, deferred{};
    void enqueue(unsigned id) noexcept {
        if (size < queue.size()) {
            queue[(head + size++) % queue.size()] = id;
            return;
        }
        for (unsigned i = 0; i < size; ++i)
            if (queue[(head + i) % queue.size()] == id) return;
        deferred |= bit(id);
    }
    unsigned pop() noexcept {
        const auto id = queue[head];
        head = (head + 1) % queue.size();
        --size;
        for (unsigned next = 0; next < names.size(); ++next) {
            if (!(deferred & bit(next))) continue;
            deferred &= ~bit(next);
            enqueue(next);
            break;
        }
        return id;
    }
};

std::atomic<bool> broker_alive{false};
#if defined(_WIN32) || defined(__linux__)
static_assert(std::atomic<unsigned>::is_always_lock_free);
std::atomic<unsigned> pending{};
constexpr auto stopping = bit(7);
#ifdef _WIN32
constexpr auto crt_term = bit(6);
HANDLE wake_event{};
void post(unsigned mask) noexcept {
    pending.fetch_or(mask, std::memory_order_release);
    SetEvent(wake_event);
}
BOOL WINAPI console_signal(DWORD kind) {
    unsigned mask{};
    switch (kind) {
        case CTRL_C_EVENT: mask = bit(2); break;
        case CTRL_BREAK_EVENT: mask = bit(0); break;
        case CTRL_CLOSE_EVENT: case CTRL_SHUTDOWN_EVENT: mask = bit(3); break;
        default: return FALSE;
    }
    // Upper bits describe the installed interest for the shared console handler.
    auto state = pending.load(std::memory_order_acquire);
    do {
        if (!(state & (mask << 8))) return FALSE;
    } while (!pending.compare_exchange_weak(state, state | mask,
                                            std::memory_order_acq_rel, std::memory_order_acquire));
    SetEvent(wake_event);
    return TRUE;
}
void crt_signal(int) { post(bit(3) | crt_term); }
#else
int wake_pipe[2]{-1,-1};
void post(unsigned mask) noexcept {
    const auto saved = errno;
    pending.fetch_or(mask, std::memory_order_release);
    const unsigned char byte = 1;
    while (write(wake_pipe[1], &byte, 1) < 0 && errno == EINTR) {}
    errno = saved;
}
void posix_signal(int number) {
    for (unsigned id = 1; id < numbers.size(); ++id)
        if (numbers[id] == number) { post(bit(id)); return; }
}
#endif
#endif

class Broker {
public:
    std::mutex mutex;
    std::condition_variable changed;
    std::array<std::shared_ptr<Subscription>,64> subscriptions{};
    std::array<unsigned,names.size()> counts{};
    std::thread dispatcher;
#ifdef _WIN32
    using Handler = void (*)(int);
    Handler previous_term{};
    bool console_installed{};
#elif defined(__linux__)
    std::array<struct sigaction,names.size()> previous{};
#endif

    Broker() noexcept { broker_alive.store(true, std::memory_order_release); }

    ~Broker() {
        broker_alive.store(false, std::memory_order_release);
#if defined(_WIN32) || defined(__linux__)
        if (!dispatcher.joinable()) return;
        post(stopping);
        dispatcher.join();
        // OS callbacks already entered on another thread may still use the
        // wake primitive. It remains valid through process teardown.
#endif
    }

    void notify() noexcept {
        changed.notify_all();
        notify_task_scheduler();
    }

    bool deliver(unsigned mask) noexcept {
        bool delivered{};
        for (auto& sub : subscriptions) {
            if (!sub || !(sub->mask & mask)) continue;
            for (unsigned id = 0; id < names.size(); ++id)
                if (sub->mask & mask & bit(id)) sub->enqueue(id);
            delivered = true;
        }
        return delivered;
    }

    std::error_code start() {
#if defined(_WIN32) || defined(__linux__)
        if (dispatcher.joinable()) return {};
#ifdef _WIN32
        wake_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!wake_event) return {static_cast<int>(GetLastError()),std::system_category()};
#else
        if (pipe2(wake_pipe, O_NONBLOCK | O_CLOEXEC) < 0) return {errno,std::generic_category()};
#endif
        try {
            dispatcher = std::thread([this] { dispatch(); });
        } catch (const std::system_error& error) {
#ifdef _WIN32
            CloseHandle(wake_event);
#else
            ::close(wake_pipe[0]);
            ::close(wake_pipe[1]);
#endif
            return error.code();
        }
#endif
        return {};
    }

    std::error_code install(unsigned id) {
#ifdef _WIN32
        if (!console_installed) {
            if (!SetConsoleCtrlHandler(console_signal, TRUE))
                return {static_cast<int>(GetLastError()),std::system_category()};
            console_installed = true;
        }
        if (id == 3) {
            previous_term = std::signal(SIGTERM, crt_signal);
            if (previous_term == SIG_ERR) {
                const auto error = errno;
                if (!counts[0] && !counts[2] && SetConsoleCtrlHandler(console_signal,FALSE))
                    console_installed = false;
                return {error,std::generic_category()};
            }
        }
        pending.fetch_or(bit(id) << 8, std::memory_order_release);
#elif defined(__linux__)
        struct sigaction action{};
        action.sa_handler = posix_signal;
        sigemptyset(&action.sa_mask);
        action.sa_flags = SA_RESTART;
        if (sigaction(numbers[id], &action, &previous[id]) < 0)
            return {errno,std::generic_category()};
#endif
        return {};
    }

    std::error_code uninstall(unsigned id) noexcept {
#ifdef _WIN32
        pending.fetch_and(~((bit(id) << 8) | bit(id) | (id == 3 ? crt_term : 0)),
                          std::memory_order_acq_rel);
        std::error_code error;
        if (id == 3 && std::signal(SIGTERM, previous_term) == SIG_ERR)
            error = {errno,std::generic_category()};
        if (!counts[0] && !counts[2] && !counts[3] && console_installed) {
            if (SetConsoleCtrlHandler(console_signal,FALSE)) console_installed = false;
            else if (!error) error = {static_cast<int>(GetLastError()),std::system_category()};
        }
        return error;
#elif defined(__linux__)
        if (sigaction(numbers[id], &previous[id], nullptr) < 0)
            return {errno,std::generic_category()};
        pending.fetch_and(~bit(id),std::memory_order_acq_rel);
#endif
        return {};
    }

    std::error_code detach(Subscription& sub) noexcept {
        std::error_code error;
        {
            std::lock_guard lock(mutex);
            if (sub.closed || !sub.mask) return {};
            sub.closed = true;
            for (unsigned id = 0; id < names.size(); ++id) {
                if (!(sub.mask & bit(id)) || --counts[id] != 0) continue;
                const auto failure = uninstall(id);
                if (!error) error = failure;
            }
            for (auto& slot : subscriptions)
                if (slot.get() == &sub) { slot.reset(); break; }
        }
        notify();
        return error;
    }

private:
#if defined(_WIN32) || defined(__linux__)
    void dispatch() {
        for (;;) {
#ifdef _WIN32
            if (WaitForSingleObject(wake_event, INFINITE) != WAIT_OBJECT_0) return;
#else
            pollfd fd{wake_pipe[0],POLLIN,0};
            int status;
            do { status = poll(&fd,1,-1); } while (status < 0 && errno == EINTR);
            if (status < 0) return;
            // A single bounded read is enough. The pipe remains readable if
            // more wake bytes arrive while the bitmap is being drained.
            unsigned char buffer[256];
            const auto ignored = read(wake_pipe[0],buffer,sizeof buffer);
            (void)ignored;
#endif
            bool delivered;
            {
                std::lock_guard lock(mutex);
                const auto mask = pending.fetch_and(~255u,std::memory_order_acq_rel);
                if (mask & stopping) return;
#ifdef _WIN32
                // CRT handlers are one-shot. Re-arm only while subscribed.
                if ((mask & crt_term) && counts[3]) std::signal(SIGTERM, crt_signal);
#endif
                delivered = deliver(mask);
            }
            if (delivered) notify();
        }
    }
#endif
};

Broker& broker() {
    // Construct the scheduler first so it outlives the dispatch thread.
    static Broker instance = [] { notify_task_scheduler(); return Broker{}; }();
    return instance;
}
} // namespace

struct SignalSubscriptionData {
    std::shared_ptr<Subscription> state = std::make_shared<Subscription>();
    ~SignalSubscriptionData() {
        if (state->mask && broker_alive.load(std::memory_order_acquire))
            broker().detach(*state);
    }
};

namespace {
constexpr auto handle_type = "std.signal.Subscription";
Value success(Value value, const std::string& type) {
    return Value(ResultValue{true,type == "void" ? nullptr : result_box(std::move(value)),
                             type,"std.error.Value",true,false});
}
Value failure(std::string code, std::string message, const std::string& result,
              const std::string& operation, std::error_code native = {}) {
    return stream_error_result({"signal",std::move(code),std::move(message),
                                native ? native.category().name() : "",
                                native ? std::optional<std::int64_t>(native.value()) : std::nullopt},
                               result,"std.signal." + operation);
}
int lookup(std::string_view name) {
    for (unsigned id = 0; id < names.size(); ++id)
        if (names[id] == name) return static_cast<int>(id);
    return -1;
}
bool canceled(RuntimeContext* context) {
    return context && !context->cleanup && context->cancellation && context->cancellation->stopped();
}
}

bool try_signal_wait_fast(const StandardFunction& f,const std::vector<Value>& args,
                          const SourceSpan& span,RuntimeContext* context,Value& out) {
    if (args.size() != f.parameters.size()) runtime_error(span,"standard function argument count mismatch","E4003");
    const auto* handle = cget_if<SignalSubscriptionValue>(&args[0].data);
    if (!handle || !handle->data) runtime_error(span,"expected std.signal.Subscription","E4003");
    const auto timeout = f.name == "try_recv" ? 0 : as_int(args[1],span);
    if (timeout > 86400000) {
        out = failure("invalid_argument","timeout_ms exceeds 86400000","string?",f.name);
        return true;
    }
    auto& service = broker();
    auto& sub = *handle->data->state;
    std::lock_guard lock(service.mutex);
    if (sub.closed) {
        out = failure("closed","subscription is closed","string?",f.name);
        return true;
    }
    if (canceled(context)) {
        out = failure("canceled","signal wait canceled","string?",f.name);
        return true;
    }
    if (sub.size) {
        out = success(Value(std::string(names[sub.pop()])),"string?");
        return true;
    }
    if (timeout == 0) {
        out = success({},"string?");
        return true;
    }
    return false;
}

Routine<Value> signal_wait(const StandardFunction& f,const std::vector<Value>& args,
                           const SourceSpan& span,RuntimeContext* context) {
    if (args.size() != f.parameters.size()) runtime_error(span,"standard function argument count mismatch","E4003");
    const auto* handle = cget_if<SignalSubscriptionValue>(&args[0].data);
    if (!handle || !handle->data) runtime_error(span,"expected std.signal.Subscription","E4003");
    const auto timeout = f.name == "try_recv" ? 0 : as_int(args[1],span);
    if (timeout > 86400000)
        co_return failure("invalid_argument","timeout_ms exceeds 86400000","string?",f.name);
    const auto deadline = timeout < 0 ? Clock::time_point::max() :
        Clock::now() + std::chrono::milliseconds(timeout);
    auto& service = broker();
    auto& sub = *handle->data->state;
    bool entered = false;
    const auto ready_locked = [&] { return sub.closed || sub.size || canceled(context); };
    for (;;) {
        {
            std::unique_lock lock(service.mutex);
            if (!entered && sub.closed)
                co_return failure("closed","subscription is closed","string?",f.name);
            entered = true;
            if (canceled(context))
                co_return failure("canceled","signal wait canceled","string?",f.name);
            if (sub.size) co_return success(Value(std::string(names[sub.pop()])),"string?");
            if (sub.closed) co_return success({},"string?");
            if (timeout >= 0 && Clock::now() >= deadline) co_return success({},"string?");
            if (!context) {
                if (timeout < 0) service.changed.wait(lock, ready_locked);
                else service.changed.wait_until(lock, deadline, ready_locked);
                continue;
            }
        }
        co_await Suspend{[&] { std::lock_guard lock(service.mutex); return ready_locked(); }, deadline};
    }
}

Value invoke_signal_standard(const StandardFunction& f,const std::vector<Value>& args,
                             const SourceSpan& span,RuntimeContext* context) {
    if (f.name == "supported") {
        auto values = managed<std::vector<Value>>();
        for (unsigned id = 0; id < names.size(); ++id)
            if (supported_mask & bit(id)) values->emplace_back(std::string(names[id]));
        const auto size = values->size();
        return Value(SliceValue{std::move(values),0,size,false,"string"});
    }
    if (f.name == "wait" || f.name == "try_recv") {
        // The synchronous bridge executes outside a resumable task. A poll
        // never suspends and still observes the current cancellation state.
        auto operation = signal_wait(f,args,span,f.name == "try_recv" ? context : nullptr);
        operation.handle.resume();
        return operation.take();
    }
    auto& service = broker();
    if (f.name == "close") {
        const auto* handle = cget_if<SignalSubscriptionValue>(&args[0].data);
        if (!handle || !handle->data) runtime_error(span,"expected std.signal.Subscription","E4003");
        const auto error = service.detach(*handle->data->state);
        if (error) return failure("os","unable to restore signal handler","void",f.name,error);
        return success({},"void");
    }
    if (f.name == "raise") {
        const auto id = lookup(string_value(args[0].data));
        if (id < 0) return failure("invalid_argument","invalid signal name","void",f.name);
        if (!(supported_mask & bit(id))) return failure("unsupported","signal is unavailable","void",f.name);
        {
            std::lock_guard lock(service.mutex);
            if (!service.deliver(bit(id))) return failure("unhandled","no active subscription","void",f.name);
        }
        service.notify();
        return success({},"void");
    }
    const auto* list = cget_if<SliceValue>(&args[0].data);
    if (!list || !list->length || list->length > 16)
        return failure("invalid_argument","expected 1–16 signal names",handle_type,f.name);
    unsigned mask{};
    for (std::size_t i = 0; i < list->length; ++i) {
        const auto id = lookup(string_value(sequence_copy_source(*list,i).data));
        if (id < 0) return failure("invalid_argument","invalid signal name",handle_type,f.name);
        if (!(supported_mask & bit(id))) return failure("unsupported","signal is unavailable",handle_type,f.name);
        mask |= bit(id);
    }
    auto handle = std::make_shared<SignalSubscriptionData>();
    std::unique_lock lock(service.mutex);
    auto slot = std::find(service.subscriptions.begin(),service.subscriptions.end(),nullptr);
    if (slot == service.subscriptions.end())
        return failure("limit","at most 64 subscriptions are active",handle_type,f.name);
    if (auto error = service.start())
        return failure("os","unable to start signal dispatcher",handle_type,f.name,error);
    unsigned acquired{};
    for (unsigned id = 0; id < names.size(); ++id) {
        if (!(mask & bit(id))) continue;
        if (!service.counts[id]) {
            if (auto error = service.install(id)) {
                for (unsigned prev = 0; prev < id; ++prev)
                    if ((acquired & bit(prev)) && --service.counts[prev] == 0) service.uninstall(prev);
                return failure("os","unable to install signal handler",handle_type,f.name,error);
            }
        }
        acquired |= bit(id);
        ++service.counts[id];
    }
    handle->state->mask = mask;
    *slot = handle->state;
    lock.unlock();
    return success(Value(SignalSubscriptionValue{std::move(handle)}),handle_type);
}
}
