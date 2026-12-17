#include "hua/pkg_lock.hpp"
#include "hua/json.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace hua {
namespace {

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

    std::string hex() noexcept {
        block[fill++] = 0x80;
        if (fill > 56) { std::memset(block + fill, 0, 64 - fill); compress(block); fill = 0; }
        std::memset(block + fill, 0, 56 - fill);
        const std::uint64_t bits = total * 8;
        for (int i = 0; i < 8; ++i) block[56 + i] = static_cast<unsigned char>(bits >> (56 - 8 * i));
        compress(block);
        static constexpr char kHex[] = "0123456789abcdef";
        std::string out;
        out.reserve(64);
        for (int i = 0; i < 8; ++i) {
            for (int j = 0; j < 4; ++j) {
                const unsigned char b = static_cast<unsigned char>(h[i] >> (24 - 8 * j));
                out.push_back(kHex[b >> 4]);
                out.push_back(kHex[b & 0xF]);
            }
        }
        return out;
    }
};

std::string utf8_str(const std::filesystem::path& p) {
    const auto u = p.u8string();
    return std::string(u.begin(), u.end());
}

std::string json_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 4);
    for (unsigned char c : s) {
        if (c == '\\') out += "\\\\";
        else if (c == '"') out += "\\\"";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c >= 0x20) out.push_back(static_cast<char>(c));
    }
    return out;
}

bool read_file_text(const std::filesystem::path& p, std::string& out) {
    std::ifstream in(p, std::ios::binary | std::ios::ate);
    if (!in) return false;
    const auto sz = in.tellg();
    if (sz < 0 || sz > 32 * 1024 * 1024) return false;
    out.assign(static_cast<std::size_t>(sz), '\0');
    in.seekg(0);
    return sz == 0 || static_cast<bool>(in.read(out.data(), sz));
}

bool hash_package_dir(const std::filesystem::path& dir, std::string& out_hex) {
    std::vector<std::filesystem::path> files;
    std::error_code ec;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(dir, ec)) {
        if (ec) return false;
        if (!entry.is_regular_file()) continue;
        const auto rel = entry.path().lexically_relative(dir);
        const auto name = utf8_str(entry.path().filename());
        if (name == "hua.lock") continue;
        const auto ext = utf8_str(entry.path().extension());
        if (name == "hua.package.json" || ext == ".hua" || ext == ".huam" || ext == ".dll" || ext == ".so") {
            files.push_back(rel);
        }
    }
    std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) {
        return a.generic_u8string() < b.generic_u8string();
    });
    Sha256 sha;
    for (const auto& rel : files) {
        std::string content;
        if (!read_file_text(dir / rel, content)) return false;
        const auto rel_u8 = rel.generic_u8string();
        std::string rel_s(rel_u8.begin(), rel_u8.end());
        sha.update(rel_s);
        sha.update("\0", 1);
        sha.update(content);
        sha.update("\0", 1);
    }
    out_hex = sha.hex();
    return true;
}

struct LockedPackage {
    std::string name;
    std::string version;
    std::string path_rel;
    std::string sha256;
    std::map<std::string, std::string> deps;
};

bool collect_packages(const std::filesystem::path& root_dir,
                      const std::filesystem::path& pkg_dir,
                      std::map<std::string, LockedPackage>& out,
                      std::set<std::string>& visiting,
                      std::string& error_msg) {
    std::error_code ec;
    const auto canon = std::filesystem::weakly_canonical(pkg_dir, ec);
    const auto manifest_path = canon / "hua.package.json";
    std::string text;
    if (!read_file_text(manifest_path, text)) {
        error_msg = "cannot read " + utf8_str(manifest_path);
        return false;
    }
    Value decoded;
    try {
        decoded = json_decode(text);
    } catch (const std::exception& e) {
        error_msg = std::string("invalid JSON in ") + utf8_str(manifest_path) + ": " + e.what();
        return false;
    }
    const auto* rv = cget_if<ResultValue>(&decoded.data);
    const auto* jv = (rv && rv->ok && rv->payload) ? hua::get_if<JsonValue>(&rv->payload->data) : nullptr;
    const auto* obj = (jv && jv->data) ? std::get_if<JsonData::Object>(&jv->data->data) : nullptr;
    if (!obj) {
        error_msg = "hua.package.json must be a JSON object: " + utf8_str(manifest_path);
        return false;
    }
    auto get_str = [&](const std::string& k) -> std::string {
        auto it = obj->find(k);
        if (it == obj->end() || !it->second) return {};
        if (const auto* s = std::get_if<std::string>(&it->second->data)) return *s;
        return {};
    };
    const std::string name = get_str("name");
    const std::string version = get_str("version");
    if (name.empty() || version.empty()) {
        error_msg = "hua.package.json requires non-empty name and version: " + utf8_str(manifest_path);
        return false;
    }
    if (visiting.contains(name)) {
        error_msg = "cyclic package dependency involving `" + name + "`";
        return false;
    }
    if (out.contains(name)) return true;

    visiting.insert(name);
    LockedPackage lp;
    lp.name = name;
    lp.version = version;
    const auto rel = canon.lexically_relative(root_dir);
    const auto rel_u8 = rel.generic_u8string();
    lp.path_rel = std::string(rel_u8.begin(), rel_u8.end());
    if (lp.path_rel.empty()) lp.path_rel = ".";
    if (!hash_package_dir(canon, lp.sha256)) {
        error_msg = "failed to hash package directory: " + utf8_str(canon);
        return false;
    }

    for (const char* deps_key : {"deps", "dependencies"}) {
        if (auto it = obj->find(deps_key); it != obj->end() && it->second) {
            if (const auto* deps_obj = std::get_if<JsonData::Object>(&it->second->data)) {
                for (const auto& [dep_name, dep_val] : *deps_obj) {
                    std::string dep_path;
                    if (dep_val) {
                        if (const auto* s = std::get_if<std::string>(&dep_val->data)) {
                            dep_path = *s;
                        } else if (const auto* dobj = std::get_if<JsonData::Object>(&dep_val->data)) {
                            if (auto pit = dobj->find("path"); pit != dobj->end() && pit->second) {
                                if (const auto* ps = std::get_if<std::string>(&pit->second->data)) dep_path = *ps;
                            }
                        }
                    }
                    if (dep_path.empty()) {
                        error_msg = "dependency `" + dep_name + "` in `" + name + "` has no local path";
                        return false;
                    }
                    lp.deps[dep_name] = dep_path;
                    const auto dep_dir = canon / std::filesystem::path(std::u8string(dep_path.begin(), dep_path.end()));
                    if (!collect_packages(root_dir, dep_dir, out, visiting, error_msg)) return false;
                }
            }
        }
    }
    visiting.erase(name);
    out.emplace(lp.name, std::move(lp));
    return true;
}

std::string render_lockfile(const std::map<std::string, LockedPackage>& pkgs) {
    std::ostringstream os;
    os << "{\n  \"schema\": \"hua.lock.v1\",\n  \"packages\": {\n";
    std::size_t idx = 0;
    for (const auto& [name, lp] : pkgs) {
        os << "    \"" << json_escape(name) << "\": {\n"
           << "      \"version\": \"" << json_escape(lp.version) << "\",\n"
           << "      \"path\": \"" << json_escape(lp.path_rel) << "\",\n"
           << "      \"sha256\": \"" << lp.sha256 << "\"\n"
           << "    }" << (++idx < pkgs.size() ? "," : "") << "\n";
    }
    os << "  }\n}\n";
    return os.str();
}

} // namespace

int pkg_lock_command(const std::filesystem::path& project_dir, std::ostream& out, std::ostream& err) {
    std::error_code ec;
    const auto root = std::filesystem::weakly_canonical(project_dir, ec);
    if (ec) {
        err << "error[E0001]: cannot access package directory: " << utf8_str(project_dir) << '\n';
        return 1;
    }
    std::map<std::string, LockedPackage> pkgs;
    std::set<std::string> visiting;
    std::string error_msg;
    if (!collect_packages(root, root, pkgs, visiting, error_msg)) {
        err << "error[E0001]: " << error_msg << '\n';
        return 1;
    }
    const auto lock_path = root / "hua.lock";
    const auto content = render_lockfile(pkgs);
    std::ofstream ofs(lock_path, std::ios::binary | std::ios::trunc);
    if (!ofs || !(ofs << content)) {
        err << "error[E0001]: cannot write " << utf8_str(lock_path) << '\n';
        return 1;
    }
    out << "Locked " << pkgs.size() << " package(s) to " << utf8_str(lock_path) << '\n';
    return 0;
}

int pkg_check_command(const std::filesystem::path& project_dir, std::ostream& out, std::ostream& err) {
    std::error_code ec;
    const auto root = std::filesystem::weakly_canonical(project_dir, ec);
    if (ec) {
        err << "error[E0001]: cannot access package directory: " << utf8_str(project_dir) << '\n';
        return 1;
    }
    const auto lock_path = root / "hua.lock";
    std::string lock_text;
    if (!read_file_text(lock_path, lock_text)) {
        err << "error[E0001]: missing hua.lock (run `hua pkg lock` first)\n";
        return 1;
    }
    std::map<std::string, LockedPackage> current;
    std::set<std::string> visiting;
    std::string error_msg;
    if (!collect_packages(root, root, current, visiting, error_msg)) {
        err << "error[E0001]: " << error_msg << '\n';
        return 1;
    }
    const std::string expected = render_lockfile(current);
    if (lock_text != expected) {
        err << "error[E0001]: hua.lock integrity mismatch (package files or versions changed since lock)\n";
        return 1;
    }
    out << "OK (" << current.size() << " package(s) verified)\n";
    return 0;
}

} // namespace hua
