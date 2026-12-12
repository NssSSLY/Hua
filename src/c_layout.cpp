#include "hua/c_layout.hpp"
#include "hua/ast.hpp"
#include "hua/gc.hpp"
#include <bit>
#include <charconv>
#include <cmath>
#include <cstring>
#include <functional>
#include <set>

namespace hua {

namespace {

constexpr std::uint64_t FNV_OFFSET = 14695981039346656037ULL;
constexpr std::uint64_t FNV_PRIME = 1099511628211ULL;

void hash_byte(std::uint64_t& h, std::uint8_t b) {
    h ^= static_cast<std::uint64_t>(b);
    h *= FNV_PRIME;
}

void hash_u64(std::uint64_t& h, std::uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        hash_byte(h, static_cast<std::uint8_t>((v >> (i * 8)) & 0xFFu));
    }
}

std::size_t align_up(std::size_t offset, std::size_t align) {
    if (align <= 1) return offset;
    const std::size_t rem = offset % align;
    return rem == 0 ? offset : (offset + (align - rem));
}

bool parse_fixed_array_type(std::string_view t, std::size_t& out_count, std::string& out_elem) {
    if (!t.starts_with('[') || t.starts_with("[]")) return false;
    auto close = t.find(']');
    if (close == std::string_view::npos || close < 2) return false;
    std::size_t count = 0;
    auto [end, ec] = std::from_chars(t.data() + 1, t.data() + close, count);
    if (ec != std::errc{} || end != t.data() + close || count == 0 || count > 1000000) return false;
    out_count = count;
    out_elem = std::string(t.substr(close + 1));
    return !out_elem.empty();
}

struct ScalarCSpec {
    char category{}; // 'b'=bool, 'i'=signed int, 'u'=unsigned int, 'f'=IEEE-754 float
    std::size_t width{};
};

std::optional<ScalarCSpec> c_scalar_spec(std::string_view t) {
    if (t == "bool") return ScalarCSpec{'b', 1};
    if (t == "i8") return ScalarCSpec{'i', 1};
    if (t == "u8" || t == "byte") return ScalarCSpec{'u', 1};
    if (t == "i16") return ScalarCSpec{'i', 2};
    if (t == "u16") return ScalarCSpec{'u', 2};
    if (t == "i32") return ScalarCSpec{'i', 4};
    if (t == "u32") return ScalarCSpec{'u', 4};
    if (t == "i64" || t == "int" || t == "isize") return ScalarCSpec{'i', 8};
    if (t == "u64" || t == "usize") return ScalarCSpec{'u', 8};
    if (t == "f32") return ScalarCSpec{'f', 4};
    if (t == "f64" || t == "float") return ScalarCSpec{'f', 8};
    return std::nullopt;
}

void hash_c_type(std::uint64_t& h,
                 std::size_t base_offset,
                 const std::string& type,
                 const CStructLayout* nested) {
    if (nested && !type.starts_with('[')) {
        hash_byte(h, '{');
        hash_u64(h, nested->size);
        hash_u64(h, nested->align);
        hash_u64(h, base_offset);
        for (const auto& f : nested->fields) {
            hash_c_type(h, base_offset + f.offset, f.type, f.nested.get());
        }
        hash_byte(h, '}');
        return;
    }
    std::size_t arr_n = 0;
    std::string arr_elem;
    if (parse_fixed_array_type(type, arr_n, arr_elem)) {
        hash_byte(h, 'a');
        hash_u64(h, arr_n);
        hash_u64(h, base_offset);
        // Retain the leaf record even through multiple fixed dimensions.
        hash_c_type(h, base_offset, arr_elem, nested);
        return;
    }
    if (auto sc = c_scalar_spec(type)) {
        hash_byte(h, static_cast<std::uint8_t>(sc->category));
        hash_u64(h, sc->width);
        hash_u64(h, base_offset);
    }
}

std::optional<Value> read_record_field_value(const Value& rec, const std::string& field_name) {
    if (const auto* pr = cget_if<PlainRecord>(&rec.data)) {
        return plain_record_field(*pr, field_name);
    }
    if (const auto* sv = hua::get_if<StructValue>(&rec.data)) {
        if (!sv->data) return std::nullopt;
        auto it = std::as_const(sv->data->fields).find(field_name);
        if (it != std::as_const(sv->data->fields).end()) return it->second;
    }
    return std::nullopt;
}

std::shared_ptr<const RecordLayout> record_shape_of_value(const Value& rec) {
    if (const auto* pr = cget_if<PlainRecord>(&rec.data)) {
        return pr->layout ? pr->layout->shape : nullptr;
    }
    if (const auto* sv = hua::get_if<StructValue>(&rec.data)) {
        return sv->data ? sv->data->fields.retain_layout() : nullptr;
    }
    return nullptr;
}

bool pack_field_value(const Value& val,
                      const std::string& type,
                      const CStructLayout* nested, std::size_t width,
                      std::uint8_t* dst,
                      std::string& err_out) {
    if (nested && !type.starts_with('[')) {
        return pack_c_struct_bytes(val, nested->layout_hash, dst, nested->size, err_out);
    }
    std::size_t arr_n = 0;
    std::string arr_elem;
    if (parse_fixed_array_type(type, arr_n, arr_elem)) {
        const auto* sv = cget_if<SliceValue>(&val.data);
        if (!sv || !sv->fixed || sv->length != arr_n) {
            err_out = "fixed array field length mismatch while packing @repr(C) struct";
            return false;
        }
        const auto elem_stride = width / arr_n;
        for (std::size_t i = 0; i < arr_n; ++i) {
            Value elem = sequence_copy_source(*sv, i);
            if (!pack_field_value(elem, arr_elem, nested, elem_stride, dst + i * elem_stride, err_out))
                return false;
        }
        return true;
    }
    auto sc = c_scalar_spec(type);
    if (!sc) {
        err_out = "unsupported field type `" + type + "` in @repr(C) struct";
        return false;
    }
    if (sc->category == 'b') {
        const auto* bv = hua::get_if<bool>(&val.data);
        if (!bv) { err_out = "expected bool field"; return false; }
        dst[0] = *bv ? 1u : 0u;
        return true;
    }
    if (sc->category == 'f') {
        double d = 0.0;
        if (const auto* dv = hua::get_if<double>(&val.data)) d = *dv;
        else if (const auto* nv = hua::get_if<NumericValue>(&val.data)) {
            if (const auto* nd = hua::get_if<double>(&nv->number)) d = *nd;
            else { err_out = "expected float field"; return false; }
        } else { err_out = "expected float field"; return false; }
        if (sc->width == 4) {
            float f = static_cast<float>(d);
            std::memcpy(dst, &f, 4);
        } else {
            std::memcpy(dst, &d, 8);
        }
        return true;
    }
    std::uint64_t bits = 0;
    if (const auto* iv = hua::get_if<std::int64_t>(&val.data)) {
        bits = std::bit_cast<std::uint64_t>(*iv);
    } else if (const auto* nv = hua::get_if<NumericValue>(&val.data)) {
        if (const auto* ni = hua::get_if<std::int64_t>(&nv->number)) bits = std::bit_cast<std::uint64_t>(*ni);
        else if (const auto* nu = hua::get_if<std::uint64_t>(&nv->number)) bits = *nu;
        else { err_out = "expected integer field"; return false; }
    } else {
        err_out = "expected integer field";
        return false;
    }
    for (std::size_t i = 0; i < sc->width; ++i) {
        dst[i] = static_cast<std::uint8_t>((bits >> (i * 8)) & 0xFFu);
    }
    return true;
}

std::optional<Value> unpack_field_value(const Value& proto_val,
                                        const std::string& type,
                                        const CStructLayout* nested, std::size_t width,
                                        const std::uint8_t* src,
                                        std::string& err_code,
                                        std::string& err_msg) {
    if (nested && !type.starts_with('[')) {
        return unpack_c_struct_bytes(proto_val, nested->layout_hash, src, nested->size, err_code, err_msg);
    }
    std::size_t arr_n = 0;
    std::string arr_elem;
    if (parse_fixed_array_type(type, arr_n, arr_elem)) {
        const auto* proto_sv = cget_if<SliceValue>(&proto_val.data);
        if (!proto_sv || !proto_sv->fixed || proto_sv->length != arr_n) {
            err_code = "InvalidPrototype";
            err_msg = "prototype fixed array mismatch for `" + type + "`";
            return std::nullopt;
        }
        Value elem_proto = sequence_copy_source(*proto_sv, 0);
        const auto elem_stride = width / arr_n;
        auto vec = managed<std::vector<Value>>();
        vec->reserve(arr_n);
        for (std::size_t i = 0; i < arr_n; ++i) {
            auto item = unpack_field_value(elem_proto, arr_elem, nested, elem_stride,
                                           src + i * elem_stride, err_code, err_msg);
            if (!item) return std::nullopt;
            vec->push_back(std::move(*item));
        }
        SliceValue temp(vec, 0, arr_n, true, arr_elem);
        return Value(fixed_array(std::move(temp), arr_elem, {}, false));
    }
    auto sc = c_scalar_spec(type);
    if (!sc) {
        err_code = "UnsupportedType";
        err_msg = "unsupported @repr(C) field type `" + type + "`";
        return std::nullopt;
    }
    if (sc->category == 'b') {
        return Value(src[0] != 0);
    }
    if (sc->category == 'f') {
        double d = 0.0;
        if (sc->width == 4) {
            float f = 0.0f;
            std::memcpy(&f, src, 4);
            d = static_cast<double>(f);
        } else {
            std::memcpy(&d, src, 8);
        }
        if (!std::isfinite(d)) {
            err_code = "NonFiniteFloat";
            err_msg = "C struct contains NaN or Inf float value";
            return std::nullopt;
        }
        if (type == "float") return Value(d);
        return convert_numeric(Value(d), type, {}, true);
    }
    std::uint64_t bits = 0;
    for (std::size_t i = 0; i < sc->width; ++i) {
        bits |= static_cast<std::uint64_t>(src[i]) << (i * 8);
    }
    if (sc->category == 'u') {
        return convert_numeric(Value(NumericValue{"u64", bits}), type, {}, true);
    }
    if (sc->width < 8 && (bits & (std::uint64_t{1} << (sc->width * 8 - 1)))) {
        bits |= (~std::uint64_t{0}) << (sc->width * 8);
    }
    std::int64_t signed_val = std::bit_cast<std::int64_t>(bits);
    if (type == "int") return Value(signed_val);
    return convert_numeric(Value(signed_val), type, {}, true);
}

Value make_cstruct_err(const std::string& code, const std::string& msg) {
    auto ed = std::make_shared<ErrorData>();
    ed->domain = "cstruct";
    ed->code = code;
    ed->message = msg;
    ed->native_domain = "c_abi";
    ResultValue r;
    r.ok = false;
    r.payload = result_box(Value(ErrorValue{std::move(ed)}));
    r.error_type = "std.error.Value";
    r.writable = true;
    return Value(std::move(r));
}

} // namespace

std::optional<CTypeMetrics> compute_c_type_metrics(const std::string& type,
                                                   CStructLookup lookup,
                                                   void* user_data) {
    if (auto sc = c_scalar_spec(type)) {
        return CTypeMetrics{sc->width, sc->width, nullptr};
    }
    std::size_t arr_n = 0;
    std::string arr_elem;
    if (parse_fixed_array_type(type, arr_n, arr_elem)) {
        auto inner = compute_c_type_metrics(arr_elem, lookup, user_data);
        if (!inner || inner->size == 0 || arr_n > (64 * 1024 * 1024) / inner->size) return std::nullopt;
        return CTypeMetrics{arr_n * inner->size, inner->align, inner->nested};
    }
    if (lookup) {
        if (const CStructLayout* st = lookup(type, user_data)) {
            // Wrap non-owning lookup copy into shared_ptr for field metadata
            return CTypeMetrics{st->size, st->align, std::make_shared<const CStructLayout>(*st)};
        }
    }
    return std::nullopt;
}

std::shared_ptr<const CStructLayout> compute_c_struct_layout(
    const std::string& nominal_name,
    const std::vector<std::pair<std::string, std::string>>& declared_fields,
    CStructLookup lookup,
    void* user_data,
    std::string* err_reason) {
    if (declared_fields.empty()) {
        if (err_reason) *err_reason = "@repr(C) struct cannot have zero fields";
        return nullptr;
    }
    auto layout = std::make_shared<CStructLayout>();
    layout->nominal_name = nominal_name;
    std::size_t cursor = 0;
    std::size_t max_align = 1;

    for (const auto& [fname, ftype] : declared_fields) {
        auto m = compute_c_type_metrics(ftype, lookup, user_data);
        if (!m) {
            if (err_reason) {
                *err_reason = "field `" + fname + "` of type `" + ftype +
                              "` is not C-layout compatible (require fixed-width scalar, fixed array, or nested @repr(C) struct)";
            }
            return nullptr;
        }
        cursor = align_up(cursor, m->align);
        if (cursor > 64 * 1024 * 1024 || m->size > 64 * 1024 * 1024 - cursor) {
            if (err_reason) *err_reason = "@repr(C) struct exceeds 64 MiB size limit";
            return nullptr;
        }
        CStructField f;
        f.name = fname;
        f.type = ftype;
        f.offset = cursor;
        f.size = m->size;
        f.align = m->align;
        f.nested = std::move(m->nested);
        layout->fields.push_back(std::move(f));
        cursor += m->size;
        if (m->align > max_align) max_align = m->align;
    }

    layout->align = max_align;
    layout->size = align_up(cursor, max_align);

    std::uint64_t h = FNV_OFFSET;
    for (const auto& f : layout->fields) {
        hash_c_type(h, f.offset, f.type, f.nested.get());
    }
    hash_u64(h, layout->size);
    hash_u64(h, layout->align);
    if (h == 0) h = 1;
    layout->layout_hash = h;
    return layout;
}

std::unordered_map<std::string, std::shared_ptr<const CStructLayout>>
validate_and_compute_model_c_layouts(const std::unordered_map<std::string, const Node*>& structures) {
    std::unordered_map<std::string, std::shared_ptr<const CStructLayout>> computed;
    std::set<std::string> visiting;

    std::function<const CStructLayout*(const std::string&)> resolve_one =
        [&](const std::string& name) -> const CStructLayout* {
        if (auto it = computed.find(name); it != computed.end()) return it->second.get();
        auto sit = structures.find(name);
        if (sit == structures.end()) return nullptr;
        const Node* decl = sit->second;
        if (!decl || decl->text.find(" @repr=c") == std::string::npos) return nullptr;
        if (decl->text.find(" interface") != std::string::npos || decl->text.find(" enum") != std::string::npos) {
            throw Diagnostic("E3004", decl->span, "@repr(C) is only supported on plain struct declarations");
        }
        if (visiting.contains(name)) {
            throw Diagnostic("E3004", decl->span, "recursive @repr(C) struct `" + display_type(name) + "` has infinite size");
        }
        visiting.insert(name);
        std::vector<std::pair<std::string, std::string>> fields;
        fields.reserve(decl->children.size());
        for (const auto& f : decl->children) {
            if (f->kind != NodeKind::Field || f->children.empty()) continue;
            std::string ft = type_name(*f->children[0]);
            // Pre-resolve nested struct dependencies to catch cycles with accurate spans
            std::string leaf = ft;
            std::size_t dummy_n = 0;
            std::string inner;
            while (parse_fixed_array_type(leaf, dummy_n, inner)) leaf = inner;
            if (structures.contains(leaf)) {
                const Node* child_decl = structures.at(leaf);
                if (child_decl->text.find(" @repr=c") == std::string::npos) {
                    throw Diagnostic("E3004", f->span,
                                     "@repr(C) struct field `" + f->text + "` references non-@repr(C) type `" + display_type(leaf) + "`");
                }
                resolve_one(leaf);
            }
            fields.emplace_back(f->text, std::move(ft));
        }

        auto lookup_cb = +[](const std::string& tname, void* ud) -> const CStructLayout* {
            auto* fn = static_cast<std::function<const CStructLayout*(const std::string&)>*>(ud);
            return (*fn)(tname);
        };
        std::string reason;
        auto layout = compute_c_struct_layout(name, fields, lookup_cb, &resolve_one, &reason);
        visiting.erase(name);
        if (!layout) {
            throw Diagnostic("E3004", decl->span, reason);
        }
        auto [ins, _] = computed.emplace(name, std::move(layout));
        return ins->second.get();
    };

    for (const auto& [name, decl] : structures) {
        if (decl && decl->text.find(" @repr=c") != std::string::npos) {
            resolve_one(name);
        }
    }
    return computed;
}

std::shared_ptr<const CStructLayout> c_layout_of_value(const Value& v) {
    auto shape = record_shape_of_value(v);
    if (!shape || !shape->repr_c) return nullptr;
    {
        std::lock_guard lock(shape->plain_mutex);
        if (shape->c_layout_cache) return shape->c_layout_cache;
    }

    std::unordered_map<std::string, std::shared_ptr<const CStructLayout>> nested_map;
    std::vector<std::pair<std::string, std::string>> fields;
    fields.reserve(shape->declared_fields.size());

    for (const auto& fname : shape->declared_fields) {
        auto ait = shape->annotations.find(fname);
        if (ait == shape->annotations.end()) return nullptr;
        const std::string& ftype = ait->second;
        fields.emplace_back(fname, ftype);

        auto fval = read_record_field_value(v, fname);
        if (!fval) return nullptr;
        // Check if field or fixed-array element is a nested @repr(C) struct
        if (auto child_c = c_layout_of_value(*fval)) {
            nested_map.emplace(ftype, std::move(child_c));
        } else if (const auto* sv = cget_if<SliceValue>(&fval->data); sv && sv->fixed && sv->length > 0) {
            std::string leaf = ftype;
            std::size_t n = 0;
            std::string inner;
            Value cur = *fval;
            while (parse_fixed_array_type(leaf, n, inner)) {
                const auto* cur_sv = cget_if<SliceValue>(&cur.data);
                if (!cur_sv || cur_sv->length == 0) break;
                cur = sequence_copy_source(*cur_sv, 0);
                leaf = inner;
            }
            if (auto elem_c = c_layout_of_value(cur)) {
                nested_map.emplace(leaf, std::move(elem_c));
            }
        }
    }

    auto lookup_cb = +[](const std::string& tname, void* ud) -> const CStructLayout* {
        const auto* mp = static_cast<const std::unordered_map<std::string, std::shared_ptr<const CStructLayout>>*>(ud);
        auto it = mp->find(tname);
        return it == mp->end() ? nullptr : it->second.get();
    };
    auto computed = compute_c_struct_layout(shape->nominal_name, fields, lookup_cb, &nested_map, nullptr);
    if (!computed) return nullptr;
    {
        std::lock_guard lock(shape->plain_mutex);
        if (!shape->c_layout_cache) shape->c_layout_cache = computed;
        return shape->c_layout_cache;
    }
}

bool pack_c_struct_bytes(const Value& v,
                         std::uint64_t expected_hash,
                         void* dst,
                         std::size_t dst_size,
                         std::string& err_out) {
    // Also support reading directly from a `CStruct` carrier value!
    std::uint64_t carrier_hash = 0;
    std::shared_ptr<const std::string> carrier_bytes;
    if (extract_cstruct_value(v, carrier_hash, carrier_bytes)) {
        if (expected_hash != 0 && carrier_hash != 0 && carrier_hash != expected_hash) {
            err_out = "CStruct layout hash mismatch between Hua and C/C++";
            return false;
        }
        if (!carrier_bytes || carrier_bytes->size() != dst_size) {
            err_out = "CStruct byte size mismatch";
            return false;
        }
        if (dst_size > 0) std::memcpy(dst, carrier_bytes->data(), dst_size);
        return true;
    }

    auto layout = c_layout_of_value(v);
    if (!layout) {
        err_out = "value is not a @repr(C) struct";
        return false;
    }
    if (expected_hash != 0 && layout->layout_hash != expected_hash) {
        err_out = "@repr(C) struct layout hash mismatch";
        return false;
    }
    if (dst_size != layout->size || (!dst && dst_size > 0)) {
        err_out = "@repr(C) struct size mismatch";
        return false;
    }
    auto* bytes = static_cast<std::uint8_t*>(dst);
    if (dst_size > 0) std::memset(bytes, 0, dst_size);
    for (const auto& f : layout->fields) {
        auto fval = read_record_field_value(v, f.name);
        if (!fval) {
            err_out = "missing @repr(C) struct field `" + f.name + "`";
            return false;
        }
        if (!pack_field_value(*fval, f.type, f.nested.get(), f.size, bytes + f.offset, err_out))
            return false;
    }
    return true;
}

std::optional<Value> unpack_c_struct_bytes(const Value& proto,
                                           std::uint64_t actual_hash,
                                           const void* src,
                                           std::size_t src_size,
                                           std::string& err_code,
                                           std::string& err_msg) {
    auto layout = c_layout_of_value(proto);
    auto shape = record_shape_of_value(proto);
    if (!layout || !shape) {
        err_code = "NotReprC";
        err_msg = "prototype is not a @repr(C) struct";
        return std::nullopt;
    }
    if (actual_hash != 0 && actual_hash != layout->layout_hash) {
        err_code = "LayoutHashMismatch";
        err_msg = "@repr(C) layout hash mismatch for `" + display_type(shape->nominal_name) + "`";
        return std::nullopt;
    }
    if (src_size != layout->size || (!src && src_size > 0)) {
        err_code = "SizeMismatch";
        err_msg = "@repr(C) byte length mismatch for `" + display_type(shape->nominal_name) +
                  "` (expected " + std::to_string(layout->size) + ", got " + std::to_string(src_size) + ")";
        return std::nullopt;
    }

    auto body = managed<StructData>();
    body->name = shape->nominal_name;
    body->fields = RecordFields(shape);
    const auto* bytes = static_cast<const std::uint8_t*>(src);

    for (const auto& f : layout->fields) {
        auto proto_f = read_record_field_value(proto, f.name);
        if (!proto_f) {
            err_code = "InvalidPrototype";
            err_msg = "missing field `" + f.name + "` on @repr(C) prototype";
            return std::nullopt;
        }
        auto unpacked = unpack_field_value(*proto_f, f.type, f.nested.get(), f.size,
                                           bytes + f.offset, err_code, err_msg);
        if (!unpacked) return std::nullopt;
        body->fields.emplace(f.name, std::move(*unpacked));
    }

    StructValue sv(std::move(body), true);
    PlainRecord plain;
    if (pack_plain_record(sv, plain)) {
        return Value(std::move(plain));
    }
    return Value(std::move(sv));
}

Value make_cstruct_value(std::uint64_t layout_hash, std::shared_ptr<const std::string> bytes) {
    static const auto carrier_layout = std::make_shared<const RecordLayout>(
        std::vector<std::string>{"bytes", "hash"},
        "CStruct",
        std::map<std::string, std::string>{{"bytes", "Bytes"}, {"hash", "u64"}},
        std::vector<std::string>{"hash", "bytes"},
        false);
    auto body = managed<StructData>();
    body->name = "CStruct";
    body->fields = RecordFields(carrier_layout);
    body->fields.emplace("hash", Value(NumericValue{"u64", layout_hash}));
    body->fields.emplace("bytes", Value(BytesValue{std::move(bytes)}));
    return Value(StructValue(std::move(body), true));
}

bool extract_cstruct_value(const Value& v, std::uint64_t& out_hash, std::shared_ptr<const std::string>& out_bytes) {
    const auto* sv = hua::get_if<StructValue>(&v.data);
    if (!sv || !sv->data || sv->data->name != "CStruct") return false;
    auto hit = std::as_const(sv->data->fields).find("hash");
    auto bit = std::as_const(sv->data->fields).find("bytes");
    if (hit == std::as_const(sv->data->fields).end() || bit == std::as_const(sv->data->fields).end()) return false;
    const auto* nv = hua::get_if<NumericValue>(&hit->second.data);
    const auto* u64p = nv ? hua::get_if<std::uint64_t>(&nv->number) : nullptr;
    const auto* bv = hua::get_if<BytesValue>(&bit->second.data);
    if (!u64p || !bv || !bv->data) return false;
    out_hash = *u64p;
    out_bytes = bv->data;
    return true;
}

Value builtin_cstruct_pack(const Value& val, const SourceSpan& span) {
    auto layout = c_layout_of_value(val);
    if (!layout) runtime_error(span, "cstruct_pack requires a @repr(C) struct value", "E4003");
    auto buf = std::make_shared<std::string>(layout->size, '\0');
    std::string err;
    if (!pack_c_struct_bytes(val, layout->layout_hash, buf->data(), buf->size(), err)) {
        runtime_error(span, err, "E4003");
    }
    return make_cstruct_value(layout->layout_hash, std::move(buf));
}

Value builtin_cstruct_bytes(const Value& val, const SourceSpan& span) {
    std::uint64_t h = 0;
    std::shared_ptr<const std::string> b;
    if (extract_cstruct_value(val, h, b)) {
        return Value(BytesValue{std::move(b)});
    }
    auto layout = c_layout_of_value(val);
    if (!layout) runtime_error(span, "cstruct_bytes requires a @repr(C) struct or CStruct value", "E4003");
    auto buf = std::make_shared<std::string>(layout->size, '\0');
    std::string err;
    if (!pack_c_struct_bytes(val, layout->layout_hash, buf->data(), buf->size(), err)) {
        runtime_error(span, err, "E4003");
    }
    return Value(BytesValue{std::move(buf)});
}

Value builtin_cstruct_unpack(const Value& proto, const Value& raw, const SourceSpan&) {
    std::uint64_t actual_hash = 0;
    std::shared_ptr<const std::string> bytes;
    if (!extract_cstruct_value(raw, actual_hash, bytes)) {
        if (const auto* bv = hua::get_if<BytesValue>(&raw.data); bv && bv->data) {
            bytes = bv->data;
        } else {
            return make_cstruct_err("TypeMismatch", "cstruct_unpack expects CStruct or Bytes");
        }
    }
    std::string err_code, err_msg;
    auto unpacked = unpack_c_struct_bytes(proto, actual_hash, bytes->data(), bytes->size(), err_code, err_msg);
    if (!unpacked) {
        return make_cstruct_err(err_code, err_msg);
    }
    ResultValue r;
    r.ok = true;
    r.payload = result_box(std::move(*unpacked));
    r.success_type = value_type(proto);
    r.error_type = "std.error.Value";
    r.writable = true;
    return Value(std::move(r));
}

} // namespace hua
