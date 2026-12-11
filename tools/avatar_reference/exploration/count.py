import sys, os, re
root = sys.argv[1]; out = open(sys.argv[2], "w")
files = []
for dp, dn, fn in os.walk(root):
    for f in fn: files.append(os.path.join(dp, f))
for p in sorted(files):
    d = open(p, "rb").read()
    strb = d.count(b"STRB")
    names = sorted(set(m.group().decode() for m in re.finditer(rb"[\w\-]+\.MsLiveAvatarAsset", d)))
    if strb or names:
        print(f"{os.path.relpath(p, root)}: STRB={strb} MsLiveAvatarAsset names={len(names)}")
        out.write(p + "\n" + "\n".join("   " + n for n in names) + "\n")
