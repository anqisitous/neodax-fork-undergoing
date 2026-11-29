// neodax tpl-cpp: graph=node nodes=8 edges=8
// 実行順: play.tick play.log watch.busy watch.diff watch.link watch.par watch.stat watch.list
#pragma once

namespace tplgen {

class node {
 public:
  // par=1 label=1 秒ごとに回す
  bool step_play_tick() { return true; }
  // par=1 label=差が出たものだけ書く
  bool step_play_log() { return true; }
  // par=2 label=変わったものだけ次へ送る
  bool step_watch_busy() { return true; }
  // par=3 label=前回との差を取る
  bool step_watch_diff() { return true; }
  // par=3 label=対象ごとに link の数を数える
  bool step_watch_link() { return true; }
  // par=5 label=対象ごとに par= を数える
  bool step_watch_par() { return true; }
  // par=5 label=対象ごとに mtime と大きさを取る
  bool step_watch_stat() { return true; }
  // par=1 label=対象の cpp を並べる
  bool step_watch_list() { return true; }

  void run() {
    step_play_tick();
    step_play_log();
    step_watch_busy();
    step_watch_diff();
    step_watch_link();
    step_watch_par();
    step_watch_stat();
    step_watch_list();
  }
};

// watch.list -next-> watch.stat
// watch.list -next-> watch.par
// watch.list -next-> watch.link
// watch.stat -next-> watch.diff
// watch.diff -next-> watch.busy
// watch.busy -next-> play.log
// play.tick -next-> watch.list
// play.log -requires-> play.tick

} // namespace tplgen
