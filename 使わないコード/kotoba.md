# kotoba の説明（ゴミ）

最初の `kotoba-explore-llm` 実装では、`essay.cpp` が `terms.tsv` を読み、
登録済みの用語が文中に最初に出た位置に `　※<term>とは: <explanation>` を
挿入する。未知の単語を自動検出して、毎回説明する実装ではない。
