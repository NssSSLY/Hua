#include "hua/tcp_socket.hpp"
#include "hua/tasks.hpp"
#include "hua/stream.hpp"
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace hua {
namespace {
#ifdef _WIN32
using Socket = SOCKET;
using AddressLength = int;
constexpr Socket invalid_socket = INVALID_SOCKET;
constexpr int read_shutdown = SD_RECEIVE;
constexpr int write_shutdown = SD_SEND;
int last_socket_error() { return WSAGetLastError(); }
bool retry(int code) { return code == WSAEINTR; }
bool pending(int code) { return code == WSAEWOULDBLOCK || code == WSAEINPROGRESS; }
bool not_connected(int code) { return code == WSAENOTCONN || code == WSAESHUTDOWN; }
void close_socket(Socket socket) noexcept { closesocket(socket); }
#else
using Socket = int;
using AddressLength = socklen_t;
constexpr Socket invalid_socket = -1;
constexpr int read_shutdown = SHUT_RD;
constexpr int write_shutdown = SHUT_WR;
int last_socket_error() { return errno; }
bool retry(int code) { return code == EINTR; }
bool pending(int code) { return code == EAGAIN || code == EWOULDBLOCK || code == EINPROGRESS; }
bool not_connected(int code) { return code == ENOTCONN; }
void close_socket(Socket socket) noexcept { ::close(socket); }
#endif

[[noreturn]] void socket_error(int code, const char* operation) {
    throw std::system_error(code, std::system_category(), operation);
}

void initialize() {
#ifdef _WIN32
    struct Winsock {
        Winsock() {
            WSADATA data{};
            const int error = WSAStartup(MAKEWORD(2, 2), &data);
            if (error) socket_error(error, "WSAStartup");
        }
        ~Winsock() { WSACleanup(); }
    };
    static Winsock winsock;
#endif
}

struct Address {
    sockaddr_storage storage{};
    AddressLength size{};
    int family{};
    const sockaddr* data() const { return reinterpret_cast<const sockaddr*>(&storage); }
};

Address numeric_address(std::string_view ip, std::uint16_t port) {
    if (ip.empty() || ip.find('\0') != std::string_view::npos)
        throw std::invalid_argument("expected numeric TCP address");
    const std::string text(ip);
    Address address;
    sockaddr_in v4{};
    if (inet_pton(AF_INET, text.c_str(), &v4.sin_addr) == 1) {
        v4.sin_family = AF_INET;
        v4.sin_port = htons(port);
        address.size = sizeof(v4);
        address.family = AF_INET;
        std::memcpy(&address.storage, &v4, sizeof(v4));
        return address;
    }
    sockaddr_in6 v6{};
    if (inet_pton(AF_INET6, text.c_str(), &v6.sin6_addr) == 1) {
        v6.sin6_family = AF_INET6;
        v6.sin6_port = htons(port);
        address.size = sizeof(v6);
        address.family = AF_INET6;
        std::memcpy(&address.storage, &v6, sizeof(v6));
        return address;
    }
    throw std::invalid_argument("expected numeric TCP address");
}

Socket create(int family) {
#ifdef _WIN32
    const auto socket = WSASocketW(family, SOCK_STREAM, IPPROTO_TCP, nullptr, 0, WSA_FLAG_NO_HANDLE_INHERIT);
#else
    const auto socket = ::socket(family, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, IPPROTO_TCP);
#endif
    if (socket == invalid_socket) socket_error(last_socket_error(), "socket");
    return socket;
}

void nonblocking(Socket socket) {
#ifdef _WIN32
    u_long mode = 1;
    if (ioctlsocket(socket, FIONBIO, &mode)) socket_error(last_socket_error(), "ioctlsocket");
#else
    (void)socket; // socket() and accept4() set SOCK_NONBLOCK atomically.
#endif
}

void configure_stream(Socket socket) {
    nonblocking(socket);
    const int on = 1;
    // Disable Nagle's algorithm so small HTTP/TCP frames avoid 40ms Delayed ACK stalls.
    (void)::setsockopt(socket, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&on), sizeof(on));
}

void poll_deadline(TcpSocket::Deadline deadline, RuntimeContext* context, const SourceSpan& span,
                   const std::atomic<bool>* closed = nullptr) {
    cancellation_checkpoint(context, span);
    if (closed && closed->load(std::memory_order_acquire))
        throw std::system_error(std::make_error_code(std::errc::operation_canceled), "TCP listener closed");
    if (std::chrono::steady_clock::now() >= deadline)
        throw std::system_error(std::make_error_code(std::errc::timed_out), "TCP deadline");
}
}

TcpSocket::TcpSocket(TcpSocket&& other) noexcept : handle_(std::exchange(other.handle_, closed)) {}
TcpSocket& TcpSocket::operator=(TcpSocket&& other) noexcept {
    if (this != &other) {
        close();
        handle_ = std::exchange(other.handle_, closed);
    }
    return *this;
}
TcpSocket::~TcpSocket() { close(); }
void TcpSocket::close() noexcept {
    if (handle_ != closed) close_socket(static_cast<Socket>(std::exchange(handle_, closed)));
}

TcpSocket TcpSocket::listen(std::string_view ip, std::uint16_t port, int backlog) {
    initialize();
    if (backlog <= 0) throw std::invalid_argument("TCP backlog must be positive");
    const auto address = numeric_address(ip, port);
    const auto socket = create(address.family);
    TcpSocket listener(static_cast<Handle>(socket));
    nonblocking(socket);
    const int on = 1;
#ifdef _WIN32
    const int option = SO_EXCLUSIVEADDRUSE;
#else
    const int option = SO_REUSEADDR;
#endif
    if (setsockopt(socket, SOL_SOCKET, option, reinterpret_cast<const char*>(&on), sizeof(on)))
        socket_error(last_socket_error(), "setsockopt");
    if (::bind(socket, address.data(), address.size)) socket_error(last_socket_error(), "bind");
    if (::listen(socket, backlog)) socket_error(last_socket_error(), "listen");
    return listener;
}

TcpSocket TcpSocket::connect(std::string_view ip, std::uint16_t port, Deadline deadline,
                             RuntimeContext* context, const SourceSpan& span) {
    initialize();
    poll_deadline(deadline, context, span);
    const auto address = numeric_address(ip, port);
    const auto socket = create(address.family);
    TcpSocket connection(static_cast<Handle>(socket));
    configure_stream(socket);
    if (::connect(socket, address.data(), address.size) == 0) return connection;
    const auto error = last_socket_error();
    if (!pending(error) && !retry(error)) socket_error(error, "connect");
    connection.wait(true, deadline, context, span);
    int result{};
    AddressLength size = sizeof(result);
    if (getsockopt(socket, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&result), &size))
        socket_error(last_socket_error(), "getsockopt");
    if (result) socket_error(result, "connect");
    return connection;
}

std::uint16_t TcpSocket::local_port() const {
    sockaddr_storage address{};
    AddressLength size = sizeof(address);
    if (::getsockname(static_cast<Socket>(handle_), reinterpret_cast<sockaddr*>(&address), &size))
        socket_error(last_socket_error(), "getsockname");
    if (address.ss_family == AF_INET) {
        sockaddr_in v4{};
        std::memcpy(&v4, &address, sizeof(v4));
        return ntohs(v4.sin_port);
    }
    sockaddr_in6 v6{};
    std::memcpy(&v6, &address, sizeof(v6));
    return ntohs(v6.sin6_port);
}

void TcpSocket::wait(bool writing, Deadline deadline, RuntimeContext* context, const SourceSpan& span,
                     const std::atomic<bool>* closed) const {
    using namespace std::chrono;
    while (true) {
        poll_deadline(deadline, context, span, closed);
        const auto remaining = ceil<milliseconds>(deadline - steady_clock::now());
        const int timeout = static_cast<int>(std::clamp(remaining, milliseconds(0), milliseconds(25)).count());
#ifdef _WIN32
        WSAPOLLFD fd{static_cast<Socket>(handle_), static_cast<short>(writing ? POLLWRNORM : POLLRDNORM), 0};
        const int ready = WSAPoll(&fd, 1, timeout);
#else
        pollfd fd{static_cast<Socket>(handle_), static_cast<short>(writing ? POLLOUT : POLLIN), 0};
        const int ready = ::poll(&fd, 1, timeout);
#endif
        if (ready > 0) return;
        if (ready < 0) {
            const auto error = last_socket_error();
            if (!retry(error)) socket_error(error, "poll");
        }
    }
}

TcpSocket TcpSocket::accept(Deadline deadline, RuntimeContext* context, const SourceSpan& span,
                            const std::atomic<bool>* closed) const {
    while (true) {
        poll_deadline(deadline, context, span, closed);
#ifdef _WIN32
        const auto accepted = ::accept(static_cast<Socket>(handle_), nullptr, nullptr);
#else
        const auto accepted = ::accept4(static_cast<Socket>(handle_), nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
#endif
        if (accepted != invalid_socket) {
            TcpSocket connection(static_cast<Handle>(accepted));
            configure_stream(accepted);
            poll_deadline(deadline, context, span, closed);
            return connection;
        }
        const auto error = last_socket_error();
        if (retry(error)) continue;
        if (!pending(error)) socket_error(error, "accept");
        wait(false, deadline, context, span, closed);
    }
}

std::size_t TcpSocket::read(std::span<char> buffer, Deadline deadline, RuntimeContext* context, const SourceSpan& span) const {
    if (buffer.empty()) return 0;
    const auto size = static_cast<int>(std::min(buffer.size(), static_cast<std::size_t>(std::numeric_limits<int>::max())));
    while (true) {
        poll_deadline(deadline, context, span);
        const auto count = ::recv(static_cast<Socket>(handle_), buffer.data(), size, 0);
        if (count >= 0) return static_cast<std::size_t>(count);
        const auto error = last_socket_error();
        if (retry(error)) continue;
        if (!pending(error)) socket_error(error, "recv");
        wait(false, deadline, context, span);
    }
}

std::size_t TcpSocket::write(std::span<const char> buffer, Deadline deadline, RuntimeContext* context, const SourceSpan& span) const {
    if (buffer.empty()) return 0;
    const auto size = static_cast<int>(std::min(buffer.size(), static_cast<std::size_t>(std::numeric_limits<int>::max())));
#ifdef _WIN32
    constexpr int flags = 0;
#else
    constexpr int flags = MSG_NOSIGNAL;
#endif
    while (true) {
        poll_deadline(deadline, context, span);
        const auto count = ::send(static_cast<Socket>(handle_), buffer.data(), size, flags);
        if (count > 0) return static_cast<std::size_t>(count);
        if (count == 0) throw std::system_error(std::make_error_code(std::errc::broken_pipe), "send");
        const auto error = last_socket_error();
        if (retry(error)) continue;
        if (!pending(error)) socket_error(error, "send");
        wait(true, deadline, context, span);
    }
}
void TcpSocket::shutdown_read() const {
    if (::shutdown(static_cast<Socket>(handle_), read_shutdown)) {
        const auto error = last_socket_error();
        if (!not_connected(error)) socket_error(error, "shutdown read");
    }
}
void TcpSocket::shutdown_write() const {
    if (::shutdown(static_cast<Socket>(handle_), write_shutdown)) {
        const auto error = last_socket_error();
        if (!not_connected(error)) socket_error(error, "shutdown write");
    }
}

namespace {
StreamError stream_error(const std::system_error& error) {
#ifdef _WIN32
    constexpr const char* native_domain = "winsock";
#else
    constexpr const char* native_domain = "errno";
#endif
    return {"tcp", error.code() == std::errc::timed_out ? "timeout" : "io",
            error.what(), native_domain, error.code().value()};
}
class TcpReader final : public StreamReaderBackend {
public:
    TcpReader(std::shared_ptr<TcpSocket> socket, std::chrono::milliseconds timeout, SourceSpan span)
        : socket_(std::move(socket)), timeout_(timeout), span_(std::move(span)) {}
    StreamReadResult read(std::size_t max_bytes, RuntimeContext* context) override {
        return read_until(max_bytes, context, StreamDeadline::max());
    }
    StreamReadResult read_until(std::size_t max_bytes, RuntimeContext* context, StreamDeadline deadline) override {
        auto socket = std::atomic_load(&socket_);
        if (!socket) return {std::nullopt, StreamError{"tcp","closed","socket reader is closed","",{}}};
        std::string bytes(max_bytes, '\0');
        try {
            const auto until = std::min(deadline, std::chrono::steady_clock::now() + timeout_);
            const auto count = socket->read(bytes, until, context, span_);
            if (count == 0) return {};
            bytes.resize(count);
            return {std::move(bytes), std::nullopt};
        } catch (const std::system_error& error) {
            return {std::nullopt, stream_error(error)};
        }
    }
    std::optional<StreamError> close() override {
        if (auto socket = std::atomic_exchange(&socket_, std::shared_ptr<TcpSocket>{})) {
            try { socket->shutdown_read(); }
            catch (const std::system_error& error) { return stream_error(error); }
        }
        return {};
    }
private:
    std::shared_ptr<TcpSocket> socket_;
    std::chrono::milliseconds timeout_;
    SourceSpan span_;
};
class TcpWriter final : public StreamWriterBackend {
public:
    TcpWriter(std::shared_ptr<TcpSocket> socket, std::chrono::milliseconds timeout, SourceSpan span)
        : socket_(std::move(socket)), timeout_(timeout), span_(std::move(span)) {}
    StreamWriteResult write(std::span<const char> bytes, RuntimeContext* context) override {
        auto socket = std::atomic_load(&socket_);
        if (!socket) return {0, StreamError{"tcp","closed","socket writer is closed","",{}}};
        try {
            return {socket->write(bytes, std::chrono::steady_clock::now() + timeout_, context, span_), std::nullopt};
        } catch (const std::system_error& error) {
            return {0, stream_error(error)};
        }
    }
    std::optional<StreamError> flush(RuntimeContext*) override { return {}; }
    std::optional<StreamError> close() override {
        if (auto socket = std::atomic_exchange(&socket_, std::shared_ptr<TcpSocket>{})) {
            try { socket->shutdown_write(); }
            catch (const std::system_error& error) { return stream_error(error); }
        }
        return {};
    }
private:
    std::shared_ptr<TcpSocket> socket_;
    std::chrono::milliseconds timeout_;
    SourceSpan span_;
};
}

TcpStreams tcp_streams(TcpSocket socket, std::chrono::milliseconds timeout, SourceSpan span) {
    if (timeout <= std::chrono::milliseconds(0) || timeout > std::chrono::hours(24))
        throw std::invalid_argument("TCP stream timeout must be within (0, 24h]");
    auto channel = std::make_shared<TcpSocket>(std::move(socket));
    return {
        std::make_shared<StreamReaderData>(std::make_shared<TcpReader>(channel, timeout, span)),
        std::make_shared<StreamWriterData>(std::make_shared<TcpWriter>(std::move(channel), timeout, std::move(span))),
    };
}
}
