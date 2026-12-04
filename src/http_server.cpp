#include "hua/http_backend.hpp"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <set>
#include <string_view>

namespace hua {
struct HttpIncomingData {
    std::string method, target;
    std::map<std::string,std::string> headers;
    std::shared_ptr<const std::string> body;
};
namespace {
constexpr std::size_t chunk_size = 8192;
constexpr std::size_t maximum_body = 16 * 1024 * 1024;
constexpr std::size_t maximum_headers = 64 * 1024;
constexpr std::size_t maximum_header_count = 128;
constexpr std::string_view request_type = "std.http.IncomingRequest";

[[noreturn]] void reject(const char* code, std::string message) {
    throw StreamError{"http",code,std::move(message),"",{}};
}

bool token(std::string_view text) {
    return !text.empty() && std::all_of(text.begin(),text.end(),[](unsigned char c) {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
               std::string_view("!#$%&'*+-.^_\x60|~").find(c) != std::string_view::npos;
    });
}
bool header_value(std::string_view text) {
    return std::all_of(text.begin(),text.end(),[](unsigned char c) { return c == '\t' || (c >= 32 && c <= 126); });
}
std::string lower(std::string_view text) {
    std::string result(text);
    for (char& c : result) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    return result;
}
std::string_view trim(std::string_view value) {
    const auto first = value.find_first_not_of(" \t");
    if (first == std::string_view::npos) return {};
    return value.substr(first,value.find_last_not_of(" \t")-first+1);
}
std::size_t parse_size(std::string_view text,int base,std::size_t limit) {
    std::size_t size{};
    const auto parsed = std::from_chars(text.data(),text.data()+text.size(),size,base);
    if (parsed.ec == std::errc::result_out_of_range) reject("body_limit","HTTP body exceeds configured limit");
    if (text.empty() || parsed.ec != std::errc{} || parsed.ptr != text.data()+text.size())
        reject("framing","invalid HTTP body length");
    if (size > limit) reject("body_limit","HTTP body exceeds configured limit");
    return size;
}

class Input {
public:
    Input(StreamReaderData& reader, RuntimeContext* context, std::chrono::steady_clock::time_point deadline)
        : reader_(reader), context_(context), deadline_(deadline) {}
    std::string line(std::size_t& remaining) {
        std::size_t search = position_;
        while (true) {
            const auto end = pending_.find('\n',search);
            if (end != std::string::npos) {
                const auto size = end+1-position_;
                if (size > remaining) reject("header_limit","HTTP lines exceed configured limit");
                if (size < 2 || pending_[end-1] != '\r') reject("framing","HTTP requires CRLF line endings");
                std::string result = pending_.substr(position_,size-2);
                position_ = end+1;
                remaining -= size;
                return result;
            }
            const auto buffered = pending_.size()-position_;
            if (buffered >= remaining) reject("header_limit","HTTP lines exceed configured limit");
            compact();
            search = pending_.size();
            fill(std::min(chunk_size,remaining-buffered));
        }
    }
    void finish_request() {
        reader_.put_back(std::string_view(pending_).substr(position_));
    }
    void exact(std::size_t length,std::string& target) {
        while (length > 0) {
            const auto count = std::min(length,pending_.size()-position_);
            if (count) {
                target.append(pending_,position_,count);
                position_ += count;
                length -= count;
            } else {
                compact();
                fill(std::min(chunk_size,length));
            }
        }
    }
private:
    void compact() {
        pending_.erase(0,position_);
        position_ = 0;
    }
    void fill(std::size_t maximum) {
        if (std::chrono::steady_clock::now() >= deadline_) reject("timeout","HTTP request deadline reached");
        auto read = reader_.read_until(maximum,context_,deadline_);
        if (read.chunk && !read.chunk->empty()) {
            pending_ += *read.chunk;
            return;
        }
        if (read.error) {
            if (read.error->code == "timeout" || std::chrono::steady_clock::now() >= deadline_)
                reject("timeout","HTTP request deadline reached");
            throw *read.error;
        }
        reject("incomplete","connection ended before the HTTP request was complete");
    }
    StreamReaderData& reader_;
    RuntimeContext* context_;
    std::chrono::steady_clock::time_point deadline_;
    std::string pending_;
    std::size_t position_{};
};
std::pair<std::string,std::string> field(std::string_view line) {
    const auto colon = line.find(':');
    if (colon == std::string_view::npos || !token(line.substr(0,colon)) || !header_value(line.substr(colon+1)))
        reject("header","invalid HTTP header field");
    return {lower(line.substr(0,colon)),std::string(trim(line.substr(colon+1)))};
}

std::shared_ptr<HttpIncomingData> read_request(StreamReaderData& reader,std::size_t header_limit,
                                               std::size_t body_limit,RuntimeContext* context,
                                               std::chrono::milliseconds timeout) {
    Input input(reader,context,std::chrono::steady_clock::now()+timeout);
    auto result = std::make_shared<HttpIncomingData>();
    auto request_line = input.line(header_limit);
    const auto method_end = request_line.find(' ');
    const auto target_end = method_end == std::string::npos ? method_end : request_line.find(' ',method_end+1);
    if (target_end == std::string::npos) reject("request_line","invalid HTTP request line");
    result->method = request_line.substr(0,method_end);
    result->target = request_line.substr(method_end+1,target_end-method_end-1);
    const auto version = std::string_view(request_line).substr(target_end+1);
    if (!token(result->method) || (!result->target.starts_with('/') && !(result->method == "OPTIONS" && result->target == "*")) ||
        !std::all_of(result->target.begin(),result->target.end(),[](unsigned char c) { return c > 32 && c < 127; }) ||
        (version != "HTTP/1.1" && version != "HTTP/1.0"))
        reject("request_line","invalid HTTP method, target, or version");
    std::size_t header_count = 0;
    for (auto line = input.line(header_limit); !line.empty(); line = input.line(header_limit)) {
        if (header_count == maximum_header_count) reject("header_limit","too many HTTP header fields");
        ++header_count;
        auto [name,value] = field(line);
        auto it = result->headers.find(name);
        if (it != result->headers.end()) {
            if (name == "host" || name == "content-length" || name == "transfer-encoding")
                reject("header","duplicate HTTP header field");
            it->second += (name == "cookie" ? "; " : ", ");
            it->second += value;
        } else {
            result->headers.emplace(std::move(name),std::move(value));
        }
    }
    if (version == "HTTP/1.1" && (!result->headers.contains("host") || result->headers.at("host").empty()))
        reject("header","HTTP/1.1 requires a Host field");
    const auto transfer = result->headers.find("transfer-encoding");
    const auto length = result->headers.find("content-length");
    std::string body;
    if (transfer != result->headers.end()) {
        if (length != result->headers.end() || lower(transfer->second) != "chunked" || version != "HTTP/1.1")
            reject("framing","unsupported or ambiguous HTTP request framing");
        // Use the remaining header budget for chunk metadata and trailers.
        for (;;) {
            const auto line = input.line(header_limit);
            if (!header_value(line)) reject("framing","invalid HTTP chunk size line");
            const auto size = parse_size(std::string_view(line).substr(0,line.find(';')),16,body_limit-body.size());
            if (size == 0) break;
            input.exact(size,body);
            std::string end;
            input.exact(2,end);
            if (end != "\r\n") reject("framing","missing HTTP chunk terminator");
        }
        for (auto line = input.line(header_limit); !line.empty(); line = input.line(header_limit)) {
            if (header_count == maximum_header_count) reject("header_limit","too many HTTP header fields");
            ++header_count;
            auto [name,value] = field(line);
            if (name == "transfer-encoding" || name == "content-length" || name == "host")
                reject("framing","unexpected HTTP trailer field");
        }
    } else if (length != result->headers.end()) {
        const auto size = parse_size(length->second,10,body_limit);
        body.reserve(std::min<std::size_t>(size,65536));
        input.exact(size,body);
    }
    input.finish_request();
    result->body = managed<const std::string>(std::move(body));
    return result;
}

void write_all(StreamWriterData& writer,std::string_view value,RuntimeContext* context) {
    while (!value.empty()) {
        auto written = writer.write(std::span<const char>(value.data(),value.size()),context);
        if (written.error) throw *written.error;
        if (written.written == 0 || written.written > value.size()) reject("io","HTTP writer made no progress");
        value.remove_prefix(written.written);
    }
}
Value ok(Value value,std::string type) {
    return Value(ResultValue{true,type == "void" ? nullptr : result_box(std::move(value)),
                             std::move(type),"std.error.Value",true,false});
}
}

Value invoke_http_server_standard(const StandardFunction& f,const std::vector<Value>& args,
                                  const SourceSpan& span,RuntimeContext* context) {
    std::string success = f.name == "read_request" ? std::string(request_type) : "void";
    try {
        if (f.name == "read_request") {
            const auto* reader = cget_if<ReaderValue>(&args[0].data);
            if (!reader || !reader->data) runtime_error(span,"expected std.stream.Reader","E4003");
            const auto headers = as_int(args[1],span);
            const auto body = as_int(args[2],span);
            const auto timeout = as_int(args[3],span);
            if (headers <= 0 || headers > static_cast<std::int64_t>(maximum_headers) ||
                body < 0 || body > static_cast<std::int64_t>(maximum_body) || timeout <= 0 || timeout > 86400000)
                reject("invalid_argument","invalid HTTP request limits");
            auto request = read_request(*reader->data,static_cast<std::size_t>(headers),static_cast<std::size_t>(body),
                                        context,std::chrono::milliseconds(timeout));
            return ok(Value(HttpIncomingValue{std::move(request)}),success);
        }
        if (f.name == "respond" || f.name == "respond_keep_alive") {
            const bool keep_alive=f.name=="respond_keep_alive";
            const auto* writer = cget_if<WriterValue>(&args[0].data);
            const auto* headers = cget_if<MapValue>(&args[2].data);
            const auto* content = cget_if<BytesValue>(&args[3].data);
            if (!writer || !writer->data || !headers || !headers->data || !content)
                runtime_error(span,"invalid HTTP response arguments","E4003");
            const auto status = as_int(args[1],span);
            if (status < 200 || status > 599) reject("invalid_argument","HTTP response status must be in 200..599");
            const std::string_view body = content->data ? std::string_view(*content->data) : std::string_view{};
            if (body.size() > maximum_body || ((status == 204 || status == 205 || status == 304) && !body.empty()))
                reject("invalid_argument","body is too large or forbidden for this HTTP status");
            std::string head = "HTTP/1.1 " + std::to_string(status) + " \r\nConnection: " +
                               (keep_alive ? "keep-alive\r\n" : "close\r\n");
            if (status != 204 && status != 304) head += "Content-Length: " + std::to_string(body.size()) + "\r\n";
            std::set<std::string> names;
            for (const auto& [key,value] : headers->data->entries) {
                const auto* key_text = std::get_if<std::string>(&key);
                const auto* value_text = string_data(&value.data);
                if (!key_text || !value_text) runtime_error(span,"HTTP headers must be map[string]string","E4003");
                const auto& name = *key_text;
                const auto& text = *value_text;
                const auto canonical = lower(name);
                if (!token(name) || !header_value(text) || canonical == "connection" ||
                    canonical == "transfer-encoding" || canonical == "content-length" ||
                    !names.insert(canonical).second)
                    reject("header","invalid, reserved, or duplicate HTTP response header");
                if (name.size() + text.size() + head.size() + 6 > maximum_headers)
                    reject("header_limit","HTTP response headers exceed maximum size");
                head += name + ": " + text + "\r\n";
            }
            head += "\r\n";
            write_all(*writer->data,head,context);
            write_all(*writer->data,body,context);
            if (!keep_alive) {
                if (auto error = writer->data->close()) throw *error;
            }
            return ok({},"void");
        }
        const auto* request = cget_if<HttpIncomingValue>(&args[0].data);
        if (!request || !request->data) runtime_error(span,"expected std.http.IncomingRequest","E4003");
        if (f.name == "request_method") return Value(request->data->method);
        if (f.name == "request_target") return Value(request->data->target);
        if (f.name == "request_body") return Value(BytesValue{request->data->body});
        if (f.name == "request_header") {
            auto found = request->data->headers.find(lower(string_value(args[1].data)));
            if (found == request->data->headers.end()) return Value{};
            return Value(found->second);
        }
        runtime_error(span,"unknown HTTP server operation","E4003");
    } catch (const StreamError& error) {
        return stream_error_result(error,success,"std.http."+f.name);
    }
}
}
