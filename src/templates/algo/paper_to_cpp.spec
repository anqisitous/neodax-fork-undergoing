# 日本語circuit: 分岐ごとの詳細を隠し、Presenterの結果だけを接続する。
step vibePresenter 論文の要約と出典を提示する
step annulusPresenter 論文の要約と出典を提示する
step combinedPresenter 二つの提示結果を合わせる requires: vibePresenter annulusPresenter
step knownTerms terms.tsvの登録語を照合する requires: combinedPresenter
step findUnknowns 未登録の専門語を一語ずつ抜き出す requires: knownTerms
step lookupEach 一語ずつ別々に検索し根拠を記録する requires: findUnknowns
step explainEach その語が論文内で意味することを日本語で説明する requires: lookupEach
step essayAppend 用語説明を一語ずつ論文要約に加える requires: explainEach
step verifiedPresenter 要件・前提・計算量を照合する requires: essayAppend
step runRecord 選んだ方法と未達理由をrun.tsvへ記録する requires: verifiedPresenter
step deliverPresenter 要約・出典・C++コード・適用範囲を渡す requires: runRecord
