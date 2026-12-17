#pragma once
#include "hua/value.hpp"
namespace hua {
// A function value has invariant annotated parameters and one return slot.
// Keep its concrete target in Callable, never in the public signature.
inline std::string callable_signature(const Node& fn) {
    using K=NodeKind;
    if(fn.text.find(" unsafe")!=std::string::npos || fn.text.find(" external")!=std::string::npos ||
       fn.text.find(" async")!=std::string::npos || fn.text.find(" mutreceiver")!=std::string::npos) return {};
    std::string out="fn<",result="void";
    for(const auto& c:fn.children) {
        if(c->kind==K::Parameter) {
            if(c->children.empty() || c->text.find(" mut")!=std::string::npos ||
               c->children[0]->kind==K::MutableType) return {};
            out+=type_name(*c->children[0])+",";
        } else if(c->kind==K::ReturnTypes) {
            if(c->children.size()!=1)return {};
            result=type_name(*c->children[0]);
        }
    }
    return out+result+">";
}
}
