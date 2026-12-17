#include "hua/lowering.hpp"
#include "hua/concurrency_lowering.hpp"
#include "hua/value.hpp"
#include "hua/stdlib.hpp"
#include <functional>
#include <map>
#include <set>
namespace hua {
namespace {
using N = NodeKind;
NodePtr clone(const Node &n) {
  auto out = std::make_unique<Node>(n.kind, n.span, n.text);
  for (const auto &c : n.children)
    out->add(clone(*c));
  return out;
}
[[noreturn]] void fail(const Node &n, const std::string &message) {
  throw Diagnostic("E3010", n.span, message);
}
std::string path(const Node &n) {
  if (n.kind == N::Name)
    return n.text;
  if (n.kind == N::Member)
    return path(*n.children[0]) + "." + n.text;
  return {};
}
struct Lower {
  Node &program;
  std::size_t serial{};
  explicit Lower(Node &root) : program(root) {}
  std::map<std::string, const Node *> templates;
  std::map<std::string, const Node *> fn_returns;
  std::map<std::string, std::string> instances;
  std::vector<NodePtr> generated;
  std::vector<std::map<std::string, NodePtr>> var_types;
  std::vector<std::map<std::string, std::string>> names, types;
  std::set<std::string> recursive_async;

  // Shared across instances. Local bindings still take precedence.
  std::map<std::string, NodePtr> signatures;
  std::map<std::string, NodePtr> struct_shapes;

  const Node *lookup_var_type(const std::string &name) const {
    for (auto it = var_types.rbegin(); it != var_types.rend(); ++it)
      if (auto f = it->find(name); f != it->end())
        return f->second.get();
    if (auto f = signatures.find(name); f != signatures.end())
      return f->second.get();
    return nullptr;
  }

  // Only annotated, single-result signatures provide evidence. Keep function
  // values in the same lexical scopes as ordinary bindings (including lambdas).
  void bind_signature(const Node &fn) {
    if (templates.empty() || var_types.empty() ||
        fn.text.find(" async") != std::string::npos)
      return;
    auto type = std::make_unique<Node>(N::GenericType, fn.span, "fn");
    for (const auto &c : fn.children) {
      if (c->kind == N::Parameter) {
        if (c->children.empty() || c->children[0]->kind == N::MutableType ||
            c->text.ends_with(" mut"))
          return;
        type->add(clone(*c->children[0]));
      } else if (c->kind == N::ReturnTypes && c->children.size() == 1) {
        type->add(clone(*c->children[0]));
        auto &bindings = var_types.size() == 1 ? signatures : var_types.back();
        bindings[declared_name(fn)] = std::move(type);
        return;
      }
    }
  }

  NodePtr infer_expr_type(const Node &e) const {
    switch (e.kind) {
    case N::Integer:
      return std::make_unique<Node>(N::TypeName, e.span, "int");
    case N::Float:
      return std::make_unique<Node>(N::TypeName, e.span, "float");
    case N::String:
      return std::make_unique<Node>(N::TypeName, e.span, "string");
    case N::Boolean:
      return std::make_unique<Node>(N::TypeName, e.span, "bool");
    case N::StructLiteral:
      return std::make_unique<Node>(N::TypeName, e.span, e.text);
    case N::MapLiteral:
    case N::ListLiteral:
      return e.children.empty() ? nullptr : clone(*e.children[0]);
    case N::Array: {
      if (e.children.empty())
        return nullptr;
      auto elem = infer_expr_type(*e.children[0]);
      if (!elem)
        return nullptr;
      auto slice = std::make_unique<Node>(N::SliceType, e.span);
      slice->add(std::move(elem));
      return slice;
    }
    case N::Name:
      if (const auto *t = lookup_var_type(e.text))
        return clone(*t);
      return nullptr;
    case N::Call: {
      if (e.children.empty() || e.children[0]->kind != N::Name)
        return nullptr;
      auto callee = std::string_view(e.children[0]->text);
      if (callee.starts_with("$core$"))
        callee.remove_prefix(6);
      if (callee == "int" || callee == "float" || callee == "bool" ||
          callee == "byte" || callee == "i8" || callee == "i16" ||
          callee == "i32" || callee == "i64" || callee == "u8" ||
          callee == "u16" || callee == "u32" || callee == "u64" ||
          callee == "f32" || callee == "f64" || callee == "isize" ||
          callee == "usize")
        return std::make_unique<Node>(N::TypeName, e.span, std::string(callee));
      if (callee == "str")
        return std::make_unique<Node>(N::TypeName, e.span, "string");
      // Only closed Result signatures provide evidence. Dynamic signatures
      // and compound payloads still need an annotation or explicit arguments.
      if (auto f = standard_function(callee)) {
        const auto &parts = type_arguments(f->result, "Result");
        if (parts.size() == 2 && (parts[1] == "string" || parts[1] == "std.error.Value") &&
            !parts[0].empty() && parts[0].find_first_of("[]<>?.") == std::string::npos) {
          auto result = std::make_unique<Node>(N::GenericType, e.span, "Result");
          for (const auto &part : parts)
            result->add(std::make_unique<Node>(N::TypeName, e.span, part));
          return result;
        }
      }
      if (auto f = lookup_var_type(e.children[0]->text); f && f->kind == N::GenericType &&
          f->text == "fn" && !f->children.empty())
        return clone(*f->children.back());
      if (auto f = fn_returns.find(e.children[0]->text); f != fn_returns.end() && f->second)
        return clone(*f->second);
      return nullptr;
    }
    default:
      return nullptr;
    }
  }

  bool unify_type(const Node &param_in, const Node &arg,
                         const std::set<std::string> &tparams,
                         std::map<std::string, NodePtr> &bound) {
    const Node &param =
        param_in.kind == N::MutableType && !param_in.children.empty()
            ? *param_in.children[0]
            : param_in;
    if (param.kind == N::TypeName && tparams.contains(param.text)) {
      if (auto f = bound.find(param.text); f != bound.end())
        return type_name(*f->second) == type_name(arg);
      bound[param.text] = clone(arg);
      return true;
    }
    if (param.kind == N::GenericType && arg.kind == N::TypeName) {
      auto shape = struct_shapes.find(arg.text);
      if (shape != struct_shapes.end() && shape->second->text == param.text)
        return unify_type(param, *shape->second, tparams, bound);
    }
    if (param.kind == N::SliceType &&
        (arg.kind == N::SliceType || arg.kind == N::ArrayType) &&
        !param.children.empty() && !arg.children.empty())
      return unify_type(*param.children[0], *arg.children[0], tparams, bound);
    if (param.kind == N::OptionalType && !param.children.empty()) {
      if (arg.kind == N::OptionalType && !arg.children.empty())
        return unify_type(*param.children[0], *arg.children[0], tparams, bound);
      return unify_type(*param.children[0], arg, tparams, bound);
    }
    if (param.kind == N::GenericType && arg.kind == N::GenericType &&
        param.text == "Result" && arg.text == "Result" &&
        param.children.size() == 2 && arg.children.size() == 1) {
      Node default_error(N::TypeName, arg.span, "string");
      return unify_type(*param.children[0], *arg.children[0], tparams, bound) &&
             unify_type(*param.children[1], default_error, tparams, bound);
    }
    if (param.kind == N::GenericType && arg.kind == N::GenericType &&
        param.text == arg.text && param.children.size() == arg.children.size()) {
      for (std::size_t i = 0; i < param.children.size(); ++i)
        if (!unify_type(*param.children[i], *arg.children[i], tparams, bound))
          return false;
      return true;
    }
    return true;
  }
  std::string unique(const std::string &name) {
    return "$local" + std::to_string(++serial) + "$" + name;
  }
  std::string resolve(const std::string &name, const auto &scopes) {
    for (auto i = scopes.rbegin(); i != scopes.rend(); ++i)
      if (auto f = i->find(name); f != i->end())
        return f->second;
    return name;
  }
  std::string instantiate(const Node &site, const std::string &name,
                          const std::vector<const Node *> &args) {
    auto found = templates.find(name);
    if (found == templates.end())
      fail(site, "unknown user generic `" + name + "`");
    auto &parameters = *found->second->children[0];
    if (parameters.children.size() != args.size())
      fail(site, "generic type argument count mismatch");
    std::string key = name + "<";
    for (auto arg : args)
      key += type_name(*arg) + ",";
    key += '>';
    if (auto f = instances.find(key); f != instances.end())
      return f->second;
    if (instances.size() >= 1024)
      fail(site, "generic instantiation limit exceeded (1024)");
    auto result = "$generic" + std::to_string(instances.size()) + "$" + name;
    instances[key] = result;
    if (found->second->kind == N::Struct) {
      auto shape = std::make_unique<Node>(N::GenericType, site.span, name);
      for (const auto *arg : args)
        shape->add(clone(*arg));
      struct_shapes.emplace(result, std::move(shape));
    }
    auto instance = clone(*found->second);
    instance->children.erase(instance->children.begin());
    instance->text = result + found->second->text.substr(name.size());
    std::function<void(Node &)> substitute = [&](Node &n) {
      for (std::size_t i = 0; i < args.size(); ++i)
        if (n.text == parameters.children[i]->text) {
          if (n.kind == N::TypeName) {
            auto copy = clone(*args[i]);
            n.kind = copy->kind;
            n.text = copy->text;
            n.children = std::move(copy->children);
            break;
          }
          if (n.kind == N::StructLiteral || n.kind == N::Name)
            n.text = type_name(*args[i]);
        }
      for (auto &c : n.children)
        substitute(*c);
    };
    substitute(*instance);
    if (instance->kind == N::Function) {
      for (const auto &c : instance->children)
        if (c->kind == N::ReturnTypes && c->children.size() == 1)
          fn_returns[result] = c->children[0].get();
    }
    auto saved_vars = std::move(var_types);
    var_types.clear();
    if (!saved_vars.empty()) {
      var_types.emplace_back();
      for (const auto &[k, v] : saved_vars.front())
        var_types.back()[k] = v ? clone(*v) : nullptr;
    }
    specialize(*instance);
    var_types = std::move(saved_vars);
    generated.push_back(std::move(instance));
    return result;
  }
  void specialize(Node &n) {
    if (n.kind == N::Program || n.kind == N::Block) {
      var_types.emplace_back();
      for (auto &c : n.children)
        specialize(*c);
      var_types.pop_back();
      return;
    }
    if (n.kind == N::Function) {
      if (var_types.size() > 1)
        bind_signature(n);
      var_types.emplace_back();
      for (auto &c : n.children) {
        if (c->kind == N::Parameter && !c->children.empty()) {
          specialize(*c);
          const Node &pt =
              c->children[0]->kind == N::MutableType && !c->children[0]->children.empty()
                  ? *c->children[0]->children[0]
                  : *c->children[0];
          var_types.back()[declared_name(*c)] = clone(pt);
        } else {
          specialize(*c);
        }
      }
      var_types.pop_back();
      return;
    }
    for (auto &c : n.children)
      specialize(*c);
    if ((n.kind == N::Let || n.kind == N::Var || n.kind == N::Const) &&
        !var_types.empty()) {
      NodePtr vt;
      if (n.children.size() >= 2)
        vt = clone(*n.children[0]);
      else if (n.children.size() == 1)
        vt = infer_expr_type(*n.children[0]);
      var_types.back()[declared_name(n)] = std::move(vt);
    }
    if (n.kind == N::GenericType && templates.contains(n.text)) {
      std::vector<const Node *> args;
      for (const auto &c : n.children)
        args.push_back(c.get());
      n.text = instantiate(n, n.text, args);
      n.kind = N::TypeName;
      n.children.clear();
    } else if (n.kind == N::Specialize) {
      auto name = path(*n.children[0]);
      std::vector<const Node *> args;
      for (std::size_t i = 1; i < n.children.size(); ++i)
        args.push_back(n.children[i].get());
      n.text = instantiate(n, name, args);
      n.kind = N::Name;
      n.children.clear();
    } else if (n.kind == N::Call && !n.children.empty() &&
               n.children[0]->kind == N::Name &&
               templates.contains(n.children[0]->text)) {
      const auto callee = n.children[0]->text;
      // A local binding hides a same-named template even without type evidence.
      for (auto it = var_types.rbegin(); it != var_types.rend(); ++it)
        if (it->contains(callee))
          return;
      const auto *tpl = templates.at(callee);
      if (tpl->kind == N::Function) {
        const auto &gp = *tpl->children[0];
        std::set<std::string> tparams;
        std::vector<std::string> ordered;
        for (const auto &p : gp.children) {
          tparams.insert(p->text);
          ordered.push_back(p->text);
        }
        std::vector<const Node *> fparams;
        for (std::size_t i = 1; i < tpl->children.size(); ++i)
          if (tpl->children[i]->kind == N::Parameter && !tpl->children[i]->children.empty())
            fparams.push_back(tpl->children[i].get());
        std::map<std::string, NodePtr> bound;
        const std::size_t arg_count = n.children.size() - 1;
        for (std::size_t i = 0; i < fparams.size() && i < arg_count; ++i) {
          if (auto arg_t = infer_expr_type(*n.children[i + 1])) {
            if (!unify_type(*fparams[i]->children[0], *arg_t, tparams, bound))
              fail(n, "conflicting inferred generic type arguments for `" + callee + "`");
          }
        }
        std::vector<const Node *> inferred;
        inferred.reserve(ordered.size());
        for (const auto &p : ordered) {
          auto f = bound.find(p);
          if (f == bound.end())
            fail(n, "cannot infer generic type argument `" + p + "` for `" + callee + "`; specify it explicitly");
          inferred.push_back(f->second.get());
        }
        n.children[0]->text = instantiate(n, callee, inferred);
      }
    } else if (n.kind == N::StructLiteral && !n.children.empty() &&
               n.children[0]->kind == N::TypeName) {
      n.text = n.children[0]->text;
      n.children.erase(n.children.begin());
    }
  }
  void lexical(Node &n, bool top = false, bool async_operand = false) {
    if (n.kind == N::Program || n.kind == N::Block) {
      names.emplace_back();
      types.emplace_back();
      std::set<std::string> declared;
      for (auto &c : n.children) {
        if (c->kind == N::Function || c->kind == N::Struct ||
            c->kind == N::Let || c->kind == N::Var || c->kind == N::Const) {
          auto name = declared_name(*c);
          if (!declared.insert(name).second)
            throw Diagnostic("E3002", c->span,
                             "duplicate declaration `" + name + "`");
        }
        lexical(*c, n.kind == N::Program);
      }
      names.pop_back();
      types.pop_back();
      return;
    }
    if (n.kind == N::For) {
      auto count = n.children.size() - 2;
      lexical(*n.children[count]);
      names.emplace_back();
      types.emplace_back();
      for (std::size_t i = 0; i < count; ++i)
        names.back()[n.children[i]->text] = n.children[i]->text;
      lexical(*n.children.back());
      names.pop_back();
      types.pop_back();
      return;
    }
    if (n.kind == N::MatchArm) {
      lexical(*n.children[0]);
      names.emplace_back();
      types.emplace_back();
      for (const auto &p : n.children[1]->children)
        names.back()[p->text] = p->text;
      if (n.children.size() == 4) lexical(*n.children[3]);
      lexical(*n.children[2]);
      names.pop_back();
      types.pop_back();
      return;
    }
    if (n.kind == N::Function) {
      auto old = declared_name(n);
      std::string async_alias, async_body;
      if (!top && old.starts_with("$async$")) {
        const auto separator = old.find('$', 7);
        if (separator != std::string::npos)
          async_alias = old.substr(separator + 1);
      }
      if (!top) {
        auto replacement = unique(old);
        names.back()[old] = replacement;
        n.text = replacement + n.text.substr(old.size());
      }
      names.emplace_back();
      types.emplace_back();
      if (!async_alias.empty()) {
        async_body = declared_name(n);
        names.back()[async_alias] = async_body;
        recursive_async.insert(async_body);
      }
      for (const auto &c : n.children)
        if (c->kind == N::Parameter)
          names.back()[declared_name(*c)] = declared_name(*c);
      for (auto &c : n.children)
        lexical(*c);
      if (!async_body.empty())
        recursive_async.erase(async_body);
      names.pop_back();
      types.pop_back();
      return;
    }
    if (n.kind == N::Struct && !top) {
      auto old = declared_name(n), replacement = unique(old);
      types.back()[old] = replacement;
      n.text = replacement + n.text.substr(old.size());
      for (auto &c : n.children)
        lexical(*c);
      generated.push_back(clone(n));
      n.kind = N::Block;
      n.children.clear();
      n.text.clear();
      return;
    }
    if (n.kind == N::Call) {
      const bool launch = n.children[0]->text == "$core$task_start" || n.children[0]->text == "$core$$task_move";
      for (std::size_t i = 0; i < n.children.size(); ++i)
        lexical(*n.children[i], false, i == 0 || (launch && i == 1));
      const auto& callee = *n.children[0];
      if (callee.kind == N::Name && recursive_async.contains(callee.text))
        n.children.insert(n.children.begin(),
                          std::make_unique<Node>(N::Name, callee.span, "$core$task_start"));
      return;
    }
    if (n.kind == N::Name) {
      n.text = resolve(n.text, names);
      if (!async_operand && recursive_async.contains(n.text))
        throw Diagnostic("E3008", n.span, "local async self reference requires a direct call");
    }
    if (n.kind == N::TypeName || n.kind == N::StructLiteral)
      n.text = resolve(n.text, types);
    for (auto &c : n.children)
      lexical(*c);
    if (n.kind == N::Let || n.kind == N::Var || n.kind == N::Const)
      names.back()[n.text] = n.text;
  }
  void run() {
    for (const auto &n : program.children) {
      if (!n->children.empty() && n->children[0]->kind == N::GenericParameters)
        templates.emplace(declared_name(*n), n.get());
      else if (n->kind == N::Function) {
        for (const auto &c : n->children)
          if (c->kind == N::ReturnTypes && c->children.size() == 1)
            fn_returns[declared_name(*n)] = c->children[0].get();
      }
    }
    var_types.emplace_back();
    for (const auto &n : program.children)
      if (n->kind == N::Function && !templates.contains(declared_name(*n)))
        bind_signature(*n);
    for (auto &n : program.children)
      if (!templates.contains(declared_name(*n)))
        specialize(*n);
    var_types.clear();
    std::vector<NodePtr> kept;
    for (auto &n : program.children)
      if (!templates.contains(declared_name(*n)))
        kept.push_back(std::move(n));
    for (auto &n : generated)
      kept.push_back(std::move(n));
    generated.clear();
    program.children = std::move(kept);
    lower_concurrency(program);
    lexical(program, true);
    for (auto &n : generated)
      program.children.push_back(std::move(n));
    const Node *entry = nullptr;
    bool main = false;
    for (const auto &n : program.children)
      if (n->kind == N::Function) {
        main |= declared_name(*n) == "main";
        if (n->text.find(" @entry") != std::string::npos) {
          if (entry)
            fail(*n, "multiple entry attributes");
          if (declared_name(*n).find('$') != std::string::npos)
            fail(*n, "entry is allowed only in the entry module");
          entry = n.get();
        }
      }
    if (entry && declared_name(*entry) != "main") {
      if (main)
        fail(*entry, "entry attribute conflicts with main");
      for (const auto &c : entry->children)
        if (c->kind == N::Parameter)
          fail(*entry, "entry function requires zero parameters");
      auto fn = std::make_unique<Node>(N::Function, entry->span, "main"),
           body = std::make_unique<Node>(N::Block, entry->span),
           statement =
               std::make_unique<Node>(N::ExpressionStatement, entry->span),
           call = std::make_unique<Node>(N::Call, entry->span);
      call->add(
          std::make_unique<Node>(N::Name, entry->span, declared_name(*entry)));
      statement->add(std::move(call));
      body->add(std::move(statement));
      fn->add(std::move(body));
      program.add(std::move(fn));
    }
  }
};
} // namespace
void lower_declarations(Node &program) {
  std::vector<NodePtr> out;
  for (auto &n : program.children) {
    if (n->kind == N::Interface) {
      auto structure =
          std::make_unique<Node>(N::Struct, n->span, n->text + " interface");
      for (auto &method : n->children)
        out.push_back(std::move(method));
      out.push_back(std::move(structure));
    } else if (n->kind == N::Enum) {
      auto name = declared_name(*n);
      auto structure =
          std::make_unique<Node>(N::Struct, n->span, n->text + " enum");
      std::set<std::string> cases;
      auto tag = std::make_unique<Node>(N::Field, n->span, "$case");
      tag->add(std::make_unique<Node>(N::TypeName, n->span, "string"));
      structure->add(std::move(tag));
      for (const auto &variant : n->children) {
        if (!cases.insert(variant->text).second)
          fail(*variant, "duplicate enum variant");
        auto size = std::max<std::size_t>(1, variant->children.size());
        for (std::size_t i = 0; i < size; ++i) {
          auto field = std::make_unique<Node>(
              N::Field, variant->span,
              "$" + variant->text + "#" + std::to_string(i) + "#" +
                  (variant->children.empty()
                       ? "void"
                       : type_name(*variant->children[i])));
          field->add(std::make_unique<Node>(N::TypeName, variant->span, ""));
          if (!variant->children.empty())
            field->add(clone(*variant->children[i]));
          structure->add(std::move(field));
        }
      }
      if (cases.empty())
        fail(*n, "enum requires at least one variant");
      for (const auto &variant : n->children) {
        auto fn = std::make_unique<Node>(
            N::Function, variant->span,
            name + "." + variant->text +
                (n->text.find(" pub") != std::string::npos ? " pub" : ""));
        for (std::size_t i = 0; i < variant->children.size(); ++i) {
          auto param = std::make_unique<Node>(N::Parameter, variant->span,
                                              "arg" + std::to_string(i));
          param->add(clone(*variant->children[i]));
          fn->add(std::move(param));
        }
        auto returns = std::make_unique<Node>(N::ReturnTypes, variant->span);
        returns->add(std::make_unique<Node>(N::TypeName, variant->span, name));
        fn->add(std::move(returns));
        auto body = std::make_unique<Node>(N::Block, variant->span),
             ret = std::make_unique<Node>(N::Return, variant->span),
             value =
                 std::make_unique<Node>(N::StructLiteral, variant->span, name);
        for (const auto &field : structure->children) {
          auto init =
              std::make_unique<Node>(N::FieldInit, variant->span, field->text);
          if (field->text == "$case")
            init->add(std::make_unique<Node>(N::String, variant->span,
                                             variant->text));
          else if (field->text.starts_with("$" + variant->text + "#") &&
                   !variant->children.empty()) {
            auto start = field->text.find('#') + 1,
                 end = field->text.find('#', start);
            init->add(std::make_unique<Node>(
                N::Name, variant->span,
                "arg" + field->text.substr(start, end - start)));
          } else
            init->add(std::make_unique<Node>(N::Nil, variant->span));
          // The module linker qualifies enum payload types in field names.
          if (field->children.size() > 1)
            init->add(clone(*field->children[1]));
          value->add(std::move(init));
        }
        ret->add(std::move(value));
        body->add(std::move(ret));
        fn->add(std::move(body));
        out.push_back(std::move(fn));
      }
      out.push_back(std::move(structure));
    } else
      out.push_back(std::move(n));
  }
  program.children = std::move(out);
}
void lower_language(Node &program) {Lower{program}.run();}
} // namespace hua
