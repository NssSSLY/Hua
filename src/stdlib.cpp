#include "hua/stdlib.hpp"
#include "task_handoff.hpp"
#include <deque>
#include <cstring>
#include "hua/file.hpp"
#include "hua/stream.hpp"
#include "hua/http_backend.hpp"
#include "hua/regex.hpp"
#include "hua/compress.hpp"
#include "hua/tasks.hpp"
#include "hua/simd.hpp"
#include "hua/json.hpp"
#include <algorithm>
#include <fstream>
#include <istream>
#include <ostream>
#include <functional>
#include <unordered_map>
namespace hua {
namespace {
using I=std::int64_t;
constexpr std::size_t max_text=16*1024*1024,max_items=1000000;
std::string utf8(const std::filesystem::path& p){auto s=p.u8string();return {s.begin(),s.end()};}
Value strings(const std::vector<std::string>& values){auto data=managed<std::vector<Value>>();for(const auto& x:values)data->emplace_back(x);return Value(SliceValue{data,0,data->size(),false,"string"});}
std::filesystem::path path(const std::string& text,RuntimeContext* context){if(text.find('\0')!=std::string::npos)throw std::runtime_error("path contains NUL");auto p=std::filesystem::path(std::u8string(text.begin(),text.end()));if(p.is_relative())p=(context&&!context->working_directory.empty()?context->working_directory:std::filesystem::current_path())/p;return p;}
void bounded(const std::string& text,const SourceSpan& s){if(text.size()>max_text)runtime_error(s,"standard library text exceeds 16 MiB","E4099");}
}
const std::vector<StandardFunction>& standard_functions() {
    static const auto functions=[] {
        std::vector<StandardFunction> entries={
        {"dns","lookup_host",{"string","int"},"Result<[]string,std.error.Value>",false,false,39},
        {"dns","lookup_v4",{"string","int"},"Result<[]string,std.error.Value>",false,false,39},
        {"dns","lookup_v6",{"string","int"},"Result<[]string,std.error.Value>",false,false,39},
        {"dns","reverse_lookup",{"string","int"},"Result<string,std.error.Value>",false,false,39},
        {"signal","close",{"std.signal.Subscription"},"Result<void,std.error.Value>",false,false,38},
        {"signal","raise",{"string"},"Result<void,std.error.Value>",false,false,38},
        {"signal","subscribe",{"[]string"},"Result<std.signal.Subscription,std.error.Value>",false,false,38},
        {"signal","supported",{},"[]string",false,false,38},
        {"signal","try_recv",{"std.signal.Subscription"},"Result<string?,std.error.Value>",false,false,38},
        {"signal","wait",{"std.signal.Subscription","int"},"Result<string?,std.error.Value>",false,false,38},
        {"tcp","accept_shared",{"std.tcp.Acceptor","int","int"},"Result<std.tcp.Connection,std.error.Value>",false,false,34},
        {"tcp","share_listener",{"std.tcp.Listener"},"Result<std.tcp.Acceptor,std.error.Value>",false,false,34},
        {"tcp","accept",{"std.tcp.Listener","int","int"},"Result<std.tcp.Connection,std.error.Value>",false,false,34},
        {"tcp","close",{"std.tcp.Connection"},"Result<void,std.error.Value>",false,false,34},
        {"tcp","close_listener",{"std.tcp.Listener"},"Result<void,std.error.Value>",false,false,34},
        {"tcp","connect",{"string","int","int"},"Result<std.tcp.Connection,std.error.Value>",false,false,34},
        {"tcp","listen",{"string","int","int"},"Result<std.tcp.Listener,std.error.Value>",false,false,34},
        {"tcp","local_port",{"std.tcp.Listener"},"Result<int,std.error.Value>",false,false,34},
        {"tcp","reader",{"std.tcp.Connection"},"Result<std.stream.Reader,std.error.Value>",false,false,34},
        {"tcp","give_back",{"std.tcp.Connection"},"Result<void,std.error.Value>",false,false,39},
        {"tcp","writer",{"std.tcp.Connection"},"Result<std.stream.Writer,std.error.Value>",false,false,34},
        {"result","map_err",{"",""},"",false,false,34,true},
        {"result","unwrap_or_else",{"",""},"",false,false,34,true},
        {"result","ignore",{""},"void",false,false,34},
        {"file","give_back",{"std.file.File"},"Result<void,std.error.Value>",false,false,39},
        {"file","open",{"string","string"},"Result<std.file.File,std.error.Value>",false,false,8},
        {"file","read",{"std.file.File","int"},"Result<Bytes?,std.file.IOFailure>",false,false,8},
        {"file","write",{"std.file.File","Bytes"},"Result<int,std.file.IOFailure>",false,false,8},
        {"file","seek",{"std.file.File","int","string"},"Result<int,std.error.Value>",false,false,8},
        {"file","tell",{"std.file.File"},"Result<int,std.error.Value>",false,false,8},
        {"file","flush",{"std.file.File"},"Result<void,std.error.Value>",false,false,8},
        {"file","close",{"std.file.File"},"Result<void,std.error.Value>",false,false,8},
        {"file","state",{"std.file.File"},"Result<string,std.error.Value>",false,false,8},
        {"file","close_error",{"std.file.File"},"Result<std.error.Value?,std.error.Value>",false,false,8},
        {"file","error",{"std.file.IOFailure"},"std.error.Value",false,false,8},
        {"file","transferred",{"std.file.IOFailure"},"int?",false,false,8},
        {"file","partial",{"std.file.IOFailure"},"Bytes?",false,false,8},
        {"error","make",{"string","string","string"},"Result<std.error.Value,string>",false,false,7},
        {"error","wrap",{"string","string","string","std.error.Value"},"Result<std.error.Value,string>",false,false,7},
        {"error","from_string",{"string","string"},"std.error.Value",false,false,7},
        {"error","with_context",{"std.error.Value","string"},"std.error.Value",false,false,7},
        {"error","with_origin",{"std.error.Value","string"},"std.error.Value",false,false,7},
        {"error","with_native",{"std.error.Value","string","int"},"std.error.Value",false,false,7},
        {"error","domain",{"std.error.Value"},"string",false,false,7},
        {"error","code",{"std.error.Value"},"string",false,false,7},
        {"error","message",{"std.error.Value"},"string",false,false,7},
        {"error","cause",{"std.error.Value"},"std.error.Value?",false,false,7},
        {"error","origin",{"std.error.Value"},"string?",false,false,7},
        {"error","native_domain",{"std.error.Value"},"string?",false,false,7},
        {"error","native_code",{"std.error.Value"},"int?",false,false,7},
        {"error","contexts",{"std.error.Value"},"[]string",false,false,7},
        {"error","truncated",{"std.error.Value"},"bool",false,false,7},
        {"error","format",{"std.error.Value"},"string",false,false,7},
        {"path","join",{"[]string"},"Result<string,string>",false,false,6},
        {"path","normalize",{"string"},"Result<string,string>",false,false,6},
        {"path","basename",{"string"},"Result<string,string>",false,false,6},
        {"path","dirname",{"string"},"Result<string,string>",false,false,6},
        {"path","ext",{"string"},"Result<string,string>",false,false,6},
        {"path","relative",{"string","string"},"Result<string,string>",false,false,6},
        {"fs","stat",{"string"},"Result<Json,string>",false,false,6},
        {"fs","rename",{"string","string"},"Result<bool,string>",false,false,6},
        {"fs","replace",{"string","string"},"Result<bool,string>",false,false,6},
        {"fs","temp_file",{"string","string"},"Result<string,string>",false,false,6},
        {"fs","temp_dir",{"string","string"},"Result<string,string>",false,false,40},
        {"math","floor",{"float"},"Result<float,string>",false,false,6},
        {"math","ceil",{"float"},"Result<float,string>",false,false,6},
        {"math","trunc",{"float"},"Result<float,string>",false,false,6},
        {"math","round",{"float"},"Result<float,string>",false,false,6},
        {"math","sin",{"float"},"Result<float,string>",false,false,6},
        {"math","cos",{"float"},"Result<float,string>",false,false,6},
        {"math","tan",{"float"},"Result<float,string>",false,false,6},
        {"math","exp",{"float"},"Result<float,string>",false,false,6},
        {"math","log",{"float"},"Result<float,string>",false,false,6},
        {"math","log2",{"float"},"Result<float,string>",false,false,6},
        {"math","log10",{"float"},"Result<float,string>",false,false,6},
        {"math","hypot",{"float","float"},"Result<float,string>",false,false,6},
        {"math","gcd",{"int","int"},"int",false,false,12},
        {"math","lcm",{"int","int"},"int",false,false,12},
        {"math","isqrt",{"int"},"int",false,false,12},
        {"math","asin",{"float"},"Result<float,string>",false,false,12},
        {"math","acos",{"float"},"Result<float,string>",false,false,12},
        {"math","atan",{"float"},"Result<float,string>",false,false,12},
        {"math","atan2",{"float","float"},"Result<float,string>",false,false,12},
        {"math","cbrt",{"float"},"Result<float,string>",false,false,12},
        {"math","fmod",{"float","float"},"Result<float,string>",false,false,12},
        {"math","pi",{},"float",false,false,12},
        {"math","e",{},"float",false,false,12},
        {"math","tau",{},"float",false,false,12},
        {"encoding","hex_encode",{"Bytes"},"string",false,false,12},
        {"encoding","hex_decode",{"string"},"Result<Bytes,string>",false,false,12},
        {"encoding","base64_encode",{"Bytes"},"string",false,false,12},
        {"encoding","base64_decode",{"string"},"Result<Bytes,string>",false,false,12},
        {"encoding","base64url_encode",{"Bytes"},"string",false,false,12},
        {"encoding","base64url_decode",{"string"},"Result<Bytes,string>",false,false,12},
        {"random","new",{"int"},"std.random.Rng",false,true,13},
        {"random","int",{"std.random.Rng","int","int"},"int",true,false,13},
        {"random","float",{"std.random.Rng"},"float",true,false,13},
        {"random","bool",{"std.random.Rng"},"bool",true,false,13},
        {"random","bytes",{"std.random.Rng","int"},"Bytes",true,false,13},
        {"random","shuffle",{"std.random.Rng",""},"void",true,false,13},
        {"random","choice",{"std.random.Rng",""},"",true,false,13},
        {"random","sample",{"std.random.Rng","","int"},"",true,false,13},
        {"crypto","random_bytes",{"int"},"Result<Bytes,string>",false,false,13},
        {"crypto","uuid4",{},"Result<string,string>",false,false,13},
        {"crypto","sha256",{"Bytes"},"Bytes",false,false,13},
        {"crypto","hmac_sha256",{"Bytes","Bytes"},"Bytes",false,false,13},
        {"crypto","equal",{"Bytes","Bytes"},"bool",false,false,13},
        {"deque","from_slice",{""},"",false,true,14},
        {"deque","len",{""},"int",false,false,14},
        {"deque","push_back",{"",""},"Result<int,string>",true,false,14},
        {"deque","push_front",{"",""},"Result<int,string>",true,false,14},
        {"deque","pop_back",{""},"",true,false,14},
        {"deque","pop_front",{""},"",true,false,14},
        {"deque","front",{""},"",false,false,14},
        {"deque","back",{""},"",false,false,14},
        {"deque","get",{"","int"},"",false,false,14},
        {"deque","clear",{""},"void",true,false,14},
        {"deque","snapshot",{""},"",false,false,14},
        {"heap","heapify",{""},"void",true,false,14},
        {"heap","push",{"",""},"Result<int,string>",true,false,14},
        {"heap","pop",{""},"",true,false,14},
        {"heap","peek",{""},"",false,false,14},
        {"heap","smallest",{"","int"},"",false,false,14},
        {"heap","largest",{"","int"},"",false,false,14},
        {"heap","push_by_key",{"","",""},"Result<int,string>",true,false,14,true},
        {"heap","pop_by_key",{"",""},"",true,false,14,true},
        {"time","since_ns",{"int"},"int",false,false,15},
        {"time","format_duration",{"int"},"string",false,false,15},
        {"time","parse_duration",{"string"},"Result<int,string>",false,false,15},
        {"time","utc_parts",{"int"},"multi<int,int,int,int,int,int,int>",false,false,15},
        {"time","utc_from_parts",{"int","int","int","int","int","int","int"},"Result<int,string>",false,false,15},
        {"time","weekday",{"int"},"int",false,false,15},
        {"time","day_of_year",{"int"},"int",false,false,15},
        {"time","is_leap_year",{"int"},"bool",false,false,15},
        {"time","days_in_month",{"int","int"},"int",false,false,15},
        {"time","format_rfc3339",{"int"},"string",false,false,15},
        {"time","format_rfc3339_offset",{"int","int"},"string",false,false,15},
        {"time","parse_rfc3339",{"string"},"Result<int,string>",false,false,15},
        {"time","utc",{},"std.time.Zone",false,false,37},
        {"time","load_zone",{"string"},"Result<std.time.Zone,string>",false,false,37},
        {"time","local_zone",{},"Result<std.time.Zone,string>",false,false,37},
        {"time","offset_seconds",{"int","std.time.Zone"},"Result<int,string>",false,false,37},
        {"time","compile_layout",{"string"},"Result<std.time.Layout,string>",false,false,37},
        {"time","format_in",{"int","std.time.Layout","std.time.Zone"},"Result<string,string>",false,false,37},
        {"time","parse_in",{"string","std.time.Layout","std.time.Zone"},"Result<int,string>",false,false,37},
        {"time","parse_candidates",{"string","std.time.Layout","std.time.Zone"},"Result<[]int,string>",false,false,37},
        {"time","parse_iso8601",{"string"},"Result<int,string>",false,false,37},
        {"time","format_rfc3339_in",{"int","std.time.Zone"},"Result<string,string>",false,false,37},
        {"os","exit",{"int"},"void",false,false,16},
        {"os","platform",{},"string",false,false,16},
        {"os","arch",{},"string",false,false,16},
        {"os","pid",{},"int",false,false,16},
        {"os","cpu_count",{},"int",false,false,16},
        {"fs","walk",{"string"},"Result<[]string,string>",false,false,17},
        {"fs","copy_file",{"string","string"},"Result<bool,string>",false,false,17},
        {"fs","copy_dir",{"string","string"},"Result<int,string>",false,false,17},
        {"fs","remove_all",{"string"},"Result<int,string>",false,false,17},
        {"fs","canonical",{"string"},"Result<string,string>",false,false,17},
        {"io","write_err",{"string"},"Result<int,string>",false,false,18},
        {"test","assert",{"bool","string"},"void",false,false,18},
        {"test","equal",{"",""},"void",false,false,18},
        {"test","not_equal",{"",""},"void",false,false,18},
        {"test","fail",{"string"},"void",false,false,18},
        {"log","debug",{"string"},"void",false,false,18},
        {"log","info",{"string"},"void",false,false,18},
        {"log","warn",{"string"},"void",false,false,18},
        {"log","error",{"string"},"void",false,false,18},
        {"log","with_fields",{"string","string","map<string,string>"},"void",false,false,18},
        {"log","set_level",{"string"},"void",false,false,18},
        {"alg","unique",{""},"",false,false,19},
        {"alg","chunk",{"","int"},"",false,false,19},
        {"alg","product",{""},"",false,false,19},
        {"alg","sorted",{""},"",false,false,6},
        {"alg","reverse",{""},"",false,false,6},
        {"alg","contains",{"",""},"",false,false,6},
        {"alg","index",{"",""},"",false,false,6},
        {"alg","lower_bound",{"",""},"",false,false,6},
        {"alg","upper_bound",{"",""},"",false,false,6},
        {"alg","binary_search",{"",""},"",false,false,6},
        {"alg","sum",{""},"",false,false,6},
        {"alg","min",{""},"",false,false,6},
        {"alg","max",{""},"",false,false,6},
        {"time","monotonic_ns",{},"int",false,false,6},
        {"time","unix_ms",{},"int",false,false,6},
        {"os","getenv",{"string"},"Result<string?,string>",false,false,6},
        {"simd","backend",{},"string",false,false,6},
        {"simd","add",{"",""},"",false,true,6},
        {"simd","sub",{"",""},"",false,true,6},
        {"simd","mul",{"",""},"",false,true,6},
        {"gc","collect",{},"int",false,false,6},
        {"gc","live",{},"int",false,false,6},
        {"gc","allocated",{},"int",false,false,6},
        {"gc","collected",{},"int",false,false,6},
        {"task","sleep",{"int"},"void",false,false,6},
        {"task","yield",{},"void",false,false,6},
        {"task","worker_id",{},"string",false,false,6},
        {"task","cancel",{""},"bool",false,false,6},
        {"task","done",{""},"bool",false,false,6},
        {"task","state",{""},"string",false,false,6},
        {"task","take_file",{""},"Result<std.file.File,std.error.Value>",false,false,39},
        {"task","take_connection",{""},"Result<std.tcp.Connection,std.error.Value>",false,false,39},
        {"task","timeout",{"","int"},"",false,true,6},
        {"task","all",{"",""},"",false,true,6},
        {"task","race",{"",""},"",false,true,6},
        {"os","args",{},"[]string"},
        {"os","cwd",{},"Result<string,string>"},
        {"io","read_line",{},"Result<string?,string>"},
        {"io","read_all",{},"Result<string,string>"},
        {"io","write",{"string"},"Result<int,string>"},
        {"fs","read_text",{"string"},"Result<string,string>"},
        {"fs","write_text",{"string","string"},"Result<bool,string>"},
        {"fs","append_text",{"string","string"},"Result<bool,string>"},
        {"fs","exists",{"string"},"Result<bool,string>"},
        {"fs","remove",{"string"},"Result<bool,string>"},
        {"fs","mkdir_all",{"string"},"Result<bool,string>"},
        {"fs","list_dir",{"string"},"Result<[]string,string>"},
        {"strings","contains",{"string","string"},"bool"},
        {"strings","starts_with",{"string","string"},"bool"},
        {"strings","ends_with",{"string","string"},"bool"},
        {"strings","index",{"string","string"},"int"},
        {"strings","len_bytes",{"string"},"int"},
        {"strings","rune_count",{"string"},"Result<int,string>"},
        {"strings","trim",{"string"},"string"},
        {"strings","lower_ascii",{"string"},"string"},
        {"strings","upper_ascii",{"string"},"string"},
        {"strings","split",{"string","string"},"[]string"},
        {"strings","join",{"[]string","string"},"string"},
        {"strings","replace",{"string","string","string"},"string"},
        {"strings","slice",{"string","int","int"},"Result<string,string>"},
        {"strings","last_index",{"string","string"},"int",false,false,9},
        {"strings","count",{"string","string"},"int",false,false,9},
        {"strings","repeat",{"string","int"},"string",false,false,9},
        {"strings","split_n",{"string","string","int"},"[]string",false,false,9},
        {"strings","fields",{"string"},"[]string",false,false,9},
        {"strings","lines",{"string"},"[]string",false,false,9},
        {"strings","trim_start",{"string"},"string",false,false,9},
        {"strings","trim_end",{"string"},"string",false,false,9},
        {"strings","trim_prefix",{"string","string"},"string",false,false,9},
        {"strings","trim_suffix",{"string","string"},"string",false,false,9},
        {"strings","pad_left",{"string","int","string"},"string",false,false,9},
        {"strings","pad_right",{"string","int","string"},"string",false,false,9},
        {"strings","replace_n",{"string","string","string","int"},"string",false,false,9},
        {"strings","is_empty",{"string"},"bool",false,false,9},
        {"strings","parse_int",{"string","int"},"Result<int,string>",false,false,9},
        {"strings","parse_float",{"string"},"Result<float,string>",false,false,9},
        {"strings","format_int",{"int","int"},"string",false,false,9},
        {"strings","format_float",{"float","int"},"string",false,false,9},
        {"strings","format",{"string","[]string"},"Result<string,string>",false,false,9},
        {"json","decode",{"string"},"Result<Json,string>"},
        {"json","encode",{""},"Result<string,string>"},
        {"json","kind",{"Json"},"string"},
        {"json","get",{"Json","string"},"Result<Json,string>"},
        {"json","at",{"Json","int"},"Result<Json,string>"},
        {"json","len",{"Json"},"Result<int,string>"},
        {"json","keys",{"Json"},"Result<[]string,string>"},
        {"json","as_string",{"Json"},"Result<string,string>"},
        {"json","as_int",{"Json"},"Result<int,string>"},
        {"json","as_float",{"Json"},"Result<float,string>"},
        {"json","as_bool",{"Json"},"Result<bool,string>"},
        {"json","is_null",{"Json"},"bool"},
        {"fs","read_bytes",{"string"},"Result<Bytes,string>",false,false,4},
        {"fs","write_bytes",{"string","Bytes"},"Result<bool,string>",false,false,4},
        {"fs","append_bytes",{"string","Bytes"},"Result<bool,string>",false,false,4},
        {"bytes","from_ints",{"[]int"},"Result<Bytes,string>",false,false,4},
        {"bytes","from_text",{"string"},"Bytes",false,false,4},
        {"bytes","to_text",{"Bytes"},"Result<string,string>",false,false,4},
        {"bytes","to_ints",{"Bytes"},"Result<[]int,string>",false,false,4},
        {"bytes","len",{"Bytes"},"int",false,false,4},
        {"bytes","at",{"Bytes","int"},"Result<int,string>",false,false,4},
        {"bytes","slice",{"Bytes","int","int"},"Result<Bytes,string>",false,false,4},
        {"bytes","concat",{"Bytes","Bytes"},"Result<Bytes,string>",false,false,4},
        {"bytes","u32_le",{"int"},"Result<Bytes,string>",false,false,4},
        {"bytes","i64_le",{"int"},"Bytes",false,false,4},
        {"bytes","read_u32_le",{"Bytes","int"},"Result<int,string>",false,false,4},
        {"bytes","read_i64_le",{"Bytes","int"},"Result<int,string>",false,false,4},
        {"bytes","crc32",{"Bytes"},"int",false,false,4},
        {"buffer","new",{},"Buffer",false,true,4},
        {"buffer","len",{"Buffer"},"int",false,false,4},
        {"buffer","append",{"Buffer","Bytes"},"Result<int,string>",true,false,4},
        {"buffer","write_u8",{"Buffer","int"},"Result<int,string>",true,false,4},
        {"buffer","write_u32_le",{"Buffer","int"},"Result<int,string>",true,false,4},
        {"buffer","write_i64_le",{"Buffer","int"},"Result<int,string>",true,false,4},
        {"buffer","write_text",{"Buffer","string"},"Result<int,string>",true,false,4},
        {"buffer","bytes",{"Buffer"},"Bytes",false,false,4},
        {"buffer","text",{"Buffer"},"Result<string,string>",false,false,4},
        {"buffer","clear",{"Buffer"},"void",true,false,4},
        {"buffer","write_str",{"Buffer","string"},"void",true,false,9},
        {"buffer","write_int",{"Buffer","int"},"void",true,false,9},
        {"buffer","take_text",{"Buffer"},"Result<string,string>",true,false,9},
        {"buffer","reserve",{"Buffer","int"},"void",true,false,9},
        {"list","from_slice",{""},"List",false,true,4},
        {"list","len",{""},"int",false,false,4},
        {"list","get",{"","int"},"",false,false,4},
        {"list","set",{"","int",""},"Result<bool,string>",true,false,4},
        {"list","append",{"",""},"Result<int,string>",true,false,4},
        {"list","extend",{"",""},"Result<int,string>",true,false,4},
        {"list","pop",{""},"",true,false,4},
        {"list","snapshot",{""},"",false,false,4},
        {"list","clear",{""},"void",true,false,4},
        {"list","reserve",{"","int"},"Result<bool,string>",true,false,4},
        {"list","insert",{"","int",""},"Result<int,string>",true,false,10},
        {"list","remove_at",{"","int"},"",true,false,10},
        {"list","index_of",{"",""},"int",false,false,10},
        {"list","contains",{"",""},"bool",false,false,10},
        {"list","reverse",{""},"void",true,false,10},
        {"list","sort",{""},"void",true,false,10},
        {"list","swap",{"","int","int"},"Result<bool,string>",true,false,10},
        {"list","truncate",{"","int"},"void",true,false,10},
        {"list","slice",{"","int","int"},"",false,false,10},
        {"maps","keys",{""},"",false,false,10},
        {"maps","values",{""},"",false,false,10},
        {"maps","entries",{""},"",false,false,10},
        {"maps","get_or",{"","",""},"",false,false,10},
        {"maps","pop",{"",""},"",true,false,10},
        {"maps","merge",{"",""},"int",true,false,10},
        {"sets","from_slice",{""},"",false,true,10},
        {"sets","union",{"",""},"",false,true,10},
        {"sets","intersection",{"",""},"",false,true,10},
        {"sets","difference",{"",""},"",false,true,10},
        {"sets","is_subset",{"",""},"bool",false,false,10},
        {"sets","is_disjoint",{"",""},"bool",false,false,10},
        {"alg","map",{"",""},"",false,false,11,true},
        {"alg","fold",{"","",""},"",false,false,11,true},
        {"alg","filter",{"",""},"",false,false,11,true},
        {"alg","any",{"",""},"",false,false,11,true},
        {"alg","all",{"",""},"",false,false,11,true},
        {"alg","find",{"",""},"",false,false,11,true},
        {"alg","find_index",{"",""},"",false,false,11,true},
        {"alg","sorted_by_key",{"",""},"",false,false,11,true},
        {"alg","sorted_by",{"",""},"",false,false,11,true},
        {"alg","min_by_key",{"",""},"",false,false,11,true},
        {"alg","max_by_key",{"",""},"",false,false,11,true},
        {"list","sort_by_key",{"",""},"void",true,false,11,true},
        {"list","sort_by",{"",""},"void",true,false,11,true},
        {"list","retain",{"",""},"int",true,false,11,true},
        {"maps","update",{"","","",""},"",true,false,11,true},
        {"alg","partition",{"",""},"",false,false,20,true},
        {"alg","zip_with",{"","",""},"",false,false,20,true},
        {"list","dedup",{""},"int",true,false,20},
        {"alg","windows",{"","int"},"",false,false,20},
        {"sets","symmetric_difference",{"",""},"",false,true,21},
        {"math","popcount",{"int"},"int",false,false,21},
        {"math","leading_zeros",{"int"},"int",false,false,21},
        {"math","trailing_zeros",{"int"},"int",false,false,21},
        {"math","rotate_left",{"int","int"},"int",false,false,21},
        {"math","rotate_right",{"int","int"},"int",false,false,21},
        {"math","checked_add",{"int","int"},"Result<int,string>",false,false,22},
        {"math","checked_sub",{"int","int"},"Result<int,string>",false,false,22},
        {"math","checked_mul",{"int","int"},"Result<int,string>",false,false,22},
        {"math","checked_neg",{"int"},"Result<int,string>",false,false,22},
        {"math","checked_abs",{"int"},"Result<int,string>",false,false,22},
        {"math","checked_pow",{"int","int"},"Result<int,string>",false,false,22},
        {"math","wrapping_add",{"int","int"},"int",false,false,22},
        {"math","wrapping_sub",{"int","int"},"int",false,false,22},
        {"math","wrapping_mul",{"int","int"},"int",false,false,22},
        {"math","wrapping_neg",{"int"},"int",false,false,22},
        {"math","wrapping_abs",{"int"},"int",false,false,22},
        {"math","wrapping_pow",{"int","int"},"int",false,false,22},
        {"math","saturating_add",{"int","int"},"int",false,false,22},
        {"math","saturating_sub",{"int","int"},"int",false,false,22},
        {"math","saturating_mul",{"int","int"},"int",false,false,22},
        {"math","saturating_neg",{"int"},"int",false,false,22},
        {"math","saturating_abs",{"int"},"int",false,false,22},
        {"math","saturating_pow",{"int","int"},"int",false,false,22},
        {"math","sinh",{"float"},"Result<float,string>",false,false,22},
        {"math","cosh",{"float"},"Result<float,string>",false,false,22},
        {"math","tanh",{"float"},"Result<float,string>",false,false,22},
        {"math","asinh",{"float"},"Result<float,string>",false,false,22},
        {"math","acosh",{"float"},"Result<float,string>",false,false,22},
        {"math","atanh",{"float"},"Result<float,string>",false,false,22},
        {"strings","center",{"string","int","string"},"string",false,false,23},
        {"strings","codepoints",{"string"},"[]int",false,false,23},
        {"strings","chars",{"string"},"[]string",false,false,23},
        {"strings","from_codepoints",{"[]int"},"Result<string,string>",false,false,23},
        {"strings","slice_runes",{"string","int","int"},"Result<string,string>",false,false,23},
        {"encoding","utf8_valid",{"Bytes"},"bool",false,false,23},
        {"encoding","utf8_encode",{"int"},"Result<Bytes,string>",false,false,23},
        {"encoding","utf8_decode",{"Bytes","int"},"multi<int,int>",false,false,23},
        {"encoding","pack_uint",{"int","int","string"},"Result<Bytes,string>",false,false,24},
        {"encoding","pack_int",{"int","int","string"},"Result<Bytes,string>",false,false,24},
        {"encoding","unpack_uint",{"Bytes","int","int","string"},"Result<int,string>",false,false,24},
        {"encoding","unpack_int",{"Bytes","int","int","string"},"Result<int,string>",false,false,24},
        {"encoding","pack_f32",{"float","string"},"Result<Bytes,string>",false,false,24},
        {"encoding","pack_f64",{"float","string"},"Result<Bytes,string>",false,false,24},
        {"encoding","unpack_f32",{"Bytes","int","string"},"Result<float,string>",false,false,24},
        {"encoding","unpack_f64",{"Bytes","int","string"},"Result<float,string>",false,false,24},
        {"strings","template",{"string","map<string,string>"},"Result<string,string>",false,false,25},
        {"strings","format_int_grouped",{"int","string"},"string",false,false,25},
        {"strings","format_float_grouped",{"float","int","string"},"string",false,false,25},
        {"strings","upper",{"string"},"string",false,false,26},
        {"strings","lower",{"string"},"string",false,false,26},
        {"strings","casefold",{"string"},"string",false,false,26},
        {"strings","equal_fold",{"string","string"},"bool",false,false,26},
        {"strings","cut",{"string","string"},"multi<string,string,bool>",false,false,35},
        {"strings","cut_last",{"string","string"},"multi<string,string,bool>",false,false,35},
        {"strings","strip_prefix",{"string","string"},"string?",false,false,35},
        {"strings","strip_suffix",{"string","string"},"string?",false,false,35},
        {"strings","rsplit",{"string","string"},"[]string",false,false,35},
        {"strings","rsplit_n",{"string","string","int"},"[]string",false,false,35},
        {"strings","splitlines",{"string","bool"},"[]string",false,false,35},
        {"strings","trim_chars",{"string","string"},"string",false,false,35},
        {"strings","trim_start_chars",{"string","string"},"string",false,false,35},
        {"strings","trim_end_chars",{"string","string"},"string",false,false,35},
        {"strings","is_blank",{"string"},"bool",false,false,35},
        {"strings","is_ascii",{"string"},"bool",false,false,35},
        {"strings","is_ascii_digit",{"string"},"bool",false,false,35},
        {"strings","is_ascii_alpha",{"string"},"bool",false,false,35},
        {"strings","is_ascii_alnum",{"string"},"bool",false,false,35},
        {"strings","reverse_runes",{"string"},"Result<string,string>",false,false,35},
        {"json","null",{},"Json",false,false,27},
        {"json","from",{""},"Result<Json,string>",false,false,27},
        {"json","array",{"[]Json"},"Json",false,false,27},
        {"json","object",{"map<string,Json>"},"Json",false,false,27},
        {"json","set",{"Json","string","Json"},"Result<Json,string>",false,false,27},
        {"json","remove",{"Json","string"},"Result<Json,string>",false,false,27},
        {"json","append",{"Json","Json"},"Result<Json,string>",false,false,27},
        {"json","set_at",{"Json","int","Json"},"Result<Json,string>",false,false,27},
        {"json","encode_pretty",{"","int"},"Result<string,string>",false,false,27},
        {"json","decode_lines",{"string"},"Result<[]Json,string>",false,false,27},
        {"json","encode_lines",{"[]Json"},"Result<string,string>",false,false,27},
        {"os","environ",{},"",false,false,28},
        {"os","parse_args",{"[]string","[]string","[]string"},"",false,false,28},
        {"process","run",{"[]string","Bytes","int"},"multi<int,Bytes,Bytes,string>",false,false,28},
        {"process","run_with",{"[]string","Bytes","int","string","map<string,string>"},"multi<int,Bytes,Bytes,string>",false,false,28},
        {"file","read_line",{"std.file.File"},"Result<string?,std.file.IOFailure>",false,false,29},
        {"file","read_all",{"std.file.File"},"Result<Bytes,std.file.IOFailure>",false,false,29},
        {"file","read_exact",{"std.file.File","int"},"Result<Bytes?,std.file.IOFailure>",false,false,29},
        {"file","write_all",{"std.file.File","Bytes"},"Result<void,std.file.IOFailure>",false,false,29},
        {"stream","from_bytes",{"Bytes"},"std.stream.Reader",false,false,31},
        {"stream","from_file",{"std.file.File"},"Result<std.stream.Reader,std.error.Value>",false,false,31},
        {"stream","to_buffer",{"Buffer"},"std.stream.Writer",true,false,31},
        {"stream","to_file",{"std.file.File"},"Result<std.stream.Writer,std.error.Value>",false,false,31},
        {"stream","limit",{"std.stream.Reader","int"},"Result<std.stream.Reader,std.error.Value>",false,false,31},
        {"stream","read",{"std.stream.Reader","int"},"Result<Bytes?,std.error.Value>",false,false,31},
        {"stream","read_exact",{"std.stream.Reader","int"},"Result<Bytes,std.error.Value>",false,false,31},
        {"stream","read_all",{"std.stream.Reader","int"},"Result<Bytes,std.error.Value>",false,false,31},
        {"stream","write",{"std.stream.Writer","Bytes"},"Result<int,std.error.Value>",false,false,31},
        {"stream","write_all",{"std.stream.Writer","Bytes"},"Result<void,std.error.Value>",false,false,31},
        {"stream","flush",{"std.stream.Writer"},"Result<void,std.error.Value>",false,false,31},
        {"stream","close_reader",{"std.stream.Reader"},"Result<void,std.error.Value>",false,false,31},
        {"stream","close_writer",{"std.stream.Writer"},"Result<void,std.error.Value>",false,false,31},
        {"stream","copy",{"std.stream.Writer","std.stream.Reader","int"},"Result<int,std.error.Value>",false,false,31},
        {"stream","copy_n",{"std.stream.Writer","std.stream.Reader","int","int"},"Result<int,std.error.Value>",false,false,40},
        {"url","parse",{"string"},"Result<map<string,string>,std.error.Value>",false,false,31},
        {"url","encode",{"string"},"string",false,false,31},
        {"url","decode",{"string"},"Result<string,std.error.Value>",false,false,31},
        {"url","build_query",{"map<string,string>"},"string",false,false,31},
        {"http","read_request",{"std.stream.Reader","int","int","int"},"Result<std.http.IncomingRequest,std.error.Value>",false,false,34},
        {"http","request_method",{"std.http.IncomingRequest"},"string",false,false,34},
        {"http","request_target",{"std.http.IncomingRequest"},"string",false,false,34},
        {"http","request_header",{"std.http.IncomingRequest","string"},"string?",false,false,34},
        {"http","request_body",{"std.http.IncomingRequest"},"Bytes",false,false,34},
        {"http","respond",{"std.stream.Writer","int","map<string,string>","Bytes"},"Result<void,std.error.Value>",false,false,34},
        {"http","respond_keep_alive",{"std.stream.Writer","int","map<string,string>","Bytes"},"Result<void,std.error.Value>",false,false,34},
        {"http","get",{"string","map<string,string>","int"},"Result<std.http.Response,std.error.Value>",false,false,31},
        {"http","post",{"string","map<string,string>","Bytes","int"},"Result<std.http.Response,std.error.Value>",false,false,31},
        {"http","request",{"string","string","map<string,string>","Bytes","map<string,Json>"},"Result<std.http.Response,std.error.Value>",false,false,31},
        {"http","status",{"std.http.Response"},"int",false,false,31},
        {"http","header",{"std.http.Response","string"},"string?",false,false,31},
        {"http","headers",{"std.http.Response"},"map<string,string>",false,false,31},
        {"http","body",{"std.http.Response"},"Bytes",false,false,31},
        {"http","text",{"std.http.Response"},"Result<string,std.error.Value>",false,false,31},
        {"http","open_stream",{"string","string","map<string,string>","Bytes","map<string,Json>"},"Result<std.http.StreamResponse,std.error.Value>",false,false,31},
        {"http","stream_status",{"std.http.StreamResponse"},"int",false,false,31},
        {"http","stream_header",{"std.http.StreamResponse","string"},"string?",false,false,31},
        {"http","stream_headers",{"std.http.StreamResponse"},"map<string,string>",false,false,31},
        {"http","stream_body",{"std.http.StreamResponse"},"std.stream.Reader",false,false,31},
        {"http","stream_close",{"std.http.StreamResponse"},"Result<void,std.error.Value>",false,false,31},
        {"regex","compile",{"string"},"Result<std.regex.Pattern,std.error.Value>",false,false,32},
        {"regex","is_match",{"std.regex.Pattern","string"},"bool",false,false,32},
        {"regex","find",{"std.regex.Pattern","string"},"string?",false,false,32},
        {"regex","find_all",{"std.regex.Pattern","string","int"},"[]string",false,false,32},
        {"regex","replace_all",{"std.regex.Pattern","string","string"},"string",false,false,32},
        {"regex","split",{"std.regex.Pattern","string","int"},"[]string",false,false,32},
        {"regex","compile_with",{"string","string"},"Result<std.regex.Pattern,std.error.Value>",false,false,36},
        {"regex","escape",{"string"},"string",false,false,36},
        {"regex","group_names",{"std.regex.Pattern"},"[]string",false,false,36},
        {"regex","captures",{"std.regex.Pattern","string"},"std.regex.Match?",false,false,36},
        {"regex","captures_all",{"std.regex.Pattern","string","int"},"[]std.regex.Match",false,false,36},
        {"regex","match_group",{"std.regex.Match","int"},"string?",false,false,36},
        {"regex","match_name",{"std.regex.Match","string"},"string?",false,false,36},
        {"regex","match_span",{"std.regex.Match","int"},"multi<int,int,bool>",false,false,36},
        {"regex","match_len",{"std.regex.Match"},"int",false,false,36},
        {"regex","replace",{"std.regex.Pattern","string","string"},"string",false,false,36},
        {"regex","replace_expand",{"std.regex.Pattern","string","string"},"string",false,false,36},
        {"regex","replace_all_expand",{"std.regex.Pattern","string","string"},"string",false,false,36},
        {"process","start",{"[]string","string","map<string,string>"},"Result<std.process.Child,std.error.Value>",false,false,32},
        {"process","stdin",{"std.process.Child"},"std.stream.Writer",false,false,32},
        {"process","stdout",{"std.process.Child"},"std.stream.Reader",false,false,32},
        {"process","stderr",{"std.process.Child"},"std.stream.Reader",false,false,32},
        {"process","wait",{"std.process.Child","int"},"Result<int,std.error.Value>",false,false,32},
        {"process","kill",{"std.process.Child"},"Result<void,std.error.Value>",false,false,32},
        {"compress","gzip_compress",{"Bytes"},"Result<Bytes,std.error.Value>",false,false,33},
        {"compress","gzip_decompress",{"Bytes","int"},"Result<Bytes,std.error.Value>",false,false,33},
        {"compress","gzip_reader",{"std.stream.Reader","int"},"Result<std.stream.Reader,std.error.Value>",false,false,33},
        {"compress","gzip_writer",{"std.stream.Writer"},"Result<std.stream.Writer,std.error.Value>",false,false,33},
        };
        for(auto& entry:entries)entry.module_id=module_lookup(entry.module);
        return entries;
    }();
    return functions;
}
std::string standard_name(const StandardFunction& f){return "$std$"+f.module+"$"+f.name;}
const StandardFunction* standard_function(std::string_view name){
    // Core builtins are not in this registry. Avoid building/looking up standard
    // names for every len/ok/unwrap call. The fixed table owns pointer lifetimes.
    if(!name.starts_with("$std$"))return nullptr;
    struct NameHash {
        using is_transparent=void;
        std::size_t operator()(std::string_view value)const noexcept{return std::hash<std::string_view>{}(value);}
    };
    static const auto index=[] {
        std::unordered_map<std::string,const StandardFunction*,NameHash,std::equal_to<>> result;
        result.reserve(standard_functions().size());
        for(const auto& function:standard_functions())result.emplace(standard_name(function),&function);
        return result;
    }();
    const auto found=index.find(name);
    return found==index.end()?nullptr:found->second;
}
bool standard_module(std::string_view name){for(const auto& f:standard_functions())if(name=="std."+f.module)return true;return false;}
Value standard_result(Value value,bool ok,const std::string& type){return Value(ResultValue{ok,result_box(std::move(value)),type,"string",true,false});}
std::string text_utf8_error(std::string_view s) {
    std::size_t i = 0;
    while (s.size() - i >= sizeof(std::uint64_t)) {
        std::uint64_t word;
        std::memcpy(&word, s.data() + i, sizeof(word));
        if (word & 0x8080808080808080ULL) break;
        i += sizeof(word);
    }
    while(i<s.size()) {auto b=static_cast<unsigned char>(s[i++]);if(b<128)continue;unsigned n;std::uint32_t v,min;
        if(b>=194&&b<=223){n=1;v=b&31;min=128;}else if(b>=224&&b<=239){n=2;v=b&15;min=2048;}else if(b>=240&&b<=244){n=3;v=b&7;min=65536;}else return "invalid UTF-8";
        if(n>s.size()-i)return "truncated UTF-8";while(n--){auto c=static_cast<unsigned char>(s[i++]);if((c&192)!=128)return "invalid UTF-8 continuation";v=(v<<6)|(c&63);}
        if(v<min||v>0x10ffff||(v>=0xd800&&v<=0xdfff))return "invalid UTF-8 code point";
    }return {};
}
namespace {
// standard_signature depends only on the function row and its first argument's type at
// run time, so each (row, type) pair is computed once per thread. A deque keeps returned
// references valid while a nested (callback) call adds rows.
thread_local std::unordered_map<const StandardFunction*,std::deque<std::pair<std::string,StandardSignature>>> signature_cache;
const StandardSignature* cached_signature(const StandardFunction& f,const Value& first,std::size_t count){
    auto& rows=signature_cache[&f];
    for(const auto& [type,signature]:rows)if(value_type_is(first,type))return &signature;
    if(rows.size()>=64)return nullptr;
    std::vector<std::string> types(count);types[0]=value_type(first);
    auto key=types[0];rows.emplace_back(std::move(key),standard_signature(f,types));return &rows.back().second;
}
// Normalized argument vectors are recycled; a lease (not one buffer) keeps nested calls safe.
thread_local std::vector<std::vector<Value>> argument_vectors;
struct ArgumentVector {
    std::vector<Value> values;
    ArgumentVector(){if(!argument_vectors.empty()){values=std::move(argument_vectors.back());argument_vectors.pop_back();}}
    ~ArgumentVector(){values.clear();if(argument_vectors.size()<32&&values.capacity()<=16)argument_vectors.push_back(std::move(values));}
    ArgumentVector(const ArgumentVector&)=delete;ArgumentVector& operator=(const ArgumentVector&)=delete;
};
}
Value invoke_standard(const StandardFunction& f,const std::vector<Value>& input,const SourceSpan& s,std::ostream& output,RuntimeContext* context) {
    if(input.size()!=f.parameters.size())runtime_error(s,"standard function argument count mismatch","E4003");
    const auto mid=standard_module_id(f);
    if (mid == module_code("result") && f.name == "ignore") {
        if (!cget_if<ResultValue>(&input[0].data)) runtime_error(s, "expected Result<T,E>", "E4003");
        return Value(VoidValue{});
    }
    // maps/sets check their own map arguments without building signature strings.
    if(f.since>=10&&(mid==module_code("maps")||mid==module_code("sets")))return invoke_collection_standard(f,input,s,context);
    // std.random draws are one-word operations: check the few argument kinds directly.
    if(f.since>=13&&mid==module_code("random"))return invoke_random_standard(f,input,s);
    if(f.since>=14&&mid==module_code("deque"))return invoke_deque_standard(f,input,s);
    if(f.since>=15&&mid==module_code("time"))return invoke_time_standard(f,input,s);
    if(f.since>=16&&mid==module_code("os"))return invoke_os_standard(f,input,s,context);
    if(f.since>=18&&(mid==module_code("io")||mid==module_code("test")||mid==module_code("log")))return invoke_report_standard(f,input,s);
    if(f.since>=14&&mid==module_code("heap")&&!f.callback)return invoke_heap_standard(f,input,s);
    if(f.since>=19&&mid==module_code("alg"))return invoke_algorithm_standard(f,input,s,context);
    // Only alg/simd/task/list signatures depend on argument types, and only on the
    // first argument's type (simd also on the count); others are the declaration.
    const bool typed=mid==module_code("alg")||mid==module_code("simd")||mid==module_code("task")||mid==module_code("list");
    StandardSignature computed;const StandardSignature* signature=nullptr;
    if(typed){
        if(!input.empty())signature=cached_signature(f,input[0],input.size());
        if(!signature){std::vector<std::string> types(input.size());if(!input.empty())types[0]=value_type(input[0]);computed=standard_signature(f,types);signature=&computed;}
    }
    const auto& parameters=typed?signature->parameters:f.parameters;
    if(mid==module_code("math")){
        // Each math parameter is exactly default float or int: no implicit numeric widening.
        for(std::size_t i=0;i<input.size();++i)if(value_type(input[i])!=f.parameters[i])runtime_error(s,"math requires explicit default "+f.parameters[i]+" arguments","E4003");
        return invoke_algorithm_standard(f,input,s,context);
    }
    if(mid==module_code("alg")&&input.size()==2&&!value_type_is(input[1],parameters[1]))
        runtime_error(s,"algorithm target requires identical element type","E4003");
    // Arguments already of their exact parameter type are used as they are, without copies.
    bool identical=true;for(std::size_t i=0;i<input.size()&&identical;++i)identical=enforce_identity(input[i],parameters[i]);
    ArgumentVector lease;
    if(!identical){auto& normalized=lease.values;normalized.reserve(input.size());for(std::size_t i=0;i<input.size();++i){if(parameters[i]=="Bytes"&&!hua::holds_alternative<BytesValue>(input[i].data))runtime_error(s,"expected Bytes","E4003");if(parameters[i]=="Buffer"&&!hua::holds_alternative<BufferValue>(input[i].data))runtime_error(s,"expected Buffer","E4003");if(f.parameters[i]=="Json"){auto j=hua::get_if<JsonValue>(&input[i].data);if(!j||!j->data)runtime_error(s,"expected a Json value","E4003");}normalized.push_back(enforce_type(input[i],parameters[i],s));}}
    const std::vector<Value>& args=identical?input:lease.values;
    if(f.mutates_first){bool writable=false;if(auto p=hua::get_if<BufferValue>(&args[0].data))writable=p->writable;if(auto p=hua::get_if<RngValue>(&args[0].data))writable=p->writable;if(auto p=hua::get_if<DequeValue>(&args[0].data))writable=p->writable;if(auto p=hua::get_if<ListValue>(&args[0].data)){writable=p->writable;if(writable&&f.name!="reserve")++p->data->revision;}if(!writable)runtime_error(s,"standard mutation requires a writable argument","E4007");}
    if(f.name=="give_back"&&(mid==module_code("file")||mid==module_code("tcp")))
        return give_back(args.at(0),s,context);
    if(mid==module_code("process"))return invoke_process_standard(f,args,s,context);
    if(mid==module_code("regex"))return invoke_regex_standard(f,args,s,context);
    if(mid==module_code("compress"))return invoke_compress_standard(f,args,s,context);
    if(mid==module_code("stream"))return invoke_stream_standard(f,args,s,context);
    if(mid==module_code("url"))return invoke_url_standard(f,args,s);
    if(mid==module_code("http"))return invoke_http_standard(f,args,s,context);
    if(mid==module_code("signal"))return invoke_signal_standard(f,args,s,context);
    if(mid==module_code("dns"))return invoke_dns_standard(f,args,s,context);
    if(mid==module_code("tcp"))return invoke_tcp_standard(f,args,s,context);
    if(mid==module_code("file"))return invoke_file_standard(f,args,s,context);
    if(mid==module_code("error"))return invoke_error_standard(f,args,s);
    if(mid==module_code("path")||(mid==module_code("fs")&&(f.since>=17||f.name=="stat"||f.name=="rename"||f.name=="replace"||f.name=="temp_file")))return invoke_filesystem_standard(f,args,s,context);
    if(mid==module_code("alg"))return invoke_algorithm_standard(f,args,s,context);
    if(mid==module_code("time")||(mid==module_code("os")&&f.name=="getenv"))return invoke_system_standard(f,args,s,context);
    if(mid==module_code("simd"))return simd_standard(f.name,args,s,context);
    if(mid==module_code("gc")){auto& heap=managed_heap();auto n=f.name=="collect"?heap.collect():f.name=="live"?heap.live():f.name=="allocated"?heap.allocated():heap.collected();if(f.name=="collect"&&(!context||!context->resumable||!context->in_task))file_checkpoint(context);return Value(static_cast<I>(n));}
    if(mid==module_code("task"))return task_standard(f.name,args,s,context);
    if(f.since>=10&&mid==module_code("list"))return invoke_list_extra(f,args,s,context);
    if(f.since>=12&&mid==module_code("encoding"))return invoke_encoding_standard(f,args,s);
    if(f.since>=13&&mid==module_code("crypto"))return invoke_crypto_standard(f,args,s,context);
    if(mid==module_code("bytes")||mid==module_code("buffer")||mid==module_code("list"))return invoke_binary_standard(f,args,s);
    if(mid==module_code("strings"))for(const auto& v:args)if(auto t=hua::string_data(&v.data))bounded(*t,s);
    if(mid==module_code("strings")&&f.since==26)return invoke_unicode_case(f,args,s);
    if(mid==module_code("strings")&&f.since>=9)return invoke_text_standard(f,args,s);
    const auto& result=type_arguments(f.result,"Result");std::string success=result.empty()?"":result[0];
    auto ok=[&](Value v){return standard_result(std::move(v),true,success);};auto err=[&](std::string text){return standard_result(Value(std::move(text)),false,success);};
    auto text=[&](std::size_t i)->const std::string& {return hua::string_value(args[i].data);};
    if(mid==module_code("os")) {
        if(f.name=="args")return strings(context?context->arguments:std::vector<std::string>{});
        try{return ok(Value(utf8(context&&!context->working_directory.empty()?context->working_directory:std::filesystem::current_path())));}catch(const std::filesystem::filesystem_error&){return err("cannot get working directory");}
    }
    if(mid==module_code("io")) {
        if(f.name=="write"){if(text(0).size()>max_text)return err("stdout text exceeds 16 MiB");auto invalid=text_utf8_error(text(0));if(!invalid.empty())return err(invalid);output.write(text(0).data(),static_cast<std::streamsize>(text(0).size()));if(!output)return err("stdout write failed");return ok(Value(static_cast<I>(text(0).size())));}
        if(!context||!context->input)return err("stdin is unavailable");auto& stream=*context->input;std::string value;char c;bool any=false,line_end=false;
        while(stream.get(c)){any=true;if(f.name=="read_line"&&c=='\n'){line_end=true;break;}if(value.size()>=max_text)return err("stdin text exceeds 16 MiB");value+=c;}
        if(stream.bad()||(!stream.eof()&&stream.fail()))return err("stdin read failed");
        if(f.name=="read_line"&&!any&&stream.eof())return ok(Value{});
        if(f.name=="read_line"&&line_end&&!value.empty()&&value.back()=='\r')value.pop_back();
        auto invalid=text_utf8_error(value);if(!invalid.empty())return err(invalid);return ok(Value(std::move(value)));
    }
    if(mid==module_code("fs")) {
        try {
            auto p=path(text(0),context);std::error_code ec;
            if(f.name=="exists"){bool exists=std::filesystem::exists(p,ec);return ec?err("cannot inspect path"):ok(Value(exists));}
            if(f.name=="remove"||f.name=="mkdir_all"){bool changed=f.name=="remove"?std::filesystem::remove(p,ec):std::filesystem::create_directories(p,ec);return ec?err("filesystem operation failed"):ok(Value(changed));}
            if(f.name=="list_dir"){std::vector<std::string> names;std::filesystem::directory_iterator it(p,ec),end;if(ec)return err("cannot list directory");for(;it!=end;it.increment(ec)){if(ec)return err("directory iteration failed");if(names.size()>=max_items)return err("directory entry limit exceeded");names.push_back(utf8(it->path().filename()));}if(ec)return err("directory iteration failed");std::sort(names.begin(),names.end());return ok(strings(names));}
            if(f.name=="read_text"||f.name=="read_bytes") {
                if(!std::filesystem::is_regular_file(p,ec)||ec)return err("cannot read regular text file");std::ifstream file(p,std::ios::binary|std::ios::ate);if(!file)return err("cannot open text file");auto size=file.tellg();if(size<0||size>static_cast<std::streamoff>(f.name=="read_bytes"?128*1024*1024:max_text))return err(f.name=="read_bytes"?"binary file is unreadable or exceeds 128 MiB":"text file is unreadable or exceeds 16 MiB");
                std::string value(static_cast<std::size_t>(size),'\0');file.seekg(0);if(!value.empty()&&!file.read(value.data(),static_cast<std::streamsize>(value.size())))return err("text file read failed");if(f.name=="read_bytes")return ok(Value(BytesValue{managed<const std::string>(std::move(value))}));auto invalid=text_utf8_error(value);if(!invalid.empty())return err(invalid);return ok(Value(std::move(value)));
            }
            bool binary=f.name=="write_bytes"||f.name=="append_bytes";const auto& content=binary?*hua::get<BytesValue>(args[1].data).data:text(1);
            if(content.size()>(binary?128*1024*1024:max_text))return err("file content exceeds size limit");if(!binary){auto invalid=text_utf8_error(content);if(!invalid.empty())return err(invalid);}
            // Existing non-regular targets (including directories/devices) are not opened.
            if(std::filesystem::exists(p,ec)&&(!std::filesystem::is_regular_file(p,ec)||ec))return err("write target is not a regular file");if(ec)return err("cannot inspect write target");
            std::ofstream file(p,std::ios::binary|((f.name=="append_text"||f.name=="append_bytes")?std::ios::app:std::ios::trunc));if(!file)return err("cannot open text file for writing");file.write(content.data(),static_cast<std::streamsize>(content.size()));file.flush();if(!file)return err("text file write failed");file.close();if(!file)return err("text file close failed");return ok(Value(true));
        }catch(const std::filesystem::filesystem_error&){return err("filesystem path operation failed");}catch(const std::runtime_error& e){return err(e.what());}
    }
    if(mid==module_code("json")) {if(f.since==27)return json_construct(f.name,args,s);if(f.name=="decode")return json_decode(text(0));if(f.name=="encode")return json_encode(args[0]);return json_access(f.name,args);}
    if(f.name=="join"){const auto& slice=cget<SliceValue>(args[0].data);std::string out;for(std::size_t i=0;i<slice.length;++i){if(i){if(text(1).size()>max_text-out.size())runtime_error(s,"join text exceeds 16 MiB","E4099");out+=text(1);}const auto& item=hua::string_value((*slice.storage)[slice.start+i].data);if(item.size()>max_text-out.size())runtime_error(s,"join text exceeds 16 MiB","E4099");out+=item;}return Value(std::move(out));}
    const auto& a=text(0);bounded(a,s);const auto& n=f.name;
    if(n=="len_bytes")return Value(static_cast<I>(a.size()));
    if(n=="contains"||n=="starts_with"||n=="ends_with"||n=="index"){const auto& b=text(1);if(n=="contains")return Value(a.find(b)!=std::string::npos);if(n=="starts_with")return Value(a.starts_with(b));if(n=="ends_with")return Value(a.ends_with(b));auto found=a.find(b);return Value(found==std::string::npos?I{-1}:static_cast<I>(found));}
    if(n=="rune_count"){auto invalid=text_utf8_error(a);if(!invalid.empty())return err(invalid);I count=0;for(unsigned char c:a)if((c&192)!=128)++count;return ok(Value(count));}
    if(n=="slice"){auto start=as_int(args[1],s),end=as_int(args[2],s);if(start<0||end<start||static_cast<std::size_t>(end)>a.size())return err("string slice bounds are invalid");auto value=a.substr(static_cast<std::size_t>(start),static_cast<std::size_t>(end-start));auto invalid=text_utf8_error(value);if(!invalid.empty())return err("string slice cuts a UTF-8 character");return ok(Value(std::move(value)));}
    if(n=="trim"){auto begin=a.find_first_not_of(" \t\r\n\v\f");if(begin==std::string::npos)return Value(std::string{});return Value(a.substr(begin,a.find_last_not_of(" \t\r\n\v\f")-begin+1));}
    if(n=="lower_ascii"||n=="upper_ascii"){auto out=a;for(char& c:out){if(n=="lower_ascii"&&c>='A'&&c<='Z')c+=32;else if(n=="upper_ascii"&&c>='a'&&c<='z')c-=32;}return Value(std::move(out));}
    if(n=="split"){
        auto out = managed<std::vector<Value>>();
        const auto& delimiter = text(1);
        auto append = [&](std::size_t first, std::size_t count) {
            if (out->size() == max_items) runtime_error(s,"split item limit exceeded","E4099");
            const auto piece = std::string_view(a).substr(first, count);
            if (piece.size() <= std::string{}.capacity()) {
                out->emplace_back().data.emplace<std::string>(piece);
            } else {
                out->emplace_back(std::string(piece));
            }
        };
        if (delimiter.empty()) {
            auto invalid = text_utf8_error(a);
            if (!invalid.empty()) runtime_error(s,invalid,"E4003");
            for (std::size_t at = 0; at < a.size();) {
                std::size_t next = at + 1;
                while (next < a.size() && (static_cast<unsigned char>(a[next]) & 192) == 128) ++next;
                append(at, next - at);
                at = next;
            }
        } else if (delimiter.size() == 1 && a.size() >= 4096) {
            const char mark = delimiter[0];
            const auto count = static_cast<std::size_t>(std::count(a.begin(), a.end(), mark)) + 1;
            if (count > max_items) runtime_error(s,"split item limit exceeded","E4099");
            out->reserve(count);
            std::size_t first = 0;
            for (std::size_t at = 0; at < a.size(); ++at) {
                if (a[at] != mark) continue;
                append(first, at - first);
                first = at + 1;
            }
            append(first, a.size() - first);
        } else {
            for (std::size_t at = 0;;) {
                const auto next = a.find(delimiter, at);
                append(at, next == std::string::npos ? next : next - at);
                if (next == std::string::npos) break;
                at = next + delimiter.size();
            }
        }
        return Value(SliceValue{out,0,out->size(),false,"string"});
    }
    if(n=="replace"){const auto& before=text(1);const auto& after=text(2);if(before.empty())return Value(a);std::string out;std::size_t at=0;while(true){auto next=a.find(before,at);auto length=next==std::string::npos?a.size()-at:next-at;if(length>max_text-out.size())runtime_error(s,"replace text exceeds 16 MiB","E4099");out.append(a,at,length);if(next==std::string::npos)break;if(after.size()>max_text-out.size())runtime_error(s,"replace text exceeds 16 MiB","E4099");out+=after;at=next+before.size();}return Value(std::move(out));}
    runtime_error(s,"unknown standard function","E4003");
}
}
