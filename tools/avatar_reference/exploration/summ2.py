import json, sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
r = json.load(open(sys.argv[1]))
ex = sys.argv[2]
from scan_lib import parse_xex
for fn, i in r["files"].items():
    if "files" in i:
        print("==", fn, i["display_name"], "ct", i["content_type"], "blocksep", i["block_sep"])
        for p, sz in i["files"]:
            extra = ""
            fp = os.path.join(ex, fn, *p.rstrip("/").split("/"))
            if not p.endswith("/") and os.path.exists(fp):
                with open(fp, "rb") as f: d = f.read()
                extra = d[:8].hex() + " " + "".join(chr(c) if 32 <= c < 127 else "." for c in d[:8])
                if d[:4] == b"XEX2":
                    x = parse_xex(d)
                    extra += f' enc={x.get("encryption")} cmp={x.get("compression")} tid={x.get("title_id")} name={x.get("original_name")} res={[a[0] for a in x.get("resources", [])][:8]}'
            print(f"   {p:50} {sz:10} {extra}")
