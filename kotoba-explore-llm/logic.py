# logic.py — 蓋然的論理回路。ニューラルなし。
# ゲートは「引数を持つ関数」: gate(ch, role, ctx)
#   ch   = 対象の文字
#   role = 要求される役割 (head 語頭 / mid 語中 / tail 語尾 / conj 活用語尾)
#   ctx  = 状況フラグ (文節先頭か、前後の文字種、文節内位置 …)
# 統計は助詞以外の出現から取り、状況に応じて場合分けした証拠を OR 回路
# (noisy-OR: P = 1 - Π(1 - e_i)) で合成して開閉を決める。

from collections import Counter, defaultdict

ROLES = ("head", "mid", "tail", "conj")  # 語頭 / 語中 / 語尾 / 活用語尾
FLOOR = 0.05  # 証拠ゼロでも論理を閉じない下限


def noisy_or(evidences):
    """OR 回路。証拠のリスト (0..1) を合成する。"""
    p = 1.0
    for e in evidences:
        p *= (1.0 - max(0.0, min(1.0, e)))
    return 1.0 - p


def noisy_and(evidences):
    """AND 回路。"""
    p = 1.0
    for e in evidences:
        p *= max(0.0, min(1.0, e))
    return p


class CharLogic:
    def __init__(self):
        # 助詞以外の文字について、役割 x 状況ごとの出現統計
        self.pos_count = {r: Counter() for r in ROLES}
        # 状況別: 文節先頭 / それ以外
        self.clause_head_count = Counter()
        self.char_total = Counter()
        self.word_set = set()
        self.conj = defaultdict(set)

    # ---------- 学習 ----------
    def learn_word(self, w: str, clause_head: bool = False, conj_tail: str = ""):
        if not w:
            return
        self.word_set.add(w)
        self.char_total.update(w)
        head, tail = w[0], w[-1]
        self.pos_count["head"][head] += 1
        self.pos_count["tail"][tail] += 1
        for ch in (w[1:-1] or w):
            self.pos_count["mid"][ch] += 1
        if clause_head:
            self.clause_head_count[w[0]] += 1
        if conj_tail and w.endswith(conj_tail):
            for ch in conj_tail:
                self.pos_count["conj"][ch] += 1

    def learn_conjugation(self, words):
        """共通語幹ペアから活用語尾を学ぶ。食べる/食べた → 語幹 食べ に {る,た}。"""
        ws = sorted(self.word_set & set(words) or words)
        for i, a in enumerate(ws):
            for b in ws[i + 1:]:
                if len(a) >= 2 and len(b) >= 2 and a[0] == b[0]:
                    k = min(len(a), len(b))
                    stem = 0
                    while stem < k and a[stem] == b[stem]:
                        stem += 1
                    if 1 <= stem < len(a) and stem < len(b):
                        self.conj[a[:stem]].add(a[stem:])
                        self.conj[a[:stem]].add(b[stem:])
        return self.conj

    def conjugate(self, stem: str):
        cand = self.conj.get(stem, set())
        return sorted(((t, self.word_score(stem + t)) for t in cand),
                      key=lambda x: -x[1])

    # ---------- ゲート (引数を持ち、状況で場合分けする) ----------
    def gate(self, ch: str, role: str, ctx: dict = None) -> float:
        """文字 ch が状況 ctx のもとで役割 role を担える蓋然性 (0..1)。"""
        ctx = ctx or {}
        t = self.char_total[ch] or 1
        ev = []

        # 場合分け 1: 役割ごとの基本証拠
        base = self.pos_count[role][ch] / t
        ev.append(base)

        # 場合分け 2: 文節先頭かどうかで語頭証拠を補強
        if role == "head" and ctx.get("clause_head"):
            ev.append(self.clause_head_count[ch] / t)

        # 場合分け 3: 前後の文字種による文脈証拠
        prev, nxt = ctx.get("prev"), ctx.get("next")
        if role == "mid" and prev is not None and prev != ch:
            # 隣接異文字で語中の可能性を補強
            ev.append(0.3 * self.pos_count["mid"][ch] / t)
        if role == "tail" and nxt is None:
            # 文末に近いなら語尾証拠を補強
            ev.append(0.5 * self.pos_count["tail"][ch] / t)
        if role == "conj" and ctx.get("after_stem"):
            ev.append(self.pos_count["conj"][ch] / t)

        return min(1.0, noisy_or(ev))

    def requirements(self, ch: str, ctx: dict = None) -> dict:
        """文字から要件を策定する: どの役割のゲートが開くか。"""
        return {r: round(self.gate(ch, r, ctx), 3) for r in ROLES}

    def word_score(self, w: str, ctx: dict = None) -> float:
        """語の適合度: 各文字の最良ゲートを AND で束ねる (蓋然的 AND)。"""
        if not w:
            return 0.0
        ev = []
        for i, ch in enumerate(w):
            c = {
                "clause_head": ctx.get("clause_head", False) if ctx else False and i == 0,
                "prev": w[i - 1] if i else None,
                "next": w[i + 1] if i + 1 < len(w) else None,
                "after_stem": ctx.get("after_stem", False) if ctx else False,
            }
            ev.append(max(self.gate(ch, r, c) for r in ROLES))
        return noisy_and(max(e, FLOOR) for e in ev)
