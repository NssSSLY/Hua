#include "hua/resume.hpp"
#include "hua/stdlib.hpp"
#include "hua/tasks.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#endif

namespace hua {
namespace {

using DnsClock = std::chrono::steady_clock;

constexpr std::size_t kMaxHostBytes = 253;
constexpr std::size_t kMaxLabelBytes = 63;
constexpr std::size_t kMaxResults = 64;
constexpr std::size_t kMaxQueuedJobs = 256;
constexpr std::int64_t kMaxTimeoutMs = 86400000;

void ensure_winsock() {
#ifdef _WIN32
    struct WinsockInit {
        WinsockInit() {
            WSADATA data{};
            (void)WSAStartup(MAKEWORD(2, 2), &data);
        }
    };
    static WinsockInit init;
    (void)init;
#endif
}

bool is_canceled(const RuntimeContext* context) noexcept {
    return context && !context->cleanup && context->cancellation &&
           context->cancellation->stopped();
}

Value dns_ok(Value payload, std::string ok_type) {
    return Value(ResultValue{true, result_box(std::move(payload)),
                             std::move(ok_type), "std.error.Value", true, false});
}

Value dns_err(std::string code, std::string message, std::string ok_type,
              std::string_view fn_name, std::string sys_domain = {},
              std::optional<std::int64_t> sys_code = {}) {
    auto data = std::make_shared<ErrorData>();
    data->domain = "dns";
    data->code = std::move(code);
    data->message = std::move(message);
    data->origin = "std.dns." + std::string(fn_name);
    data->native_domain = std::move(sys_domain);
    data->native_code = sys_code;
    return Value(ResultValue{false, result_box(Value(ErrorValue{std::move(data)})),
                             std::move(ok_type), "std.error.Value", true, false});
}

Value make_string_slice(const std::vector<std::string>& items) {
    auto values = managed<std::vector<Value>>();
    values->reserve(items.size());
    for (const auto& item : items) {
        values->emplace_back(item);
    }
    const auto n = values->size();
    return Value(SliceValue{std::move(values), 0, n, false, "string"});
}

// Parse strict numeric IPv4 or IPv6 literal and format into canonical string.
// Returns 4 for IPv4, 6 for IPv6, 0 if not a valid numeric IP literal.
int parse_numeric_ip(std::string_view text, std::string& canonical) {
    if (text.empty() || text.size() > 64) return 0;
    for (unsigned char ch : text) {
        if (ch <= 0x20 || ch == 0x7f || ch == '%') return 0;
    }
    ensure_winsock();
    const std::string s(text);
    in_addr v4{};
    if (inet_pton(AF_INET, s.c_str(), &v4) == 1) {
        char buf[INET_ADDRSTRLEN]{};
        if (inet_ntop(AF_INET, &v4, buf, sizeof(buf))) {
            canonical = buf;
            return 4;
        }
    }
    in6_addr v6{};
    if (inet_pton(AF_INET6, s.c_str(), &v6) == 1) {
        char buf[INET6_ADDRSTRLEN]{};
        if (inet_ntop(AF_INET6, &v6, buf, sizeof(buf))) {
            canonical = buf;
            return 6;
        }
    }
    return 0;
}

bool valid_hostname(std::string_view host) {
    if (host.empty() || host.size() > kMaxHostBytes) return false;
    for (unsigned char ch : host) {
        if (ch <= 0x20 || ch == 0x7f || ch == ':' || ch == '/' ||
            ch == '?' || ch == '#' || ch == '@' || ch == '%') {
            return false;
        }
    }
    if (host.front() == '.') return false;
    std::string_view body = host;
    if (body.back() == '.') {
        body.remove_suffix(1);
        if (body.empty()) return false;
    }
    std::size_t label_len = 0;
    for (char ch : body) {
        if (ch == '.') {
            if (label_len == 0 || label_len > kMaxLabelBytes) return false;
            label_len = 0;
        } else {
            ++label_len;
            if (label_len > kMaxLabelBytes) return false;
        }
    }
    return label_len > 0 && label_len <= kMaxLabelBytes;
}

enum class DnsOp { LookupHost, LookupV4, LookupV6, ReverseLookup };

DnsOp op_for(std::string_view name) {
    if (name == "lookup_host") return DnsOp::LookupHost;
    if (name == "lookup_v4") return DnsOp::LookupV4;
    if (name == "lookup_v6") return DnsOp::LookupV6;
    return DnsOp::ReverseLookup;
}

std::string ok_type_for(DnsOp op) {
    return op == DnsOp::ReverseLookup ? "string" : "[]string";
}

struct DnsJobOutcome {
    bool ok{false};
    std::vector<std::string> addrs;
    std::string hostname;
    std::string err_code;
    std::string err_message;
    std::string sys_domain;
    std::optional<std::int64_t> sys_code;
};

struct DnsJob {
    DnsOp op{DnsOp::LookupHost};
    std::string input;
    std::atomic<bool> done{false};
    std::mutex mutex;
    std::condition_variable cv;
    DnsJobOutcome outcome;
};

void map_gai_error(int rc, DnsJobOutcome& out) {
    out.ok = false;
#ifdef _WIN32
    out.sys_domain = "winsock";
    out.sys_code = static_cast<std::int64_t>(rc);
    if (rc == WSAHOST_NOT_FOUND || rc == WSANO_DATA || rc == EAI_NONAME) {
        out.err_code = "not_found";
        out.err_message = "DNS host not found";
        return;
    }
    if (rc == WSATRY_AGAIN || rc == EAI_AGAIN) {
        out.err_code = "temporary";
        out.err_message = "temporary DNS resolution failure";
        return;
    }
    out.err_code = "io";
    out.err_message = "DNS lookup failed";
#else
    out.sys_domain = "gai";
    out.sys_code = static_cast<std::int64_t>(rc);
    if (rc == EAI_NONAME
#ifdef EAI_NODATA
        || rc == EAI_NODATA
#endif
    ) {
        out.err_code = "not_found";
        out.err_message = gai_strerror(rc);
        return;
    }
    if (rc == EAI_AGAIN) {
        out.err_code = "temporary";
        out.err_message = gai_strerror(rc);
        return;
    }
    out.err_code = "io";
    out.err_message = gai_strerror(rc);
#endif
}

void execute_dns_job(const std::shared_ptr<DnsJob>& job) {
    ensure_winsock();
    DnsJobOutcome out;
    if (job->op == DnsOp::ReverseLookup) {
        sockaddr_storage ss{};
        socklen_t salen = 0;
        in_addr v4{};
        in6_addr v6{};
        if (inet_pton(AF_INET, job->input.c_str(), &v4) == 1) {
            auto* sin = reinterpret_cast<sockaddr_in*>(&ss);
            sin->sin_family = AF_INET;
            sin->sin_addr = v4;
            salen = sizeof(sockaddr_in);
        } else if (inet_pton(AF_INET6, job->input.c_str(), &v6) == 1) {
            auto* sin6 = reinterpret_cast<sockaddr_in6*>(&ss);
            sin6->sin6_family = AF_INET6;
            sin6->sin6_addr = v6;
            salen = sizeof(sockaddr_in6);
        } else {
            out.err_code = "invalid_argument";
            out.err_message = "expected numeric IP address";
        }
        if (salen > 0) {
            char hostbuf[NI_MAXHOST]{};
            const int rc = getnameinfo(reinterpret_cast<const sockaddr*>(&ss), salen,
                                       hostbuf, static_cast<socklen_t>(sizeof(hostbuf)),
                                       nullptr, 0, NI_NAMEREQD);
            if (rc == 0) {
                out.ok = true;
                out.hostname = hostbuf;
            } else {
                map_gai_error(rc, out);
            }
        }
    } else {
        addrinfo hints{};
        hints.ai_socktype = SOCK_STREAM;
        if (job->op == DnsOp::LookupV4) hints.ai_family = AF_INET;
        else if (job->op == DnsOp::LookupV6) hints.ai_family = AF_INET6;
        else hints.ai_family = AF_UNSPEC;

        addrinfo* res = nullptr;
        const int rc = getaddrinfo(job->input.c_str(), nullptr, &hints, &res);
        if (rc != 0) {
            map_gai_error(rc, out);
        } else {
            std::unordered_set<std::string> seen;
            for (addrinfo* p = res; p != nullptr && out.addrs.size() < kMaxResults; p = p->ai_next) {
                char buf[INET6_ADDRSTRLEN]{};
                const char* formatted = nullptr;
                if (p->ai_family == AF_INET) {
                    const auto* sin = reinterpret_cast<const sockaddr_in*>(p->ai_addr);
                    formatted = inet_ntop(AF_INET, &sin->sin_addr, buf, sizeof(buf));
                } else if (p->ai_family == AF_INET6) {
                    const auto* sin6 = reinterpret_cast<const sockaddr_in6*>(p->ai_addr);
                    formatted = inet_ntop(AF_INET6, &sin6->sin6_addr, buf, sizeof(buf));
                }
                if (formatted && *formatted) {
                    std::string ip_str(formatted);
                    if (seen.insert(ip_str).second) {
                        out.addrs.push_back(std::move(ip_str));
                    }
                }
            }
            freeaddrinfo(res);
            if (out.addrs.empty()) {
                out.ok = false;
                out.err_code = "not_found";
                out.err_message = "DNS lookup returned no addresses";
            } else {
                out.ok = true;
            }
        }
    }

    {
        std::lock_guard lock(job->mutex);
        job->outcome = std::move(out);
        job->done.store(true, std::memory_order_release);
    }
    job->cv.notify_all();
}

class DnsPool {
public:
    bool submit(std::shared_ptr<DnsJob> job) {
        std::lock_guard lock(mutex_);
        if (queue_.size() >= kMaxQueuedJobs) return false;
        queue_.push_back(std::move(job));
        if (idle_workers_ == 0 && total_workers_ < max_workers_) {
            ++total_workers_;
            std::thread(&DnsPool::worker_loop, this).detach();
        }
        cv_.notify_one();
        return true;
    }

private:
    void worker_loop() {
        for (;;) {
            std::shared_ptr<DnsJob> job;
            {
                std::unique_lock lock(mutex_);
                ++idle_workers_;
                cv_.wait(lock, [this] { return !queue_.empty(); });
                --idle_workers_;
                job = std::move(queue_.front());
                queue_.pop_front();
            }
            execute_dns_job(job);
        }
    }

    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<std::shared_ptr<DnsJob>> queue_;
    unsigned total_workers_{0};
    unsigned idle_workers_{0};
    unsigned max_workers_{std::clamp(std::thread::hardware_concurrency() * 2u, 4u, 16u)};
};

DnsPool& dns_pool() {
    // Immortal heap singleton avoids blocking process exit if a slow OS getaddrinfo is still pending.
    static auto* pool = new DnsPool();
    return *pool;
}

Value outcome_to_value(const DnsJobOutcome& out, DnsOp op, std::string_view fn_name) {
    const std::string ok_type = ok_type_for(op);
    if (!out.ok) {
        return dns_err(out.err_code, out.err_message, ok_type, fn_name,
                       out.sys_domain, out.sys_code);
    }
    if (op == DnsOp::ReverseLookup) {
        return dns_ok(Value(out.hostname), ok_type);
    }
    return dns_ok(make_string_slice(out.addrs), ok_type);
}

// Validate arguments and handle fast paths (pre-canceled, invalid_argument, numeric IP literal).
// Returns true if `out_result` is already populated without needing the blocking DNS pool.
bool validate_or_fast_path(const StandardFunction& f, const std::vector<Value>& args,
                           const SourceSpan& span, RuntimeContext* context,
                           std::string& validated_input, std::int64_t& timeout_ms,
                           Value& out_result) {
    if (args.size() != f.parameters.size()) {
        runtime_error(span, "standard function argument count mismatch", "E4003");
    }
    const auto op = op_for(f.name);
    const std::string ok_type = ok_type_for(op);
    const std::string input = string_value(args[0].data);
    timeout_ms = as_int(args[1], span);

    if (is_canceled(context)) {
        out_result = dns_err("canceled", "DNS lookup canceled", ok_type, f.name);
        return true;
    }
    if (timeout_ms < 1 || timeout_ms > kMaxTimeoutMs) {
        out_result = dns_err("invalid_argument", "timeout_ms must be in 1..86400000", ok_type, f.name);
        return true;
    }

    if (op == DnsOp::ReverseLookup) {
        std::string canonical;
        if (parse_numeric_ip(input, canonical) == 0) {
            out_result = dns_err("invalid_argument", "reverse_lookup requires a valid numeric IP address", ok_type, f.name);
            return true;
        }
        validated_input = std::move(canonical);
        return false;
    }

    // Numeric IP literal fast path (0 blocking pool / 0 network I/O).
    std::string canonical;
    const int family = parse_numeric_ip(input, canonical);
    if (family != 0) {
        if ((op == DnsOp::LookupV4 && family != 4) || (op == DnsOp::LookupV6 && family != 6)) {
            out_result = dns_err("not_found", "IP literal family does not match lookup family", ok_type, f.name);
            return true;
        }
        out_result = dns_ok(make_string_slice({canonical}), ok_type);
        return true;
    }

    if (!valid_hostname(input)) {
        out_result = dns_err("invalid_argument", "invalid DNS host name", ok_type, f.name);
        return true;
    }
    validated_input = input;
    return false;
}

} // namespace

bool try_dns_fast(const StandardFunction& f, const std::vector<Value>& args,
                  const SourceSpan& span, RuntimeContext* context, Value& result) {
    std::string input;
    std::int64_t timeout_ms = 0;
    return validate_or_fast_path(f, args, span, context, input, timeout_ms, result);
}

Routine<Value> dns_invoke_async(const StandardFunction& f, const std::vector<Value>& args,
                                const SourceSpan& span, RuntimeContext* context) {
    std::string input;
    std::int64_t timeout_ms = 0;
    Value fast;
    if (validate_or_fast_path(f, args, span, context, input, timeout_ms, fast)) {
        co_return fast;
    }
    const auto op = op_for(f.name);
    const std::string ok_type = ok_type_for(op);
    auto job = std::make_shared<DnsJob>();
    job->op = op;
    job->input = std::move(input);
    if (!dns_pool().submit(job)) {
        co_return dns_err("busy", "DNS resolver worker pool is saturated", ok_type, f.name);
    }

    const auto deadline = DnsClock::now() + std::chrono::milliseconds(timeout_ms);
    for (;;) {
        if (is_canceled(context)) {
            co_return dns_err("canceled", "DNS lookup canceled", ok_type, f.name);
        }
        if (job->done.load(std::memory_order_acquire)) {
            std::lock_guard lock(job->mutex);
            co_return outcome_to_value(job->outcome, op, f.name);
        }
        if (DnsClock::now() >= deadline) {
            co_return dns_err("timeout", "DNS lookup timed out", ok_type, f.name);
        }
        if (!context) {
            std::unique_lock lock(job->mutex);
            job->cv.wait_until(lock, deadline, [&] {
                return job->done.load(std::memory_order_acquire);
            });
            continue;
        }
        co_await Suspend{[job, context] {
            return job->done.load(std::memory_order_acquire) || is_canceled(context);
        }, deadline};
    }
}

Value invoke_dns_standard(const StandardFunction& f, const std::vector<Value>& args,
                          const SourceSpan& span, RuntimeContext* context) {
    std::string input;
    std::int64_t timeout_ms = 0;
    Value fast;
    if (validate_or_fast_path(f, args, span, context, input, timeout_ms, fast)) {
        return fast;
    }
    const auto op = op_for(f.name);
    const std::string ok_type = ok_type_for(op);
    auto job = std::make_shared<DnsJob>();
    job->op = op;
    job->input = std::move(input);
    if (!dns_pool().submit(job)) {
        return dns_err("busy", "DNS resolver worker pool is saturated", ok_type, f.name);
    }

    const auto deadline = DnsClock::now() + std::chrono::milliseconds(timeout_ms);
    std::unique_lock lock(job->mutex);
    for (;;) {
        if (is_canceled(context)) {
            return dns_err("canceled", "DNS lookup canceled", ok_type, f.name);
        }
        if (job->done.load(std::memory_order_acquire)) {
            return outcome_to_value(job->outcome, op, f.name);
        }
        const auto now = DnsClock::now();
        if (now >= deadline) {
            return dns_err("timeout", "DNS lookup timed out", ok_type, f.name);
        }
        const auto slice_until = context
            ? std::min(deadline, now + std::chrono::milliseconds(10))
            : deadline;
        job->cv.wait_until(lock, slice_until, [&] {
            return job->done.load(std::memory_order_acquire);
        });
    }
}

} // namespace hua
