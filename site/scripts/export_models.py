"""Writes models.json, the sprites each ship and rocket prefab draws, and the planet images, for the replay viewer.

The client loads a ship's look with Resources.Load("ships/<Model>"), where Model is the capital_ships column for the
ship's level, and a rocket's with the projectiles Model column ("projectiles/<name>"). Resources paths come from the
ResourceManager object in the game data. Each prefab is a tree of SpriteRenderers: the hull (on the GameObject named
like the prefab), a selection glow (a sprite ending in _Glow) and engine flames. The sprite names do not always follow the prefab name (Fighter_Cerberus3_DrkNeb_lv1 draws
Fighter_Cerberus_DrkNeb), so they are read from the prefab.

Planets load from "planets/<model>/lv0", where model is the planet's AppearanceModels entry at its
AppearanceVariation. Every planet body sprite is named "lv0", so the sprite export keeps only one of them; this
script saves each as planets/<model>.png instead, at most 256 pixels across. Their keys in models.json are lower case,
as Resources paths are. Stars are left out: they are drawn mostly with particle systems, which a sprite cannot stand
in for.

Usage: python -I export_models.py <Unity Data folder> <output folder>
"""
import os

import json
import sys

import UnityPy
from PIL import Image, ImageChops

FOLDERS = {"ships": "ships/", "projectiles": "projectiles/"}
IMAGE_SIZE = 256


def renderers(game_object, out):
    for component in game_object.m_Component:
        pointer = component.component if hasattr(component, "component") else component
        try:
            target = pointer.read()
        except Exception:
            continue
        kind = target.object_reader.type.name
        if kind == "SpriteRenderer" and target.m_Sprite.path_id:
            out.append((game_object.m_Name, target.m_Sprite.read().m_Name, target.m_SortingOrder))
        if kind == "Transform":
            for child in target.m_Children:
                renderers(child.read().m_GameObject.read(), out)
    return out


def describe(root):
    found = renderers(root, [])
    glow = next((sprite for _, sprite, _ in found if sprite.endswith("_Glow")), None)
    body = next((sprite for owner, sprite, _ in found if owner == root.m_Name and not sprite.endswith("_Glow")), None)
    if body is None:
        others = [(order, sprite) for owner, sprite, order in found if not sprite.endswith("_Glow") and not sprite.startswith("currency_impulse")]
        body = max(others)[1] if others else None
    return {"sprite": body, "glow": glow}


def save_image(sprite, path, mask=None):
    image = sprite.image.convert("RGBA")
    image.thumbnail((IMAGE_SIZE, IMAGE_SIZE))
    # Planet sprites are opaque, with space drawn black; the game masks them in its Masked Planet shader with the
    # material's _MaskTex (Planet_Mask), so the sprite's alpha is multiplied by that mask: its alpha when it has one,
    # else its brightness. Without a mask, brightness stands in for it, so the black around a planet turns transparent.
    if mask is not None:
        shape = mask.convert("RGBA").resize(image.size)
        cut = shape.getchannel("A") if shape.getchannel("A").getextrema() != (255, 255) else shape.convert("L")
        image.putalpha(ImageChops.multiply(image.getchannel("A"), cut))
    elif image.getchannel("A").getextrema() == (255, 255):
        red, green, blue, _ = image.split()
        brightness = Image.eval(ImageChops.lighter(ImageChops.lighter(red, green), blue), lambda v: min(255, v * 4))
        image.putalpha(brightness)
    image.save(path)
    return {"width": image.width, "height": image.height}


def body_sprite(root):
    """(sprite, mask) for the SpriteRenderer on the prefab's root object, else the largest one under it: its sprite,
    and the image of its material's _MaskTex, or None."""
    candidates = []

    def walk(game_object, depth):
        for component in game_object.m_Component:
            pointer = component.component if hasattr(component, "component") else component
            try:
                target = pointer.read()
            except Exception:
                continue
            kind = target.object_reader.type.name
            if kind == "SpriteRenderer" and target.m_Sprite.path_id:
                sprite = target.m_Sprite.read()
                candidates.append((depth == 0, sprite.m_Rect.width * sprite.m_Rect.height, sprite, mask_image(target)))
            if kind == "Transform":
                for child in target.m_Children:
                    if child.path_id:
                        walk(child.read().m_GameObject.read(), depth + 1)

    walk(root, 0)
    best = max(candidates, key=lambda c: (c[0], c[1])) if candidates else None
    return (best[2], best[3]) if best else (None, None)


def mask_image(renderer):
    """The image of a renderer's first material's _MaskTex, or None."""
    try:
        material = renderer.m_Materials[0].read()
        for name, entry in material.m_SavedProperties.m_TexEnvs:
            if name == "_MaskTex" and entry.m_Texture.path_id:
                return entry.m_Texture.read().image
    except Exception:
        return None
    return None


def main(data_dir, out_dir):
    env = UnityPy.load(data_dir)
    manager = next(obj.read() for obj in env.objects if obj.type.name == "ResourceManager")
    models = {kind: {} for kind in FOLDERS}
    # The Resources table lists a prefab once per object in it; only the GameObject entries are prefab roots.
    for path, pointer in manager.m_Container:
        kind = next((k for k, folder in FOLDERS.items() if path.startswith(folder)), None)
        if kind is None or not pointer.path_id or pointer.type.name != "GameObject":
            continue
        root = pointer.read()
        if root.m_Name not in models[kind]:
            models[kind][root.m_Name] = describe(root)
    os.makedirs(os.path.join(out_dir, "planets"), exist_ok=True)
    models["planets"] = {}
    for path, pointer in manager.m_Container:
        if not pointer.path_id or pointer.type.name != "GameObject":
            continue
        parts = path.split("/")
        if parts[0] != "planets" or len(parts) != 3 or parts[2] != "lv0" or parts[1] in models["planets"]:
            continue
        sprite, mask = body_sprite(pointer.read())
        if sprite is not None:
            models["planets"][parts[1]] = save_image(sprite, os.path.join(out_dir, "planets", f"{parts[1]}.png"), mask)
    for kind in models:
        models[kind] = dict(sorted(models[kind].items()))
    with open(f"{out_dir}/models.json", "w") as f:
        json.dump(models, f, indent=1)
    print(", ".join(f"{len(v)} {k}" for k, v in models.items()))


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
