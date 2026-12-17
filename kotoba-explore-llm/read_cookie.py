#!/usr/bin/env python3
# read_cookie.py — ブラウザ app パスからログイン cookie を cookie.tsv に落とす
# 使い方: read_cookie.py <app パス> [host フィルタ]  (例: read_cookie.py /Applications/Brave\ Browser.app codewars)
# 出力:   cookie.tsv (<host>\t<cookie>) — webfetch が読む。既存行は残す (追記)
import sys,os,sqlite3,hashlib,subprocess,tempfile,shutil

app=sys.argv[1]
flt=sys.argv[2] if len(sys.argv)>2 else None
# 1) cookie DB を探す。app バンドルには無い — Application Support 側:
#    <app の bundle id に対応するフォルダ>/<Default|Profile */>/Cookies
import plistlib
sup=os.path.expanduser("~/Library/Application Support")
ident=None
try:
    with open(os.path.join(app,"Contents","Info.plist"),"rb") as f:
        ident=plistlib.load(f).get("CFBundleIdentifier")
except Exception: pass
cand=[]
if ident:
    cand+= [os.path.join(sup,ident), os.path.join(sup,os.path.basename(app.rstrip('/'))),
            os.path.join(sup,ident.split('.')[-1])]
dbs=[]
for c in cand:
    if os.path.isdir(c):
        for root,_,files in os.walk(c):
            if "Cookies" in files and (os.path.basename(root)=="Default" or os.path.basename(root).startswith("Profile ")):
                dbs.append(os.path.join(root,"Cookies"))
if not dbs:  # 最後の手段: Application Support 全体から同じ名前のフォルダを探す
    for root,_,files in os.walk(sup):
        if "Cookies" in files and os.path.basename(root) in ("Default",):
            dbs.append(os.path.join(root,"Cookies"))
if not dbs:
    print("cookie DB が見つからない:",app); sys.exit(1)
dbs=dbs[:8]  # 走査は打ち切り (8 プロファイルまで)
    if os.path.basename(root) in ("Default",) or os.path.basename(root).startswith("Profile "):
        if "Cookies" in files: dbs.append(os.path.join(root,"Cookies"))
if not dbs:
    print("cookie DB が見つからない:",app); sys.exit(1)
# 2) Keychain の鍵 (app 名から "<名前> Safe Storage" を引く)
name=ident.split('.')[-1].replace("-Browser","").replace("Browser","Brave") if ident else os.path.basename(app.rstrip('/')).replace(" Browser","")
tryname=[f"{name} Safe Storage"]
if ident: tryname.append(f"{os.path.basename(app.rstrip('/')).replace(' Browser','')} Safe Storage")
key=""
for tn in tryname:
    key=subprocess.run(["security","find-generic-password","-w","-s",tn],capture_output=True,text=True).stdout.strip()
    if key: break
if not key:
    print("Keychain に鍵がない:",tryname); sys.exit(1)
k=hashlib.pbkdf2_hmac('sha1',key.encode(),b'saltysalt',1003,16)
out=open("cookie.tsv","ab")
added=0
tmp=tempfile.mktemp()
for db in dbs:
    shutil.copy(db,tmp)
    try: con=sqlite3.connect(tmp)
    except Exception: continue
    for host,enc in con.execute("SELECT host_key,encrypted_value FROM cookies WHERE encrypted_value IS NOT NULL"):
        if flt and flt not in host: continue
        if enc[:3]==b'v10':
            iv,ct=enc[3:19],enc[19:]
        elif enc[:3]==b'v11':
            print("v11 (未対応) :",host); continue
        else: continue
        p=subprocess.run(["openssl","enc","-d","-aes-128-cbc","-K",k.hex(),"-iv",iv.hex()],
                         input=ct,capture_output=True)
        val=p.stdout.strip()
        i=val.find(b'eyJ')  # くずの先頭 16 バイトを落として ASCII 境界に寄せる
        if i>0: val=val[i:]
        if not val: continue
        host=host.lstrip('.')
        out.write(f"{host}\t{val.decode('ascii',errors='replace')}\n".encode())
        added+=1
    con.close()
out.close()
print(f"cookie.tsv に {added} 件追加 (host フィルタ={flt or 'なし'})")
