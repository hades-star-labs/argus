import os, shutil, sys
from PIL import Image
src, dst, max_width = sys.argv[1], sys.argv[2], int(sys.argv[3])
resized = 0
for name in os.listdir(src):
    if not name.endswith(".png") or name.startswith("_"):
        continue
    with Image.open(os.path.join(src, name)) as im:
        if im.width <= max_width:
            shutil.copyfile(os.path.join(src, name), os.path.join(dst, name))
            continue
        height = round(im.height * max_width / im.width)
        im.resize((max_width, height), Image.LANCZOS).save(os.path.join(dst, name), optimize=True)
        resized += 1
print(f"resized {resized} sprites wider than {max_width}px")
