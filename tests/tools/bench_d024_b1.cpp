#include <chrono>
#include <cstdint>
#include <iostream>
#include <unordered_map>
#include <vector>

using I = std::int64_t;
I total;
void add(I x) { total += x; }
struct Guard {
    I x;
    ~Guard() { add(x); }
};

I scalar(I n) {
    I x = 7;
    for (I i = 0; i < n; ++i) x = (x * 33 + i) & 65535;
    return x;
}

I swap_pair(I n) {
    std::vector<I> a{7, 13};
    for (I i = 0; i < n; ++i) {
        I next = (a.at(0) * 33 + a.at(1) + i) & 65535;
        a.at(0) = a.at(1);
        a.at(1) = next;
    }
    return a.at(0) + a.at(1);
}

I pairs(I n) {
    std::unordered_map<I, I> m{{0, 7}, {1, 13}};
    for (I i = 0; i < n; ++i) {
        I a = m.at(0), b = m.at(1);
        m[0] = b;
        m[1] = (a * 33 + b + i) & 65535;
    }
    return m.at(0) + m.at(1);
}

I cleanup(I n) {
    total = 0;
    I x = 7;
    for (I i = 0; i < n; ++i) {
        x = (x * 33 + i) & 65535;
        Guard guard{x};
    }
    return total;
}

I now() {
    using namespace std::chrono;
    return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
}

int main() {
    constexpr I n = 2000000;
    I t0 = now(), a = scalar(n), t1 = now(), b = swap_pair(n), t2 = now();
    I c = pairs(n), t3 = now(), d = cleanup(n), t4 = now();
    std::cout << a << ' ' << b << ' ' << c << ' ' << d << '\n'
              << t1-t0 << ' ' << t2-t1 << ' ' << t3-t2 << ' ' << t4-t3 << '\n';
}
