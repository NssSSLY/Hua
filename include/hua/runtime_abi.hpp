#pragma once
// Stable C ABI headers for in-process x86_64 JIT and future native backends.
// Every field offset is locked with static_assert so generated machine code
// never depends on C++ STL container internals.
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace hua {

struct HuaListI64Header {
    std::int64_t* data;      // +0:  contiguous int64_t buffer
    std::uint64_t len;       // +8:  logical element count
    std::uint64_t cap;       // +16: valid addressable int64_t slots
    std::uint64_t revision;  // +24: content mutation revision counter
    void*         owner;     // +32: opaque ListData* for slow-path grow/sync
    std::uint8_t  int_fast;  // +40: 1 iff backed by contiguous int64_t storage
    std::uint8_t  writable;  // +41: 1 iff handle permits mutation
    std::uint8_t  pad[6];    // +42..47
};

static_assert(offsetof(HuaListI64Header, data) == 0);
static_assert(offsetof(HuaListI64Header, len) == 8);
static_assert(offsetof(HuaListI64Header, cap) == 16);
static_assert(offsetof(HuaListI64Header, revision) == 24);
static_assert(offsetof(HuaListI64Header, owner) == 32);
static_assert(offsetof(HuaListI64Header, int_fast) == 40);
static_assert(offsetof(HuaListI64Header, writable) == 41);
static_assert(sizeof(HuaListI64Header) == 48);

// 24-byte SSO string view/value for stable C ABI.
struct HuaStr {
    union {
        struct {
            const char*   ptr;    // +0
            std::uint64_t len;    // +8
            std::uint32_t hash;   // +16
            std::uint8_t  pad[3]; // +20..22
            std::uint8_t  tag;    // +23: 1 = external pointer view
        } heap;
        struct {
            char          buf[22]; // +0..21
            std::uint8_t  len;     // +22
            std::uint8_t  tag;     // +23: 0 = inline SSO (len <= 22)
        } sso;
    };

    static HuaStr from_view(std::string_view sv) noexcept {
        HuaStr out{};
        if (sv.size() <= 22) {
            if (!sv.empty()) std::memcpy(out.sso.buf, sv.data(), sv.size());
            out.sso.len = static_cast<std::uint8_t>(sv.size());
            out.sso.tag = 0;
        } else {
            out.heap.ptr = sv.data();
            out.heap.len = static_cast<std::uint64_t>(sv.size());
            out.heap.hash = 0;
            out.heap.tag = 1;
        }
        return out;
    }

    std::string_view view() const noexcept {
        return sso.tag == 0 ? std::string_view(sso.buf, sso.len)
                            : std::string_view(heap.ptr, static_cast<std::size_t>(heap.len));
    }
};

static_assert(sizeof(HuaStr) == 24);

struct HuaMapHeader {
    void*          owner;    // +0:  opaque MapData*
    std::uint32_t* index;    // +8:  open-addressing index table (reserved)
    std::uint64_t  mask;     // +16: index mask (reserved)
    std::uint64_t  len;      // +24: live entry count
    std::uint8_t   key_kind; // +32: 1=int, 2=string
    std::uint8_t   val_kind; // +33: 1=int
    std::uint8_t   writable; // +34: 1 iff handle permits mutation
    std::uint8_t   pad[13];  // +35..47
};

static_assert(offsetof(HuaMapHeader, owner) == 0);
static_assert(offsetof(HuaMapHeader, index) == 8);
static_assert(offsetof(HuaMapHeader, mask) == 16);
static_assert(offsetof(HuaMapHeader, len) == 24);
static_assert(offsetof(HuaMapHeader, key_kind) == 32);
static_assert(offsetof(HuaMapHeader, val_kind) == 33);
static_assert(offsetof(HuaMapHeader, writable) == 34);
static_assert(sizeof(HuaMapHeader) == 48);

struct HuaBufHeader {
    void*         owner;    // +0:  std::string* (BufferValue::data.get())
    std::uint64_t len;      // +8:  current byte length
    std::uint8_t  writable; // +16: 1 iff handle permits mutation
    std::uint8_t  pad[15];  // +17..31
};

static_assert(offsetof(HuaBufHeader, owner) == 0);
static_assert(offsetof(HuaBufHeader, len) == 8);
static_assert(offsetof(HuaBufHeader, writable) == 16);
static_assert(sizeof(HuaBufHeader) == 32);

// Unified context pointer passed in RCX (Win64) / RDI (SysV) to JIT entries.
struct NativeVmCtx {
    std::int64_t*     regs;        // +0:  scalar register buffer
    std::int64_t      step_limit;  // +8:  remaining VM step budget
    std::int64_t      steps_out;   // +16: steps executed before return/deopt
    std::int64_t      result_out;  // +24: return value (when returning from fn)
    HuaListI64Header* lists;       // +32: bound List<int> headers
    HuaMapHeader*     maps;        // +40: bound Map headers
    HuaBufHeader*     bufs;        // +48: bound Buffer headers
    const HuaStr*     strings;     // +56: bound constant/input HuaStr views
};

static_assert(offsetof(NativeVmCtx, regs) == 0);
static_assert(offsetof(NativeVmCtx, step_limit) == 8);
static_assert(offsetof(NativeVmCtx, steps_out) == 16);
static_assert(offsetof(NativeVmCtx, result_out) == 24);
static_assert(offsetof(NativeVmCtx, lists) == 32);
static_assert(offsetof(NativeVmCtx, maps) == 40);
static_assert(offsetof(NativeVmCtx, bufs) == 48);
static_assert(offsetof(NativeVmCtx, strings) == 56);
static_assert(sizeof(NativeVmCtx) == 64);

// Method-level / .huac execution context passed in R15 (entry arg RCX/RDI).
struct MethodVmCtx {
    std::int64_t*       args;        // +0:  entry argument array
    std::int64_t        step_limit;  // +8:  maximum allowed VM steps
    std::int64_t        steps_used;  // +16: exact executed register steps
    std::int64_t        result_out;  // +24: return value from entry function
    std::uint64_t       call_depth;  // +32: current user call depth
    std::uint64_t       call_limit;  // +40: maximum allowed user call depth
    std::uint64_t       peak_calls;  // +48: peak user call depth observed
    std::uint32_t       trap_code;   // +56: 0=ok, 1=overflow, 2=div0, 3=budget, 4=call_depth, 5=shift_range, 6=shift_overflow, 7=range_zero
    std::uint32_t       trap_pc;     // +60: .text offset of trapping op
    std::uint32_t       trace_len;   // +64: number of caller frames in trace_pcs
    std::uint32_t       trace_cap;   // +68: capacity of trace_pcs
    std::uint32_t*      trace_pcs;   // +72: caller .text offsets for `called from`
    void*               output;      // +80: std::ostream* for print
    const std::uint8_t* rodata;      // +88: .rodata base pointer
};

static_assert(offsetof(MethodVmCtx, args) == 0);
static_assert(offsetof(MethodVmCtx, step_limit) == 8);
static_assert(offsetof(MethodVmCtx, steps_used) == 16);
static_assert(offsetof(MethodVmCtx, result_out) == 24);
static_assert(offsetof(MethodVmCtx, call_depth) == 32);
static_assert(offsetof(MethodVmCtx, call_limit) == 40);
static_assert(offsetof(MethodVmCtx, peak_calls) == 48);
static_assert(offsetof(MethodVmCtx, trap_code) == 56);
static_assert(offsetof(MethodVmCtx, trap_pc) == 60);
static_assert(offsetof(MethodVmCtx, trace_len) == 64);
static_assert(offsetof(MethodVmCtx, trace_cap) == 68);
static_assert(offsetof(MethodVmCtx, trace_pcs) == 72);
static_assert(offsetof(MethodVmCtx, output) == 80);
static_assert(offsetof(MethodVmCtx, rodata) == 88);
static_assert(sizeof(MethodVmCtx) == 96);

enum class RuntimeSymbolId : std::uint32_t {
    RodataBase  = 0,
    PrintI64    = 1,
    PrintBool   = 2,
    PrintStr    = 3,
    MonotonicNs = 4,
};

std::uintptr_t resolve_runtime_symbol(RuntimeSymbolId id, const std::uint8_t* rodata_base) noexcept;

} // namespace hua

extern "C" {
// List<int> slow-path growth.
std::int32_t hua_rt_list_i64_grow(hua::HuaListI64Header* hdr, std::uint64_t min_cap) noexcept;

// Map<string, int> zero-allocation prefix+decimal-int key helpers.
std::int32_t hua_rt_map_put_prefix_i64(hua::HuaMapHeader* map, const hua::HuaStr* prefix, std::int64_t num, std::int64_t val) noexcept;
std::int64_t hua_rt_map_get_or_prefix_i64(const hua::HuaMapHeader* map, const hua::HuaStr* prefix, std::int64_t num, std::int64_t fallback) noexcept;
std::int64_t hua_rt_map_has_prefix_i64(const hua::HuaMapHeader* map, const hua::HuaStr* prefix, std::int64_t num) noexcept;
std::int32_t hua_rt_map_get_prefix_i64(const hua::HuaMapHeader* map, const hua::HuaStr* prefix, std::int64_t num, std::int64_t* out_val) noexcept;

// Map<int, int> zero-boxing helpers.
std::int32_t hua_rt_map_put_i64(hua::HuaMapHeader* map, std::int64_t key, std::int64_t val) noexcept;
std::int64_t hua_rt_map_get_or_i64(const hua::HuaMapHeader* map, std::int64_t key, std::int64_t fallback) noexcept;
std::int64_t hua_rt_map_has_i64(const hua::HuaMapHeader* map, std::int64_t key) noexcept;
std::int32_t hua_rt_map_get_i64(const hua::HuaMapHeader* map, std::int64_t key, std::int64_t* out_val) noexcept;

// Buffer zero-boxing write helpers.
std::int32_t hua_rt_buf_write_str(hua::HuaBufHeader* buf, const hua::HuaStr* str) noexcept;
std::int32_t hua_rt_buf_write_int(hua::HuaBufHeader* buf, std::int64_t val) noexcept;

// Method-level / .huac runtime helpers.
void hua_rt_print_i64(void* output, std::int64_t val) noexcept;
void hua_rt_print_bool(void* output, std::int64_t val) noexcept;
void hua_rt_print_str(void* output, const char* ptr, std::uint64_t len) noexcept;
std::int64_t hua_rt_monotonic_ns() noexcept;
}
