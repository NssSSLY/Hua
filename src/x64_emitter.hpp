#pragma once
// Zero-dependency in-process x86_64 machine-code emitter and strict W^X CodeArena.
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <mutex>
#include <vector>

#if defined(__x86_64__) || defined(_M_X64)
#define HUA_X64_JIT_SUPPORTED 1
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#include <unistd.h>
#endif
#else
#define HUA_X64_JIT_SUPPORTED 0
#endif

namespace hua::x64 {

enum class Reg : std::uint8_t {
    RAX = 0, RCX = 1, RDX = 2, RBX = 3, RSP = 4, RBP = 5, RSI = 6, RDI = 7,
    R8  = 8, R9  = 9, R10 = 10, R11 = 11, R12 = 12, R13 = 13, R14 = 14, R15 = 15
};

enum class CC : std::uint8_t {
    O  = 0x0, NO = 0x1,
    B  = 0x2, AE = 0x3, // unsigned <, >=
    E  = 0x4, NE = 0x5,
    BE = 0x6, A  = 0x7, // unsigned <=, >
    S  = 0x8, NS = 0x9,
    L  = 0xC, GE = 0xD, // signed <, >=
    LE = 0xE, G  = 0xF  // signed <=, >
};

struct Label {
    std::size_t offset{static_cast<std::size_t>(-1)};
    std::vector<std::size_t> fixups;
    bool bound() const { return offset != static_cast<std::size_t>(-1); }
};

struct Reloc {
    std::uint32_t text_offset{};
    std::uint32_t symbol_id{};
    std::int32_t  addend{};
};

struct PcLnEntry {
    std::uint32_t pc_offset{};
    std::uint32_t file_id{};
    std::uint32_t line{};
    std::uint32_t col{};
    std::uint32_t fn_id{};
    std::uint32_t start_offset{};
    std::uint32_t end_offset{};
};

class X64Emitter {
public:
    std::vector<std::uint8_t> buf;
    std::vector<Reloc> relocs;
    std::vector<PcLnEntry> pclntab;

    void record_pcln(std::uint32_t file_id, std::uint32_t line, std::uint32_t col, std::uint32_t fn_id,
                     std::uint32_t start_offset = 0, std::uint32_t end_offset = 0) {
        const auto off = static_cast<std::uint32_t>(buf.size());
        if (!pclntab.empty()) {
            auto& back = pclntab.back();
            if (back.file_id == file_id && back.line == line && back.col == col && back.fn_id == fn_id &&
                back.start_offset == start_offset && back.end_offset == end_offset) return;
            if (back.pc_offset == off) {
                back.file_id = file_id;
                back.line = line;
                back.col = col;
                back.fn_id = fn_id;
                back.start_offset = start_offset;
                back.end_offset = end_offset;
                return;
            }
        }
        pclntab.push_back({off, file_id, line, col, fn_id, start_offset, end_offset});
    }

    void emit8(std::uint8_t v) { buf.push_back(v); }
    void emit32(std::int32_t v) {
        const auto u = static_cast<std::uint32_t>(v);
        buf.push_back(static_cast<std::uint8_t>(u & 0xFF));
        buf.push_back(static_cast<std::uint8_t>((u >> 8) & 0xFF));
        buf.push_back(static_cast<std::uint8_t>((u >> 16) & 0xFF));
        buf.push_back(static_cast<std::uint8_t>((u >> 24) & 0xFF));
    }
    void emit64(std::int64_t v) {
        const auto u = static_cast<std::uint64_t>(v);
        for (int i = 0; i < 8; ++i) buf.push_back(static_cast<std::uint8_t>((u >> (i * 8)) & 0xFF));
    }

    static std::uint8_t rnum(Reg r) { return static_cast<std::uint8_t>(r); }
    static bool fits_i8(std::int64_t v) { return v >= -128 && v <= 127; }
    static bool fits_i32(std::int64_t v) {
        return v >= std::numeric_limits<std::int32_t>::min() &&
               v <= std::numeric_limits<std::int32_t>::max();
    }

    void rex(bool w, std::uint8_t r, std::uint8_t x, std::uint8_t b) {
        const std::uint8_t byte = static_cast<std::uint8_t>(
            0x40u | (w ? 8u : 0u) | ((r >> 3) << 2) | ((x >> 3) << 1) | (b >> 3));
        if (byte != 0x40u) emit8(byte);
    }
    void rex_force(bool w, std::uint8_t r, std::uint8_t x, std::uint8_t b) {
        emit8(static_cast<std::uint8_t>(
            0x40u | (w ? 8u : 0u) | ((r >> 3) << 2) | ((x >> 3) << 1) | (b >> 3)));
    }
    void modrm_rr(std::uint8_t reg, std::uint8_t rm) {
        emit8(static_cast<std::uint8_t>(0xC0u | ((reg & 7u) << 3) | (rm & 7u)));
    }
    void emit_mem(std::uint8_t reg_field, Reg base, std::int32_t disp) {
        const std::uint8_t b = rnum(base) & 7u;
        std::uint8_t mod = 0;
        if (disp == 0 && b != 5u) mod = 0;
        else if (fits_i8(disp)) mod = 1;
        else mod = 2;
        emit8(static_cast<std::uint8_t>((mod << 6) | ((reg_field & 7u) << 3) | b));
        if (b == 4u) emit8(0x24u); // SIB for RSP/R12
        if (mod == 1) emit8(static_cast<std::uint8_t>(static_cast<std::int8_t>(disp)));
        else if (mod == 2) emit32(disp);
    }
    // scale_bits: 0->1, 1->2, 2->4, 3->8; index must not be RSP.
    void emit_sib_mem(std::uint8_t reg_field, Reg base, Reg index, std::uint8_t scale_bits, std::int32_t disp) {
        const std::uint8_t b = rnum(base) & 7u;
        const std::uint8_t idx = rnum(index) & 7u;
        std::uint8_t mod = 0;
        if (disp == 0 && b != 5u) mod = 0;
        else if (fits_i8(disp)) mod = 1;
        else mod = 2;
        emit8(static_cast<std::uint8_t>((mod << 6) | ((reg_field & 7u) << 3) | 4u));
        emit8(static_cast<std::uint8_t>((scale_bits << 6) | (idx << 3) | b));
        if (mod == 1) emit8(static_cast<std::uint8_t>(static_cast<std::int8_t>(disp)));
        else if (mod == 2) emit32(disp);
    }

    // Stack & control
    void push(Reg r) { if (rnum(r) >= 8) emit8(0x41); emit8(static_cast<std::uint8_t>(0x50 | (rnum(r) & 7))); }
    void pop(Reg r)  { if (rnum(r) >= 8) emit8(0x41); emit8(static_cast<std::uint8_t>(0x58 | (rnum(r) & 7))); }
    void ret() { emit8(0xC3); }
    void nop() { emit8(0x90); }
    void call_reg(Reg target) { rex(false, 0, 0, rnum(target)); emit8(0xFF); modrm_rr(2, rnum(target)); }
    void call_rel32(Label& l) { emit8(0xE8); emit_rel32(l); }

    // Relocatable 64-bit immediate load (patched at load time via Reloc table).
    void mov_imm64_reloc(Reg dst, std::uint32_t symbol_id, std::int32_t addend = 0) {
        rex(true, 0, 0, rnum(dst));
        emit8(static_cast<std::uint8_t>(0xB8 | (rnum(dst) & 7)));
        relocs.push_back({static_cast<std::uint32_t>(buf.size()), symbol_id, addend});
        emit64(0);
    }

    // Data movement
    void mov(Reg dst, Reg src) {
        if (dst == src) return;
        rex(true, rnum(src), 0, rnum(dst)); emit8(0x89); modrm_rr(rnum(src), rnum(dst));
    }
    void mov32(Reg dst, Reg src) {
        rex(false, rnum(src), 0, rnum(dst)); emit8(0x89); modrm_rr(rnum(src), rnum(dst));
    }
    void xor32(Reg dst, Reg src) {
        rex(false, rnum(src), 0, rnum(dst)); emit8(0x31); modrm_rr(rnum(src), rnum(dst));
    }
    void mov_imm(Reg dst, std::int64_t val) {
        if (val == 0) { xor32(dst, dst); return; }
        if (val > 0 && static_cast<std::uint64_t>(val) <= 0xFFFFFFFFull) {
            rex(false, 0, 0, rnum(dst));
            emit8(static_cast<std::uint8_t>(0xB8 | (rnum(dst) & 7)));
            emit32(static_cast<std::int32_t>(static_cast<std::uint32_t>(val)));
            return;
        }
        if (fits_i32(val)) {
            rex(true, 0, 0, rnum(dst)); emit8(0xC7); modrm_rr(0, rnum(dst));
            emit32(static_cast<std::int32_t>(val));
            return;
        }
        rex(true, 0, 0, rnum(dst));
        emit8(static_cast<std::uint8_t>(0xB8 | (rnum(dst) & 7)));
        emit64(val);
    }
    void mov_load(Reg dst, Reg base, std::int32_t disp = 0) {
        rex(true, rnum(dst), 0, rnum(base)); emit8(0x8B); emit_mem(rnum(dst), base, disp);
    }
    void mov_store(Reg base, std::int32_t disp, Reg src) {
        rex(true, rnum(src), 0, rnum(base)); emit8(0x89); emit_mem(rnum(src), base, disp);
    }
    void mov_load32(Reg dst, Reg base, std::int32_t disp = 0) {
        rex(false, rnum(dst), 0, rnum(base)); emit8(0x8B); emit_mem(rnum(dst), base, disp);
    }
    void mov_store32(Reg base, std::int32_t disp, Reg src) {
        rex(false, rnum(src), 0, rnum(base)); emit8(0x89); emit_mem(rnum(src), base, disp);
    }
    void mov_store32_imm(Reg base, std::int32_t disp, std::int32_t imm) {
        rex(false, 0, 0, rnum(base)); emit8(0xC7); emit_mem(0, base, disp); emit32(imm);
    }
    void cmp_mem32_imm(Reg base, std::int32_t disp, std::int32_t imm) {
        rex(false, 0, 0, rnum(base));
        if (fits_i8(imm)) { emit8(0x83); emit_mem(7, base, disp); emit8(static_cast<std::uint8_t>(static_cast<std::int8_t>(imm))); }
        else { emit8(0x81); emit_mem(7, base, disp); emit32(imm); }
    }
    void mov_load_sib(Reg dst, Reg base, Reg index, std::uint8_t scale_bits, std::int32_t disp = 0) {
        rex(true, rnum(dst), rnum(index), rnum(base)); emit8(0x8B);
        emit_sib_mem(rnum(dst), base, index, scale_bits, disp);
    }
    void mov_store_sib(Reg base, Reg index, std::uint8_t scale_bits, std::int32_t disp, Reg src) {
        rex(true, rnum(src), rnum(index), rnum(base)); emit8(0x89);
        emit_sib_mem(rnum(src), base, index, scale_bits, disp);
    }
    void lea(Reg dst, Reg base, std::int32_t disp) {
        rex(true, rnum(dst), 0, rnum(base)); emit8(0x8D); emit_mem(rnum(dst), base, disp);
    }

    // ALU reg-reg / reg-imm32
    void alu_rr(std::uint8_t op, Reg dst, Reg src) {
        rex(true, rnum(src), 0, rnum(dst)); emit8(op); modrm_rr(rnum(src), rnum(dst));
    }
    void alu_ri(std::uint8_t ext, Reg dst, std::int32_t imm) {
        rex(true, 0, 0, rnum(dst));
        if (fits_i8(imm)) { emit8(0x83); modrm_rr(ext, rnum(dst)); emit8(static_cast<std::uint8_t>(static_cast<std::int8_t>(imm))); }
        else { emit8(0x81); modrm_rr(ext, rnum(dst)); emit32(imm); }
    }
    void add(Reg dst, Reg src) { alu_rr(0x01, dst, src); }
    void add_imm(Reg dst, std::int32_t imm) { alu_ri(0, dst, imm); }
    void or_(Reg dst, Reg src) { alu_rr(0x09, dst, src); }
    void or_imm(Reg dst, std::int32_t imm) { alu_ri(1, dst, imm); }
    void and_(Reg dst, Reg src) { alu_rr(0x21, dst, src); }
    void and_imm(Reg dst, std::int32_t imm) { alu_ri(4, dst, imm); }
    void sub(Reg dst, Reg src) { alu_rr(0x29, dst, src); }
    void sub_imm(Reg dst, std::int32_t imm) { alu_ri(5, dst, imm); }
    void xor_(Reg dst, Reg src) { alu_rr(0x31, dst, src); }
    void xor_imm(Reg dst, std::int32_t imm) { alu_ri(6, dst, imm); }
    void cmp(Reg lhs, Reg rhs) { alu_rr(0x39, lhs, rhs); }
    void cmp_imm(Reg lhs, std::int32_t imm) { alu_ri(7, lhs, imm); }
    void cmp_rm(Reg lhs, Reg base, std::int32_t disp = 0) {
        rex(true, rnum(lhs), 0, rnum(base)); emit8(0x3B); emit_mem(rnum(lhs), base, disp);
    }
    void test(Reg a, Reg b) { rex(true, rnum(b), 0, rnum(a)); emit8(0x85); modrm_rr(rnum(b), rnum(a)); }
    void neg(Reg dst) { rex(true, 0, 0, rnum(dst)); emit8(0xF7); modrm_rr(3, rnum(dst)); }
    void inc_mem64(Reg base, std::int32_t disp = 0) {
        rex(true, 0, 0, rnum(base)); emit8(0xFF); emit_mem(0, base, disp);
    }
    void dec_mem64(Reg base, std::int32_t disp = 0) {
        rex(true, 0, 0, rnum(base)); emit8(0xFF); emit_mem(1, base, disp);
    }

    // Multiply / Divide
    void imul(Reg dst, Reg src) {
        rex(true, rnum(dst), 0, rnum(src)); emit8(0x0F); emit8(0xAF); modrm_rr(rnum(dst), rnum(src));
    }
    void imul_imm(Reg dst, Reg src, std::int32_t imm) {
        rex(true, rnum(dst), 0, rnum(src));
        if (fits_i8(imm)) { emit8(0x6B); modrm_rr(rnum(dst), rnum(src)); emit8(static_cast<std::uint8_t>(static_cast<std::int8_t>(imm))); }
        else { emit8(0x69); modrm_rr(rnum(dst), rnum(src)); emit32(imm); }
    }
    void mul_u64(Reg src) { rex(true, 0, 0, rnum(src)); emit8(0xF7); modrm_rr(4, rnum(src)); }
    void cqo() { emit8(0x48); emit8(0x99); }
    void idiv(Reg src) { rex(true, 0, 0, rnum(src)); emit8(0xF7); modrm_rr(7, rnum(src)); }
    void div64(Reg src) { rex(true, 0, 0, rnum(src)); emit8(0xF7); modrm_rr(6, rnum(src)); }
    void div32(Reg src) { rex(false, 0, 0, rnum(src)); emit8(0xF7); modrm_rr(6, rnum(src)); }

    // Shifts
    void shl_cl(Reg dst) { rex(true, 0, 0, rnum(dst)); emit8(0xD3); modrm_rr(4, rnum(dst)); }
    void shr_cl(Reg dst) { rex(true, 0, 0, rnum(dst)); emit8(0xD3); modrm_rr(5, rnum(dst)); }
    void sar_cl(Reg dst) { rex(true, 0, 0, rnum(dst)); emit8(0xD3); modrm_rr(7, rnum(dst)); }
    void shl_imm(Reg dst, std::uint8_t s) { rex(true, 0, 0, rnum(dst)); emit8(0xC1); modrm_rr(4, rnum(dst)); emit8(s); }
    void shr_imm(Reg dst, std::uint8_t s) { rex(true, 0, 0, rnum(dst)); emit8(0xC1); modrm_rr(5, rnum(dst)); emit8(s); }
    void sar_imm(Reg dst, std::uint8_t s) { rex(true, 0, 0, rnum(dst)); emit8(0xC1); modrm_rr(7, rnum(dst)); emit8(s); }

    // Conditional set / move
    void setcc_zext(CC cc, Reg dst) {
        if (rnum(dst) >= 4) rex_force(false, 0, 0, rnum(dst));
        emit8(0x0F); emit8(static_cast<std::uint8_t>(0x90 | static_cast<std::uint8_t>(cc)));
        modrm_rr(0, rnum(dst));
        rex(true, rnum(dst), 0, rnum(dst)); emit8(0x0F); emit8(0xB6); modrm_rr(rnum(dst), rnum(dst));
    }
    void cmovcc(CC cc, Reg dst, Reg src) {
        rex(true, rnum(dst), 0, rnum(src)); emit8(0x0F);
        emit8(static_cast<std::uint8_t>(0x40 | static_cast<std::uint8_t>(cc)));
        modrm_rr(rnum(dst), rnum(src));
    }

    // Labels & branches (rel32)
    void bind(Label& l) {
        l.offset = buf.size();
        for (const auto at : l.fixups) {
            const auto rel = static_cast<std::int64_t>(l.offset) - static_cast<std::int64_t>(at + 4);
            patch32(at, static_cast<std::int32_t>(rel));
        }
        l.fixups.clear();
    }
    void jmp(Label& l) {
        emit8(0xE9);
        emit_rel32(l);
    }
    void jcc(CC cc, Label& l) {
        emit8(0x0F);
        emit8(static_cast<std::uint8_t>(0x80 | static_cast<std::uint8_t>(cc)));
        emit_rel32(l);
    }

private:
    void patch32(std::size_t at, std::int32_t v) {
        const auto u = static_cast<std::uint32_t>(v);
        buf[at + 0] = static_cast<std::uint8_t>(u & 0xFF);
        buf[at + 1] = static_cast<std::uint8_t>((u >> 8) & 0xFF);
        buf[at + 2] = static_cast<std::uint8_t>((u >> 16) & 0xFF);
        buf[at + 3] = static_cast<std::uint8_t>((u >> 24) & 0xFF);
    }
    void emit_rel32(Label& l) {
        const std::size_t at = buf.size();
        if (l.bound()) {
            const auto rel = static_cast<std::int64_t>(l.offset) - static_cast<std::int64_t>(at + 4);
            emit32(static_cast<std::int32_t>(rel));
        } else {
            l.fixups.push_back(at);
            emit32(0);
        }
    }
};

// Strict W^X executable code arena: each compiled function receives its own
// 4 KiB-aligned page range (RW while emitting -> RX before execution, never RWX).
class CodeArena {
public:
    static CodeArena& instance() {
        static CodeArena arena;
        return arena;
    }

    void* publish(const std::vector<std::uint8_t>& code) {
        return publish_relocated(code.data(), code.size(), {}, nullptr, nullptr);
    }

    using SymbolResolver = std::uintptr_t(*)(std::uint32_t symbol_id, const std::uint8_t* rodata_base);

    void* publish_relocated(const std::uint8_t* code, std::size_t code_size,
                            const std::vector<Reloc>& relocs,
                            const std::uint8_t* rodata_base,
                            SymbolResolver resolver) {
#if HUA_X64_JIT_SUPPORTED
        if (!code || code_size == 0) return nullptr;
        const std::size_t page_size = 4096;
        const std::size_t needed = (code_size + page_size - 1) & ~(page_size - 1);
        std::lock_guard lock(mutex_);
        std::size_t slab_idx = 0;
        std::size_t saved_used = 0;
        std::uint8_t* dst = alloc_pages(needed, &slab_idx, &saved_used);
        if (!dst) return nullptr;
        auto rollback = [&]() {
            if (slab_idx < slabs_.size()) slabs_[slab_idx].used = saved_used;
        };
        std::memcpy(dst, code, code_size);
        for (const auto& r : relocs) {
            if (static_cast<std::size_t>(r.text_offset) + 8 > code_size) { rollback(); return nullptr; }
            if (!resolver) { rollback(); return nullptr; }
            const std::uintptr_t base = resolver(r.symbol_id, rodata_base);
            if (!base) { rollback(); return nullptr; }
            const std::uint64_t val = static_cast<std::uint64_t>(
                static_cast<std::int64_t>(base) + static_cast<std::int64_t>(r.addend));
            std::memcpy(dst + r.text_offset, &val, 8);
        }
#if defined(_WIN32)
        DWORD old_prot = 0;
        if (!VirtualProtect(dst, needed, PAGE_EXECUTE_READ, &old_prot)) { rollback(); return nullptr; }
        FlushInstructionCache(GetCurrentProcess(), dst, code_size);
#else
        if (mprotect(dst, needed, PROT_READ | PROT_EXEC) != 0) { rollback(); return nullptr; }
#endif
        return dst;
#else
        (void)code; (void)code_size; (void)relocs; (void)rodata_base; (void)resolver;
        return nullptr;
#endif
    }

private:
    struct Slab { std::uint8_t* base{}; std::size_t size{}; std::size_t used{}; };
    std::mutex mutex_;
    std::vector<Slab> slabs_;

    std::uint8_t* alloc_pages(std::size_t needed, std::size_t* out_slab_idx = nullptr, std::size_t* out_saved_used = nullptr) {
#if HUA_X64_JIT_SUPPORTED
        for (std::size_t i = 0; i < slabs_.size(); ++i) {
            auto& s = slabs_[i];
            if (s.size - s.used >= needed) {
                if (out_slab_idx) *out_slab_idx = i;
                if (out_saved_used) *out_saved_used = s.used;
                auto* ptr = s.base + s.used;
                s.used += needed;
                return ptr;
            }
        }
        const std::size_t slab_size = std::max<std::size_t>(65536, needed);
#if defined(_WIN32)
        auto* raw = static_cast<std::uint8_t*>(
            VirtualAlloc(nullptr, slab_size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
#else
        auto* raw = static_cast<std::uint8_t*>(
            mmap(nullptr, slab_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
        if (raw == MAP_FAILED) raw = nullptr;
#endif
        if (!raw) return nullptr;
        if (out_slab_idx) *out_slab_idx = slabs_.size();
        if (out_saved_used) *out_saved_used = 0;
        slabs_.push_back({raw, slab_size, needed});
        return raw;
#else
        (void)needed; (void)out_slab_idx; (void)out_saved_used;
        return nullptr;
#endif
    }

    ~CodeArena() {
#if HUA_X64_JIT_SUPPORTED
        for (auto& s : slabs_) {
#if defined(_WIN32)
            VirtualFree(s.base, 0, MEM_RELEASE);
#else
            munmap(s.base, s.size);
#endif
        }
#endif
    }
};

} // namespace hua::x64
