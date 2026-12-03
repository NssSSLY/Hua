#include "hua/dap.hpp"
#include "hua/archive.hpp"
#include "hua/bytecode.hpp"
#include "hua/json.hpp"
#include "hua/module.hpp"
#include "hua/sema.hpp"
#include "hua/vm.hpp"
#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <iostream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace hua {
namespace {

std::string json_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
        case '\\': out += "\\\\"; break;
        case '"':  out += "\\\""; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
        }
    }
    return out;
}

std::string normalize_path_key(const std::string& p) {
    std::error_code ec;
    auto fs_p = std::filesystem::weakly_canonical(std::filesystem::path(std::u8string(p.begin(), p.end())), ec);
    auto u = (ec ? std::filesystem::path(std::u8string(p.begin(), p.end())) : fs_p).u8string();
    std::string s(u.begin(), u.end());
    for (char& c : s) {
        if (c == '\\') c = '/';
#ifdef _WIN32
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
#endif
    }
    return s;
}

const JsonData* obj_get(const JsonData* node, const std::string& key) {
    if (!node) return nullptr;
    auto* m = std::get_if<JsonData::Object>(&node->data);
    if (!m) return nullptr;
    auto it = m->find(key);
    return it == m->end() ? nullptr : it->second.get();
}

std::string obj_str(const JsonData* node, const std::string& key, std::string def = {}) {
    const auto* v = obj_get(node, key);
    if (!v) return def;
    if (auto* s = std::get_if<std::string>(&v->data)) return *s;
    return def;
}

std::int64_t obj_int(const JsonData* node, const std::string& key, std::int64_t def = 0) {
    const auto* v = obj_get(node, key);
    if (!v) return def;
    if (auto* n = std::get_if<std::int64_t>(&v->data)) return *n;
    return def;
}

class DapSession {
public:
    struct Frame {
        int id{};
        std::string name;
        std::string file;
        std::size_t line{};
        std::vector<std::pair<std::string, std::string>> locals;
    };

    enum class StepMode { Continue, StepIn, Next, StepOut };

    class Observer final : public VMCallObserver {
    public:
        explicit Observer(DapSession& s) : session_(s) {}
        void enter(const Node* callee, const Node*, const std::vector<Value>& args) override {
            session_.on_enter(callee, args);
        }
        void leave(const Node* callee, const Value*) override {
            session_.on_leave(callee);
        }
    private:
        DapSession& session_;
    };

    int run() {
        std::string payload;
        while (read_message(payload)) {
            Value decoded;
            try {
                decoded = json_decode(payload);
            } catch (...) {
                continue;
            }
            const auto* rv = cget_if<ResultValue>(&decoded.data);
            const auto* jv = (rv && rv->ok && rv->payload) ? hua::get_if<JsonValue>(&rv->payload->data) : nullptr;
            if (!jv || !jv->data) continue;
            const auto* root = jv->data.get();
            const std::int64_t req_seq = obj_int(root, "seq");
            const std::string cmd = obj_str(root, "command");
            const auto* args = obj_get(root, "arguments");

            if (cmd == "initialize") {
                send_response(req_seq, cmd, true,
                    "{\"supportsConfigurationDoneRequest\":true,\"supportsFunctionBreakpoints\":false}");
                send_event("initialized", "{}");
            } else if (cmd == "setBreakpoints") {
                handle_set_breakpoints(req_seq, args);
            } else if (cmd == "launch") {
                handle_launch(req_seq, args);
            } else if (cmd == "configurationDone") {
                send_response(req_seq, cmd, true, "{}");
                start_launched_program();
            } else if (cmd == "threads") {
                send_response(req_seq, cmd, true, "{\"threads\":[{\"id\":1,\"name\":\"main\"}]}");
            } else if (cmd == "stackTrace") {
                handle_stack_trace(req_seq);
            } else if (cmd == "scopes") {
                const int frame_id = static_cast<int>(obj_int(args, "frameId", 1));
                send_response(req_seq, cmd, true,
                    "{\"scopes\":[{\"name\":\"Arguments\",\"variablesReference\":" +
                    std::to_string(frame_id) + ",\"expensive\":false}]}");
            } else if (cmd == "variables") {
                handle_variables(req_seq, static_cast<int>(obj_int(args, "variablesReference", 1)));
            } else if (cmd == "continue") {
                send_response(req_seq, cmd, true, "{\"allThreadsContinued\":true}");
                resume(StepMode::Continue);
            } else if (cmd == "next") {
                send_response(req_seq, cmd, true, "{}");
                resume(StepMode::Next);
            } else if (cmd == "stepIn") {
                send_response(req_seq, cmd, true, "{}");
                resume(StepMode::StepIn);
            } else if (cmd == "stepOut") {
                send_response(req_seq, cmd, true, "{}");
                resume(StepMode::StepOut);
            } else if (cmd == "disconnect") {
                stop_vm();
                send_response(req_seq, cmd, true, "{}");
                break;
            } else {
                send_response(req_seq, cmd, false, "{\"message\":\"unsupported DAP command\"}");
            }
        }
        stop_vm();
        return 0;
    }

private:
    std::mutex io_mutex_;
    std::int64_t next_seq_{1};

    std::mutex dbg_mutex_;
    std::condition_variable dbg_cv_;
    std::map<std::string, std::set<std::size_t>> breakpoints_;
    std::vector<Frame> frames_;
    bool paused_{false};
    bool terminating_{false};
    bool launched_{false};
    bool started_{false};
    StepMode step_mode_{StepMode::Continue};
    std::size_t step_target_depth_{0};
    std::string program_path_;
    bool stop_on_entry_{false};
    std::shared_ptr<Cancellation> cancellation_;
    std::thread vm_thread_;

    bool read_message(std::string& out) {
        std::string line;
        std::size_t content_length = 0;
        while (std::getline(std::cin, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) break;
            constexpr std::string_view prefix = "Content-Length:";
            if (line.size() >= prefix.size() && line.compare(0, prefix.size(), prefix) == 0) {
                content_length = static_cast<std::size_t>(std::stoull(line.substr(prefix.size())));
            }
        }
        if (content_length == 0 || !std::cin) return false;
        out.assign(content_length, '\0');
        return static_cast<bool>(std::cin.read(out.data(), static_cast<std::streamsize>(content_length)));
    }

    void write_message(const std::string& json) {
        std::lock_guard lock(io_mutex_);
        std::cout << "Content-Length: " << json.size() << "\r\n\r\n" << json << std::flush;
    }

    void send_response(std::int64_t req_seq, const std::string& cmd, bool ok, const std::string& body) {
        std::ostringstream os;
        os << "{\"seq\":" << next_seq_++
           << ",\"type\":\"response\",\"request_seq\":" << req_seq
           << ",\"success\":" << (ok ? "true" : "false")
           << ",\"command\":\"" << json_escape(cmd) << "\",\"body\":" << body << "}";
        write_message(os.str());
    }

    void send_event(const std::string& event, const std::string& body) {
        std::ostringstream os;
        os << "{\"seq\":" << next_seq_++
           << ",\"type\":\"event\",\"event\":\"" << json_escape(event)
           << "\",\"body\":" << body << "}";
        write_message(os.str());
    }

    void handle_set_breakpoints(std::int64_t req_seq, const JsonData* args) {
        const auto* src = obj_get(args, "source");
        const std::string file = obj_str(src, "path");
        const std::string key = normalize_path_key(file);
        std::set<std::size_t> lines;
        std::ostringstream body;
        body << "{\"breakpoints\":[";
        bool first = true;
        if (const auto* arr_node = obj_get(args, "breakpoints")) {
            if (const auto* arr = std::get_if<JsonData::Array>(&arr_node->data)) {
                for (const auto& item : *arr) {
                    const auto ln = static_cast<std::size_t>(obj_int(item.get(), "line", 0));
                    if (ln > 0) {
                        lines.insert(ln);
                        if (!first) body << ',';
                        first = false;
                        body << "{\"verified\":true,\"line\":" << ln << "}";
                    }
                }
            }
        }
        body << "]}";
        {
            std::lock_guard lock(dbg_mutex_);
            breakpoints_[key] = std::move(lines);
        }
        send_response(req_seq, "setBreakpoints", true, body.str());
    }

    void handle_launch(std::int64_t req_seq, const JsonData* args) {
        program_path_ = obj_str(args, "program");
        if (const auto* soe = obj_get(args, "stopOnEntry")) {
            if (const auto* b = std::get_if<bool>(&soe->data)) stop_on_entry_ = *b;
        }
        if (program_path_.empty()) {
            send_response(req_seq, "launch", false, "{\"message\":\"missing program path\"}");
            return;
        }
        launched_ = true;
        send_response(req_seq, "launch", true, "{}");
    }

    void start_launched_program() {
        if (!launched_ || started_) return;
        started_ = true;
        cancellation_ = std::make_shared<Cancellation>();
        vm_thread_ = std::thread([this] { run_target_vm(); });
    }

    void run_target_vm() {
        int exit_code = 0;
        std::ostringstream captured_out;
        try {
            RuntimeContext ctx;
            ctx.input = &std::cin;
            ctx.working_directory = std::filesystem::current_path();
            ctx.cancellation = cancellation_;
            Observer obs(*this);
            const auto path = std::filesystem::path(std::u8string(program_path_.begin(), program_path_.end()));
            if (path.extension() == ".huab") {
                auto image = read_huab(path);
                VirtualMachine vm(image.model, captured_out, &ctx, &obs);
                exit_code = vm.run(image.bytecode).exit_code;
            } else {
                ModuleLoader loader;
                const auto& tree = loader.load(path);
                auto model = SemanticAnalyzer{}.analyze(tree, loader.externals());
                auto bytecode = BytecodeCompiler{}.compile(tree, model);
                VirtualMachine vm(model, captured_out, &ctx, &obs);
                exit_code = vm.run(bytecode).exit_code;
            }
        } catch (const Diagnostic& d) {
            exit_code = 1;
            send_event("output", "{\"category\":\"stderr\",\"output\":\"" +
                json_escape("error[" + d.code() + "]: " + d.what() + "\n") + "\"}");
        } catch (const std::exception& e) {
            exit_code = 1;
            send_event("output", "{\"category\":\"stderr\",\"output\":\"" +
                json_escape(std::string(e.what()) + "\n") + "\"}");
        }
        const auto out = captured_out.str();
        if (!out.empty()) {
            send_event("output", "{\"category\":\"stdout\",\"output\":\"" + json_escape(out) + "\"}");
        }
        send_event("exited", "{\"exitCode\":" + std::to_string(exit_code) + "}");
        send_event("terminated", "{}");
    }

    void on_enter(const Node* callee, const std::vector<Value>& args) {
        std::unique_lock lock(dbg_mutex_);
        if (terminating_) return;
        Frame f;
        f.id = static_cast<int>(frames_.size()) + 1;
        f.name = callee ? declared_name(*callee) : "<anonymous>";
        f.file = callee ? callee->span.file_id : "";
        f.line = callee ? callee->span.line : 1;
        if (callee) {
            std::size_t idx = 0;
            for (const auto& child : callee->children) {
                if (child->kind == NodeKind::Parameter && idx < args.size()) {
                    f.locals.emplace_back(declared_name(*child), show(args[idx]));
                    ++idx;
                }
            }
        }
        frames_.push_back(std::move(f));

        const std::size_t depth = frames_.size();
        const auto key = normalize_path_key(frames_.back().file);
        bool hit_bp = false;
        if (auto it = breakpoints_.find(key); it != breakpoints_.end()) {
            if (it->second.contains(frames_.back().line)) hit_bp = true;
        }
        bool should_stop = false;
        std::string reason = "step";
        if (stop_on_entry_ && depth == 1) {
            stop_on_entry_ = false;
            should_stop = true;
            reason = "entry";
        } else if (hit_bp) {
            should_stop = true;
            reason = "breakpoint";
        } else if (step_mode_ == StepMode::StepIn) {
            should_stop = true;
        } else if (step_mode_ == StepMode::Next && depth <= step_target_depth_) {
            should_stop = true;
        }

        if (should_stop) {
            paused_ = true;
            lock.unlock();
            send_event("stopped", "{\"reason\":\"" + reason + "\",\"threadId\":1,\"allThreadsStopped\":true}");
            lock.lock();
            dbg_cv_.wait(lock, [this] { return !paused_ || terminating_; });
        }
    }

    void on_leave(const Node*) {
        std::unique_lock lock(dbg_mutex_);
        if (!frames_.empty()) frames_.pop_back();
        if (step_mode_ == StepMode::StepOut && frames_.size() < step_target_depth_ && !frames_.empty() && !terminating_) {
            paused_ = true;
            lock.unlock();
            send_event("stopped", "{\"reason\":\"step\",\"threadId\":1,\"allThreadsStopped\":true}");
            lock.lock();
            dbg_cv_.wait(lock, [this] { return !paused_ || terminating_; });
        }
    }

    void handle_stack_trace(std::int64_t req_seq) {
        std::lock_guard lock(dbg_mutex_);
        std::ostringstream body;
        body << "{\"stackFrames\":[";
        bool first = true;
        for (auto it = frames_.rbegin(); it != frames_.rend(); ++it) {
            if (!first) body << ',';
            first = false;
            body << "{\"id\":" << it->id
                 << ",\"name\":\"" << json_escape(it->name)
                 << "\",\"source\":{\"path\":\"" << json_escape(it->file)
                 << "\"},\"line\":" << it->line << ",\"column\":1}";
        }
        body << "],\"totalFrames\":" << frames_.size() << "}";
        send_response(req_seq, "stackTrace", true, body.str());
    }

    void handle_variables(std::int64_t req_seq, int frame_id) {
        std::lock_guard lock(dbg_mutex_);
        std::ostringstream body;
        body << "{\"variables\":[";
        if (frame_id >= 1 && static_cast<std::size_t>(frame_id) <= frames_.size()) {
            const auto& locals = frames_[static_cast<std::size_t>(frame_id - 1)].locals;
            for (std::size_t i = 0; i < locals.size(); ++i) {
                if (i) body << ',';
                body << "{\"name\":\"" << json_escape(locals[i].first)
                     << "\",\"value\":\"" << json_escape(locals[i].second)
                     << "\",\"variablesReference\":0}";
            }
        }
        body << "]}";
        send_response(req_seq, "variables", true, body.str());
    }

    void resume(StepMode mode) {
        {
            std::lock_guard lock(dbg_mutex_);
            step_mode_ = mode;
            step_target_depth_ = frames_.size();
            paused_ = false;
        }
        dbg_cv_.notify_all();
    }

    void stop_vm() {
        {
            std::lock_guard lock(dbg_mutex_);
            terminating_ = true;
            paused_ = false;
            if (cancellation_) cancellation_->requested = true;
        }
        dbg_cv_.notify_all();
        if (vm_thread_.joinable()) vm_thread_.join();
    }
};

} // namespace

int run_dap() {
    DapSession session;
    return session.run();
}

} // namespace hua
