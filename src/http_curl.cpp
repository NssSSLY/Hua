#include "hua/http_backend.hpp"
#include "hua/tasks.hpp"
#include <curl/curl.h>
#include <algorithm>
#include <charconv>
#include <chrono>
#include <climits>
#include <string_view>

namespace hua {
namespace {
using Clock = std::chrono::steady_clock;
constexpr std::size_t queue_limit = 64 * 1024;
constexpr std::size_t headers_limit = 64 * 1024;

StreamError failure(std::string code,std::string detail,std::optional<std::int64_t> native={}) {
    return {"http",std::move(code),std::move(detail),native ? "curl" : "",native};
}
StreamError curl_failure(CURLcode error) {
    std::string code = "io";
    if (error == CURLE_OPERATION_TIMEDOUT) code = "timeout";
    if (error == CURLE_PEER_FAILED_VERIFICATION || error == CURLE_SSL_CACERT_BADFILE ||
        error == CURLE_SSL_CONNECT_ERROR) code = "tls";
    return failure(std::move(code),curl_easy_strerror(error),error);
}
std::string lower(std::string_view text) {
    std::string result(text);
    for (char& c : result) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a'-'A'));
    return result;
}
std::string_view trim(std::string_view text) {
    const auto begin = text.find_first_not_of(" \t\r\n");
    if (begin == std::string_view::npos) return {};
    return text.substr(begin,text.find_last_not_of(" \t\r\n")-begin+1);
}
bool token(std::string_view text) {
    return !text.empty() && std::all_of(text.begin(),text.end(),[](unsigned char c) {
        return (c>='0'&&c<='9') || (c>='A'&&c<='Z') || (c>='a'&&c<='z') ||
            std::string_view("!#$%&'*+-.^_\x60|~").find(c)!=std::string_view::npos;
    });
}
void curl_init() {
    struct Global {
        Global() { if (auto result=curl_global_init(CURL_GLOBAL_DEFAULT); result!=CURLE_OK) throw curl_failure(result); }
        ~Global() { curl_global_cleanup(); }
    };
    static Global runtime;
}
long millis_until(Clock::time_point deadline) {
    return static_cast<long>(std::clamp<std::int64_t>(
        std::chrono::ceil<std::chrono::milliseconds>(deadline-Clock::now()).count(),1,LONG_MAX));
}

class Transfer {
public:
    Transfer(const HttpRequest& request,Clock::time_point deadline)
        : request_(request),deadline_(deadline),easy_(curl_easy_init(),curl_easy_cleanup),
          multi_(curl_multi_init(),curl_multi_cleanup),request_headers_(nullptr,curl_slist_free_all) {
        if (!easy_ || !multi_) throw failure("io","could not create HTTP transfer");
        if (!token(request_.method)) throw failure("invalid_argument","invalid HTTP method");
        append_header("Expect:");
        for (const auto& [name,value] : request_.headers) {
            if (!token(name) || value.find_first_of("\r\n")!=std::string::npos || value.find('\0')!=std::string::npos)
                throw failure("invalid_argument","invalid HTTP request header");
            append_header(name+": "+value);
        }
        set(CURLOPT_URL,request_.url.c_str());
        set(CURLOPT_PROTOCOLS_STR,"http,https");
        set(CURLOPT_PROXY,"");
        set(CURLOPT_FOLLOWLOCATION,0L);
        set(CURLOPT_NOSIGNAL,1L);
        set(CURLOPT_SUPPRESS_CONNECT_HEADERS,1L);
        set(CURLOPT_HTTP_VERSION,static_cast<long>(CURL_HTTP_VERSION_1_1));
        set(CURLOPT_CONNECTTIMEOUT_MS,static_cast<long>(std::min<std::int64_t>(
            std::max<std::int64_t>(1,request_.options.connect_timeout_ms),millis_until(deadline_))));
        set(CURLOPT_TIMEOUT_MS,millis_until(deadline_));
        set(CURLOPT_SSL_VERIFYPEER,request_.options.tls_verify ? 1L : 0L);
        set(CURLOPT_SSL_VERIFYHOST,request_.options.tls_verify ? 2L : 0L);
        if (request_.options.tls_verify && !request_.options.ca_cert_pem.empty()) {
            if (request_.options.ca_cert_pem.find('\0') != std::string::npos)
                throw failure("tls","invalid CA certificate file path");
            set(CURLOPT_CAINFO,request_.options.ca_cert_pem.c_str());
        }
        set(CURLOPT_HTTPHEADER,request_headers_.get());
        if (!request_.body.empty() || request_.method=="POST") {
            set(CURLOPT_POSTFIELDSIZE_LARGE,static_cast<curl_off_t>(request_.body.size()));
            set(CURLOPT_POSTFIELDS,request_.body.data());
        }
        if (request_.method=="HEAD") set(CURLOPT_NOBODY,1L);
        set(CURLOPT_CUSTOMREQUEST,request_.method.c_str());
        set(CURLOPT_HEADERFUNCTION,&Transfer::header_callback);
        set(CURLOPT_HEADERDATA,this);
        set(CURLOPT_WRITEFUNCTION,&Transfer::body_callback);
        set(CURLOPT_WRITEDATA,this);
        check_multi(curl_multi_add_handle(multi_.get(),easy_.get()));
        linked_=true;
    }
    ~Transfer() {
        if (linked_) curl_multi_remove_handle(multi_.get(),easy_.get());
    }
    Transfer(const Transfer&)=delete;
    Transfer& operator=(const Transfer&)=delete;
    long status{};
    std::map<std::string,std::string> headers;
    bool ready_headers{}, finished{};
    std::optional<StreamError> error;

    void pump(RuntimeContext* context,bool until_headers) {
        const auto read_limit=std::clamp<std::int64_t>(request_.options.read_timeout_ms,1,INT_MAX);
        const auto until=std::min(deadline_,Clock::now()+std::chrono::milliseconds(read_limit));
        try {
            while (!finished && !(until_headers ? ready_headers : available()>0)) {
                if (context && !context->cleanup && context->cancellation && context->cancellation->stopped())
                    throw failure("canceled","HTTP transfer canceled");
                if (Clock::now()>=until) throw failure("timeout","HTTP transfer deadline reached");
                if (paused_ && available()<=queue_limit-CURL_MAX_WRITE_SIZE) {
                    paused_=false;
                    const auto code=curl_easy_pause(easy_.get(),CURLPAUSE_CONT);
                    if (code!=CURLE_OK) throw curl_failure(code);
                }
                int running{};
                check_multi(curl_multi_perform(multi_.get(),&running));
                int left{};
                while (auto* message=curl_multi_info_read(multi_.get(),&left)) {
                    if (message->msg!=CURLMSG_DONE) continue;
                    finished=true;
                    if (body_overflow_) throw failure("body_too_large","HTTP response exceeds configured size");
                    if (header_overflow_) throw failure("limit","HTTP response headers exceed configured size");
                    if (message->data.result!=CURLE_OK) throw curl_failure(message->data.result);
                }
                if (!finished && !(until_headers ? ready_headers : available()>0))
                    check_multi(curl_multi_poll(multi_.get(),nullptr,0,static_cast<int>(std::min(25L,millis_until(until))),nullptr));
            }
        } catch (const StreamError& problem) {
            error=problem;
            finished=true;
        }
    }
    std::string drain(std::size_t maximum) {
        const auto count=std::min(maximum,available());
        auto chunk=bytes_.substr(position_,count);
        position_+=count;
        if (position_==bytes_.size()) { bytes_.clear(); position_=0; }
        return chunk;
    }
private:
    template<class T> void set(CURLoption option,T value) {
        if (const auto code=curl_easy_setopt(easy_.get(),option,value); code!=CURLE_OK) throw curl_failure(code);
    }
    static void check_multi(CURLMcode code) {
        if (code!=CURLM_OK) throw failure("io",curl_multi_strerror(code),code);
    }
    void append_header(const std::string& line) {
        auto* list=curl_slist_append(request_headers_.get(),line.c_str());
        if (!list) throw failure("io","could not allocate HTTP header");
        if (list!=request_headers_.get()) request_headers_.reset(list);
    }
    std::size_t available() const { return bytes_.size()-position_; }
    static std::size_t header_callback(char* ptr,std::size_t size,std::size_t count,void* context) noexcept {
        auto& self=*static_cast<Transfer*>(context);
        const std::string_view line(ptr,size*count);
        try {
            self.header_bytes_+=line.size();
            if (self.header_bytes_>headers_limit) { self.header_overflow_=true; return 0; }
            if (line.starts_with("HTTP/")) {
                const auto space=line.find(' ');
                if (space==std::string_view::npos || line.size()<space+4) return 0;
                const auto code=line.substr(space+1,3);
                auto parsed=std::from_chars(code.data(),code.data()+code.size(),self.status);
                if (parsed.ec!=std::errc{} || parsed.ptr!=code.data()+code.size()) return 0;
                self.headers.clear();
                self.ready_headers=false;
            } else if (line=="\r\n" || line=="\n") {
                self.ready_headers=self.status>=200;
            } else if (!self.ready_headers) {
                const auto colon=line.find(':');
                if (colon!=std::string_view::npos)
                    self.headers.insert_or_assign(lower(line.substr(0,colon)),std::string(trim(line.substr(colon+1))));
            }
            return line.size();
        } catch (...) { return 0; }
    }
    static std::size_t body_callback(char* ptr,std::size_t size,std::size_t count,void* context) noexcept {
        auto& self=*static_cast<Transfer*>(context);
        const auto length=size*count;
        try {
            const auto limit=static_cast<std::uint64_t>(self.request_.options.max_response_bytes);
            if (self.received_+length>limit) { self.body_overflow_=true; return 0; }
            if (self.available()+length>queue_limit) { self.paused_=true; return CURL_WRITEFUNC_PAUSE; }
            if (self.position_) { self.bytes_.erase(0,self.position_); self.position_=0; }
            self.bytes_.append(ptr,length);
            self.received_+=length;
            return length;
        } catch (...) { return 0; }
    }
    HttpRequest request_;
    Clock::time_point deadline_;
    std::unique_ptr<CURL,decltype(&curl_easy_cleanup)> easy_;
    std::unique_ptr<CURLM,decltype(&curl_multi_cleanup)> multi_;
    std::unique_ptr<curl_slist,decltype(&curl_slist_free_all)> request_headers_;
    std::string bytes_;
    std::size_t position_{},header_bytes_{};
    std::uint64_t received_{};
    bool linked_{},paused_{},body_overflow_{},header_overflow_{};
};

class CurlReader final : public StreamReaderBackend {
public:
    explicit CurlReader(std::unique_ptr<Transfer> transfer) : transfer_(std::move(transfer)) {}
    StreamReadResult read(std::size_t maximum,RuntimeContext* context) override {
        std::lock_guard lock(mutex_);
        if (!transfer_) return {std::nullopt,failure("closed","HTTP reader is closed")};
        transfer_->pump(context,false);
        if (transfer_->error) return {std::nullopt,transfer_->error};
        auto chunk=transfer_->drain(maximum);
        if (chunk.empty()) return {};
        return {std::move(chunk),std::nullopt};
    }
    std::optional<StreamError> close() override {
        std::lock_guard lock(mutex_);
        transfer_.reset();
        return std::nullopt;
    }
private:
    std::mutex mutex_;
    std::unique_ptr<Transfer> transfer_;
};

std::string redirect_url(const std::string& base,const std::string& location) {
    std::unique_ptr<CURLU,decltype(&curl_url_cleanup)> url(curl_url(),curl_url_cleanup);
    if (!url || curl_url_set(url.get(),CURLUPART_URL,base.c_str(),0)!=CURLUE_OK ||
        curl_url_set(url.get(),CURLUPART_URL,location.c_str(),0)!=CURLUE_OK)
        throw failure("redirect","invalid HTTP redirect location");
    char* data=nullptr;
    if (curl_url_get(url.get(),CURLUPART_URL,&data,0)!=CURLUE_OK)
        throw failure("redirect","could not resolve HTTP redirect");
    std::unique_ptr<char,decltype(&curl_free)> text(data,curl_free);
    return std::string(text.get());
}
bool redirect_status(long status) {
    return status==301||status==302||status==303||status==307||status==308;
}

class CurlHttpBackend final : public HttpBackend {
public:
    HttpOpenStreamResult open_stream(const HttpRequest& original,RuntimeContext* context) override {
        try {
            curl_init();
            if (original.options.max_redirects<0 ||
                original.options.max_response_bytes<0 || original.options.total_deadline_ms<=0)
                throw failure("invalid_argument","invalid HTTP security options or limits");
            auto current=original;
            const auto deadline=Clock::now()+std::chrono::milliseconds(
                std::min<std::int64_t>(current.options.total_deadline_ms,INT_MAX));
            for (std::int64_t redirects=0;;++redirects) {
                std::string detail;
                auto origin=parse_url_strict(current.url,detail);
                if (!origin) throw failure("invalid_argument",detail);
                if (Clock::now()>=deadline) throw failure("timeout","HTTP transfer deadline reached");
                auto transfer=std::make_unique<Transfer>(current,deadline);
                transfer->pump(context,true);
                if (transfer->error) return {{},std::move(transfer->error)};
                if (!transfer->ready_headers) throw failure("io","HTTP response headers are incomplete");
                if (auto location=transfer->headers.find("location");
                    redirect_status(transfer->status) && location!=transfer->headers.end()) {
                    if (redirects>=current.options.max_redirects) throw failure("too_many_redirects","HTTP redirect limit exceeded");
                    auto next=redirect_url(current.url,location->second);
                    auto target=parse_url_strict(next,detail);
                    if (!target) throw failure("redirect",detail);
                    if (url_origin(*origin)!=url_origin(*target)) {
                        std::erase_if(current.headers,[](const auto& header) {
                            const auto name=lower(header.first);
                            return name!="accept" && name!="content-type" && name!="user-agent";
                        });
                    }
                    if ((transfer->status==303 && current.method!="HEAD") ||
                        ((transfer->status==301||transfer->status==302)&&current.method=="POST")) {
                        current.method="GET";
                        current.body.clear();
                        std::erase_if(current.headers,[](const auto& header) {
                            auto name=lower(header.first);
                            return name=="content-type" || name=="content-length" || name=="transfer-encoding";
                        });
                    }
                    current.url=std::move(next);
                    continue;
                }
                auto stream=std::make_shared<HttpStreamData>();
                stream->status=transfer->status;
                stream->headers=std::move(transfer->headers);
                stream->reader=std::make_shared<StreamReaderData>(std::make_shared<CurlReader>(std::move(transfer)));
                return {std::move(stream),{}};
            }
        } catch (const StreamError& error) { return {{},error}; }
    }
    HttpFetchResult fetch(const HttpRequest& request,RuntimeContext* context) override {
        auto response=open_stream(request,context);
        if (response.error) return {{},std::move(response.error)};
        std::string body;
        while (true) {
            auto chunk=response.stream->reader->read(16384,context);
            if (chunk.error) return {{},std::move(chunk.error)};
            if (!chunk.chunk) break;
            body+=*chunk.chunk;
        }
        return {std::make_shared<HttpResponseData>(HttpResponseData{
            response.stream->status,std::move(response.stream->headers),
            std::make_shared<const std::string>(std::move(body))}),{}};
    }
};
}
HttpBackend& curl_http_backend() {
    static CurlHttpBackend backend;
    return backend;
}
}
