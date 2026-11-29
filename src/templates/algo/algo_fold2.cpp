// neodax tpl-cpp: graph=node nodes=3 edges=3
// 実行順: c a b
#pragma once

namespace tplgen {

class node {
 public:
  // par=0 label=x
  bool step_a() { return true; }
  // par=0 label=y
  bool step_b() { return true; }
  // par=0 label=z
  bool step_c() { return true; }

  void run() {
    step_a();
    step_b();
    step_c();
  }
};

// a -next-> b
// b -next-> c
// a -requires-> c

} // namespace tplgen
