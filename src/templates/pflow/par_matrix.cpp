// neodax tpl-cpp: graph=node nodes=7 edges=7
// 実行順: bench dot store reduce split load.b load.a
#pragma once

namespace tplgen {

class node {
 public:
  // par=0 label=A を読む
  bool step_load_a() { return true; }
  // par=0 label=B を読む
  bool step_load_b() { return true; }
  // par=0 label=行ブロックに分ける
  bool step_split() { return true; }
  // par=8 label=行ブロックごとに積を取る
  bool step_dot() { return true; }
  // par=1 label=部分行列をまとめる
  bool step_reduce() { return true; }
  // par=1 label=C を書く
  bool step_store() { return true; }
  // par=1 label=経過を見る
  bool step_bench() { return true; }

  void run() {
    step_load_a();
    step_load_b();
    step_split();
    step_dot();
    step_reduce();
    step_store();
    step_bench();
  }
};

// load.a -next-> split
// load.b -next-> split
// split -next-> dot
// dot -next-> reduce
// reduce -next-> store
// store -next-> bench
// dot -requires-> bench

} // namespace tplgen
