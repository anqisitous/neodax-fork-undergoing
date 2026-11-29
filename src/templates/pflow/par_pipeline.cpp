// neodax tpl-cpp: graph=node nodes=5 edges=5
// 実行順: write filter map read meter
#pragma once

namespace tplgen {

class node {
 public:
  // par=2 label=書く
  bool step_write() { return true; }
  // par=4 label=捨てる
  bool step_filter() { return true; }
  // par=8 label=変換する
  bool step_map() { return true; }
  // par=2 label=読む
  bool step_read() { return true; }
  // par=1 label=流量を見る
  bool step_meter() { return true; }

  void run() {
    step_write();
    step_filter();
    step_map();
    step_read();
    step_meter();
  }
};

// read -next-> map
// map -next-> filter
// filter -next-> write
// write -next-> meter
// meter -requires-> read

} // namespace tplgen
