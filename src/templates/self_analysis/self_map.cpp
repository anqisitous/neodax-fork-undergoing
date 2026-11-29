// neodax tpl-cpp: graph=node nodes=8 edges=10
// 実行順: graph.shape graph.check graph.merge graph.build node.read edge.read roots.scan self.show
#pragma once

namespace tplgen {

class node {
 public:
  // par=4 label=par の配置を出す
  bool step_graph_shape() { return true; }
  // par=4 label=孤立・環・切れを出す
  bool step_graph_check() { return true; }
  // par=1 label=同名ノードを寄せる
  bool step_graph_merge() { return true; }
  // par=1 label=全体を 1 つのグラフにする
  bool step_graph_build() { return true; }
  // par=6 label=根ごとに node 行を読む
  bool step_node_read() { return true; }
  // par=6 label=根ごとに link を読む
  bool step_edge_read() { return true; }
  // par=1 label=node 資産の根を並べる
  bool step_roots_scan() { return true; }
  // par=1 label=いまの形を書く
  bool step_self_show() { return true; }

  void run() {
    step_graph_shape();
    step_graph_check();
    step_graph_merge();
    step_graph_build();
    step_node_read();
    step_edge_read();
    step_roots_scan();
    step_self_show();
  }
};

// roots.scan -next-> edge.read
// roots.scan -next-> node.read
// edge.read -next-> graph.build
// node.read -next-> graph.build
// graph.build -next-> graph.merge
// graph.merge -next-> graph.check
// graph.merge -next-> graph.shape
// graph.check -next-> self.show
// graph.shape -next-> self.show
// self.show -requires-> roots.scan

} // namespace tplgen
