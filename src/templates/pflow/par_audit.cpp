// neodax tpl-cpp: graph=node nodes=7 edges=9
// 実行順: report racey serialish orphan widths fanout scan
#pragma once

namespace tplgen {

class node {
 public:
  // par=1 label=ノードと edge を読む
  bool step_scan() { return true; }
  // par=4 label=入次数・出次数を数える
  bool step_fanout() { return true; }
  // par=4 label=par を集計する
  bool step_widths() { return true; }
  // par=2 label=辺の無いノードを探す
  bool step_orphan() { return true; }
  // par=2 label=par=0 が並んでいる連結を探す
  bool step_serialish() { return true; }
  // par=2 label=par>1 同士が直列に連なる箇所を探す
  bool step_racey() { return true; }
  // par=1 label=表にまとめる
  bool step_report() { return true; }

  void run() {
    step_scan();
    step_fanout();
    step_widths();
    step_orphan();
    step_serialish();
    step_racey();
    step_report();
  }
};

// scan -next-> fanout
// scan -next-> widths
// scan -next-> orphan
// fanout -next-> serialish
// fanout -next-> racey
// widths -next-> report
// orphan -next-> report
// serialish -next-> report
// racey -next-> report

} // namespace tplgen
