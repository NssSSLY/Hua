#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>

namespace hua {
struct RuntimeContext;
struct SourceSpan;
struct StreamReaderData;
struct StreamWriterData;

// Move-only nonblocking transport. A server can transfer ownership of an
// accepted socket without teaching Task snapshots to copy native handles.
class TcpSocket {
public:
    using Deadline = std::chrono::steady_clock::time_point;

    TcpSocket(TcpSocket&& other) noexcept;
    TcpSocket& operator=(TcpSocket&& other) noexcept;
    ~TcpSocket();

    static TcpSocket listen(std::string_view address, std::uint16_t port, int backlog);
    static TcpSocket connect(std::string_view address, std::uint16_t port, Deadline,
                             RuntimeContext*, const SourceSpan&);
    std::uint16_t local_port() const;
    TcpSocket accept(Deadline, RuntimeContext*, const SourceSpan&, const std::atomic<bool>* closed = nullptr) const;
    std::size_t read(std::span<char>, Deadline, RuntimeContext*, const SourceSpan&) const;
    std::size_t write(std::span<const char>, Deadline, RuntimeContext*, const SourceSpan&) const;
    void shutdown_read() const;
    void shutdown_write() const;

private:
    using Handle = std::uintptr_t;
    static constexpr Handle closed = static_cast<Handle>(-1);
    explicit TcpSocket(Handle handle) noexcept : handle_(handle) {}
    void close() noexcept;
    void wait(bool writing, Deadline, RuntimeContext*, const SourceSpan&, const std::atomic<bool>* closed = nullptr) const;
    Handle handle_{closed};
};

struct TcpStreams {
    std::shared_ptr<StreamReaderData> reader;
    std::shared_ptr<StreamWriterData> writer;
};
TcpStreams tcp_streams(TcpSocket socket, std::chrono::milliseconds timeout, SourceSpan span);
}
