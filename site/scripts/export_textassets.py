import os, sys, collections
import UnityPy

src, out = sys.argv[1], sys.argv[2]
env = UnityPy.load(src)
type_counts = collections.Counter()
seen_names = collections.Counter()
for obj in env.objects:
    type_counts[obj.type.name] += 1
    if obj.type.name != "TextAsset":
        continue
    data = obj.read()
    name = data.m_Name or f"unnamed_{obj.path_id}"
    seen_names[name] += 1
    if seen_names[name] > 1:
        name = f"{name}__{seen_names[name]}"
    script = data.m_Script
    raw = script.encode("utf-8", "surrogateescape") if isinstance(script, str) else bytes(script)
    with open(os.path.join(out, name + ".txt"), "wb") as fh:
        fh.write(raw)
for t, n in type_counts.most_common(25):
    print(f"{t}: {n}")
