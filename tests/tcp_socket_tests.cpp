#include "hua/tcp_socket.hpp"
#include "hua/stdlib.hpp"
#include "hua/stream.hpp"
#include "hua/tasks.hpp"
#include <array>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <thread>

namespace {
using namespace std::chrono_literals;
void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
}
int main() try {
    using namespace hua;
    const SourceSpan span{};
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    auto listener = TcpSocket::listen("127.0.0.1", 0, 8);
    const auto port = listener.local_port();
    auto first = TcpSocket::connect("127.0.0.1", port, deadline, nullptr, span);
    auto slow = listener.accept(deadline, nullptr, span);
    auto second = TcpSocket::connect("127.0.0.1", port, deadline, nullptr, span);
    auto fast = listener.accept(deadline, nullptr, span);

    RuntimeContext context;
    context.cancellation = std::make_shared<Cancellation>();
    bool stopped = false;
    std::jthread blocked([&] {
        try {
            std::array<char, 4> buffer{};
            slow.read(buffer, deadline, &context, span);
        } catch (const Diagnostic& error) {
            stopped = error.code() == "E4101";
        }
    });
    const std::string_view message = "hua!";
    require(second.write(message, deadline, nullptr, span) == message.size(), "loopback write");
    second.shutdown_write();
    std::array<char, 4> buffer{};
    std::size_t received = 0;
    while (received < buffer.size()) {
        const auto count = fast.read(std::span(buffer).subspan(received), deadline, nullptr, span);
        require(count != 0, "unexpected early EOF");
        received += count;
    }
    require(std::string_view(buffer.data(), received) == message, "loopback read");
    require(fast.read(buffer, deadline, nullptr, span) == 0, "peer half-close");
    context.cancellation->requested = true;
    blocked.join();
    require(stopped, "cancel waits while another connection remains usable");

    auto client = TcpSocket::connect("127.0.0.1", port, deadline, nullptr, span);
    auto peer = listener.accept(deadline, nullptr, span);
    auto client_stream = tcp_streams(std::move(client), 1s, span);
    auto peer_stream = tcp_streams(std::move(peer), 1s, span);
    auto written = client_stream.writer->write(message, nullptr);
    require(!written.error && written.written == message.size(), "stream writer");
    require(!client_stream.writer->close(), "half-close stream writer");
    std::string payload;
    for (;;) {
        auto read = peer_stream.reader->read(2, nullptr);
        require(!read.error, "stream reader");
        if (!read.chunk) break;
        payload += *read.chunk;
    }
    require(payload == message, "stream chunking and EOF");
    auto response = peer_stream.writer->write(message, nullptr);
    require(!response.error && response.written == message.size(), "reading stays open after local write half-close");
    auto reply = client_stream.reader->read(message.size(), nullptr);
    require(!reply.error && reply.chunk && !reply.chunk->empty(), "reply on the other half of the connection");

    try {
        listener.accept(std::chrono::steady_clock::now() + 20ms, nullptr, span);
        throw std::runtime_error("accept did not time out");
    } catch (const std::system_error& error) {
        require(error.code() == std::errc::timed_out, "accept timeout error");
    }
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
