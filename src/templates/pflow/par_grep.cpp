// neodax tpl-cpp: graph=node nodes=5 edges=5
// 実行順: report worker merge queue open
#pragma once

namespace tplgen {

class node {
 public:
  // par=0 label=根を開く
  bool step_open() { return true; }
  // par=1 label=部分木を配る
  bool step_queue() { return true; }
  // par=16 label=部分木ごとに走査
  bool step_worker() { return true; }
  // par=1 label=結果を寄せる
  bool step_merge() { return true; }
  // par=1 label=件数を出す
  bool step_report() { return true; }

  void run() {
    step_open();
    step_queue();
    step_worker();
    step_merge();
    step_report();
  }
};

// open -next-> queue
// queue -next-> worker
// worker -next-> merge
// merge -next-> report
// worker -requires-> report

} // namespace tplgen
