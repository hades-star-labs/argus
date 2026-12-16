import os, sys, UnityPy
env = UnityPy.load(sys.argv[1])
done, failed = {}, []
for obj in env.objects:
    if obj.type.name != "Sprite":
        continue
    d = obj.read()
    try:
        img = d.image
    except Exception as exc:
        failed.append(f"{d.m_Name}: {exc}")
        continue
    area = img.width * img.height
    if done.get(d.m_Name, -1) >= area:
        continue
    img.save(os.path.join(sys.argv[2], d.m_Name + ".png"))
    done[d.m_Name] = area
print(f"exported {len(done)} sprites, {len(failed)} failed")
for f in failed[:10]:
    print("FAIL", f)
