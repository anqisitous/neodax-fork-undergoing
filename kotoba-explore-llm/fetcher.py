# fetcher.py — 自作ミニブラウザ。curl_cffi で TLS 指紋を偽装して取得する。
# Cloudflare の basic 挑戦は chrome124 指紋で通る実績がある。
from curl_cffi import requests

_UA_IMPERSONATE = "chrome124"

def fetch(url: str, timeout: int = 30) -> str:
    r = requests.get(url, impersonate=_UA_IMPERSONATE, timeout=timeout)
    r.raise_for_status()
    return r.text

def fetch_text(url: str, timeout: int = 30, limit: int = 200_000) -> str:
    """HTML を素朴に本文テキストへ。タグ落とし + スクリプト除去。"""
    import re, html
    try:
        h = fetch(url, timeout)
    except Exception as e:
        return ""
    h = re.sub(r"<(script|style)[^>]*>.*?</\1>", " ", h, flags=re.S | re.I)
    h = re.sub(r"<br\s*/?>", "\n", h, flags=re.I)
    h = re.sub(r"</(p|div|h[1-6]|li|pre|tr|td)>", "\n", h, flags=re.I)
    h = re.sub(r"<[^>]+>", " ", h)
    t = html.unescape(h)
    t = re.sub(r"[ \t\r]+", " ", t)
    t = re.sub(r"\n\s*\n+", "\n", t)
    return t.strip()[:limit]
