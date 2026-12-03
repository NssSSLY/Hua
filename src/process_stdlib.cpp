// std.process (since 28): run a child to completion and collect its output. No shell;
// argv is passed as is. Pipes are drained concurrently, so a child that fills one cannot
// deadlock. The whole process tree is killed on timeout, output limit and cancellation.
// Helper threads only touch plain host strings; Values are built after they have joined.
#include "hua/stdlib.hpp"
#include "hua/stream.hpp"
#include "hua/tasks.hpp"
#include <atomic>
#include <chrono>
#include <map>
#include <mutex>
#include <thread>
#include <system_error>
#include <utility>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "windows_command_line.hpp"
#else
#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>
#ifdef __linux__
#include <pthread.h>
#include <spawn.h>
#endif
#include <unistd.h>
extern char** environ;
#endif
namespace hua {
namespace {
using I = std::int64_t;
using Clock = std::chrono::steady_clock;
constexpr std::size_t max_output = 128 * 1024 * 1024;

struct Request {
    std::vector<std::string> argv;
    const std::string* input{};
    I timeout_ms{};
    std::string cwd;
    std::map<std::string, std::string> env;
    const Cancellation* cancel{};
};
struct Outcome {
    I code{-1};
    std::string out, err, problem;
    bool canceled{};
};
bool has_nul(const std::string& text) { return text.find('\0') != std::string::npos; }

#ifdef _WIN32
using windows_command_line::append_argument;
using windows_command_line::wide;
struct Handle {
    HANDLE value{};
    ~Handle() { reset(); }
    void reset() { if (value) { CloseHandle(value); value = nullptr; } }
};
std::wstring upper_key(std::wstring key) {
    if (!key.empty()) CharUpperBuffW(key.data(), static_cast<DWORD>(key.size()));
    return key;
}
// The current environment with overrides applied; names compare case-insensitively on Windows.
std::wstring environment_block(const std::map<std::string, std::string>& extra) {
    std::map<std::wstring, std::wstring> merged;
    auto* block = GetEnvironmentStringsW();
    for (auto* p = block; p && *p; p += wcslen(p) + 1) {
        const std::wstring entry(p);
        const auto at = entry.find(L'=', 1);
        if (at != std::wstring::npos) merged[upper_key(entry.substr(0, at))] = entry;
    }
    if (block) FreeEnvironmentStringsW(block);
    for (const auto& [k, v] : extra) merged[upper_key(wide(k))] = wide(k) + L'=' + wide(v);
    std::wstring out;
    for (const auto& [_, entry] : merged) { out += entry; out += L'\0'; }
    out += L'\0';
    return out;
}
void reader(HANDLE pipe, std::string& out, std::atomic<bool>& overflow) {
    char buffer[65536];
    DWORD got = 0;
    while (ReadFile(pipe, buffer, sizeof buffer, &got, nullptr) && got) {
        if (out.size() + got > max_output) { overflow = true; return; }
        out.append(buffer, got);
    }
}
void writer(HANDLE pipe, const std::string& data) {
    std::size_t at = 0;
    while (at < data.size()) {
        DWORD wrote = 0;
        const auto chunk = static_cast<DWORD>(std::min<std::size_t>(data.size() - at, 1 << 20));
        if (!WriteFile(pipe, data.data() + at, chunk, &wrote, nullptr)) return;
        at += wrote;
    }
}
Outcome run_child(const Request& request) {
    Outcome outcome;
    auto start_failed = [&](const char* step) { outcome.problem = std::string("PROCESS_START: ") + step + " failed (" + std::to_string(GetLastError()) + ")"; return outcome; };
    SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
    Handle in_read, in_write, out_read, out_write, err_read, err_write;
    if (!CreatePipe(&in_read.value, &in_write.value, &inherit, 0) || !CreatePipe(&out_read.value, &out_write.value, &inherit, 0) || !CreatePipe(&err_read.value, &err_write.value, &inherit, 0)) return start_failed("CreatePipe");
    SetHandleInformation(in_write.value, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(out_read.value, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(err_read.value, HANDLE_FLAG_INHERIT, 0);
    Handle job;
    job.value = CreateJobObjectW(nullptr, nullptr);
    if (!job.value) return start_failed("CreateJobObject");
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job.value, JobObjectExtendedLimitInformation, &limits, sizeof limits);
    // Inherit only this child's pipes, even when other Tasks spawn at the same time.
    HANDLE inherited[] = {in_read.value, out_write.value, err_write.value};
    SIZE_T attribute_size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attribute_size);
    std::string attribute_storage(attribute_size, '\0');
    auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attribute_storage.data());
    if (!InitializeProcThreadAttributeList(attributes, 1, 0, &attribute_size)) return start_failed("InitializeProcThreadAttributeList");
    UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited, sizeof inherited, nullptr, nullptr);
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof startup;
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = in_read.value;
    startup.StartupInfo.hStdOutput = out_write.value;
    startup.StartupInfo.hStdError = err_write.value;
    startup.lpAttributeList = attributes;
    std::wstring line;
    for (const auto& arg : request.argv) append_argument(line, wide(arg));
    const auto block = environment_block(request.env);
    const auto directory = wide(request.cwd);
    PROCESS_INFORMATION process{};
    const BOOL created = CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE, CREATE_SUSPENDED | CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT,
        const_cast<wchar_t*>(block.c_str()), directory.empty() ? nullptr : directory.c_str(), &startup.StartupInfo, &process);
    const auto start_error = GetLastError();
    DeleteProcThreadAttributeList(attributes);
    if (!created) { SetLastError(start_error); return start_failed("CreateProcess"); }
    Handle process_handle, thread_handle;
    process_handle.value = process.hProcess;
    thread_handle.value = process.hThread;
    AssignProcessToJobObject(job.value, process.hProcess);
    ResumeThread(process.hThread);
    in_read.reset();
    out_write.reset();
    err_write.reset();
    std::atomic<bool> overflow{false};
    HANDLE stdin_pipe = in_write.value;
    in_write.value = nullptr;
    std::thread feed([&] { writer(stdin_pipe, *request.input); CloseHandle(stdin_pipe); });
    std::thread drain_out([&] { reader(out_read.value, outcome.out, overflow); });
    std::thread drain_err([&] { reader(err_read.value, outcome.err, overflow); });
    const auto deadline = Clock::now() + std::chrono::milliseconds(request.timeout_ms);
    bool killed = false;
    auto kill_tree = [&](const char* why) { if (why) outcome.problem = why; TerminateJobObject(job.value, 1); killed = true; };
    while (WaitForSingleObject(process.hProcess, 10) == WAIT_TIMEOUT) {
        if (killed) continue;
        if (request.cancel && request.cancel->stopped()) { outcome.canceled = true; kill_tree(nullptr); }
        else if (overflow) kill_tree("PROCESS_OUTPUT_LIMIT: output exceeds 128 MiB");
        else if (request.timeout_ms > 0 && Clock::now() >= deadline) kill_tree("PROCESS_TIMEOUT: time limit exceeded");
    }
    if (!killed && overflow) kill_tree("PROCESS_OUTPUT_LIMIT: output exceeds 128 MiB");
    DWORD code = 0;
    GetExitCodeProcess(process.hProcess, &code);
    // Descendants still hold the pipes open; ending the job lets the readers finish.
    TerminateJobObject(job.value, 1);
    feed.join();
    drain_out.join();
    drain_err.join();
    if (overflow && outcome.problem.empty()) outcome.problem = "PROCESS_OUTPUT_LIMIT: output exceeds 128 MiB";
    outcome.code = outcome.problem.empty() && !outcome.canceled ? static_cast<I>(code) : -1;
    return outcome;
}
#else
// POSIX path: not exercised on the development machine.
void close_fd(int& fd) { if (fd >= 0) { close(fd); fd = -1; } }
Outcome run_child(const Request& request) {
    Outcome outcome;
    int in[2]{-1, -1}, out[2]{-1, -1}, err[2]{-1, -1}, report[2]{-1, -1};
    auto start_failed = [&](const char* step, int code) { outcome.problem = std::string("PROCESS_START: ") + step + " failed (" + std::strerror(code) + ")"; return outcome; };
    if (pipe2(in, O_CLOEXEC) || pipe2(out, O_CLOEXEC) || pipe2(err, O_CLOEXEC) || pipe2(report, O_CLOEXEC)) return start_failed("pipe", errno);
    std::vector<char*> args;
    for (const auto& a : request.argv) args.push_back(const_cast<char*>(a.c_str()));
    args.push_back(nullptr);
    std::map<std::string, std::string> merged;
    for (auto** p = environ; p && *p; ++p) { std::string entry(*p); const auto at = entry.find('='); if (at != std::string::npos) merged[entry.substr(0, at)] = entry.substr(at + 1); }
    for (const auto& [k, v] : request.env) merged[k] = v;
    std::vector<std::string> entries;
    for (const auto& [k, v] : merged) entries.push_back(k + "=" + v);
    std::vector<char*> envp;
    for (auto& e : entries) envp.push_back(e.data());
    envp.push_back(nullptr);
    const pid_t child = fork();
    if (child < 0) return start_failed("fork", errno);
    if (child == 0) {
        setpgid(0, 0);
        dup2(in[0], 0);
        dup2(out[1], 1);
        dup2(err[1], 2);
        if (request.cwd.empty() || chdir(request.cwd.c_str()) == 0) {
            environ = envp.data();
            execvp(args[0], args.data());
        }
        const int code = errno;
        (void)!write(report[1], &code, sizeof code);
        _exit(127);
    }
    setpgid(child, child);
    close_fd(in[0]);
    close_fd(out[1]);
    close_fd(err[1]);
    close_fd(report[1]);
    int exec_error = 0;
    const bool exec_failed = read(report[0], &exec_error, sizeof exec_error) == static_cast<ssize_t>(sizeof exec_error);
    close_fd(report[0]);
    if (exec_failed) {
        int status;
        waitpid(child, &status, 0);
        close_fd(in[1]);
        close_fd(out[0]);
        close_fd(err[0]);
        return start_failed("exec", exec_error);
    }
    signal(SIGPIPE, SIG_IGN);
    fcntl(in[1], F_SETFL, O_NONBLOCK);
    std::size_t sent = 0;
    if (request.input->empty()) close_fd(in[1]);
    const auto deadline = Clock::now() + std::chrono::milliseconds(request.timeout_ms);
    bool killed = false, overflow = false;
    auto kill_tree = [&](const char* why) { if (why) outcome.problem = why; kill(-child, SIGKILL); killed = true; };
    while (out[0] >= 0 || err[0] >= 0) {
        if (!killed) {
            if (request.cancel && request.cancel->stopped()) { outcome.canceled = true; kill_tree(nullptr); }
            else if (overflow) kill_tree("PROCESS_OUTPUT_LIMIT: output exceeds 128 MiB");
            else if (request.timeout_ms > 0 && Clock::now() >= deadline) kill_tree("PROCESS_TIMEOUT: time limit exceeded");
        }
        pollfd fds[3]{{out[0], POLLIN, 0}, {err[0], POLLIN, 0}, {in[1], POLLOUT, 0}};
        if (poll(fds, 3, 10) < 0 && errno != EINTR) break;
        char buffer[65536];
        auto drain = [&](pollfd& p, int& fd, std::string& into) {
            if (fd < 0 || !(p.revents & (POLLIN | POLLHUP | POLLERR))) return;
            const auto got = read(fd, buffer, sizeof buffer);
            if (got > 0) { if (into.size() + static_cast<std::size_t>(got) > max_output) overflow = true; else into.append(buffer, static_cast<std::size_t>(got)); }
            else if (got == 0 || errno != EINTR) close_fd(fd);
        };
        drain(fds[0], out[0], outcome.out);
        drain(fds[1], err[0], outcome.err);
        if (in[1] >= 0 && (fds[2].revents & (POLLOUT | POLLERR | POLLHUP))) {
            const auto wrote = write(in[1], request.input->data() + sent, request.input->size() - sent);
            if (wrote > 0) sent += static_cast<std::size_t>(wrote);
            if (sent == request.input->size() || (wrote < 0 && errno != EAGAIN && errno != EINTR)) close_fd(in[1]);
        }
        // The child is gone: end any descendant still holding the pipes open.
        int status;
        if (!killed && waitpid(child, &status, WNOHANG) == child) {
            outcome.code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
            kill(-child, SIGKILL);
            killed = true;
            close_fd(in[1]);
            while (out[0] >= 0 || err[0] >= 0) {
                pollfd rest[2]{{out[0], POLLIN, 0}, {err[0], POLLIN, 0}};
                if (poll(rest, 2, 100) <= 0) break;
                drain(rest[0], out[0], outcome.out);
                drain(rest[1], err[0], outcome.err);
            }
            close_fd(out[0]);
            close_fd(err[0]);
            return outcome;
        }
    }
    close_fd(in[1]);
    close_fd(out[0]);
    close_fd(err[0]);
    int status = 0;
    if (!killed) waitpid(child, &status, 0);
    else { kill(-child, SIGKILL); waitpid(child, &status, 0); }
    if (outcome.problem.empty() && !outcome.canceled) outcome.code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    return outcome;
}
#endif
Value bytes_value(std::string text) { return Value(BytesValue{managed<const std::string>(std::move(text))}); }

#ifdef _WIN32
class PipeReaderBackend final : public StreamReaderBackend {
    std::mutex mutex_;
    HANDLE pipe_{};
public:
    explicit PipeReaderBackend(HANDLE h) : pipe_(h) {}
    ~PipeReaderBackend() override { (void)close(); }
    StreamReadResult read(std::size_t max_bytes, RuntimeContext*) override {
        HANDLE h = nullptr;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            h = pipe_;
        }
        if (!h) return {std::nullopt, StreamError{"io", "closed", "pipe reader is closed", "", {}}};
        std::size_t want = std::min<std::size_t>(max_bytes, 65536);
        std::string buf(want, '\0');
        DWORD got = 0;
        if (!ReadFile(h, buf.data(), static_cast<DWORD>(want), &got, nullptr)) {
            DWORD err = GetLastError();
            if (err == ERROR_BROKEN_PIPE || err == ERROR_HANDLE_EOF) {
                return {std::nullopt, std::nullopt};
            }
            return {std::nullopt, StreamError{"io", "io", "pipe read failed", "win32", static_cast<std::int64_t>(err)}};
        }
        if (got == 0) return {std::nullopt, std::nullopt};
        buf.resize(got);
        return {std::move(buf), std::nullopt};
    }
    std::optional<StreamError> close() override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (pipe_) {
            CloseHandle(pipe_);
            pipe_ = nullptr;
        }
        return std::nullopt;
    }
};

class PipeWriterBackend final : public StreamWriterBackend {
    std::mutex mutex_;
    HANDLE pipe_{};
public:
    explicit PipeWriterBackend(HANDLE h) : pipe_(h) {}
    ~PipeWriterBackend() override { (void)close(); }
    StreamWriteResult write(std::span<const char> data, RuntimeContext*) override {
        HANDLE h = nullptr;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            h = pipe_;
        }
        if (!h) return {0, StreamError{"io", "closed", "pipe writer is closed", "", {}}};
        DWORD wrote = 0;
        DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(data.size(), 1 << 20));
        if (!WriteFile(h, data.data(), chunk, &wrote, nullptr)) {
            DWORD err = GetLastError();
            return {0, StreamError{"io", "io", "pipe write failed", "win32", static_cast<std::int64_t>(err)}};
        }
        return {static_cast<std::size_t>(wrote), std::nullopt};
    }
    std::optional<StreamError> flush(RuntimeContext*) override { return std::nullopt; }
    std::optional<StreamError> close() override {
        std::lock_guard<std::mutex> lock(mutex_);
        if (pipe_) {
            CloseHandle(pipe_);
            pipe_ = nullptr;
        }
        return std::nullopt;
    }
};
#elif defined(__linux__)
class PipeFd {
public:
    explicit PipeFd(int fd = -1) : fd_(fd) {}
    ~PipeFd() { close_fd(fd_); }
    PipeFd(const PipeFd&) = delete;
    PipeFd& operator=(const PipeFd&) = delete;
    PipeFd(PipeFd&& other) noexcept : fd_(std::exchange(other.fd_,-1)) {}
    int get() const { return fd_; }
    void close() { close_fd(fd_); }
private:
    int fd_;
};
struct Pipe {
    PipeFd reader, writer;
};
Pipe make_pipe() {
    int pair[2];
    if (pipe2(pair,O_CLOEXEC) != 0) throw std::system_error(errno,std::generic_category(),"pipe2");
    return {PipeFd(pair[0]), PipeFd(pair[1])};
}
void nonblocking_pipe(int fd) {
    const int current = fcntl(fd,F_GETFL);
    if (current < 0 || fcntl(fd,F_SETFL,current|O_NONBLOCK) < 0)
        throw std::system_error(errno,std::generic_category(),"configure parent pipe");
}
StreamError pipe_error(int error, const char* operation) {
    return {"process", "io", operation, "errno", error};
}
bool cancelled(const RuntimeContext* context) {
    return context && !context->cleanup && context->cancellation && context->cancellation->stopped();
}
int wait_pipe(int fd, short events, const RuntimeContext* context) {
    while (!cancelled(context)) {
        pollfd item{fd, events, 0};
        const int status = poll(&item, 1, 25);
        if (status > 0) return 0;
        if (status < 0 && errno != EINTR) return errno;
    }
    return ECANCELED;
}
// A broken child pipe cannot terminate the host. Change the signal mask only
// for this write and preserve a SIGPIPE that was already pending.
ssize_t write_pipe(int fd, std::span<const char> bytes, int& error) {
    sigset_t pipe_signal{}, previous{}, pending_signal{};
    sigemptyset(&pipe_signal);
    sigaddset(&pipe_signal,SIGPIPE);
    error = pthread_sigmask(SIG_BLOCK,&pipe_signal,&previous);
    if (error) return -1;
    if (sigpending(&pending_signal) != 0) {
        error = errno;
        pthread_sigmask(SIG_SETMASK,&previous,nullptr);
        return -1;
    }
    const bool already_pending = sigismember(&pending_signal,SIGPIPE);
    const auto written = ::write(fd,bytes.data(),bytes.size());
    error = written < 0 ? errno : 0;
    if (error == EPIPE && !already_pending) {
        const timespec immediate{0,0};
        while (sigtimedwait(&pipe_signal,nullptr,&immediate) < 0 && errno == EINTR) {}
    }
    pthread_sigmask(SIG_SETMASK,&previous,nullptr);
    return written;
}
class PipeReaderBackend final : public StreamReaderBackend {
    std::mutex mutex_;
    PipeFd pipe_;
public:
    explicit PipeReaderBackend(PipeFd pipe) : pipe_(std::move(pipe)) {}
    StreamReadResult read(std::size_t max_bytes, RuntimeContext* context) override {
        std::lock_guard lock(mutex_);
        if (pipe_.get() < 0) return {std::nullopt, pipe_error(EBADF,"pipe reader is closed")};
        std::string buffer(std::min<std::size_t>(max_bytes,65536),'\0');
        while (!cancelled(context)) {
            const auto size = ::read(pipe_.get(),buffer.data(),buffer.size());
            if (size > 0) { buffer.resize(static_cast<std::size_t>(size)); return {std::move(buffer), std::nullopt}; }
            if (size == 0) return {};
            const int error = errno;
            if (error == EINTR) continue;
            if (error != EAGAIN && error != EWOULDBLOCK) return {std::nullopt, pipe_error(error,"pipe read failed")};
            if (const auto wait = wait_pipe(pipe_.get(),POLLIN,context); wait != 0)
                return {std::nullopt, pipe_error(wait,"pipe read wait failed")};
        }
        return {std::nullopt, pipe_error(ECANCELED,"pipe read canceled")};
    }
    std::optional<StreamError> close() override {
        std::lock_guard lock(mutex_);
        pipe_.close();
        return {};
    }
};
class PipeWriterBackend final : public StreamWriterBackend {
    std::mutex mutex_;
    PipeFd pipe_;
public:
    explicit PipeWriterBackend(PipeFd pipe) : pipe_(std::move(pipe)) {}
    StreamWriteResult write(std::span<const char> bytes, RuntimeContext* context) override {
        std::lock_guard lock(mutex_);
        if (pipe_.get() < 0) return {0, pipe_error(EBADF,"pipe writer is closed")};
        while (!cancelled(context)) {
            int error{};
            const auto size = write_pipe(pipe_.get(),bytes.first(std::min<std::size_t>(bytes.size(),65536)),error);
            if (size >= 0) return {static_cast<std::size_t>(size), std::nullopt};
            if (error == EINTR) continue;
            if (error != EAGAIN && error != EWOULDBLOCK) return {0, pipe_error(error,"pipe write failed")};
            if (const auto wait = wait_pipe(pipe_.get(),POLLOUT,context); wait != 0)
                return {0, pipe_error(wait,"pipe write wait failed")};
        }
        return {0, pipe_error(ECANCELED,"pipe write canceled")};
    }
    std::optional<StreamError> flush(RuntimeContext*) override { return {}; }
    std::optional<StreamError> close() override {
        std::lock_guard lock(mutex_);
        pipe_.close();
        return {};
    }
};

void checked_spawn(int error, const char* operation) {
    if (error) throw std::system_error(error,std::generic_category(),operation);
}
class SpawnSpec {
public:
    SpawnSpec() {
        checked_spawn(posix_spawn_file_actions_init(&files),"spawn file actions");
        if (const int error = posix_spawnattr_init(&attributes)) {
            posix_spawn_file_actions_destroy(&files);
            checked_spawn(error,"spawn attributes");
        }
    }
    ~SpawnSpec() {
        posix_spawnattr_destroy(&attributes);
        posix_spawn_file_actions_destroy(&files);
    }
    SpawnSpec(const SpawnSpec&) = delete;
    SpawnSpec& operator=(const SpawnSpec&) = delete;
    posix_spawn_file_actions_t files{};
    posix_spawnattr_t attributes{};
};
#endif
}

struct ProcessChildData {
    std::mutex mutex;
#ifdef _WIN32
    HANDLE process{};
    HANDLE job{};
#elif defined(__linux__)
    pid_t process{-1};
#endif
    bool exited{};
    I exit_code{-1};
    std::shared_ptr<StreamWriterData> stdin_writer;
    std::shared_ptr<StreamReaderData> stdout_reader;
    std::shared_ptr<StreamReaderData> stderr_reader;

    void kill_locked() {
#ifdef _WIN32
        if (job) {
            TerminateJobObject(job, 1);
        } else if (process) {
            TerminateProcess(process, 1);
        }
#elif defined(__linux__)
        if (process > 0) ::kill(-process,SIGKILL);
#endif
    }
    void cleanup_handles_locked() {
#ifdef _WIN32
        if (process) { CloseHandle(process); process = nullptr; }
        if (job) { CloseHandle(job); job = nullptr; }
#elif defined(__linux__)
        if (process > 0) {
            int status{};
            while (waitpid(process,&status,0) < 0 && errno == EINTR) {}
            process = -1;
        }
#endif
    }
    ~ProcessChildData() {
#ifdef __linux__
        // Terminate the child before waiting for the pipe adapters to close.
        if (!exited) kill_locked();
#endif
        if (stdin_writer) (void)stdin_writer->close();
        if (stdout_reader) (void)stdout_reader->close();
        if (stderr_reader) (void)stderr_reader->close();
        std::lock_guard<std::mutex> lock(mutex);
#ifndef __linux__
        if (!exited) kill_locked();
#endif
        cleanup_handles_locked();
    }
};

namespace {
Value ok_proc(Value payload, std::string success_type) {
    return Value(ResultValue{true, result_box(std::move(payload)), std::move(success_type), "std.error.Value", true, false});
}
Value ok_proc_void() {
    return Value(ResultValue{true, {}, "void", "std.error.Value", true, false});
}
}

Value invoke_process_standard(const StandardFunction& f, const std::vector<Value>& args, const SourceSpan& s, RuntimeContext* context) {
    if (f.name == "start") {
        const auto& argv_slice = cget<SliceValue>(args[0].data);
        if (argv_slice.length == 0) {
            return stream_error_result({"process", "invalid_argument", "process argv must not be empty", "", {}}, "std.process.Child", "std.process.start");
        }
        std::vector<std::string> argv;
        for (std::size_t i = 0; i < argv_slice.length; ++i) {
            argv.push_back(string_value(sequence_read(argv_slice, i).data));
            if (has_nul(argv.back())) {
                return stream_error_result({"process", "invalid_argument", "argument contains NUL", "", {}}, "std.process.Child", "std.process.start");
            }
        }
        std::string cwd = string_value(args[1].data);
        if (has_nul(cwd)) {
            return stream_error_result({"process", "invalid_argument", "cwd contains NUL", "", {}}, "std.process.Child", "std.process.start");
        }
        std::map<std::string, std::string> env;
        for (const auto& [k, v] : hua::get<MapValue>(args[2].data).data->entries) {
            const auto& name = hua::get<std::string>(k);
            const auto& value = string_value(v.data);
            if (name.empty() || name.find('=') != std::string::npos || has_nul(name) || has_nul(value)) {
                return stream_error_result({"process", "invalid_argument", "invalid environment entry", "", {}}, "std.process.Child", "std.process.start");
            }
            env.emplace(name, value);
        }
#ifdef _WIN32
        SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
        Handle in_read, in_write, out_read, out_write, err_read, err_write;
        if (!CreatePipe(&in_read.value, &in_write.value, &inherit, 0) ||
            !CreatePipe(&out_read.value, &out_write.value, &inherit, 0) ||
            !CreatePipe(&err_read.value, &err_write.value, &inherit, 0)) {
            return stream_error_result({"process", "start", "CreatePipe failed", "win32", static_cast<I>(GetLastError())}, "std.process.Child", "std.process.start");
        }
        SetHandleInformation(in_write.value, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(out_read.value, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(err_read.value, HANDLE_FLAG_INHERIT, 0);
        Handle job;
        job.value = CreateJobObjectW(nullptr, nullptr);
        if (!job.value) {
            return stream_error_result({"process", "start", "CreateJobObject failed", "win32", static_cast<I>(GetLastError())}, "std.process.Child", "std.process.start");
        }
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job.value, JobObjectExtendedLimitInformation, &limits, sizeof limits);

        HANDLE inherited[] = {in_read.value, out_write.value, err_write.value};
        SIZE_T attr_size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &attr_size);
        std::string attr_buf(attr_size, '\0');
        auto* attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attr_buf.data());
        if (!InitializeProcThreadAttributeList(attrs, 1, 0, &attr_size)) {
            return stream_error_result({"process", "start", "InitializeProcThreadAttributeList failed", "win32", static_cast<I>(GetLastError())}, "std.process.Child", "std.process.start");
        }
        UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited, sizeof inherited, nullptr, nullptr);
        STARTUPINFOEXW startup{};
        startup.StartupInfo.cb = sizeof startup;
        startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        startup.StartupInfo.hStdInput = in_read.value;
        startup.StartupInfo.hStdOutput = out_write.value;
        startup.StartupInfo.hStdError = err_write.value;
        startup.lpAttributeList = attrs;
        std::wstring line;
        for (const auto& arg : argv) append_argument(line, wide(arg));
        const auto block = environment_block(env);
        const auto directory = wide(cwd);
        PROCESS_INFORMATION proc{};
        const BOOL created = CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE,
            CREATE_SUSPENDED | CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT,
            const_cast<wchar_t*>(block.c_str()), directory.empty() ? nullptr : directory.c_str(), &startup.StartupInfo, &proc);
        const DWORD err_code = GetLastError();
        DeleteProcThreadAttributeList(attrs);
        if (!created) {
            return stream_error_result({"process", "start", "CreateProcessW failed", "win32", static_cast<I>(err_code)}, "std.process.Child", "std.process.start");
        }
        AssignProcessToJobObject(job.value, proc.hProcess);
        ResumeThread(proc.hThread);
        CloseHandle(proc.hThread);
        in_read.reset();
        out_write.reset();
        err_write.reset();

        auto child = std::make_shared<ProcessChildData>();
        child->process = proc.hProcess;
        child->job = job.value;
        job.value = nullptr;
        child->stdin_writer = std::make_shared<StreamWriterData>(std::make_shared<PipeWriterBackend>(in_write.value));
        in_write.value = nullptr;
        child->stdout_reader = std::make_shared<StreamReaderData>(std::make_shared<PipeReaderBackend>(out_read.value));
        out_read.value = nullptr;
        child->stderr_reader = std::make_shared<StreamReaderData>(std::make_shared<PipeReaderBackend>(err_read.value));
        err_read.value = nullptr;
        return ok_proc(Value(ProcessChildValue{std::move(child)}), "std.process.Child");
#elif defined(__linux__)
        try {
            auto in = make_pipe(), out = make_pipe(), err = make_pipe();
            nonblocking_pipe(in.writer.get());
            nonblocking_pipe(out.reader.get());
            nonblocking_pipe(err.reader.get());
            SpawnSpec spec;
            checked_spawn(posix_spawn_file_actions_adddup2(&spec.files,in.reader.get(),STDIN_FILENO),"spawn stdin");
            checked_spawn(posix_spawn_file_actions_adddup2(&spec.files,out.writer.get(),STDOUT_FILENO),"spawn stdout");
            checked_spawn(posix_spawn_file_actions_adddup2(&spec.files,err.writer.get(),STDERR_FILENO),"spawn stderr");
            if (!cwd.empty()) checked_spawn(posix_spawn_file_actions_addchdir_np(&spec.files,cwd.c_str()),"spawn cwd");
            checked_spawn(posix_spawnattr_setpgroup(&spec.attributes,0),"spawn process group");
            checked_spawn(posix_spawnattr_setflags(&spec.attributes,POSIX_SPAWN_SETPGROUP),"spawn flags");
            std::map<std::string,std::string> merged;
            for (auto** item = environ; item && *item; ++item) {
                std::string entry(*item);
                const auto equals = entry.find('=');
                if (equals != std::string::npos) merged.emplace(entry.substr(0,equals),entry.substr(equals+1));
            }
            for (const auto& [key,value] : env) merged.insert_or_assign(key,value);
            std::vector<std::string> entries;
            for (const auto& [key,value] : merged) entries.push_back(key+"="+value);
            std::vector<char*> envp, native_argv;
            for (auto& item : entries) envp.push_back(item.data());
            envp.push_back(nullptr);
            for (auto& item : argv) native_argv.push_back(item.data());
            native_argv.push_back(nullptr);
            auto child = std::make_shared<ProcessChildData>();
            checked_spawn(posix_spawnp(&child->process,native_argv.front(),&spec.files,&spec.attributes,
                                       native_argv.data(),envp.data()),"start process");
            in.reader.close();
            out.writer.close();
            err.writer.close();
            child->stdin_writer = std::make_shared<StreamWriterData>(std::make_shared<PipeWriterBackend>(std::move(in.writer)));
            child->stdout_reader = std::make_shared<StreamReaderData>(std::make_shared<PipeReaderBackend>(std::move(out.reader)));
            child->stderr_reader = std::make_shared<StreamReaderData>(std::make_shared<PipeReaderBackend>(std::move(err.reader)));
            return ok_proc(Value(ProcessChildValue{std::move(child)}), "std.process.Child");
        } catch (const std::system_error& error) {
            return stream_error_result({"process","start",error.what(),"errno",error.code().value()},
                                       "std.process.Child","std.process.start");
        }
#else
        return stream_error_result({"process", "unsupported", "process.spawn is not yet implemented on this platform", "", {}}, "std.process.Child", "std.process.start");
#endif
    }
    if (f.name == "stdin") {
        auto* c = get_if<ProcessChildValue>(&args.at(0).data);
        if (!c || !c->data) runtime_error(s, "std.process.stdin expects std.process.Child", "E4003");
        return Value(WriterValue{c->data->stdin_writer});
    }
    if (f.name == "stdout") {
        auto* c = get_if<ProcessChildValue>(&args.at(0).data);
        if (!c || !c->data) runtime_error(s, "std.process.stdout expects std.process.Child", "E4003");
        return Value(ReaderValue{c->data->stdout_reader});
    }
    if (f.name == "stderr") {
        auto* c = get_if<ProcessChildValue>(&args.at(0).data);
        if (!c || !c->data) runtime_error(s, "std.process.stderr expects std.process.Child", "E4003");
        return Value(ReaderValue{c->data->stderr_reader});
    }
    if (f.name == "kill") {
        auto* c = get_if<ProcessChildValue>(&args.at(0).data);
        if (!c || !c->data) runtime_error(s, "std.process.kill expects std.process.Child", "E4003");
        std::lock_guard<std::mutex> lock(c->data->mutex);
        if (!c->data->exited) {
            c->data->kill_locked();
#ifdef __linux__
            c->data->cleanup_handles_locked();
#endif
            c->data->exited = true;
            c->data->exit_code = -1;
        }
        return ok_proc_void();
    }
    if (f.name == "wait") {
        auto* c = get_if<ProcessChildValue>(&args.at(0).data);
        auto* timeout_ms = get_if<I>(&args.at(1).data);
        if (!c || !c->data || !timeout_ms) runtime_error(s, "std.process.wait expects (Child, int)", "E4003");
        if (*timeout_ms < 0) return stream_error_result({"process", "invalid_argument", "timeout_ms must be >= 0", "", {}}, "int", "std.process.wait");
#ifdef _WIN32
        HANDLE proc_h = nullptr;
        {
            std::lock_guard<std::mutex> lock(c->data->mutex);
            if (c->data->exited) return ok_proc(Value(c->data->exit_code), "int");
            proc_h = c->data->process;
        }
        if (!proc_h) return ok_proc(Value(I{-1}), "int");
        auto deadline = (*timeout_ms > 0) ? (Clock::now() + std::chrono::milliseconds(*timeout_ms)) : Clock::time_point::max();
        for (;;) {
            if (context && !context->cleanup && context->cancellation && context->cancellation->stopped()) {
                std::lock_guard<std::mutex> lock(c->data->mutex);
                c->data->kill_locked();
                c->data->exited = true;
                return stream_error_result({"process", "canceled", "process wait canceled", "", {}}, "int", "std.process.wait");
            }
            DWORD wait_slice = 20;
            if (deadline != Clock::time_point::max()) {
                auto now = Clock::now();
                if (now >= deadline) {
                    std::lock_guard<std::mutex> lock(c->data->mutex);
                    c->data->kill_locked();
                    c->data->exited = true;
                    return stream_error_result({"process", "timeout", "process timed out", "", {}}, "int", "std.process.wait");
                }
                auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
                wait_slice = static_cast<DWORD>(std::min<std::int64_t>(20, std::max<std::int64_t>(1, rem)));
            }
            DWORD w = WaitForSingleObject(proc_h, wait_slice);
            if (w == WAIT_OBJECT_0) {
                DWORD code = 0;
                GetExitCodeProcess(proc_h, &code);
                std::lock_guard<std::mutex> lock(c->data->mutex);
                c->data->exited = true;
                c->data->exit_code = static_cast<I>(code);
                return ok_proc(Value(c->data->exit_code), "int");
            }
            if (w != WAIT_TIMEOUT) {
                return stream_error_result({"process", "io", "WaitForSingleObject failed", "win32", static_cast<I>(GetLastError())}, "int", "std.process.wait");
            }
        }
#elif defined(__linux__)
        const auto limit = std::chrono::milliseconds(std::min<I>(*timeout_ms,86400000));
        const auto deadline = *timeout_ms == 0 ? Clock::time_point::max() : Clock::now() + limit;
        while (true) {
            {
                std::lock_guard lock(c->data->mutex);
                if (c->data->exited) return ok_proc(Value(c->data->exit_code),"int");
                int status{};
                const auto pid = waitpid(c->data->process,&status,WNOHANG);
                if (pid == c->data->process) {
                    c->data->process = -1;
                    c->data->exited = true;
                    c->data->exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : 128+WTERMSIG(status);
                    return ok_proc(Value(c->data->exit_code),"int");
                }
                if (pid < 0 && errno != EINTR)
                    return stream_error_result({"process","io","waitpid failed","errno",errno},"int","std.process.wait");
                const bool stopped = cancelled(context);
                if (stopped || Clock::now() >= deadline) {
                    c->data->kill_locked();
                    c->data->cleanup_handles_locked();
                    c->data->exited = true;
                    return stream_error_result({"process",stopped?"canceled":"timeout",
                                                 stopped?"process wait canceled":"process timed out","",{}},
                                                "int","std.process.wait");
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
#else
        return stream_error_result({"process", "unsupported", "process.wait is not yet implemented on this platform", "", {}}, "int", "std.process.wait");
#endif
    }

    Request request;
    const auto& argv = cget<SliceValue>(args[0].data);
    if (argv.length == 0) runtime_error(s, "process argv must not be empty", "E4003");
    auto started = [](std::string problem) { return make_multi({Value(I{-1}), bytes_value({}), bytes_value({}), Value(std::move(problem))}); };
    for (std::size_t i = 0; i < argv.length; ++i) {
        request.argv.push_back(string_value(sequence_read(argv, i).data));
        if (has_nul(request.argv.back())) return started("PROCESS_START: argument contains NUL");
    }
    request.input = hua::get<BytesValue>(args[1].data).data.get();
    request.timeout_ms = as_int(args[2], s);
    if (request.timeout_ms < 0) runtime_error(s, "process timeout must not be negative", "E4003");
    if (f.name == "run_with") {
        request.cwd = string_value(args[3].data);
        if (has_nul(request.cwd)) return started("PROCESS_START: cwd contains NUL");
        for (const auto& [k, v] : hua::get<MapValue>(args[4].data).data->entries) {
            const auto& name = hua::get<std::string>(k);
            const auto& value = string_value(v.data);
            if (name.empty() || name.find('=') != std::string::npos || has_nul(name) || has_nul(value)) return started("PROCESS_START: invalid environment entry");
            request.env.emplace(name, value);
        }
    }
    if (context) request.cancel = context->cancellation.get();
    auto outcome = run_child(request);
    if (outcome.canceled) runtime_error(s, "task canceled", "E4101");
    return make_multi({Value(outcome.code), bytes_value(std::move(outcome.out)), bytes_value(std::move(outcome.err)), Value(std::move(outcome.problem))});
}
}
