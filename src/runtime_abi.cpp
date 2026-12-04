#include "hua/runtime_abi.hpp"
#include "hua/stdlib.hpp"
#include "hua/value.hpp"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstring>
#include <ostream>

namespace {
constexpr std::size_t kMaxBufferBytes = 128u * 1024u * 1024u;
constexpr std::size_t kMaxTextBytes   = 16u * 1024u * 1024u;

// Format prefix + base-10 signed int64 into a stack buffer when small.
struct PrefixKeyBuf {
    char stack[96];
    std::string heap;
    std::string_view view;

    bool build(std::string_view prefix, std::int64_t num) noexcept {
        char digits[24];
        auto res = std::to_chars(digits, digits + sizeof(digits), num);
        const std::size_t dlen = static_cast<std::size_t>(res.ptr - digits);
        const std::size_t total = prefix.size() + dlen;
        if (total > kMaxTextBytes) return false;
        if (total <= sizeof(stack)) {
            if (!prefix.empty()) std::memcpy(stack, prefix.data(), prefix.size());
            std::memcpy(stack + prefix.size(), digits, dlen);
            view = std::string_view(stack, total);
            return true;
        }
        try {
            heap.reserve(total);
            heap.append(prefix);
            heap.append(digits, dlen);
            view = heap;
            return true;
        } catch (...) {
            return false;
        }
    }
};
} // namespace

extern "C" {

std::int32_t hua_rt_list_i64_grow(hua::HuaListI64Header* hdr, std::uint64_t min_cap) noexcept {
    constexpr std::uint64_t kMaxListItems = 1'000'000;
    if (!hdr || !hdr->owner || !hdr->int_fast || !hdr->writable || min_cap > kMaxListItems) return 0;
    auto* list = static_cast<hua::ListData*>(hdr->owner);
    if (!list->int_storage) return 0;
    std::uint64_t target = std::max<std::uint64_t>(min_cap, hdr->cap ? hdr->cap * 2 : 16);
    if (target > kMaxListItems) target = kMaxListItems;
    try {
        list->ints.resize(static_cast<std::size_t>(target));
    } catch (...) {
        return 0;
    }
    hdr->data = list->ints.data();
    hdr->cap = static_cast<std::uint64_t>(list->ints.size());
    return 1;
}

std::int32_t hua_rt_map_put_prefix_i64(hua::HuaMapHeader* map, const hua::HuaStr* prefix, std::int64_t num, std::int64_t val) noexcept {
    if (!map || !map->owner || !map->writable || map->key_kind != 2 || map->val_kind != 1 || !prefix) return 0;
    PrefixKeyBuf key;
    if (!key.build(prefix->view(), num)) return 0;
    auto* data = static_cast<hua::MapData*>(map->owner);
    if (data->entries.size() >= 1'000'000) {
        std::int64_t dummy = 0;
        if (!data->entries.find_str_val(key.view, dummy)) return 0;
    }
    try {
        data->entries.put_str_val(key.view, val);
        map->len = static_cast<std::uint64_t>(data->entries.size());
        return 1;
    } catch (...) {
        return 0;
    }
}

std::int64_t hua_rt_map_get_or_prefix_i64(const hua::HuaMapHeader* map, const hua::HuaStr* prefix, std::int64_t num, std::int64_t fallback) noexcept {
    if (!map || !map->owner || !prefix) return fallback;
    PrefixKeyBuf key;
    if (!key.build(prefix->view(), num)) return fallback;
    auto* data = static_cast<hua::MapData*>(map->owner);
    std::int64_t out = fallback;
    if (data->entries.find_str_val(key.view, out)) return out;
    return fallback;
}

std::int64_t hua_rt_map_has_prefix_i64(const hua::HuaMapHeader* map, const hua::HuaStr* prefix, std::int64_t num) noexcept {
    if (!map || !map->owner || !prefix) return 0;
    PrefixKeyBuf key;
    if (!key.build(prefix->view(), num)) return 0;
    auto* data = static_cast<hua::MapData*>(map->owner);
    std::int64_t dummy = 0;
    return data->entries.find_str_val(key.view, dummy) ? 1 : 0;
}

std::int32_t hua_rt_map_get_prefix_i64(const hua::HuaMapHeader* map, const hua::HuaStr* prefix, std::int64_t num, std::int64_t* out_val) noexcept {
    if (!map || !map->owner || !prefix || !out_val) return 0;
    PrefixKeyBuf key;
    if (!key.build(prefix->view(), num)) return 0;
    auto* data = static_cast<hua::MapData*>(map->owner);
    return data->entries.find_str_val(key.view, *out_val) ? 1 : 0;
}

std::int32_t hua_rt_map_put_i64(hua::HuaMapHeader* map, std::int64_t key, std::int64_t val) noexcept {
    if (!map || !map->owner || !map->writable || map->key_kind != 1 || map->val_kind != 1) return 0;
    auto* data = static_cast<hua::MapData*>(map->owner);
    if (data->entries.size() >= 1'000'000) {
        std::int64_t dummy = 0;
        if (!data->entries.find_int_val(key, dummy)) return 0;
    }
    try {
        data->entries.put_int_val(key, val);
        map->len = static_cast<std::uint64_t>(data->entries.size());
        return 1;
    } catch (...) {
        return 0;
    }
}

std::int64_t hua_rt_map_get_or_i64(const hua::HuaMapHeader* map, std::int64_t key, std::int64_t fallback) noexcept {
    if (!map || !map->owner) return fallback;
    auto* data = static_cast<hua::MapData*>(map->owner);
    std::int64_t out = fallback;
    if (data->entries.find_int_val(key, out)) return out;
    return fallback;
}

std::int64_t hua_rt_map_has_i64(const hua::HuaMapHeader* map, std::int64_t key) noexcept {
    if (!map || !map->owner) return 0;
    auto* data = static_cast<hua::MapData*>(map->owner);
    std::int64_t dummy = 0;
    return data->entries.find_int_val(key, dummy) ? 1 : 0;
}

std::int32_t hua_rt_map_get_i64(const hua::HuaMapHeader* map, std::int64_t key, std::int64_t* out_val) noexcept {
    if (!map || !map->owner || !out_val) return 0;
    auto* data = static_cast<hua::MapData*>(map->owner);
    return data->entries.find_int_val(key, *out_val) ? 1 : 0;
}

std::int32_t hua_rt_buf_write_str(hua::HuaBufHeader* buf, const hua::HuaStr* str) noexcept {
    if (!buf || !buf->owner || !buf->writable || !str) return 0;
    auto* out = static_cast<std::string*>(buf->owner);
    const auto sv = str->view();
    if (out->size() > kMaxBufferBytes || sv.size() > kMaxBufferBytes - out->size()) return 0;
    try {
        out->append(sv.data(), sv.size());
        buf->len = static_cast<std::uint64_t>(out->size());
        return 1;
    } catch (...) {
        return 0;
    }
}

std::int32_t hua_rt_buf_write_int(hua::HuaBufHeader* buf, std::int64_t val) noexcept {
    if (!buf || !buf->owner || !buf->writable) return 0;
    auto* out = static_cast<std::string*>(buf->owner);
    char digits[24];
    auto res = std::to_chars(digits, digits + sizeof(digits), val);
    const std::size_t dlen = static_cast<std::size_t>(res.ptr - digits);
    if (out->size() > kMaxBufferBytes || dlen > kMaxBufferBytes - out->size()) return 0;
    try {
        out->append(digits, dlen);
        buf->len = static_cast<std::uint64_t>(out->size());
        return 1;
    } catch (...) {
        return 0;
    }
}

void hua_rt_print_i64(void* output, std::int64_t val) noexcept {
    if (!output) return;
    try {
        auto* os = static_cast<std::ostream*>(output);
        char digits[24];
        auto res = std::to_chars(digits, digits + sizeof(digits), val);
        os->write(digits, res.ptr - digits);
        os->put('\n');
    } catch (...) {}
}

void hua_rt_print_bool(void* output, std::int64_t val) noexcept {
    if (!output) return;
    try {
        auto* os = static_cast<std::ostream*>(output);
        if (val) os->write("true\n", 5);
        else os->write("false\n", 6);
    } catch (...) {}
}

void hua_rt_print_str(void* output, const char* ptr, std::uint64_t len) noexcept {
    if (!output) return;
    try {
        auto* os = static_cast<std::ostream*>(output);
        if (ptr && len) os->write(ptr, static_cast<std::streamsize>(len));
        os->put('\n');
    } catch (...) {}
}

std::int64_t hua_rt_monotonic_ns() noexcept {
    try {
        return hua::monotonic_now_ns({});
    } catch (...) {
        return 0;
    }
}

} // extern "C"

namespace hua {

std::uintptr_t resolve_runtime_symbol(RuntimeSymbolId id, const std::uint8_t* rodata_base) noexcept {
    switch (id) {
    case RuntimeSymbolId::RodataBase:  return reinterpret_cast<std::uintptr_t>(rodata_base);
    case RuntimeSymbolId::PrintI64:    return reinterpret_cast<std::uintptr_t>(&hua_rt_print_i64);
    case RuntimeSymbolId::PrintBool:   return reinterpret_cast<std::uintptr_t>(&hua_rt_print_bool);
    case RuntimeSymbolId::PrintStr:    return reinterpret_cast<std::uintptr_t>(&hua_rt_print_str);
    case RuntimeSymbolId::MonotonicNs: return reinterpret_cast<std::uintptr_t>(&hua_rt_monotonic_ns);
    default: return 0;
    }
}

} // namespace hua
