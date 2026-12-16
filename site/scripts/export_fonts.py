import os, sys, UnityPy
env = UnityPy.load(sys.argv[1])
for obj in env.objects:
    if obj.type.name != "Font":
        continue
    d = obj.read()
    data = bytes(d.m_FontData) if d.m_FontData else b""
    if not data:
        print(f"{d.m_Name}: no embedded data"); continue
    ext = ".otf" if data[:4] == b"OTTO" else ".ttf"
    path = os.path.join(sys.argv[2], d.m_Name + ext)
    if not os.path.exists(path):
        open(path, "wb").write(data)
        print(f"{d.m_Name}{ext}: {len(data)} bytes")
