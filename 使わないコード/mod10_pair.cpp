#include <bits/stdc++.h>
using namespace std;

// mod 10 で 1..10 に正規化（0 は 10 として扱う）
int m10(long long x){ int r = int((x % 10 + 10) % 10); return r ? r : 10; }

int main(){
    vector<int> order;
    bool seen[11] = {};
    auto push = [&](long long v){
        int r = m10(v);
        if (!seen[r]) { seen[r] = true; order.push_back(r); }
    };

    for (int n = 1; n <= 20 && order.size() < 10u; ++n) {
        for (int m = 1; m <= 20 && order.size() < 10u; ++m) {
            if ((n % 10) * (m % 10) % 10 != 1) continue;   // n*m ≡ 1 (mod 10)

            cout << "pair (" << n << "," << m << ") d=" << n - m << " : ";
            size_t before = order.size();

            long long d = n - m;
            for (int k = 0; k <= 4; ++k) push(k * d);              // (n-m) の倍数
            for (int j = 0; j <= 4; ++j) {                          // bezout 線形結合
                push(n + 1LL * j * m);
                push(m + 1LL * j * n);
            }

            for (size_t i = before; i < order.size(); ++i) cout << order[i] << ' ';
            cout << '\n';
        }
    }

    cout << "\nunique:";
    for (int v : order) cout << ' ' << v;
    cout << "  (" << order.size() << "個)\n";

    bool ok = order.size() == 10u;
    for (int v = 1; v <= 10; ++v) ok &= seen[v];
    cout << (ok ? "OK: 1..10 が重複なく揃った\n" : "NG\n");
}
