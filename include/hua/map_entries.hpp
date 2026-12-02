#pragma once
// Map storage (V4; D3 2026-11-08: iteration stays in ascending key order). Entries live in
// chunked stable nodes so references to a stored Value stay valid until that entry is erased.
// Hot map[int]int and map[string]int tables stay in compact flat open-addressing slabs
// (zero per-entry heap allocation, zero GC edges) and materialize transparently on demand.
// Requires Value to be complete.
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <deque>
#include <iterator>
#include <stdexcept>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
namespace hua {
class MapEntries {
public:
    using value_type=std::pair<MapKey,Value>;
private:
    struct Node { value_type kv; std::uint64_t hash; };
    struct FlatIntSlot { std::int64_t key{}; std::int64_t val{}; std::uint8_t state{}; }; // 0 empty, 1 live
    struct FlatStrSlot {
        std::uint64_t hash{};
        std::int64_t val{};
        std::string* heap{}; // non-null iff state==1 && len==255
        char sso[22]{};
        std::uint8_t len{};  // 0..22 inline, 255 heap
        std::uint8_t state{}; // 0 empty, 1 live
        std::string_view view() const noexcept {
            return len == 255 ? std::string_view(*heap) : std::string_view(sso, len);
        }
    };
    mutable std::uint8_t flat_mode_{0}; // 0 generic, 1 flat int->int, 2 flat str->int
    mutable std::vector<FlatIntSlot> flat_int_;
    mutable std::vector<FlatStrSlot> flat_str_;
    mutable std::size_t flat_live_{};

    mutable std::deque<Node> pool_;           // chunked stable storage (references never invalidate)
    mutable std::vector<Node*> order_;        // nullptr marks an erased entry
    mutable std::vector<std::uint32_t> index_; // 0 empty, deleted marker, else position+1
    mutable std::size_t live_{},dead_{},used_{}; // used_: non-empty index slots (live+deleted)
    mutable bool sorted_{true};
    mutable Node* max_{}; // greatest key while sorted_ (the last live node)
    static constexpr std::uint32_t deleted=0xffffffffu;

    static std::uint64_t mix(std::uint64_t x){x^=x>>33;x*=0xff51afd7ed558ccdULL;x^=x>>33;x*=0xc4ceb9fe1a85ec53ULL;x^=x>>33;return x;}
    static std::uint64_t hash_text(std::string_view s){
        std::uint64_t h=0xcbf29ce484222325ULL^s.size();
        const auto* bytes=reinterpret_cast<const unsigned char*>(s.data());
        std::size_t n=s.size();
        while(n>=8){
            std::uint64_t word;
            std::memcpy(&word,bytes,8);
            h=(h^mix(word))*0x100000001b3ULL;
            bytes+=8;n-=8;
        }
        std::uint64_t tail=0;
        if(n)std::memcpy(&tail,bytes,n);
        return mix(h^tail^(static_cast<std::uint64_t>(n)<<56));
    }
    static std::uint64_t hash_int(std::int64_t k){
        return mix(static_cast<std::uint64_t>(k)+0x243f6a8885a308d3ULL);
    }
    static std::uint64_t hash_of(const MapKey& k){
        switch(k.index()){
        case 0:return mix(hua::get<0>(k)?0x9e3779b97f4a7c15ULL:0x6a09e667f3bcc909ULL);
        case 1:return hash_int(hua::get<1>(k));
        default:return hash_text(hua::get<2>(k));
        }
    }
    void release_flat_str() const noexcept {
        for (auto& s : flat_str_) {
            if (s.state && s.heap) { delete s.heap; s.heap = nullptr; }
        }
        flat_str_.clear();
        flat_live_ = 0;
    }
    void rehash_flat_int(std::size_t cap) const {
        std::vector<FlatIntSlot> next(cap);
        const std::size_t mask = cap - 1;
        for (const auto& s : flat_int_) {
            if (!s.state) continue;
            std::size_t i = hash_int(s.key) & mask;
            while (next[i].state) i = (i + 1) & mask;
            next[i] = s;
        }
        flat_int_.swap(next);
    }
    void rehash_flat_str(std::size_t cap) const {
        std::vector<FlatStrSlot> next(cap);
        const std::size_t mask = cap - 1;
        for (auto& s : flat_str_) {
            if (!s.state) continue;
            std::size_t i = s.hash & mask;
            while (next[i].state) i = (i + 1) & mask;
            next[i] = s;
            s.heap = nullptr;
            s.state = 0;
        }
        flat_str_.swap(next);
    }
    void materialize() const {
        if (!flat_mode_) return;
        const std::uint8_t mode = flat_mode_;
        flat_mode_ = 0;
        if (mode == 1) {
            if (flat_live_) {
                order_.reserve(flat_live_);
                std::size_t c = 8; while (flat_live_ * 2 > c) c *= 2;
                index_.assign(c, 0);
                const std::size_t mask = c - 1;
                for (const auto& s : flat_int_) {
                    if (!s.state) continue;
                    const auto h = hash_int(s.key);
                    pool_.push_back(Node{value_type{MapKey(s.key), Value(s.val)}, h});
                    Node* n = &pool_.back();
                    order_.push_back(n);
                    std::size_t i = h & mask;
                    while (index_[i]) i = (i + 1) & mask;
                    index_[i] = static_cast<std::uint32_t>(order_.size());
                }
                live_ = flat_live_; used_ = flat_live_; sorted_ = false; max_ = nullptr;
            }
            flat_int_.clear(); flat_live_ = 0;
        } else if (mode == 2) {
            if (flat_live_) {
                order_.reserve(flat_live_);
                std::size_t c = 8; while (flat_live_ * 2 > c) c *= 2;
                index_.assign(c, 0);
                const std::size_t mask = c - 1;
                for (auto& s : flat_str_) {
                    if (!s.state) continue;
                    std::string key = s.heap ? std::move(*s.heap) : std::string(s.sso, s.len);
                    if (s.heap) { delete s.heap; s.heap = nullptr; }
                    s.state = 0;
                    pool_.push_back(Node{value_type{MapKey(std::move(key)), Value(s.val)}, s.hash});
                    Node* n = &pool_.back();
                    order_.push_back(n);
                    std::size_t i = s.hash & mask;
                    while (index_[i]) i = (i + 1) & mask;
                    index_[i] = static_cast<std::uint32_t>(order_.size());
                }
                live_ = flat_live_; used_ = flat_live_; sorted_ = false; max_ = nullptr;
            }
            flat_str_.clear(); flat_live_ = 0;
        }
    }

    template<class Match>
    std::size_t probe_if(std::uint64_t h,bool& found,Match matches)const{
        const std::size_t mask=index_.size()-1;std::size_t i=h&mask,first_free=static_cast<std::size_t>(-1);
        for(;;i=(i+1)&mask){
            auto slot=index_[i];
            if(!slot){found=false;return first_free!=static_cast<std::size_t>(-1)?first_free:i;}
            if(slot==deleted){if(first_free==static_cast<std::size_t>(-1))first_free=i;continue;}
            const Node* n=order_[slot-1];
            if(n->hash==h&&matches(n->kv.first)){found=true;return i;}
        }
    }
    std::size_t probe(const MapKey& k,std::uint64_t h,bool& found)const{
        return probe_if(h,found,[&](const MapKey& stored){return stored==k;});
    }
    void rebuild(std::size_t capacity,bool compact=false)const{
        if(compact&&dead_){std::size_t w=0;for(auto* n:order_)if(n)order_[w++]=n;order_.resize(w);dead_=0;}
        index_.assign(capacity,0);used_=live_;const std::size_t mask=capacity-1;
        for(std::size_t pos=0;pos<order_.size();++pos)if(const Node* n=order_[pos]){std::size_t i=n->hash&mask;while(index_[i])i=(i+1)&mask;index_[i]=static_cast<std::uint32_t>(pos+1);}
    }
    void reserve_one(){
        if(index_.empty()){rebuild(8);return;}
        if((used_+1)*4>index_.size()*3){std::size_t c=index_.size();while((live_+1)*2>c)c*=2;rebuild(c);}
    }
    void release()noexcept{release_flat_str();flat_int_.clear();flat_mode_=0;pool_.clear();}
    void ensure_sorted()const{
        if(flat_mode_)materialize();
        if(sorted_)return;
        std::size_t w=0;for(auto* n:order_)if(n)order_[w++]=n;order_.resize(w);dead_=0;
        std::sort(order_.begin(),order_.end(),[](const Node* a,const Node* b){return a->kv.first<b->kv.first;});
        rebuild(index_.size());sorted_=true;max_=order_.empty()?nullptr:order_.back();
    }
public:
    template<class Ptr,class Ref,class Owner> class basic_iterator {
        friend class MapEntries;Owner* owner_{};std::size_t pos_{};
        void skip(){while(pos_<owner_->order_.size()&&!owner_->order_[pos_])++pos_;}
    public:
        using iterator_category=std::bidirectional_iterator_tag;using value_type=MapEntries::value_type;using difference_type=std::ptrdiff_t;using pointer=Ptr;using reference=Ref;
        basic_iterator()=default;
        basic_iterator(Owner* owner,std::size_t pos):owner_(owner),pos_(pos){skip();}
        template<class P,class R,class O> basic_iterator(const basic_iterator<P,R,O>& o):owner_(o.owner_),pos_(o.pos_){}
        Ref operator*()const{return owner_->order_[pos_]->kv;}
        Ptr operator->()const{return &owner_->order_[pos_]->kv;}
        basic_iterator& operator++(){++pos_;skip();return *this;}
        basic_iterator operator++(int){auto t=*this;++*this;return t;}
        basic_iterator& operator--(){do --pos_;while(!owner_->order_[pos_]);return *this;}
        basic_iterator operator--(int){auto t=*this;--*this;return t;}
        template<class P,class R,class O> bool operator==(const basic_iterator<P,R,O>& o)const{return pos_==o.pos_;}
        template<class P,class R,class O> friend class basic_iterator;
    };
    using iterator=basic_iterator<value_type*,value_type&,MapEntries>;
    using const_iterator=basic_iterator<const value_type*,const value_type&,const MapEntries>;
    MapEntries()=default;
    MapEntries(const MapEntries& o){
        if (o.flat_mode_ == 1) {
            flat_mode_ = 1; flat_int_ = o.flat_int_; flat_live_ = o.flat_live_; return;
        }
        if (o.flat_mode_ == 2) {
            flat_mode_ = 2; flat_live_ = o.flat_live_; flat_str_.resize(o.flat_str_.size());
            try {
                for (std::size_t i = 0; i < o.flat_str_.size(); ++i) {
                    auto slot = o.flat_str_[i];
                    if (slot.state && slot.heap) slot.heap = new std::string(*slot.heap);
                    flat_str_[i] = slot;
                }
            } catch (...) { release_flat_str(); flat_mode_ = 0; throw; }
            return;
        }
        order_.reserve(o.live_);
        try{for(std::size_t p=0;p<o.order_.size();++p)if(const Node* n=o.order_[p]){pool_.push_back(Node{n->kv,n->hash});order_.push_back(&pool_.back());++live_;}}catch(...){release();throw;}
        if(live_){std::size_t c=8;while(live_*2>c)c*=2;rebuild(c);}
        sorted_=o.sorted_;max_=sorted_&&!order_.empty()?order_.back():nullptr;
    }
    MapEntries(MapEntries&& o)noexcept
        :flat_mode_(o.flat_mode_),flat_int_(std::move(o.flat_int_)),flat_str_(std::move(o.flat_str_)),flat_live_(o.flat_live_),
         pool_(std::move(o.pool_)),order_(std::move(o.order_)),index_(std::move(o.index_)),
         live_(o.live_),dead_(o.dead_),used_(o.used_),sorted_(o.sorted_),max_(o.max_){
        o.flat_mode_=0;o.flat_live_=0;o.order_.clear();o.index_.clear();o.live_=o.dead_=o.used_=0;o.sorted_=true;o.max_=nullptr;
    }
    MapEntries& operator=(MapEntries o)noexcept{swap(o);return *this;}
    ~MapEntries(){release();}
    void swap(MapEntries& o)noexcept{
        std::swap(flat_mode_,o.flat_mode_);flat_int_.swap(o.flat_int_);flat_str_.swap(o.flat_str_);std::swap(flat_live_,o.flat_live_);
        pool_.swap(o.pool_);order_.swap(o.order_);index_.swap(o.index_);
        std::swap(live_,o.live_);std::swap(dead_,o.dead_);std::swap(used_,o.used_);std::swap(sorted_,o.sorted_);std::swap(max_,o.max_);
    }

    template<class Transform>
    MapEntries copy_values(Transform transform) const {
        // Flat tables only contain immutable keys and int values.
        if (flat_mode_) return MapEntries(*this);
        ensure_sorted();
        MapEntries out;
        out.order_.reserve(live_);
        for (const auto* node : order_) {
            if (!node) continue;
            out.pool_.push_back(Node{value_type{node->kv.first, transform(node->kv.second)}, node->hash});
            out.order_.push_back(&out.pool_.back());
        }
        out.live_ = out.order_.size();
        if (out.live_) {
            std::size_t capacity = 8;
            while (out.live_ * 2 > capacity) capacity *= 2;
            out.rebuild(capacity);
            out.max_ = out.order_.back();
        }
        return out;
    }

    bool is_flat_scalar() const noexcept { return flat_mode_ != 0; }
    std::size_t size()const{return flat_mode_?flat_live_:live_;}
    bool empty()const{return size()==0;}
    void clear(){release();order_.clear();index_.clear();live_=dead_=used_=0;sorted_=true;max_=nullptr;}
    void reserve(std::size_t n){
        if(flat_mode_)materialize();
        if(n>live_){order_.reserve(n+order_.size()-live_);std::size_t c=index_.empty()?8:index_.size();while(n*2>c)c*=2;if(c>index_.size())rebuild(c);}
    }

    // The JIT can estimate capacity for counted loops with distinct integer keys.
    void reserve_int_values(std::size_t n) {
        if (flat_mode_ != 1 && (flat_mode_ != 0 || live_ != 0 || !order_.empty())) return;
        if (n * 4 <= flat_int_.size() * 3) return;
        std::size_t capacity = std::max<std::size_t>(16, flat_int_.size());
        while (n * 4 > capacity * 3) capacity *= 2;
        rehash_flat_int(capacity);
        flat_mode_ = 1;
    }

    // Compact flat int64 -> int64 fast paths (zero Value/MapKey boxing).
    void put_int_val(std::int64_t k, std::int64_t v) {
        if (flat_mode_ == 0 && live_ == 0 && order_.empty()) flat_mode_ = 1;
        if (flat_mode_ == 1) {
            if (flat_int_.empty()) flat_int_.resize(16);
            else if ((flat_live_ + 1) * 4 > flat_int_.size() * 3) rehash_flat_int(flat_int_.size() * 2);
            const std::size_t mask = flat_int_.size() - 1;
            std::size_t i = hash_int(k) & mask;
            for (;; i = (i + 1) & mask) {
                auto& s = flat_int_[i];
                if (!s.state) { s.key = k; s.val = v; s.state = 1; ++flat_live_; return; }
                if (s.key == k) { s.val = v; return; }
            }
        }
        insert_or_assign_int(k, v);
    }
    bool find_int_val(std::int64_t k, std::int64_t& out) const noexcept {
        if (flat_mode_ == 1) {
            if (!flat_live_) return false;
            const std::size_t mask = flat_int_.size() - 1;
            std::size_t i = hash_int(k) & mask;
            for (;; i = (i + 1) & mask) {
                const auto& s = flat_int_[i];
                if (!s.state) return false;
                if (s.key == k) { out = s.val; return true; }
            }
        }
        if (flat_mode_ != 0) return false;
        if (!live_) return false;
        bool found;
        const auto slot = probe_if(hash_int(k), found, [&](const MapKey& stored){
            const auto* key = hua::get_if<std::int64_t>(&stored);
            return key && *key == k;
        });
        if (!found) return false;
        if (const auto* p = hua::get_if<std::int64_t>(&order_[index_[slot] - 1]->kv.second.data)) { out = *p; return true; }
        return false;
    }

    // Compact flat string -> int64 fast paths (22B SSO inline, zero heap alloc for short keys).
    void put_str_val(std::string_view text, std::int64_t v) {
        if (flat_mode_ == 0 && live_ == 0 && order_.empty()) flat_mode_ = 2;
        if (flat_mode_ == 2) {
            if (flat_str_.empty()) flat_str_.resize(16);
            else if ((flat_live_ + 1) * 4 > flat_str_.size() * 3) rehash_flat_str(flat_str_.size() * 2);
            const auto h = hash_text(text);
            const std::size_t mask = flat_str_.size() - 1;
            std::size_t i = h & mask;
            for (;; i = (i + 1) & mask) {
                auto& s = flat_str_[i];
                if (!s.state) {
                    s.hash = h; s.val = v; s.state = 1;
                    if (text.size() <= 22) {
                        if (!text.empty()) std::memcpy(s.sso, text.data(), text.size());
                        s.len = static_cast<std::uint8_t>(text.size());
                        s.heap = nullptr;
                    } else {
                        s.heap = new std::string(text);
                        s.len = 255;
                    }
                    ++flat_live_;
                    return;
                }
                if (s.hash == h && s.view() == text) { s.val = v; return; }
            }
        }
        insert_or_assign_text(text, v);
    }
    bool find_str_val(std::string_view text, std::int64_t& out) const noexcept {
        if (flat_mode_ == 2) {
            if (!flat_live_) return false;
            const auto h = hash_text(text);
            const std::size_t mask = flat_str_.size() - 1;
            std::size_t i = h & mask;
            for (;; i = (i + 1) & mask) {
                const auto& s = flat_str_[i];
                if (!s.state) return false;
                if (s.hash == h && s.view() == text) { out = s.val; return true; }
            }
        }
        if (flat_mode_ != 0) return false;
        if (!live_) return false;
        bool found;
        const auto slot = probe_if(hash_text(text), found, [&](const MapKey& stored){
            const auto* key = hua::get_if<std::string>(&stored);
            return key && *key == text;
        });
        if (!found) return false;
        if (const auto* p = hua::get_if<std::int64_t>(&order_[index_[slot] - 1]->kv.second.data)) { out = *p; return true; }
        return false;
    }

    iterator begin(){ensure_sorted();return {this,0};}
    iterator end(){if(flat_mode_)materialize();return {this,order_.size()};}
    const_iterator begin()const{ensure_sorted();return {this,0};}
    const_iterator end()const{if(flat_mode_)materialize();return {this,order_.size()};}
    iterator find(const MapKey& k){if(flat_mode_)materialize();if(!live_)return end();bool f;auto i=probe(k,hash_of(k),f);return f?iterator{this,index_[i]-1u}:end();}
    const_iterator find(const MapKey& k)const{if(flat_mode_)materialize();if(!live_)return end();bool f;auto i=probe(k,hash_of(k),f);return f?const_iterator{this,index_[i]-1u}:end();}
    iterator find_text(std::string_view text){
        if(flat_mode_)materialize();
        if(!live_)return end();
        bool found;
        auto slot=probe_if(hash_text(text),found,[&](const MapKey& stored){
            const auto* key=hua::get_if<std::string>(&stored);
            return key&&*key==text;
        });
        return found?iterator{this,index_[slot]-1u}:end();
    }
    iterator find_int(std::int64_t k){
        if(flat_mode_)materialize();
        if(!live_)return end();
        bool found;
        auto slot=probe_if(hash_int(k),found,[&](const MapKey& stored){
            const auto* key=hua::get_if<std::int64_t>(&stored);
            return key&&*key==k;
        });
        return found?iterator{this,index_[slot]-1u}:end();
    }
    template<class V> void insert_or_assign_text(std::string_view text,V&& v){
        if(flat_mode_)materialize();
        const auto h=hash_text(text);
        if(live_){
            bool found;
            auto slot=probe_if(h,found,[&](const MapKey& stored){
                const auto* key=hua::get_if<std::string>(&stored);
                return key&&*key==text;
            });
            if(found){order_[index_[slot]-1]->kv.second=Value(std::forward<V>(v));return;}
            if((used_+1)*4<=index_.size()*3){
                if(!index_[slot])++used_;
                MapKey k{std::string(text)};
                const bool ascending=!max_||max_->kv.first<k;
                pool_.push_back(Node{value_type{std::move(k),Value(std::forward<V>(v))},h});
                order_.push_back(&pool_.back());++live_;
                if(sorted_){if(ascending)max_=order_.back();else{sorted_=false;max_=nullptr;}}
                index_[slot]=static_cast<std::uint32_t>(order_.size());
                return;
            }
        }
        reserve_one();
        bool found;
        auto slot=probe_if(h,found,[&](const MapKey& stored){
            const auto* key=hua::get_if<std::string>(&stored);
            return key&&*key==text;
        });
        if(found){order_[index_[slot]-1]->kv.second=Value(std::forward<V>(v));return;}
        if(!index_[slot])++used_;
        MapKey k{std::string(text)};
        const bool ascending=!max_||max_->kv.first<k;
        pool_.push_back(Node{value_type{std::move(k),Value(std::forward<V>(v))},h});
        order_.push_back(&pool_.back());++live_;
        if(sorted_){if(ascending)max_=order_.back();else{sorted_=false;max_=nullptr;}}
        index_[slot]=static_cast<std::uint32_t>(order_.size());
    }
    template<class V> void insert_or_assign_int(std::int64_t k,V&& v){
        if(flat_mode_)materialize();
        const auto h=hash_int(k);
        if(live_){
            bool found;
            auto slot=probe_if(h,found,[&](const MapKey& stored){
                const auto* key=hua::get_if<std::int64_t>(&stored);
                return key&&*key==k;
            });
            if(found){order_[index_[slot]-1]->kv.second=Value(std::forward<V>(v));return;}
            if((used_+1)*4<=index_.size()*3){
                if(!index_[slot])++used_;
                MapKey mk(k);
                const bool ascending=!max_||max_->kv.first<mk;
                pool_.push_back(Node{value_type{std::move(mk),Value(std::forward<V>(v))},h});
                order_.push_back(&pool_.back());++live_;
                if(sorted_){if(ascending)max_=order_.back();else{sorted_=false;max_=nullptr;}}
                index_[slot]=static_cast<std::uint32_t>(order_.size());
                return;
            }
        }
        reserve_one();
        bool found;
        auto slot=probe_if(h,found,[&](const MapKey& stored){
            const auto* key=hua::get_if<std::int64_t>(&stored);
            return key&&*key==k;
        });
        if(found){order_[index_[slot]-1]->kv.second=Value(std::forward<V>(v));return;}
        if(!index_[slot])++used_;
        MapKey mk(k);
        const bool ascending=!max_||max_->kv.first<mk;
        pool_.push_back(Node{value_type{std::move(mk),Value(std::forward<V>(v))},h});
        order_.push_back(&pool_.back());++live_;
        if(sorted_){if(ascending)max_=order_.back();else{sorted_=false;max_=nullptr;}}
        index_[slot]=static_cast<std::uint32_t>(order_.size());
    }
    bool contains(const MapKey& k)const{return find(k)!=end();}
    template<class V> std::pair<iterator,bool> emplace(MapKey k,V&& v){
        if(flat_mode_)materialize();
        reserve_one();const auto h=hash_of(k);bool f;auto i=probe(k,h,f);
        if(f)return {iterator{this,index_[i]-1u},false};
        if(!index_[i])++used_;
        const bool ascending=!max_||max_->kv.first<k;
        pool_.push_back(Node{value_type{std::move(k),Value(std::forward<V>(v))},h});
        order_.push_back(&pool_.back());++live_;
        if(sorted_){if(ascending)max_=order_.back();else{sorted_=false;max_=nullptr;}}
        index_[i]=static_cast<std::uint32_t>(order_.size());return {iterator{this,order_.size()-1},true};
    }
    template<class V> std::pair<iterator,bool> insert_or_assign(MapKey k,V&& v){
        if(flat_mode_)materialize();
        if(live_){bool f;auto i=probe(k,hash_of(k),f);if(f){auto& slot=order_[index_[i]-1]->kv.second;slot=std::forward<V>(v);return {iterator{this,index_[i]-1u},false};}}
        return emplace(std::move(k),std::forward<V>(v));
    }
    template<class V> iterator emplace_hint(const_iterator,MapKey k,V&& v){return emplace(std::move(k),std::forward<V>(v)).first;}
    Value& at(const MapKey& k){auto it=find(k);if(it==end())throw std::out_of_range("map key");return it->second;}
    const Value& at(const MapKey& k)const{auto it=find(k);if(it==end())throw std::out_of_range("map key");return it->second;}
    Value& operator[](const MapKey& k){return emplace(k,Value{}).first->second;}
    iterator erase(const_iterator it){
        if(flat_mode_)materialize();
        const std::size_t pos=it.pos_;Node* n=order_[pos];bool f;auto i=probe(n->kv.first,n->hash,f);
        index_[i]=deleted;order_[pos]=nullptr;--live_;++dead_;
        if(n==max_){max_=nullptr;for(std::size_t p=pos;p-->0;)if(order_[p]){max_=order_[p];break;}}
        n->kv=value_type{};
        iterator next{this,pos+1};
        if(dead_>16&&dead_>live_){
            std::size_t before=0;for(std::size_t p=0;p<pos;++p)if(order_[p])++before;
            rebuild(index_.size(),true);return iterator{this,before};}
        return next;
    }
    iterator erase(iterator it){return erase(const_iterator(it));}
    std::size_t erase(const MapKey& k){auto it=find(k);if(it==end())return 0;erase(it);return 1;}
};
}
