// neodax tpl-cpp: graph=node nodes=6 edges=5
// 実行順: a.report a.write a.width a.island a.edges a.nodes
#pragma once

namespace tplgen {

class node {
 public:
  // par=2 label=ノード数と par を数える
  bool step_a_nodes() { return true; }
  // par=2 label=edge の種類を数える
  bool step_a_edges() { return true; }
  // par=2 label=孤立を出す
  bool step_a_island() { return true; }
  // par=2 label=並列の幅が使われているか出す
  bool step_a_width() { return true; }
  // par=1 label=書き込み権限の範囲を出す
  bool step_a_write() { return true; }
  // par=1 label=直す所だけ書く
  bool step_a_report() { return true; }

  void run() {
    step_a_nodes();
    step_a_edges();
    step_a_island();
    step_a_width();
    step_a_write();
    step_a_report();
  }
};

// a.nodes -next-> a.report
// a.edges -next-> a.report
// a.island -next-> a.report
// a.width -next-> a.report
// a.write -next-> a.report

} // namespace tplgen
