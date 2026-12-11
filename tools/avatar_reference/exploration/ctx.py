import sys, re, os
pat = re.compile(sys.argv[1].encode(), re.I)
for p in sys.argv[2:]:
    d = open(p, "rb").read()
    seen = []
    for m in re.finditer(rb"[\x20-\x7e]{5,}", d):
        s = m.group()
        if pat.search(s):
            t = s.decode()[:140]
            if t not in seen: seen.append(t)
    for m in re.finditer(rb"(?:\x00[\x20-\x7e]){5,}", d):
        s = m.group().decode("utf-16-be")
        if pat.search(s.encode()):
            t = "U16:" + s[:140]
            if t not in seen: seen.append(t)
    print("=====", os.path.basename(p), len(seen))
    for t in seen[:int(os.environ.get("MAXN", "60"))]: print("  ", t)
