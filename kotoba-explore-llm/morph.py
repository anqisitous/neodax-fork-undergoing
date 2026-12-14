# morph.py — 助詞で意味を区切る分かち書き。
# 「[自分 読んだ 言語 中枢]に[探索機を渡し][文章を書けるようにする。]」
# の「に / を」に当たる単語で区切り、助詞は無視する。

# 区切り助詞 (この前後で文節を切る)。読みの等価な揺れも収める。
KUTOUTEN = "、。！？!?\n"
JOSHI = [
    "において", "について", "としても", "ならば", "からは", "までも",
    "によって", "としては", "への", "には", "では", "では",
    "の", "に", "へ", "を", "が", "は", "で", "と", "も", "や", "か",
    "から", "より", "って", "た", "だ", "ば", "ね", "よ", "な",
]

def split_clauses(text: str):
    """文 → 文節リスト。各文節は助詞を除いた内容語列。"""
    out = []
    buf = []
    i = 0
    while i < len(text):
        ch = text[i]
        if ch in KUTOUTEN:
            if buf:
                out.append("".join(buf).strip())
                buf = []
            i += 1
            continue
        matched = False
        for j in JOSHI:
            if text.startswith(j, i):
                # 助詞の直前に日本語があるときだけ区切る (英単語の途中を守る)
                if buf:
                    out.append("".join(buf).strip())
                    buf = []
                i += len(j)
                matched = True
                break
        if not matched:
            buf.append(ch)
            i += 1
    if buf:
        out.append("".join(buf).strip())
    return [c for c in out if c]

def tokenize(clause: str):
    """文節 → 内容語トークン列。英数の連なりは 1 語、それ以外は 1 字ずつも許す。"""
    toks, cur = [], ""
    for ch in clause:
        if ch.isspace():
            if cur: toks.append(cur); cur = ""
        elif ch.isascii() and (ch.isalnum() or ch in "_-.#/"):
            cur += ch
        else:
            if cur: toks.append(cur); cur = ""
            toks.append(ch)
    if cur: toks.append(cur)
    return toks

def segment(text: str):
    """テキスト → [[語…], [語…], …] の文節木素。助詞は捨てる。"""
    segs = []
    for clause in split_clauses(text):
        toks = tokenize(clause)
        if toks:
            segs.append(toks)
    return segs
