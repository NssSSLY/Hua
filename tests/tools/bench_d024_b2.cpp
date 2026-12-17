#include <chrono>
#include <cstdint>
#include <iostream>
#include <utility>

using I = std::int64_t;

I scalar(I n) {
    I a = 7, b = 13;
    for (I i = 0; i < n; ++i) {
        I next = (a * 33 + b + i) & 65535;
        a = b;
        b = next;
    }
    return a + b;
}

I record(I n) {
    struct Pair { I a, b; };
    Pair p{7, 13};
    for (I i = 0; i < n; ++i) {
        I next = (p.a * 33 + p.b + i) & 65535;
        p.a = p.b;
        p.b = next;
    }
    return p.a + p.b;
}

I single(I n) {
    auto step = [](I a, I b, I i) { return (a * 33 + b + i) & 65535; };
    I a = 7, b = 13;
    for (I i = 0; i < n; ++i) {
        I next = step(a, b, i);
        a = b;
        b = next;
    }
    return a + b;
}

I multi(I n) {
    auto step = [](I a, I b, I i) { return std::pair{b, (a * 33 + b + i) & 65535}; };
    I a = 7, b = 13;
    for (I i = 0; i < n; ++i) {
        auto [x, y] = step(a, b, i);
        a = x;
        b = y;
    }
    return a + b;
}

I now() {
    using namespace std::chrono;
    return duration_cast<nanoseconds>(steady_clock::now().time_since_epoch()).count();
}

int main() {
    constexpr I n = 2000000;
    I t0 = now(), a = scalar(n), t1 = now(), b = record(n), t2 = now();
    I c = single(n), t3 = now(), d = multi(n), t4 = now();
    std::cout << a << ' ' << b << ' ' << c << ' ' << d << '\n'
              << t1-t0 << ' ' << t2-t1 << ' ' << t3-t2 << ' ' << t4-t3 << '\n';
}
