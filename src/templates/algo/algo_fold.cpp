// neodax tpl-cpp: graph=node nodes=6 edges=5
// 実行順: sweep check sign side map spec
#pragma once

namespace tplgen {

class node {
 public:
  // par=0 label=左右の端と周期を書く
  bool step_spec() { return true; }
  // par=0 label=値を 1 周期に畳む
  bool step_map() { return true; }
  // par=0 label=上下どちら側かを符号で選ぶ
  bool step_side() { return true; }
  // par=0 label=符号を戻す
  bool step_sign() { return true; }
  // par=0 label=仕様点を通す
  bool step_check() { return true; }
  // par=0 label=全域を掃く
  bool step_sweep() { return true; }

  void run() {
    step_spec();
    step_map();
    step_side();
    step_sign();
    step_check();
    step_sweep();
  }
};

// spec -next-> map
// map -next-> side
// side -next-> sign
// sign -next-> check
// check -next-> sweep

} // namespace tplgen
