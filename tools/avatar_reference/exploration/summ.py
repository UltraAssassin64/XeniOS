import json, sys, collections
r = json.load(open(sys.argv[1]))
kinds = collections.Counter()
for fn, i in r["files"].items():
    kinds[(i["kind"], i["magic_ascii"][:4])] += 1
    line = f'{fn[:46]:46} {i["kind"]:10} {i["magic_hex"][:32]}'
    if "xex" in i:
        x = i["xex"]
        line += f' enc={x.get("encryption")} cmp={x.get("compression")} tid={x.get("title_id")} name={x.get("original_name")} res={[a[0] for a in x.get("resources", [])][:8]}'
    if "content_type" in i:
        line += f' ct={i["content_type"]} tid={i["title_id"]} name="{i["display_name"]}" nfiles={len(i.get("files", []))} err={i.get("stfs_error")}'
    if fn.startswith("L.") and i["kind"] != "XEX2":
        continue
    print(line)
print(kinds)
print("--- term hits (file, (ascii, utf16be, utf16le)) ---")
for t, l in r["term_hits"].items():
    print(t, len(l))
    for fn, v in l[:60]:
        print("   ", fn, v)
