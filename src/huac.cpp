#include "hua/huac.hpp"
#include "hua/entry.hpp"
#include <array>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <random>
#include <sstream>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace hua {

namespace {

constexpr std::uint32_t kHuacVersion    = 1;
constexpr std::uint32_t kHuacFlagNative = 1u << 0;
constexpr std::uint32_t kHuacFlagHuab   = 1u << 1;

// Fixed 64-byte binary header matching design spec §4.3.
struct HuacHeader {
    char          magic[4];      // +0:  "HUAC"
    std::uint32_t version;       // +4:  1
    std::uint32_t flags;         // +8:  bit 0 = Tier 1 native, bit 1 = Tier 2 huab
    std::uint32_t abi_hash;      // +12: ABI/ISA fingerprint
    std::uint8_t  key_hash[32];  // +16: SHA-256(abi + isa + profile + closure digests)
    std::uint32_t entry_offset;  // +48: entry offset in .text
    std::uint32_t text_size;     // +52: .text byte length
    std::uint32_t rodata_size;   // +56: .rodata byte length
    std::uint32_t reloc_count;   // +60: MethodReloc count
};
static_assert(sizeof(HuacHeader) == 64);

struct HuacAuxHeader {
    std::uint32_t manifest_size;
    std::uint32_t pcln_count;
    std::uint32_t string_table_size;
    std::uint32_t init_steps;
    std::uint8_t  entry_result_kind;
    std::uint8_t  pad0;
    std::uint16_t entry_param_count;
    std::uint32_t entry_file_id;
    std::uint32_t entry_line;
    std::uint32_t entry_col;
    std::uint32_t entry_start_offset;
    std::uint32_t entry_end_offset;
    std::uint32_t reserved;
};
static_assert(sizeof(HuacAuxHeader) == 44);

// Minimal self-contained FIPS 180-4 SHA-256 for cache keys & closure validation.
constexpr std::array<std::uint32_t, 64> kShaK{
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
    0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
    0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
};

struct Sha256 {
    std::array<std::uint32_t, 8> h{
        0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,
        0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19
    };
    unsigned char block[64]{};
    std::size_t fill{0};
    std::uint64_t total{0};

    static std::uint32_t rotr(std::uint32_t x, int n) noexcept { return (x >> n) | (x << (32 - n)); }

    void compress(const unsigned char* b) noexcept {
        std::uint32_t w[64];
        for (int i = 0; i < 16; ++i)
            w[i] = (std::uint32_t(b[4*i]) << 24) | (std::uint32_t(b[4*i+1]) << 16) |
                   (std::uint32_t(b[4*i+2]) << 8) | std::uint32_t(b[4*i+3]);
        for (int i = 16; i < 64; ++i) {
            const auto s0 = rotr(w[i-15], 7) ^ rotr(w[i-15], 18) ^ (w[i-15] >> 3);
            const auto s1 = rotr(w[i-2], 17) ^ rotr(w[i-2], 19) ^ (w[i-2] >> 10);
            w[i] = w[i-16] + s0 + w[i-7] + s1;
        }
        auto a = h[0], bb = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], k = h[7];
        for (int i = 0; i < 64; ++i) {
            const auto t1 = k + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + kShaK[i] + w[i];
            const auto t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & bb) ^ (a & c) ^ (bb & c));
            k = g; g = f; f = e; e = d + t1; d = c; c = bb; bb = a; a = t1 + t2;
        }
        h[0] += a; h[1] += bb; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += k;
    }

    void update(const void* data, std::size_t len) noexcept {
        const auto* p = static_cast<const unsigned char*>(data);
        total += len;
        while (len) {
            if (!fill && len >= 64) { compress(p); p += 64; len -= 64; }
            else {
                const auto take = std::min<std::size_t>(64 - fill, len);
                std::memcpy(block + fill, p, take);
                fill += take; p += take; len -= take;
                if (fill == 64) { compress(block); fill = 0; }
            }
        }
    }

    void update(std::string_view sv) noexcept { update(sv.data(), sv.size()); }

    std::array<std::uint8_t, 32> finish() noexcept {
        block[fill++] = 0x80;
        if (fill > 56) { std::memset(block + fill, 0, 64 - fill); compress(block); fill = 0; }
        std::memset(block + fill, 0, 56 - fill);
        const std::uint64_t bits = total * 8;
        for (int i = 0; i < 8; ++i) block[56 + i] = static_cast<unsigned char>(bits >> (56 - 8 * i));
        compress(block);
        std::array<std::uint8_t, 32> out{};
        for (int i = 0; i < 8; ++i)
            for (int j = 0; j < 4; ++j)
                out[4 * i + j] = static_cast<std::uint8_t>(h[i] >> (24 - 8 * j));
        return out;
    }
};

std::string to_hex_prefix(const std::array<std::uint8_t, 32>& digest, std::size_t bytes = 12) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes * 2);
    for (std::size_t i = 0; i < bytes; ++i) {
        out.push_back(kHex[digest[i] >> 4]);
        out.push_back(kHex[digest[i] & 0xF]);
    }
    return out;
}

std::uint32_t current_abi_hash() noexcept {
    Sha256 s;
    s.update("hua-huac-abi-v1:");
#if defined(_WIN32)
    s.update("win64-x86_64:");
#elif defined(__x86_64__)
    s.update("sysv-x86_64:");
#else
    s.update("other:");
#endif
    const std::uint32_t sizes[4] = {
        static_cast<std::uint32_t>(sizeof(MethodVmCtx)),
        static_cast<std::uint32_t>(sizeof(HuacHeader)),
        static_cast<std::uint32_t>(sizeof(MethodReloc)),
        static_cast<std::uint32_t>(sizeof(MethodPcLn)),
    };
    s.update(sizes, sizeof(sizes));
    const auto d = s.finish();
    std::uint32_t h = 0;
    std::memcpy(&h, d.data(), 4);
    return h;
}

std::string utf8_path(const std::filesystem::path& p) {
    const auto u = p.u8string();
    return std::string(u.begin(), u.end());
}

std::filesystem::path path_from_utf8(const std::string& s) {
    return std::filesystem::path(std::u8string(s.begin(), s.end()));
}

std::filesystem::path cache_directory() {
    if (const char* env = std::getenv("HUA_CACHE_DIR"); env && *env) {
        return path_from_utf8(env);
    }
#ifdef _WIN32
    if (const char* local = std::getenv("LOCALAPPDATA"); local && *local) {
        return path_from_utf8(local) / "hua" / "huac";
    }
    if (const char* tmp = std::getenv("TEMP"); tmp && *tmp) {
        return path_from_utf8(tmp) / "hua-huac";
    }
    return std::filesystem::temp_directory_path() / "hua-huac";
#else
    if (const char* xdg = std::getenv("XDG_CACHE_HOME"); xdg && *xdg) {
        return path_from_utf8(xdg) / "hua" / "huac";
    }
    if (const char* home = std::getenv("HOME"); home && *home) {
        return path_from_utf8(home) / ".cache" / "hua" / "huac";
    }
    return std::filesystem::temp_directory_path() / "hua-huac";
#endif
}

struct FileStat {
    std::uint64_t size{};
    std::uint64_t mtime_ns{};
};

bool stat_file(const std::filesystem::path& p, FileStat& out) noexcept {
#ifdef _WIN32
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &data)) return false;
    if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) return false;
    out.size = (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
    out.mtime_ns = (static_cast<std::uint64_t>(data.ftLastWriteTime.dwHighDateTime) << 32) |
                   data.ftLastWriteTime.dwLowDateTime;
    return true;
#else
    std::error_code ec;
    if (!std::filesystem::is_regular_file(p, ec) || ec) return false;
    out.size = std::filesystem::file_size(p, ec);
    if (ec) return false;
    const auto ft = std::filesystem::last_write_time(p, ec);
    if (ec) return false;
    out.mtime_ns = static_cast<std::uint64_t>(ft.time_since_epoch().count());
    return true;
#endif
}

bool sha256_file(const std::filesystem::path& p, std::array<std::uint8_t, 32>& out) noexcept {
    try {
        std::ifstream in(p, std::ios::binary);
        if (!in) return false;
        Sha256 s;
        char buf[16384];
        while (in.read(buf, sizeof(buf)) || in.gcount() > 0) {
            s.update(buf, static_cast<std::size_t>(in.gcount()));
        }
        out = s.finish();
        return true;
    } catch (...) {
        return false;
    }
}

struct ManifestEntry {
    std::string path_utf8;
    std::uint64_t size{};
    std::uint64_t mtime_ns{};
    std::array<std::uint8_t, 32> sha256{};
};

std::filesystem::path cache_file_path(const std::filesystem::path& entry_path,
                                      const std::string& profile_tag) {
    std::error_code ec;
    auto canon = std::filesystem::weakly_canonical(entry_path, ec);
    if (ec) canon = entry_path;
    Sha256 s;
    s.update(utf8_path(canon));
    s.update("\0", 1);
    s.update(profile_tag);
    const auto digest = s.finish();
    return cache_directory() / (to_hex_prefix(digest, 12) + ".huac");
}

std::array<std::uint8_t, 32> compute_key_hash(std::uint32_t abi_hash,
                                              const std::string& profile_tag,
                                              const std::vector<ManifestEntry>& manifest) {
    Sha256 s;
    s.update(&abi_hash, sizeof(abi_hash));
    s.update(profile_tag);
    for (const auto& m : manifest) {
        s.update(m.path_utf8);
        s.update("\0", 1);
        s.update(m.sha256.data(), m.sha256.size());
    }
    return s.finish();
}

void write_u32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    const auto at = out.size();
    out.resize(at + 4);
    std::memcpy(out.data() + at, &v, 4);
}
void write_u64(std::vector<std::uint8_t>& out, std::uint64_t v) {
    const auto at = out.size();
    out.resize(at + 8);
    std::memcpy(out.data() + at, &v, 8);
}

bool read_u32(const std::uint8_t* data, std::size_t size, std::size_t& off, std::uint32_t& v) {
    if (off + 4 > size) return false;
    std::memcpy(&v, data + off, 4);
    off += 4;
    return true;
}
bool read_u64(const std::uint8_t* data, std::size_t size, std::size_t& off, std::uint64_t& v) {
    if (off + 8 > size) return false;
    std::memcpy(&v, data + off, 8);
    off += 8;
    return true;
}

std::vector<std::uint8_t> serialize_manifest(const std::vector<ManifestEntry>& entries) {
    std::vector<std::uint8_t> out;
    write_u32(out, static_cast<std::uint32_t>(entries.size()));
    for (const auto& e : entries) {
        write_u32(out, static_cast<std::uint32_t>(e.path_utf8.size()));
        out.insert(out.end(), e.path_utf8.begin(), e.path_utf8.end());
        write_u64(out, e.size);
        write_u64(out, e.mtime_ns);
        out.insert(out.end(), e.sha256.begin(), e.sha256.end());
    }
    return out;
}

bool parse_and_validate_manifest(const std::uint8_t* data, std::size_t size,
                                 std::vector<ManifestEntry>& out) {
    std::size_t off = 0;
    std::uint32_t count = 0;
    if (!read_u32(data, size, off, count) || count == 0 || count > 256) return false;
    out.clear();
    out.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        std::uint32_t plen = 0;
        if (!read_u32(data, size, off, plen) || plen == 0 || plen > 16384 || off + plen > size) return false;
        ManifestEntry e;
        e.path_utf8.assign(reinterpret_cast<const char*>(data + off), plen);
        off += plen;
        if (!read_u64(data, size, off, e.size) || !read_u64(data, size, off, e.mtime_ns)) return false;
        if (off + 32 > size) return false;
        std::memcpy(e.sha256.data(), data + off, 32);
        off += 32;

        // Fast NTFS/POSIX stat validation (< 0.05 ms per file).
        const auto fp = path_from_utf8(e.path_utf8);
        FileStat st{};
        if (!stat_file(fp, st)) return false;
        if (st.size != e.size) return false;
        if (st.mtime_ns != e.mtime_ns) {
            // Mtime changed (e.g. touch/checkout): confirm via SHA-256.
            std::array<std::uint8_t, 32> actual{};
            if (!sha256_file(fp, actual) || actual != e.sha256) return false;
        }
        out.push_back(std::move(e));
    }
    return off == size;
}

bool build_manifest(const std::vector<std::filesystem::path>& files,
                    std::vector<ManifestEntry>& out) {
    if (files.empty() || files.size() > 256) return false;
    out.clear();
    out.reserve(files.size());
    for (const auto& f : files) {
        std::error_code ec;
        auto canon = std::filesystem::weakly_canonical(f, ec);
        if (ec) canon = f;
        FileStat st{};
        if (!stat_file(canon, st)) return false;
        std::array<std::uint8_t, 32> digest{};
        if (!sha256_file(canon, digest)) return false;
        out.push_back({utf8_path(canon), st.size, st.mtime_ns, digest});
    }
    return true;
}

bool atomic_write_bytes(const std::filesystem::path& target, const std::vector<std::uint8_t>& bytes) {
    std::error_code ec;
    std::filesystem::create_directories(target.parent_path(), ec);
    if (ec) return false;
    std::random_device rd;
    auto tmp = target;
    tmp += ".tmp-" + std::to_string(rd()) + "-" + std::to_string(rd());
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        if (!bytes.empty()) out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        out.flush();
        if (!out) { std::filesystem::remove(tmp, ec); return false; }
    }
#ifdef _WIN32
    if (!MoveFileExW(tmp.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        std::filesystem::remove(tmp, ec);
        return false;
    }
#else
    std::filesystem::rename(tmp, target, ec);
    if (ec) { std::filesystem::remove(tmp, ec); return false; }
#endif
    return true;
}

} // namespace

bool huac_cache_enabled() noexcept {
    static const bool disabled = [] {
        const char* no_huac = std::getenv("HUA_NO_HUAC");
        if (no_huac && *no_huac && *no_huac != '0') return true;
        const char* no_reg = std::getenv("HUA_NO_REGISTER_VM");
        if (no_reg && *no_reg && *no_reg != '0') return true;
        return false;
    }();
    return !disabled;
}

HuacRunResult try_run_huac(const std::filesystem::path& entry_path,
                           const std::string& profile_tag,
                           const ExecutionLimits& limits,
                           const std::shared_ptr<ExecutionMetrics>& metrics,
                           std::ostream& output,
                           std::ostream& err_output,
                           std::unique_ptr<BytecodeImage>& cached_bytecode) {
    if (!huac_cache_enabled()) return {};
    try {
        const auto cache_path = cache_file_path(entry_path, profile_tag);
        std::ifstream in(cache_path, std::ios::binary | std::ios::ate);
        if (!in) return {};
        const auto fsize = in.tellg();
        if (fsize < static_cast<std::streamoff>(sizeof(HuacHeader) + sizeof(HuacAuxHeader)) ||
            fsize > 64 * 1024 * 1024) return {};
        std::vector<std::uint8_t> raw(static_cast<std::size_t>(fsize));
        in.seekg(0);
        if (!in.read(reinterpret_cast<char*>(raw.data()), fsize)) return {};

        HuacHeader hdr{};
        HuacAuxHeader aux{};
        std::memcpy(&hdr, raw.data(), sizeof(hdr));
        std::memcpy(&aux, raw.data() + sizeof(hdr), sizeof(aux));

        if (std::memcmp(hdr.magic, "HUAC", 4) != 0 ||
            hdr.version != kHuacVersion ||
            hdr.abi_hash != current_abi_hash()) {
            return {};
        }

        std::size_t off = sizeof(hdr) + sizeof(aux);
        if (off + aux.manifest_size > raw.size()) return {};
        std::vector<ManifestEntry> manifest;
        if (!parse_and_validate_manifest(raw.data() + off, aux.manifest_size, manifest)) return {};
        off += aux.manifest_size;

        const auto expected_key = compute_key_hash(hdr.abi_hash, profile_tag, manifest);
        if (std::memcmp(hdr.key_hash, expected_key.data(), 32) != 0) return {};

        // Tier 2: Bytecode cache hit (.huab companion file)
        if (hdr.flags & kHuacFlagHuab) {
            auto huab_path = cache_path;
            huab_path += ".huab";
            try {
                cached_bytecode = std::make_unique<BytecodeImage>(read_huab(huab_path));
            } catch (...) {
                cached_bytecode.reset();
            }
            return {false, 0};
        }

        // Tier 1: Direct Native .huac hit!
        if (!(hdr.flags & kHuacFlagNative)) return {};
        static const bool method_jit_disabled = [] {
            const char* v = std::getenv("HUA_NO_METHOD_JIT");
            return v && *v && *v != '0';
        }();
        if (method_jit_disabled) return {};

        const std::size_t reloc_bytes = static_cast<std::size_t>(hdr.reloc_count) * sizeof(MethodReloc);
        const std::size_t pcln_bytes  = static_cast<std::size_t>(aux.pcln_count) * sizeof(MethodPcLn);
        if (off + hdr.text_size + hdr.rodata_size + reloc_bytes + pcln_bytes + aux.string_table_size != raw.size()) {
            return {};
        }

        CompiledMethodImage img;
        img.entry_offset = hdr.entry_offset;
        img.init_steps = aux.init_steps;
        img.entry_result_kind = aux.entry_result_kind;
        img.entry_param_count = aux.entry_param_count;

        img.text.assign(raw.data() + off, raw.data() + off + hdr.text_size);
        off += hdr.text_size;
        img.rodata.assign(raw.data() + off, raw.data() + off + hdr.rodata_size);
        off += hdr.rodata_size;
        img.relocs.resize(hdr.reloc_count);
        if (reloc_bytes) std::memcpy(img.relocs.data(), raw.data() + off, reloc_bytes);
        off += reloc_bytes;
        img.pclntab.resize(aux.pcln_count);
        if (pcln_bytes) std::memcpy(img.pclntab.data(), raw.data() + off, pcln_bytes);
        off += pcln_bytes;

        const std::size_t str_end = off + aux.string_table_size;
        std::uint32_t scount = 0;
        if (!read_u32(raw.data(), str_end, off, scount) || scount > 65536) return {};
        img.strings.reserve(scount);
        for (std::uint32_t i = 0; i < scount; ++i) {
            std::uint32_t slen = 0;
            if (!read_u32(raw.data(), str_end, off, slen) || off + slen > str_end) return {};
            img.strings.emplace_back(reinterpret_cast<const char*>(raw.data() + off), slen);
            off += slen;
        }
        if (off != str_end) return {};

        auto loaded = load_method_image(img);
        if (!loaded || !loaded->valid()) return {};

        SourceSpan entry_span;
        if (aux.entry_file_id < loaded->strings.size()) entry_span.file_id = loaded->strings[aux.entry_file_id];
        entry_span.line = aux.entry_line;
        entry_span.column = aux.entry_col;
        entry_span.start_offset = aux.entry_start_offset;
        entry_span.end_offset = aux.entry_end_offset;

        std::uint32_t trace_buf[128]{};
        MethodVmCtx mctx{};
        mctx.step_limit = static_cast<std::int64_t>(
            limits.steps > static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max())
                ? std::numeric_limits<std::int64_t>::max() : limits.steps);
        mctx.steps_used = static_cast<std::int64_t>(loaded->init_steps);
        mctx.call_depth = 1;
        mctx.call_limit = static_cast<std::uint64_t>(limits.calls);
        mctx.peak_calls = 1;
        mctx.trace_cap = 128;
        mctx.trace_pcs = trace_buf;
        mctx.output = &output;

        const std::int32_t rc = loaded->execute(mctx);
        if (metrics) {
            metrics->steps += static_cast<std::uint64_t>(mctx.steps_used);
            metrics->call(static_cast<unsigned>(mctx.peak_calls));
        }
        if (rc != 0) {
            const Diagnostic diag = loaded->build_trap_diagnostic(mctx, entry_span);
            // Cold path: load source file from disk if present to render caret snippet identically.
            std::unique_ptr<Source> src;
            if (!diag.span().file_id.empty()) {
                const auto fp = path_from_utf8(diag.span().file_id);
                std::ifstream sin(fp, std::ios::binary | std::ios::ate);
                if (sin) {
                    const auto sz = sin.tellg();
                    if (sz >= 0 && sz <= 16 * 1024 * 1024) {
                        std::string text(static_cast<std::size_t>(sz), '\0');
                        sin.seekg(0);
                        if (text.empty() || sin.read(text.data(), sz)) {
                            src = std::make_unique<Source>(diag.span().file_id, std::move(text));
                        }
                    }
                }
            }
            if (src) err_output << diag.render(*src);
            else {
                err_output << "error[" << diag.code() << "]: " << diag.what() << '\n';
                if (!diag.span().file_id.empty()) {
                    err_output << " --> " << diag.span().file_id << ':' << diag.span().line << ':' << diag.span().column << '\n';
                }
                err_output << render_source_trace(diag.trace());
            }
            return {true, diagnostic_exit_code(diag.code())};
        }
        return {true, 0};
    } catch (...) {
        return {};
    }
}

void write_huac_native(const std::filesystem::path& entry_path,
                       const std::string& profile_tag,
                       const std::vector<std::filesystem::path>& closure_files,
                       const CompiledMethodImage& image,
                       const SourceSpan& entry_span) noexcept {
    if (!huac_cache_enabled()) return;
    try {
        std::vector<ManifestEntry> manifest;
        if (!build_manifest(closure_files, manifest)) return;
        const auto manifest_bytes = serialize_manifest(manifest);

        // Ensure entry_span.file_id is in the string table.
        std::vector<std::string> strings = image.strings;
        std::uint32_t entry_file_id = static_cast<std::uint32_t>(strings.size());
        for (std::uint32_t i = 0; i < strings.size(); ++i) {
            if (strings[i] == entry_span.file_id) { entry_file_id = i; break; }
        }
        if (entry_file_id == strings.size()) strings.push_back(entry_span.file_id);

        std::vector<std::uint8_t> str_bytes;
        write_u32(str_bytes, static_cast<std::uint32_t>(strings.size()));
        for (const auto& s : strings) {
            write_u32(str_bytes, static_cast<std::uint32_t>(s.size()));
            str_bytes.insert(str_bytes.end(), s.begin(), s.end());
        }

        HuacHeader hdr{};
        std::memcpy(hdr.magic, "HUAC", 4);
        hdr.version = kHuacVersion;
        hdr.flags = kHuacFlagNative;
        hdr.abi_hash = current_abi_hash();
        const auto key = compute_key_hash(hdr.abi_hash, profile_tag, manifest);
        std::memcpy(hdr.key_hash, key.data(), 32);
        hdr.entry_offset = image.entry_offset;
        hdr.text_size = static_cast<std::uint32_t>(image.text.size());
        hdr.rodata_size = static_cast<std::uint32_t>(image.rodata.size());
        hdr.reloc_count = static_cast<std::uint32_t>(image.relocs.size());

        HuacAuxHeader aux{};
        aux.manifest_size = static_cast<std::uint32_t>(manifest_bytes.size());
        aux.pcln_count = static_cast<std::uint32_t>(image.pclntab.size());
        aux.string_table_size = static_cast<std::uint32_t>(str_bytes.size());
        aux.init_steps = image.init_steps;
        aux.entry_result_kind = image.entry_result_kind;
        aux.entry_param_count = image.entry_param_count;
        aux.entry_file_id = entry_file_id;
        aux.entry_line = static_cast<std::uint32_t>(entry_span.line);
        aux.entry_col = static_cast<std::uint32_t>(entry_span.column);
        aux.entry_start_offset = static_cast<std::uint32_t>(entry_span.start_offset);
        aux.entry_end_offset = static_cast<std::uint32_t>(entry_span.end_offset);

        const std::size_t reloc_bytes = image.relocs.size() * sizeof(MethodReloc);
        const std::size_t pcln_bytes = image.pclntab.size() * sizeof(MethodPcLn);
        std::vector<std::uint8_t> out;
        out.reserve(sizeof(hdr) + sizeof(aux) + manifest_bytes.size() + image.text.size() +
                    image.rodata.size() + reloc_bytes + pcln_bytes + str_bytes.size());
        auto append = [&](const void* p, std::size_t n) {
            if (!n) return;
            const auto at = out.size();
            out.resize(at + n);
            std::memcpy(out.data() + at, p, n);
        };
        append(&hdr, sizeof(hdr));
        append(&aux, sizeof(aux));
        append(manifest_bytes.data(), manifest_bytes.size());
        append(image.text.data(), image.text.size());
        append(image.rodata.data(), image.rodata.size());
        append(image.relocs.data(), reloc_bytes);
        append(image.pclntab.data(), pcln_bytes);
        append(str_bytes.data(), str_bytes.size());

        atomic_write_bytes(cache_file_path(entry_path, profile_tag), out);
    } catch (...) {}
}

void write_huac_bytecode(const std::filesystem::path& entry_path,
                         const std::string& profile_tag,
                         const std::vector<std::filesystem::path>& closure_files,
                         const Bytecode& bytecode,
                         const SemanticModel& model,
                         const std::vector<const Source*>& sources) noexcept {
    if (!huac_cache_enabled()) return;
    try {
        std::vector<ManifestEntry> manifest;
        if (!build_manifest(closure_files, manifest)) return;
        const auto manifest_bytes = serialize_manifest(manifest);

        const auto cache_path = cache_file_path(entry_path, profile_tag);
        std::error_code ec;
        std::filesystem::create_directories(cache_path.parent_path(), ec);
        if (ec) return;
        auto huab_path = cache_path;
        huab_path += ".huab";
        write_huab(huab_path, bytecode, model, sources);

        HuacHeader hdr{};
        std::memcpy(hdr.magic, "HUAC", 4);
        hdr.version = kHuacVersion;
        hdr.flags = kHuacFlagHuab;
        hdr.abi_hash = current_abi_hash();
        const auto key = compute_key_hash(hdr.abi_hash, profile_tag, manifest);
        std::memcpy(hdr.key_hash, key.data(), 32);

        HuacAuxHeader aux{};
        aux.manifest_size = static_cast<std::uint32_t>(manifest_bytes.size());

        std::vector<std::uint8_t> out;
        out.reserve(sizeof(hdr) + sizeof(aux) + manifest_bytes.size());
        auto append = [&](const void* p, std::size_t n) {
            if (!n) return;
            const auto at = out.size();
            out.resize(at + n);
            std::memcpy(out.data() + at, p, n);
        };
        append(&hdr, sizeof(hdr));
        append(&aux, sizeof(aux));
        append(manifest_bytes.data(), manifest_bytes.size());

        atomic_write_bytes(cache_path, out);
    } catch (...) {}
}

} // namespace hua
