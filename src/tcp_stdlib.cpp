#include "task_handoff.hpp"
#include "hua/stream.hpp"
#include "hua/tcp_socket.hpp"
#include <atomic>
#include <stdexcept>
#include <system_error>

namespace hua {
#if defined(_WIN32) || defined(__linux__)
struct TcpListenerData {
    std::shared_ptr<TcpSocket> socket;
    std::atomic<bool> closed{false};
};
struct TcpConnectionData {
    TcpStreams streams;
    std::atomic<bool> closed{false};
    bool moved{};
    explicit TcpConnectionData(TcpStreams value) : streams(std::move(value)) {}
};

Value move_connection(const TcpConnectionValue& value,const SourceSpan& span) {
    const auto& src=value.data;
    if (!src || src->closed || src->moved) runtime_error(span,"TCP connection unavailable","E4104");
    auto& streams=src->streams;
    if (streams.reader.use_count()!=1 || streams.writer.use_count()!=1)
        runtime_error(span,"cannot move TCP connection with live stream views","E4104");
    std::scoped_lock lock(streams.reader->mutex,streams.writer->mutex);
    if(streams.reader->state!=1 || streams.writer->state!=1 ||
       streams.reader->backend.use_count()!=1 || streams.writer->backend.use_count()!=1)
        runtime_error(span,"cannot move a closed or active TCP connection","E4104");
    auto target=std::make_shared<TcpConnectionData>(std::move(streams));
    src->moved=true;
    return Value(TcpConnectionValue{std::move(target)});
}
namespace {
using Duration = std::chrono::milliseconds;
constexpr std::string_view listener_type = "std.tcp.Listener";
constexpr std::string_view connection_type = "std.tcp.Connection";

Value succeed(Value payload, const std::string& type) {
    return Value(ResultValue{true,type == "void" ? nullptr : result_box(std::move(payload)),
                             type,"std.error.Value",true,false});
}
Duration timeout(const Value& value, const SourceSpan& span) {
    const auto ms = as_int(value,span);
    if (ms <= 0 || ms > 86400000) throw std::invalid_argument("timeout_ms must be in 1..86400000");
    return Duration(ms);
}
std::uint16_t port(const Value& value, const SourceSpan& span, bool allow_zero) {
    const auto number = as_int(value,span);
    if (number < (allow_zero ? 0 : 1) || number > 65535) throw std::invalid_argument("TCP port is out of range");
    return static_cast<std::uint16_t>(number);
}
StreamError network_error(const std::system_error& error) {
#ifdef _WIN32
    const auto* domain = "winsock";
#else
    const auto* domain = "errno";
#endif
    if (error.code() == std::errc::operation_canceled) return {"tcp","closed",error.what(),"",{}};
    return {"tcp", error.code() == std::errc::timed_out ? "timeout" : "io",
            error.what(), domain, error.code().value()};
}
Value connection(TcpSocket socket, Duration duration, const SourceSpan& span) {
    auto data = std::make_shared<TcpConnectionData>(tcp_streams(std::move(socket),duration,span));
    return succeed(Value(TcpConnectionValue{std::move(data)}),std::string(connection_type));
}
}

Value invoke_tcp_standard(const StandardFunction& f,const std::vector<Value>& args,const SourceSpan& span,
                          RuntimeContext* context) {
    const std::string origin = "std.tcp." + f.name;
    const auto parts = type_arguments(f.result,"Result");
    const auto success = parts.empty() ? f.result : parts[0];
    const auto fail = [&](const StreamError& error) { return stream_error_result(error,success,origin); };
    try {
        if (f.name == "listen") {
            const auto backlog = as_int(args[2],span);
            if (backlog <= 0 || backlog > 1024) throw std::invalid_argument("backlog must be in 1..1024");
            auto data = std::make_shared<TcpListenerData>();
            data->socket = std::make_shared<TcpSocket>(TcpSocket::listen(
                string_value(args[0].data),port(args[1],span,true),static_cast<int>(backlog)));
            return succeed(Value(TcpListenerValue{std::move(data)}),std::string(listener_type));
        }
        if (f.name == "connect") {
            const auto duration = timeout(args[2],span);
            auto socket = TcpSocket::connect(string_value(args[0].data),port(args[1],span,false),
                                             std::chrono::steady_clock::now()+duration,context,span);
            return connection(std::move(socket),duration,span);
        }
        if (f.name == "accept" || f.name == "accept_shared" || f.name == "local_port" ||
            f.name == "close_listener" || f.name == "share_listener") {
            std::shared_ptr<TcpListenerData> listener;
            if (f.name == "accept_shared") {
                const auto* handle = cget_if<TcpAcceptorValue>(&args[0].data);
                if (!handle || !handle->data) runtime_error(span,"expected std.tcp.Acceptor","E4003");
                listener = handle->data;
            } else {
                const auto* handle = cget_if<TcpListenerValue>(&args[0].data);
                if (!handle || !handle->data) runtime_error(span,"expected std.tcp.Listener","E4003");
                listener = handle->data;
            }
            if (f.name == "close_listener") {
                listener->closed.store(true,std::memory_order_release);
                std::atomic_store(&listener->socket,std::shared_ptr<TcpSocket>{});
                return succeed({},"void");
            }
            auto socket = std::atomic_load(&listener->socket);
            if (!socket || listener->closed) return fail({"tcp","closed","listener is closed","",{}});
            if (f.name == "share_listener") return succeed(Value(TcpAcceptorValue{listener}),"std.tcp.Acceptor");
            if (f.name == "local_port") return succeed(Value(static_cast<std::int64_t>(socket->local_port())),"int");
            const auto waiting = timeout(args[1],span);
            const auto io = timeout(args[2],span);
            return connection(socket->accept(std::chrono::steady_clock::now()+waiting,context,span,&listener->closed),io,span);
        }
        const auto* value = cget_if<TcpConnectionValue>(&args[0].data);
        if (!value || !value->data) runtime_error(span,"expected std.tcp.Connection","E4003");
        auto& data = *value->data;
        if(data.moved)return fail({"tcp","wrong_owner","TCP connection ownership has been transferred","",{}});
        if (f.name == "close") {
            if (!data.closed.exchange(true)) {
                const auto written = data.streams.writer->close();
                const auto read = data.streams.reader->close();
                if (written) return fail(*written);
                if (read) return fail(*read);
            }
            return succeed({},"void");
        }
        if (data.closed) return fail({"tcp","closed","connection is closed","",{}});
        if (f.name == "reader") return succeed(Value(ReaderValue{data.streams.reader}),"std.stream.Reader");
        if (f.name == "writer") return succeed(Value(WriterValue{data.streams.writer}),"std.stream.Writer");
        runtime_error(span,"unknown TCP operation","E4003");
    } catch (const std::invalid_argument& error) {
        return fail({"tcp","invalid_argument",error.what(),"",{}});
    } catch (const std::system_error& error) {
        return fail(network_error(error));
    }
}
#else
Value move_connection(const TcpConnectionValue&,const SourceSpan& span){runtime_error(span,"TCP unavailable","E4104");}
Value invoke_tcp_standard(const StandardFunction& f,const std::vector<Value>&,const SourceSpan&,RuntimeContext*) {
    const auto parts = type_arguments(f.result,"Result");
    return stream_error_result({"tcp","unsupported","TCP is unavailable on this platform","",{}},
                               parts.empty() ? f.result : parts[0],"std.tcp."+f.name);
}
#endif
}
