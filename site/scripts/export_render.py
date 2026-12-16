"""Writes render.json and the textures the replay viewer needs to draw the solar-system map the way the client does.

The client builds its map from prefabs: the star (Resources/Stars/<model>), the Bomber coverage and Blue Star star
damage overlays on hex cells, the Blue Star collapse circles, asteroid fields, ship health bars, shield effects, the
selection arrow, the Destroyer threat circle and Cerberus bases (Resources/CerberusStations/<model>). Colours and sizes live in those prefabs and in fields of the client's
Main object, not in code. An IL2CPP build carries no type trees for its scripts, so they are generated from the game
binary and its metadata (TypeTreeGeneratorAPI, the generator UnityPy uses).

Each prefab is flattened into drawable layers in the prefab's own units (Unity units; one logic unit is 0.002):
  image   a sprite name (drawn from the sprite export) or "tex:<texture>" (saved here, under textures/)
  m       the 2D affine matrix [a, b, c, d, e, f] that maps a unit square centred on the origin, image upright, onto the
          layer's place in the prefab, y up
  blend   "normal", "add" or "multiply", from the material's shader
  colour  the effective colour multiplied into the image: the renderer colour times the shader tint (legacy particle
          shaders double their tint)
  kind    "sprite", "quad" (a mesh with a texture) or "particle" (a particle system drawn as one particle of its start
          size and colour; the client animates these)
  path    the GameObject path inside the prefab, so a caller can pick parts (such as one state of an indicator)
Inactive objects are left out with everything under them.

Usage: python -I export_render.py <Unity Data folder> <libil2cpp.so> <global-metadata.dat> <textassets folder> <out>
"""
import csv
import hashlib
import json
import math
import os
import sys

import UnityPy
from PIL import Image
from TypeTreeGeneratorAPI import TypeTreeGenerator
from UnityPy.helpers.TypeTreeNode import TypeTreeNode

TEXTURE_SIZE = 512
# Shaders whose programs were read from the build (an Android build stores its GLES3 programs as GLSL source in the
# Shader's compressed blob) with their blend state, by lower-case name: how each colours its texture ("none": the
# texture as it is, so a material's leftover _Color is not applied; "double": 2 * colour * _TintColor) and blends.
# Maskable Mesh (the home star buildings' models) draws _MainTex opaque, unlit, culling back faces. Masked City (their
# lights) computes 2 * vertex colour * _TintColor * _MainTex, its alpha times _MaskTex's red, blends SrcAlpha One and
# draws both faces.
READ_SHADERS = {
    "hades' star/maskable mesh": {"tint": "none", "blend": "normal", "cull": "back"},
    "hades' star/planets/masked city": {"tint": "double", "blend": "add", "cull": "off"},
}
# Star prefabs by name: Red, Dark Red and Blue Stars, the Quantum (corporation) Star, and the home stars (one look per
# appearance, ClientStar.CreateStar).
STAR_PREFIXES = ("DRed_Star_", "Red_Star", "Blue_Star", "Corp_Star", "Home_Star")
# Main fields holding prefabs the map draws, and the names they get in render.json.
MAIN_PREFABS = {
    "SectorAttackRangeIndicatorPrefab": "bomberCoverage",
    "SectorStarDamageIndicatorPrefab": "starDamage",
    "BlueStarRangeIndicatorPrefab": "killCircle",
    "SelectionIndicatorFx": "selection",
    "DestroyerThreatPrefab": "destroyerThreat",
    "ShipPivotPrefab": "pivot",
    "AsteroidFieldPrefabs_RS": "asteroidsRS",
    "AsteroidFieldPrefabs_BS": "asteroidsBS",
    "AsteroidField_Credits": "asteroidsCredits",
    "BatteryProjectilePrefab": "batteryProjectile",
    "StrongBatteryProjectilePrefab": "strongBatteryProjectile",
    "ExplosionFX_Cerberus": "explosionCerberus",
    "ExplosionPrefab": "explosion",
    "DestinyThreatPrefab": "destinyThreat",
    "VengeanceThreatPrefab": "vengeanceThreat",
    "LeapThreatPrefab": "leapThreat",
    "DispatchThreatPrefab": "dispatchThreat",
    "TeleportIndicatorPrefab": "teleportIndicator",
    "GenericAOEIndicator": "areaDamage",
    "RouteDestinationIndicatorPrefab": "routeDestination",
    "SolitudeIndicatorPrefab": "solitude",
    "ShipSpawnerPrefab": "shipSpawner",
    "AsteroidFieldPrefabs": "asteroids",
    "NumShipmentIndicator": "numShipments",
    "MinerRouteIndicatorPrefab": "minerRoute",
    "HexCellUnderExplorationPrefab": "underExploration",
    "SectorRevealFx": "sectorReveal",
    "BSAnomalyPrefab": "bsAnomaly",
}
# Main prefabs whose TextMesh labels are exported too, as "text" layers: the countdown on a hex being scanned
# (ClientSector.SetUnderExploration).
TEXT_PREFABS = {"underExploration", "numShipments", "minerRoute"}
# Main prefabs whose root the client places itself, so the root's own transform is left out: the shipment count panel
# (ShipmentIndicator sets its local position).
PLACED_PREFABS = {"numShipments"}
# The parts of the HUD prefab (Main.HUDPrefab) exported as a layout: the player's level and name (ProfilePanel, with its
# PlayerIndicator) and the column of credits, hydrogen, crystals and ships (HUDCurrencyDisplay).
HUD_PARTS = ("ProfilePanel", "HUDCurrencyDisplay")
# Fields of the HUD scripts that hold colours the client switches between (CreditsDisplayPanel and FuelDisplayPanel's
# fill colours by how full the storage is).
HUD_COLOUR_FIELDS = ("DefaultColor", "CapacityWarningColor", "CapacityFullWarningColor")
# Columns of the modules table naming module_fx prefabs, and the names they get in render.json's "moduleEffects".
MODULE_FX_COLUMNS = {"ClientActivationFx": "charge", "ActivateFX": "activate", "ActivationTargetFX": "target",
                     "SustainedFX": "sustained", "SustainedFX_Enemy": "sustainedEnemy"}
# A module_fx prefab the client plays by name rather than from the table (an Impulse module's range, OnModuleActivated).
EXTRA_MODULE_FX = ("Impulse_Sustained",)
MAIN_BEAMS = {"EnemyBeamPrefab": "enemy", "FriendlyBeamPrefab": "friendly", "NeutralBeamPrefab": "neutral"}
MAIN_COLOURS = [
    "OwnFleetColor", "CerberusColor", "DarkCerberusColor", "QuantumCerberusColor", "BlueStarBotShips", "EnemyWSShips",
    "FriendlyWSShips", "OtherPlayersColor", "HealthStateColors", "ModuleColorsByType", "AOEColor", "RedPreset",
    "RedPreset_Light", "BluePreset", "GreenPreset", "PurplePreset_Light", "SelectedFleetRouteColor",
    "SelectedFleetDepartingRouteColor", "UndiscoveredHexFillColor", "BluePreset_Light", "YellowPreset_Light", "GreenPreset_Light", "YellowPreset",
]
CAMERA_FIELDS = ["MinZoomFactor", "MaxZoomFactor", "InitialZoomFactor", "MinOrthoSize", "MaxOrthoSize", "MaxScaleZoomLevel", "MinScaleZoomLevel"]


class Exporter:
    def __init__(self, data_dir, binary, metadata, out_dir):
        self.env = UnityPy.load(data_dir)
        self.generator = TypeTreeGenerator(self.env.objects[0].assets_file.unity_version)
        with open(binary, "rb") as b, open(metadata, "rb") as m:
            self.generator.load_il2cpp(b.read(), m.read())
        self.nodes = {}
        self.out_dir = out_dir
        self.textures = {}
        # Whether flatten exports TextMesh labels as "text" layers; only for TEXT_PREFABS.
        self.texts = False
        # Whether flatten draws textured meshes into images (baked_mesh); only for building models and the Blue Star
        # anomaly, whose looks are mostly meshes.
        self.bake = False
        # Whether flatten exports particle systems that draw a sprite from their texture sheet module; only for the home
        # stars, whose sun is made of them.
        self.sheet_sprites = False
        # Inactive objects flatten draws all the same, by path id (a building's working indicator).
        self.force_active = set()
        self.baked = {}
        os.makedirs(os.path.join(out_dir, "textures"), exist_ok=True)

    # ---------- scripts ----------

    def script(self, reader):
        """(class name, fields) of a MonoBehaviour, read with a generated type tree."""
        behaviour = reader.read(check_read=False)
        script = behaviour.m_Script.read()
        key = (script.m_AssemblyName, f"{script.m_Namespace}.{script.m_ClassName}" if script.m_Namespace else script.m_ClassName)
        if key not in self.nodes:
            self.nodes[key] = TypeTreeNode.from_list(json.loads(self.generator.get_nodes_as_json(*key)))
        return script.m_ClassName, reader.read_typetree(self.nodes[key], check_read=False)

    def resolve(self, owner, reference):
        """The object a serialized {m_FileID, m_PathID} reference in owner's file points at."""
        file_id, path_id = reference["m_FileID"], reference["m_PathID"]
        if not path_id:
            return None
        if file_id == 0:
            return owner.assets_file.objects.get(path_id)
        name = owner.assets_file.externals[file_id - 1].path.split("/")[-1].lower()
        for obj in self.env.objects:
            if obj.path_id == path_id and obj.assets_file.name.lower() == name:
                return obj
        return None

    def game_object(self, reader):
        if reader is None:
            return None
        if reader.type.name == "GameObject":
            return reader.read()
        return reader.read(check_read=False).m_GameObject.read()

    # ---------- textures and materials ----------

    def texture(self, pointer):
        if not pointer.path_id:
            return None
        texture = pointer.read()
        name = texture.m_Name
        if name not in self.textures:
            try:
                image = texture.image.convert("RGBA")
                image.thumbnail((TEXTURE_SIZE, TEXTURE_SIZE))
                image.save(os.path.join(self.out_dir, "textures", f"{name}.png"))
                self.textures[name] = [texture.m_Width, texture.m_Height]
            except Exception:
                self.textures[name] = None
        return f"tex:{name}" if self.textures[name] else None

    def material(self, pointer):
        if not pointer.path_id:
            return {}
        material = pointer.read()
        try:
            shader = material.m_Shader.read().m_ParsedForm.m_Name if material.m_Shader.path_id else ""
        except Exception:
            shader = ""
        properties = material.m_SavedProperties
        textures = {name: entry.m_Texture for name, entry in properties.m_TexEnvs if entry.m_Texture.path_id}
        colours = {name: [c.r, c.g, c.b, c.a] for name, c in properties.m_Colors}
        floats = {name: value for name, value in properties.m_Floats}
        return {"name": material.m_Name, "shader": shader, "textures": textures, "colours": colours, "floats": floats}

    def activated_indicator(self, root):
        """(path inside the prefab, path id) of the object its root's BuildingActivatedIndicator turns on, or None."""
        target = None
        for component in root.m_Component:
            reader = (component.component if hasattr(component, "component") else component).deref()
            if reader.type.name != "MonoBehaviour":
                continue
            try:
                name, fields = self.script(reader)
            except Exception:
                continue
            if name == "BuildingActivatedIndicator" and fields.get("ActivatedIndicator", {}).get("m_PathID"):
                target = self.resolve(reader, fields["ActivatedIndicator"])
        if target is None:
            return None
        found = self.path_to(root, target.path_id)
        return (found, target.path_id) if found else None

    def path_to(self, root, wanted):
        """The path inside root's prefab of the object with path id wanted, as walk names layers, or None."""

        def find(game_object, path):
            path = f"{path}/{game_object.m_Name}" if path else game_object.m_Name
            if game_object.object_reader.path_id == wanted:
                return path
            for child in self.ui_children(game_object) or self.transform_children(game_object):
                found = find(child, path)
                if found:
                    return found
            return None

        return find(root, "")

    def warp_lane_hub(self, root):
        """({"active", "inactive", "beam"}, path ids to draw though inactive) for a root carrying WarpLaneHubStateManager,
        else None. active and inactive are the paths of its EnabledRoot, shown while the hub's lane is active, and its
        DisabledRoot, shown otherwise; both are inactive in the prefab. beam is its ActiveBeam, the F3DBeam line the
        client draws from the hub to the hub it is linked to while the lane is active: the line's texture, colour and
        blend, its width in Unity units (the width curve's start times the multiplier), the texture's repeats per Unity
        unit of length (F3DBeam.SetBeamPositions: beamScale / 10) and how fast it scrolls (UVTime a second, AnimateUV)."""
        for component in root.m_Component:
            reader = (component.component if hasattr(component, "component") else component).deref()
            if reader.type.name != "MonoBehaviour":
                continue
            try:
                name, fields = self.script(reader)
            except Exception:
                continue
            if name != "WarpLaneHubStateManager":
                continue
            enabled, disabled = self.resolve(reader, fields["EnabledRoot"]), self.resolve(reader, fields["DisabledRoot"])
            beam_object = self.game_object(self.resolve(reader, fields["ActiveBeam"]))
            line = (self.beam(beam_object) or [None])[0]
            if enabled is None or disabled is None or line is None:
                return None
            for part in beam_object.m_Component:
                target = (part.component if hasattr(part, "component") else part).deref()
                if target.type.name == "LineRenderer":
                    parameters = target.read().m_Parameters
                    keys = parameters.widthCurve.m_Curve
                    line["width"] = round(parameters.widthMultiplier * (keys[0].value if keys else 1), 4)
                elif target.type.name == "MonoBehaviour":
                    try:
                        script_name, beam_fields = self.script(target)
                    except Exception:
                        continue
                    if script_name == "F3DBeam":
                        line["repeat"] = round(beam_fields["beamScale"] / 10, 4)
                        line["scroll"] = round(beam_fields["UVTime"], 4) if beam_fields.get("AnimateUV") else 0
            return ({"active": self.path_to(root, enabled.path_id), "inactive": self.path_to(root, disabled.path_id), "beam": line},
                    {enabled.path_id, disabled.path_id})
        return None

    def ring(self, ring):
        """A ShipmentsInfoRing object: its local position, its layers without its own transform, and its parts."""
        at = None
        parts = {}
        for component in ring.m_Component:
            reader = (component.component if hasattr(component, "component") else component).deref()
            if reader.type.name == "Transform":
                position = reader.read().m_LocalPosition
                at = [round(position.x, 4), round(position.y, 4)]
            elif reader.type.name == "MonoBehaviour":
                try:
                    name, fields = self.script(reader)
                except Exception:
                    continue
                if name == "ShipmentsInfoRing":
                    for field in ("Ring", "Fillbar", "ShipmentsImage"):
                        target = self.resolve(reader, fields[field]) if fields.get(field, {}).get("m_PathID") else None
                        parts[field] = self.game_object(target).m_Name if target is not None else None
        return {"at": at, "layers": self.flatten(ring, own_transform=False), "parts": parts}

    def transform_children(self, game_object):
        for component in game_object.m_Component:
            reader = (component.component if hasattr(component, "component") else component).deref()
            if reader.type.name == "Transform":
                return [child.read().m_GameObject.read() for child in reader.read().m_Children if child.path_id]
        return []

    def baked_mesh(self, mesh_pointer, texture_pointer, world, cull_back):
        """A textured mesh drawn as the map camera sees it. The camera (Solar System Camera) is orthographic and looks
        along +z unrotated, so each vertex goes through world, the object's full 3x4 matrix in the prefab root's frame,
        and lands at its x and y, nearer the camera the lower its z. Each pixel is the texture at the nearest triangle's
        UVs, wrapped (a depth buffer); with cull_back, triangles whose vertex normals face away from the camera are left
        out, as the shader's Cull Back does. Saved under textures/ as mesh_<mesh>_<texture>_<placement>.png, with
        {image, centre, size} in the root's units for a quad layer, and depth, the mesh's mean z. The material's colour
        is the layer's, as for any quad. None for a mesh with no UVs or no triangles."""
        from UnityPy.helpers.MeshHelper import MeshHandler
        mesh = mesh_pointer.read()
        texture = texture_pointer.read()
        placement = hashlib.md5(repr([[round(v, 4) for v in row] for row in world] + [cull_back]).encode()).hexdigest()[:8]
        key = f"mesh_{mesh.m_Name}_{texture.m_Name}_{placement}"
        if key in self.baked:
            return self.baked[key]
        self.baked[key] = None
        try:
            handler = MeshHandler(mesh)
            handler.process()
            raw, uvs, normals = handler.m_Vertices, handler.m_UV0, handler.m_Normals
            triangles = [tuple(triangle) for submesh in handler.get_triangles() for triangle in submesh]
            source = texture.image.convert("RGBA")
        except Exception:
            return None
        if not uvs or not triangles:
            return None
        vertices = [self.apply3(world, vertex) for vertex in raw]
        if cull_back and normals:
            # Normals turn by the inverse transpose of the linear part; a face whose mean normal points along +z faces
            # away from the camera.
            normal_matrix = self.inverse_transpose3(world)
            facing = [sum(normal_matrix[2][k] * normal[k] for k in range(3)) for normal in normals]
            triangles = [t for t in triangles if facing[t[0]] + facing[t[1]] + facing[t[2]] < 0]
        xs, ys = [v[0] for v in vertices], [v[1] for v in vertices]
        left, right, bottom, top = min(xs), max(xs), min(ys), max(ys)
        if right - left <= 0 or top - bottom <= 0 or not triangles:
            return None
        scale = TEXTURE_SIZE / max(right - left, top - bottom)
        width, height = max(1, round((right - left) * scale)), max(1, round((top - bottom) * scale))
        out = Image.new("RGBA", (width, height), (0, 0, 0, 0))
        pixels, texels = out.load(), source.load()
        tw, th = source.size
        depth = [math.inf] * (width * height)

        def place(index):
            x, y = vertices[index][0], vertices[index][1]
            return (x - left) * scale, (top - y) * scale

        for a, b, c in triangles:
            (ax, ay), (bx, by), (cx, cy) = place(a), place(b), place(c)
            za, zb, zc = vertices[a][2], vertices[b][2], vertices[c][2]
            area = (bx - ax) * (cy - ay) - (cx - ax) * (by - ay)
            if abs(area) < 1e-9:
                continue
            for py in range(max(0, int(min(ay, by, cy))), min(height, int(max(ay, by, cy)) + 1)):
                for px in range(max(0, int(min(ax, bx, cx))), min(width, int(max(ax, bx, cx)) + 1)):
                    sx, sy = px + 0.5, py + 0.5
                    wa = ((bx - sx) * (cy - sy) - (cx - sx) * (by - sy)) / area
                    wb = ((cx - sx) * (ay - sy) - (ax - sx) * (cy - sy)) / area
                    wc = 1 - wa - wb
                    if wa < 0 or wb < 0 or wc < 0:
                        continue
                    z = wa * za + wb * zb + wc * zc
                    if z >= depth[py * width + px]:
                        continue
                    u = wa * uvs[a][0] + wb * uvs[b][0] + wc * uvs[c][0]
                    v = wa * uvs[a][1] + wb * uvs[b][1] + wc * uvs[c][1]
                    texel = texels[int((u % 1) * tw) % tw, int((1 - v % 1) * th) % th]
                    if texel[3]:
                        pixels[px, py] = texel
                        depth[py * width + px] = z
        out.save(os.path.join(self.out_dir, "textures", f"{key}.png"))
        self.textures[key] = [width, height]
        self.baked[key] = {"image": f"tex:{key}", "centre": [round((left + right) / 2, 5), round((top + bottom) / 2, 5)],
                           "size": [round(right - left, 5), round(top - bottom, 5)], "depth": sum(v[2] for v in vertices) / len(vertices)}
        return self.baked[key]

    # ---------- 3D placement (building models) ----------

    @staticmethod
    def local3(transform):
        """A transform's local matrix as 3 rows of [x, y, z, translation]: scale, then its full rotation, then position."""
        p, q, s = transform.m_LocalPosition, transform.m_LocalRotation, transform.m_LocalScale
        x, y, z, w = q.x, q.y, q.z, q.w
        rotation = [[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                    [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                    [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]]
        position = (p.x, p.y, p.z)
        return [[rotation[i][0] * s.x, rotation[i][1] * s.y, rotation[i][2] * s.z, position[i]] for i in range(3)]

    @staticmethod
    def compose3(m, n):
        return [[sum(m[i][k] * n[k][j] for k in range(3)) + (m[i][3] if j == 3 else 0) for j in range(4)] for i in range(3)]

    @staticmethod
    def apply3(m, point):
        return [m[i][0] * point[0] + m[i][1] * point[1] + m[i][2] * point[2] + m[i][3] for i in range(3)]

    @staticmethod
    def inverse_transpose3(m):
        (a, b, c), (d, e, f), (g, h, i) = [row[:3] for row in m]
        det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g)
        if abs(det) < 1e-12:
            return [[0, 0, 0], [0, 0, 0], [0, 0, 0]]
        cofactors = [[e * i - f * h, -(d * i - f * g), d * h - e * g],
                     [-(b * i - c * h), a * i - c * g, -(a * h - b * g)],
                     [b * f - c * e, -(a * f - c * d), a * e - b * d]]
        return [[value / det for value in row] for row in cofactors]

    @staticmethod
    def seen(m):
        """The 2D layer matrix of a 3D one as the map camera sees it: its x and y basis vectors' x and y, and its origin's."""
        return [m[0][0], m[1][0], m[0][1], m[1][1], m[0][3], m[1][3]]

    @staticmethod
    def billboard(m):
        """A particle's 2D matrix under a 3D one: particles face the camera, so they keep the transform's size (the cube
        root of its volume scale) whatever its tilt, placed at its origin as seen."""
        (a, b, c), (d, e, f), (g, h, i) = [row[:3] for row in m]
        size = abs(a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g)) ** (1 / 3)
        return [size, 0, 0, size, m[0][3], m[1][3]]

    @staticmethod
    def blend(shader):
        lowered = shader.lower()
        if lowered in READ_SHADERS:
            return READ_SHADERS[lowered]["blend"]
        if "multiply" in lowered:
            return "multiply"
        # The game's compiled NonOverlappingParticles shader (Suspend's and Barrier's rings) cannot be read; its textures
        # are opaque on black, which only an additive blend draws without black squares.
        if "additive" in lowered or "nonoverlappingparticles" in lowered:
            return "add"
        return "normal"

    @staticmethod
    def tint(material, base):
        """base colour times the shader's tint: legacy particle shaders compute 2 * colour * _TintColor."""
        colours = material.get("colours", {})
        shader = material.get("shader", "").lower()
        if shader in READ_SHADERS:
            tint = READ_SHADERS[shader]["tint"]
            if tint == "double" and "_TintColor" in colours:
                return [min(4.0, 2 * base[i] * colours["_TintColor"][i]) for i in range(4)]
            return list(base)
        if "multiply" in shader:
            return list(base)
        if "particles" in shader and "_TintColor" in colours:
            tint = colours["_TintColor"]
            return [min(4.0, 2 * base[i] * tint[i]) for i in range(4)]
        if "_Color" in colours and "sprites" not in shader:
            colour = colours["_Color"]
            return [base[i] * colour[i] for i in range(4)]
        return list(base)

    # ---------- prefab flattening ----------

    @staticmethod
    def multiply(m, n):
        a, b, c, d, e, f = m
        a2, b2, c2, d2, e2, f2 = n
        return [a * a2 + c * b2, b * a2 + d * b2, a * c2 + c * d2, b * c2 + d * d2, a * e2 + c * f2 + e, b * e2 + d * f2 + f]

    def local(self, transform):
        p, q, s = transform.m_LocalPosition, transform.m_LocalRotation, transform.m_LocalScale
        # Rotation about z only: the map is drawn from straight above, so tilts about x or y are ignored. Building
        # models, which are 3D, are placed with their full transforms instead (walk's 3D placement).
        angle = 2 * math.atan2(q.z, q.w) if abs(q.x) < 1e-3 and abs(q.y) < 1e-3 else 0.0
        cos, sin = math.cos(angle), math.sin(angle)
        return [cos * s.x, sin * s.x, -sin * s.y, cos * s.y, p.x, p.y]

    def flatten(self, root, own_transform=True):
        """own_transform=False leaves out the root's own position, rotation and scale, for prefabs whose root the
        client places and scales itself."""
        layers = []
        self.walk(root, [1, 0, 0, 1, 0, 0], "", layers, own_transform)
        if self.bake:
            # Farthest first (the highest z, the camera looking along +z): an order the viewer can paint in, standing in
            # for the depth test the game's meshes and the sprites drawn after them share. Equal depths keep the
            # prefab's order.
            depths = [layer["depth"] for layer in layers]
            for layer in layers:
                del layer["depth"]
            layers = [layer for _, layer in sorted(zip(depths, layers), key=lambda pair: -pair[0])]
        return layers

    def walk(self, game_object, parent, path, layers, own_transform=True, parent3=None):
        """parent3 is the parent's full 3D matrix (local3), followed alongside parent while building models are baked
        (self.bake): their layers are then placed as the camera sees them in 3D (seen, billboard), not by z rotation
        only."""
        if not game_object.m_IsActive and game_object.object_reader.path_id not in self.force_active:
            return
        first = len(layers)
        path = f"{path}/{game_object.m_Name}" if path else game_object.m_Name
        parent3 = parent3 or [[1, 0, 0, 0], [0, 1, 0, 0], [0, 0, 1, 0]]
        matrix, matrix3, children, particle_renderer, particle, levels = parent, parent3, [], None, None, None
        # The place without the object's own rotation and scale, for particle systems the client rescales to a module's
        # effect radius (ClientObject.CreateModuleFX sets each system's localScale to the effect's diameter).
        unscaled = parent
        components = []
        scripts = []
        for component in game_object.m_Component:
            pointer = component.component if hasattr(component, "component") else component
            try:
                components.append((pointer, pointer.read()))
            except Exception:
                # A script component whose fields read only with a generated type tree (script).
                try:
                    levels = self.levels_shown(pointer.deref()) or levels
                    scripts.append(pointer.deref())
                except Exception:
                    pass
                continue
        for pointer, target in components:
            if target.object_reader.type.name in ("Transform", "RectTransform"):
                matrix = self.multiply(parent, self.local(target)) if own_transform else parent
                if own_transform:
                    unscaled = self.multiply(parent, [1, 0, 0, 1, target.m_LocalPosition.x, target.m_LocalPosition.y])
                    matrix3 = self.compose3(parent3, self.local3(target))
                    own_scale = target.m_LocalScale.x
                    if self.bake:
                        position = target.m_LocalPosition
                        matrix = self.seen(matrix3)
                        unscaled = self.seen(self.compose3(parent3, [[1, 0, 0, position.x], [0, 1, 0, position.y], [0, 0, 1, position.z]]))
                children = [child for child in target.m_Children if child.path_id]
        for pointer, target in components:
            kind = target.object_reader.type.name
            if kind == "SpriteRenderer" and target.m_Enabled and target.m_Sprite.path_id:
                sprite = target.m_Sprite.read()
                # The exported images are the sprite's packed rectangle (UnityPy Sprite.image: textureRect), which can
                # leave out a transparent border of the full rectangle (m_Rect); the layer covers just that part, placed
                # where it sits in the full rectangle (textureRectOffset), relative to the pivot.
                ppu = sprite.m_PixelsToUnits
                full, packed, offset, pivot = sprite.m_Rect, sprite.m_RD.textureRect, sprite.m_RD.textureRectOffset, sprite.m_Pivot
                width, height = packed.width / ppu, packed.height / ppu
                # flipX mirrors the sprite about its pivot, so an off-centre pivot puts the image on the other side.
                flip = -1 if target.m_FlipX else 1
                centre = [flip * (offset.x + packed.width / 2 - pivot.x * full.width) / ppu, (offset.y + packed.height / 2 - pivot.y * full.height) / ppu]
                material = self.material(target.m_Materials[0]) if target.m_Materials else {}
                colour = [target.m_Color.r, target.m_Color.g, target.m_Color.b, target.m_Color.a]
                layers.append(self.layer(path, "sprite", sprite.m_Name, matrix, centre, [flip * width, height], material, colour, target.m_SortingOrder))
                layers[-1]["id"] = pointer.path_id
            elif kind == "MeshRenderer" and target.m_Enabled and target.m_Materials:
                material = self.material(target.m_Materials[0])
                mesh_pointer = next((t.m_Mesh for _, t in components if t.object_reader.type.name == "MeshFilter" and t.m_Mesh.path_id), None)
                mesh = mesh_pointer.read().m_Name if mesh_pointer is not None else None
                texture = material.get("textures", {}).get("_MainTex") or material.get("textures", {}).get("_MaskTex")
                cull_back = READ_SHADERS.get(material.get("shader", "").lower(), {}).get("cull") == "back"
                baked = self.baked_mesh(mesh_pointer, texture, matrix3, cull_back) if self.bake and mesh not in (None, "Quad") and texture is not None else None
                if mesh == "Quad" and texture is not None:
                    image = self.texture(texture)
                    if image:
                        layers.append(self.layer(path, "quad", image, matrix, [0, 0], [1, 1], material, [1, 1, 1, 1], getattr(target, "m_SortingOrder", 0)))
                elif baked:
                    # The bake is already in the root's frame.
                    layers.append(self.layer(path, "quad", baked["image"], [1, 0, 0, 1, 0, 0], baked["centre"], baked["size"], material, [1, 1, 1, 1], getattr(target, "m_SortingOrder", 0)))
                    layers[-1]["depth"] = baked["depth"]
                elif mesh:
                    # Meshes other than quads (hex fills, circle outlines) are drawn by the viewer from their shape.
                    layers.append({"path": path, "kind": "mesh", "mesh": mesh, "m": matrix, "blend": self.blend(material.get("shader", "")),
                                   "colour": self.tint(material, [1, 1, 1, 1]), "order": getattr(target, "m_SortingOrder", 0)})
            elif kind == "TextMesh" and self.texts:
                # A world-space label: its text as the prefab holds it (the client replaces it), and the raw sizing
                # fields: Unity sizes a TextMesh glyph from CharacterSize, FontSize and the font's own size, and the font
                # size is not read here, so the viewer approximates the height.
                # A ColorRGBA is packed with red in the low byte, as Unity stores its bytes; UnityPy's r, g, b and a read
                # it the other way round (the miner route number then reads as its hex corners' purple, and the shipment
                # count as the game's light blue).
                colour = target.m_Color
                packed = getattr(colour, "rgba", None)
                if packed is not None:
                    rgba = [((packed >> shift) & 0xFF) / 255 for shift in (0, 8, 16, 24)]
                else:
                    rgba = [colour.a, colour.b, colour.g, colour.r]
                layers.append({"path": path, "kind": "text", "m": [round(v, 5) for v in matrix], "text": target.m_Text,
                               "characterSize": round(target.m_CharacterSize, 4), "fontSize": target.m_FontSize,
                               "anchor": target.m_Anchor, "alignment": target.m_Alignment,
                               "colour": [round(v, 4) for v in rgba], "order": 0})
            elif kind == "ParticleSystem":
                particle = target
            elif kind == "ParticleSystemRenderer" and target.m_Enabled:
                particle_renderer = target
            elif kind == "MonoBehaviour":
                levels = self.levels_shown(target.object_reader) or levels
                scripts.append(target.object_reader)
        if particle is not None and particle_renderer is not None and particle_renderer.m_Materials:
            try:
                initial = particle.InitialModule
                size = initial.startSize.scalar
                start = initial.startColor.maxColor
                colour = [start.r, start.g, start.b, start.a]
                material = self.material(particle_renderer.m_Materials[0])
                texture = material.get("textures", {}).get("_MainTex")
                image = self.texture(texture) if texture is not None else None
                # A system whose material has no texture and whose texture sheet module draws sprites (mode 1): its
                # first sprite, by name, as a home star's glow and ring are drawn (sheet_sprites).
                sheet = None
                uv = getattr(particle, "UVModule", None)
                if image is None and self.sheet_sprites and uv is not None and uv.enabled and getattr(uv, "mode", 0) == 1 and uv.sprites:
                    pointer = getattr(uv.sprites[0], "sprite", uv.sprites[0])
                    sheet = pointer.read().m_Name if pointer.path_id else None
                if image or sheet:
                    layers.append(self.layer(path, "particle", image or sheet, self.billboard(matrix3) if self.bake else matrix, [0, 0], [size, size], material, colour, 0))
                    if sheet:
                        layers[-1]["sprite"] = True
                    # unit: placed at one Unity unit of system scale, to be scaled by an effect's diameter; life: the
                    # particle's start lifetime in seconds; scaling: the system's scalingMode (0 Hierarchy and 1 Local
                    # scale its particles with the transform, 2 Shape only its emitter's shape).
                    layers[-1]["unit"] = [round(v, 5) for v in self.multiply(unscaled, [size, 0, 0, -size, 0, 0])]
                    layers[-1]["life"] = round(initial.startLifetime.scalar, 3)
                    layers[-1]["scaling"] = particle.scalingMode
                    # delay: seconds before the system starts (the system's startDelay); alpha: its colour over
                    # lifetime as [share of the lifetime, alpha] keys (ColorModule's gradient, times stored over 65535),
                    # when enabled.
                    delay = getattr(particle, "startDelay", None)
                    if delay is not None:
                        layers[-1]["delay"] = round(delay.scalar, 3)
                    # looping: false for a system that plays once when its object turns on, such as a building's
                    # activation burst.
                    layers[-1]["looping"] = bool(getattr(particle, "looping", True))
                    colour_module = getattr(particle, "ColorModule", None)
                    if colour_module is not None and colour_module.enabled:
                        gradient = colour_module.gradient.maxGradient
                        layers[-1]["alpha"] = [[round(getattr(gradient, f"atime{i}") / 65535, 3), round(getattr(gradient, f"key{i}").a, 3)]
                                               for i in range(gradient.m_NumAlphaKeys)]
            except Exception:
                pass
        if self.bake:
            # How far from the camera each of this object's layers sits (its origin's z, or a bake's mean), for drawing
            # a building's layers farthest first.
            for layer in layers[first:]:
                layer.setdefault("depth", matrix3[2][3])
        for child in children:
            self.walk(child.read().m_GameObject.read(), matrix, path, layers, parent3=matrix3)
        # A module effect's part shown only at some module levels (ModuleFxForSpecificLevels hides its object, and so
        # everything under it, when the module's level is not among Levels, or below Levels[0] with
        # ShowForAllGreaterLevels): each layer under it carries [levels, and above] for every such object above it.
        if levels is not None:
            for layer in layers[first:]:
                layer["levels"] = [levels] + layer.get("levels", [])
        # A building model's part the client rescales with the zoom (ZoomScaler.Update sets its localScale to MinScale
        # zoomed out, MaxScale zoomed in), such as each station's outer node, drawn here at the scale its prefab stores:
        # each layer under it carries [pivot x, pivot y, stored scale, MinScale, MaxScale], outermost first, to be
        # rescaled about the pivot (the node's origin as the camera sees it) by the scale for the zoom over the stored one.
        zoom = next((found for found in (self.zoom_scaler(reader) for reader in scripts) if found), None) if self.bake and own_transform else None
        if zoom is not None:
            entry = [round(matrix[4], 5), round(matrix[5], 5), round(own_scale, 5), round(zoom[0], 4), round(zoom[1], 4)]
            for layer in layers[first:]:
                layer["zoom"] = [entry] + layer.get("zoom", [])

    def zoom_scaler(self, reader):
        """(MinScale, MaxScale) of a ZoomScaler component, else None."""
        try:
            if reader.read(check_read=False).m_Script.read().m_ClassName != "ZoomScaler":
                return None
            fields = self.script(reader)[1]
            return float(fields["MinScale"]), float(fields["MaxScale"])
        except Exception:
            return None

    def levels_shown(self, reader):
        """[Levels, ShowForAllGreaterLevels] of a ModuleFxForSpecificLevels component, else None."""
        try:
            if reader.read(check_read=False).m_Script.read().m_ClassName != "ModuleFxForSpecificLevels":
                return None
            fields = self.script(reader)[1]
            return [list(fields.get("Levels") or []), bool(fields.get("ShowForAllGreaterLevels"))]
        except Exception:
            return None

    def layer(self, path, kind, image, matrix, centre, size, material, colour, order):
        placed = self.multiply(matrix, [size[0], 0, 0, -size[1], centre[0], centre[1]])
        return {"path": path, "kind": kind, "image": image, "m": [round(v, 5) for v in placed],
                "blend": self.blend(material.get("shader", "")), "colour": [round(v, 4) for v in self.tint(material, colour)], "order": order}

    # ---------- the export ----------

    def main_object(self):
        for obj in self.env.objects:
            if obj.type.name != "MonoBehaviour":
                continue
            try:
                name, fields = self.script(obj)
            except Exception:
                continue
            if name == "Main":
                return obj, fields
        raise SystemExit("no Main object in the data")

    def scripts_named(self, class_name):
        for obj in self.env.objects:
            if obj.type.name != "MonoBehaviour":
                continue
            try:
                behaviour = obj.read(check_read=False)
                if behaviour.m_Script.read().m_ClassName != class_name:
                    continue
                yield obj, self.script(obj)[1]
            except Exception:
                continue

    def run(self, textassets):
        main, fields = self.main_object()
        out = {"source": "the client's Main object and map prefabs, read by scripts/export_render.py"}

        def colour(value):
            return [round(value[k], 4) for k in "rgba"]

        out["palette"] = {name: ([colour(v) for v in fields[name]] if isinstance(fields[name], list) else colour(fields[name])) for name in MAIN_COLOURS if name in fields}

        camera = next((f for obj, f in self.scripts_named("SolarSystemCamera") if self.game_object(obj).m_Name == "Solar System Camera"), None)
        out["camera"] = {name: round(camera[name], 4) for name in CAMERA_FIELDS} if camera else None
        out["camera"]["logicToUnity"] = 0.002

        out["prefabs"] = {}
        for field, name in MAIN_PREFABS.items():
            references = fields.get(field)
            references = references if isinstance(references, list) else [references]
            self.texts = name in TEXT_PREFABS
            self.bake = name == "bsAnomaly"
            own = name not in PLACED_PREFABS
            flattened = [self.flatten(self.game_object(self.resolve(main, reference)), own) for reference in references if reference and reference["m_PathID"]]
            self.texts = self.bake = False
            out["prefabs"][name] = flattened if isinstance(fields.get(field), list) else (flattened[0] if flattened else None)

        hud_root = self.game_object(self.resolve(main, fields["HUDPrefab"]))
        out["hud"] = self.hud(hud_root)

        out["beams"] = {}
        for field, name in MAIN_BEAMS.items():
            root = self.game_object(self.resolve(main, fields[field]))
            out["beams"][name] = self.beam(root)

        route_root = self.game_object(self.resolve(main, fields["RouteSegmentPrefab"]))
        out["route"] = self.beam(route_root)

        manager = next(o.read() for o in self.env.objects if o.type.name == "ResourceManager")
        container = {path: pointer for path, pointer in manager.m_Container if pointer.path_id and pointer.type.name == "GameObject"}

        ship = next((self.game_object(obj) for obj, _ in self.scripts_named("ClientCapitalShip")), None)
        out["prefabs"]["shipBars"] = self.flatten(ship) if ship else None
        # The object every building hangs its model on (ClientSpaceBuilding): its construction and scan fill bar
        # (ConstructOrUpgradeFillbar) among other parts.
        building = next((self.game_object(obj) for obj, _ in self.scripts_named("ClientSpaceBuilding")), None)
        out["prefabs"]["buildingFrame"] = self.flatten(building) if building else None
        # A planet's shipment ring sits InfoRingOffsetY above it, times the planet's scale (ClientPlanet.Refresh).
        planet_script = next((fields for obj, fields in self.scripts_named("ClientPlanet")), None)
        out["planetInfoRingOffsetY"] = round(planet_script["InfoRingOffsetY"], 4) if planet_script else None
        planet_root = self.game_object(self.resolve(main, fields["ClientPlanetPrefab"])) if fields.get("ClientPlanetPrefab") else None
        planet_bar = next((self.game_object(obj) for obj, _ in self.scripts_named("PlanetHealthBar")), None)
        out["prefabs"]["planetBar"] = self.flatten(planet_bar) if planet_bar else None

        out["stars"] = {}
        for obj, star in self.scripts_named("ClientStar"):
            root = self.game_object(obj)
            if not root.m_Name.startswith(STAR_PREFIXES):
                continue
            nebula = self.resolve(obj, star["NebulaRenderer"]) if star.get("NebulaRenderer") else None
            nebula_entry = None
            if nebula is not None:
                renderer = nebula.read()
                material = self.material(renderer.m_Materials[0])
                nebula_entry = {
                    "shader": material["shader"],
                    "textures": {k: self.texture(v) for k, v in material["textures"].items()},
                    "colours": {k: [round(x, 4) for x in v] for k, v in material["colours"].items() if k in ("_Color", "_Color2", "_TintColor")},
                    "scroll": round(star["NebulaScrollSpeed"], 4),
                    "scaleAtMaxZoom": star["NebulaScaleAtMaxZoom"],
                    "scaleAtMinZoom": star["NebulaScaleAtMinZoom"],
                }
            # Children the client shows only at times: the nebula (drawn from nebula_entry), the supernova, the selection,
            # and the rush effect it plays when a flare-up is rushed (RushTimerFx, StartRushAnimation).
            hidden = {"Nebula", "supernovaFX", "Selected_Fx"}
            rush = self.resolve(obj, star["RushTimerFx"]) if star.get("RushTimerFx") and star["RushTimerFx"]["m_PathID"] else None
            if rush is not None:
                hidden.add(rush.read().m_Name)
            self.sheet_sprites = root.m_Name.startswith("Home_Star")
            every = self.flatten(root)
            self.sheet_sprites = False
            layers = [layer for layer in every if not layer["path"].split("/")[1:2] or layer["path"].split("/")[1] not in hidden]
            # The particle systems the client ramps up before a supernova, or before a Quantum Star's flare-up, and leaves
            # at full emission (MaxSuperNovaVFXEmission) through the flare-up (ClientStar.SupernovaFX,
            # UpdateSupernovaAppearance).
            flare_names = set()
            for reference in star.get("SupernovaFX") or []:
                system = self.resolve(obj, reference) if reference and reference["m_PathID"] else None
                if system is not None:
                    flare_names.add(self.game_object(system).m_Name)
            flare = [layer for layer in every if flare_names & set(layer["path"].split("/")[1:])]
            out["stars"][root.m_Name] = {"skyboxTint": colour(star["SkyboxTintColor"]), "nebula": nebula_entry, "layers": layers,
                                         "flare": flare, "flareEmission": star.get("MaxSuperNovaVFXEmission")}

        scaler = next((fields for _, fields in self.scripts_named("PlanetScaler")), None)
        out["planetScaler"] = {key: scaler[key] for key in ("MaxScale", "StartScalingAfterZoomLevel")} if scaler else None
        # A base's ScaleRoot grows as the view zooms out, by these fields of its ClientCerberusStation.
        out["baseScalers"] = {self.game_object(obj).m_Name: {key: fields[key] for key in ("MaxScale", "StartScalingAfterZoomLevel") if key in fields}
                              for obj, fields in self.scripts_named("ClientCerberusStation")}
        out["skybox"] = self.skybox()
        out["ships"] = self.ships(container)
        out["shipCargo"] = self.cargo_bays(container)
        out["bases"] = self.bases(container)
        # A moon (ClientMoon.createMoon loads Resources/moon): its image, which the client turns to the star, its
        # shadow and its shipment ring.
        # The client places the moon's root itself, so the root's own transform is left out.
        moon = container.get("moon")
        moon_root = moon.read() if moon is not None else None
        out["prefabs"]["moon"] = self.flatten(moon_root, own_transform=False) if moon_root is not None else None
        # The line of a moon's orbit (ClientMoon's LineRenderer, 0.125 units wide, white, faded in once the camera's
        # zoom factor is at most SolarSystemCamera.MoonRevealZoomFactor): its material's texture, blend and tint.
        moon_object, moon_script = next(((obj, fields) for obj, fields in self.scripts_named("ClientMoon")), (None, None))
        orbit_reference = moon_script.get("m_orbitalPathMaterial") if moon_script else None
        orbit_material = self.resolve(moon_object, orbit_reference) if orbit_reference and orbit_reference.get("m_PathID") else None
        orbit = self.material(orbit_material) if orbit_material is not None else {}
        texture = orbit.get("textures", {}).get("_MainTex")
        camera_script = next((f for obj, f in self.scripts_named("SolarSystemCamera") if self.game_object(obj).m_Name == "Solar System Camera"), None)
        out["moonOrbit"] = {"image": self.texture(texture) if texture is not None else None, "blend": self.blend(orbit.get("shader", "")),
                            "colour": [round(v, 4) for v in self.tint(orbit, [1, 1, 1, 1])] if orbit else [1, 1, 1, 1], "width": 0.125,
                            "revealZoom": round(camera_script["MoonRevealZoomFactor"], 4) if camera_script and "MoonRevealZoomFactor" in camera_script else None}
        # The shipment ring a planet or moon shows (ShipmentsInfoRing), without its own transform, which the client sets:
        # a planet's at planetInfoRingOffsetY times the planet's scale above it, at that scale (ClientPlanet.Refresh), a
        # moon's where the prefab puts it ("at") at the scale ClientMoon gives it. "parts" names the objects the ring
        # script colours and scales: Ring, Fillbar (scaled across to the share of shipments) and ShipmentsImage.
        out["rings"] = {}
        for key, root in (("planet", planet_root), ("moon", moon_root)):
            ring = next((child for child in self.transform_children(root) if child.m_Name == "InfoRing"), None) if root is not None else None
            if ring is not None:
                out["rings"][key] = self.ring(ring)
        # Building models, by the spacebuildings table's PrefabModel in lower case: ClientSpaceBuilding.LoadModel loads
        # spacebuildings/<PrefabModel>, and Resources paths ignore case (the table's station_trade is station_Trade). The
        # build menu's (_ui), _hs and icon variants are not drawn on the map.
        out["buildings"] = {}
        # The part of a building's model the client shows only while the building works, scanning or researching
        # (BuildingActivatedIndicator.ActivatedIndicator, ClientSpaceBuilding.Update and IsBuildingWorking), as the path
        # its layers start with.
        out["buildingIndicators"] = {}
        # A warp lane hub's two looks and the line of its lane (warp_lane_hub), by model.
        out["warpLaneHubs"] = {}
        for path, pointer in container.items():
            if path.startswith("spacebuildings/") and not path.endswith(("_ui", "_hs", "_buildicon")):
                name = path.split("/", 1)[1]
                root = pointer.read()
                indicator = self.activated_indicator(root)
                lane = self.warp_lane_hub(root)
                # The indicator and a hub's looks are inactive in the prefab, so they are drawn as though on, for the
                # viewer to show the one that applies.
                self.force_active = ({indicator[1]} if indicator else set()) | (lane[1] if lane else set())
                self.bake = True
                out["buildings"].setdefault(name, self.flatten(root))
                self.bake = False
                self.force_active = set()
                if indicator:
                    out["buildingIndicators"][name] = indicator[0]
                if lane:
                    out["warpLaneHubs"][name] = lane[0]
        # Planet bodies: the width in Unity units of the sprite on the root of planets/<model>/lv0, which the client
        # loads as the planet's SpriteRenderer and the image models.json (scripts/export_models.py) saves, without
        # the root's own scale: the client sets that to PlanetSize / 100 times PlanetScaler's zoom growth
        # (ClientPlanet.LoadPlanetImage, ClientPlanet.Refresh).
        out["planets"] = {}
        for path, pointer in container.items():
            parts = path.split("/")
            if parts[0] == "planets" and len(parts) == 3 and parts[2] == "lv0" and parts[1] not in out["planets"]:
                root = pointer.read()
                sprites = [layer for layer in self.flatten(root, own_transform=False) if layer["kind"] == "sprite" and layer["path"] == root.m_Name]
                if sprites:
                    out["planets"][parts[1]] = round(math.hypot(sprites[0]["m"][0], sprites[0]["m"][1]), 4)

        # A rocket's impact and destroyed effects (projectiles table ImpactFX and DestroyedFX, which the client loads from
        # Resources by that path when the rocket lands or is shot down), by their lower-case path.
        out["projectileFx"] = {path: self.flatten(pointer.read()) for path, pointer in container.items()
                               if path.startswith("projectiles/") and (path.endswith("hit_fx") or path.endswith("death_fx"))}
        out["moduleEffects"], out["moduleFx"] = {}, {}
        for module, effects in self.module_effects(textassets).items():
            out["moduleEffects"][module] = effects
            for name in [value for key, value in effects.items() if key in MODULE_FX_COLUMNS.values() and value] + list(EXTRA_MODULE_FX):
                pointer = container.get(f"module_fx/{name}".lower())
                if pointer is not None and name not in out["moduleFx"]:
                    out["moduleFx"][name] = self.flatten(pointer.read())

        # The one-off burst a star plays when its supernova, or a Quantum Star's flare-up, is SupernovaFXSpawnTimeSec away
        # (stars table SupernovaFX, which ClientStar.UpdateSupernovaAppearance loads from Resources as stars/<name> and
        # puts on the star system's effects root), by star model.
        for model, (name, lead) in self.star_bursts(textassets).items():
            pointer = container.get(f"stars/{name}".lower())
            if pointer is not None and model in out["stars"]:
                out["stars"][model]["burst"] = self.flatten(pointer.read())
                out["stars"][model]["burstLead"] = lead

        out["shields"] = {}
        for name, (effect, enemy) in self.shield_effects(textassets).items():
            for variant in filter(None, (effect, enemy)):
                pointer = container.get(f"module_fx/{variant}".lower())
                if pointer is not None and variant not in out["shields"]:
                    out["shields"][variant] = self.flatten(pointer.read())
            out["shields"].setdefault("byModule", {})[name] = {"own": effect, "enemy": enemy or effect}

        with open(os.path.join(self.out_dir, "render.json"), "w") as f:
            json.dump(out, f, indent=1)
        print(f"{len(out['stars'])} stars, {len(out['prefabs'])} prefabs, {len(out['shields']) - 1} shield effects, {len([t for t in self.textures.values() if t])} textures")

    # ---------- the HUD ----------

    def hud(self, root):
        """HUD_PARTS of the HUD prefab as a layout, in the canvas's units (the client scales the canvas by
        Screen.width / 1920 * 0.4 * InterfaceScale, ClientSettingsManager.RefreshUIScale). Each node, active ones only:
          name, rect      the RectTransform: anchorMin, anchorMax, anchoredPosition, sizeDelta, pivot, scale
          image           an Image: its sprite, colour, type (0 simple, 1 sliced, 3 filled), and for a filled image the
                          fill method (4 radial 360), origin, direction and amount; a sliced one's sprite border
                          [left, bottom, right, top] in sprite pixels, with the sprite's pixels per unit, its full size
                          and the image's pixels per unit multiplier
          text            a TextMeshProUGUI: its text, size, colour, alignment and auto sizing
          layout          a vertical or horizontal layout group; element, a LayoutElement; fitter, a ContentSizeFitter
          outline         an Outline effect
          colours         the HUD_COLOUR_FIELDS of a panel script
        """
        def find(game_object, name):
            if game_object.m_Name == name:
                return game_object
            for child in self.ui_children(game_object):
                found = find(child, name)
                if found is not None:
                    return found
            return None

        return {part: self.ui_node(found) for part in HUD_PARTS if (found := find(root, part)) is not None}

    def ui_children(self, game_object):
        for component in game_object.m_Component:
            reader = (component.component if hasattr(component, "component") else component).deref()
            if reader.type.name == "RectTransform":
                return [child.read().m_GameObject.read() for child in reader.read().m_Children if child.path_id]
        return []

    def ui_node(self, game_object):
        def pair(v):
            return [round(v.x, 3), round(v.y, 3)]

        def colour(c):
            return [round(c[k], 4) for k in "rgba"]

        node = {"name": game_object.m_Name}
        for component in game_object.m_Component:
            reader = (component.component if hasattr(component, "component") else component).deref()
            if reader.type.name == "RectTransform":
                rect = reader.read()
                node["rect"] = {"anchorMin": pair(rect.m_AnchorMin), "anchorMax": pair(rect.m_AnchorMax), "position": pair(rect.m_AnchoredPosition),
                                "size": pair(rect.m_SizeDelta), "pivot": pair(rect.m_Pivot), "scale": [round(rect.m_LocalScale.x, 3), round(rect.m_LocalScale.y, 3)]}
                continue
            if reader.type.name != "MonoBehaviour":
                continue
            try:
                name, fields = self.script(reader)
            except Exception:
                continue
            if not fields.get("m_Enabled", 1):
                continue
            if name == "Image":
                sprite = self.resolve(reader, fields["m_Sprite"])
                image = {"sprite": None, "colour": colour(fields["m_Color"]), "type": fields["m_Type"]}
                if sprite is not None:
                    data = sprite.read()
                    image["sprite"] = data.m_Name
                    if fields["m_Type"] == 1:
                        border = data.m_Border
                        image["border"] = [round(border.x, 2), round(border.y, 2), round(border.z, 2), round(border.w, 2)]
                        image["spriteSize"] = [round(data.m_Rect.width, 2), round(data.m_Rect.height, 2)]
                        image["ppu"] = round(data.m_PixelsToUnits, 3)
                        image["ppuMultiplier"] = round(fields.get("m_PixelsPerUnitMultiplier", 1) or 1, 3)
                if fields["m_Type"] == 3:
                    image["fill"] = {"method": fields["m_FillMethod"], "origin": fields["m_FillOrigin"], "clockwise": bool(fields["m_FillClockwise"]),
                                     "amount": round(fields["m_FillAmount"], 3)}
                node["image"] = image
            elif name == "TextMeshProUGUI":
                node["text"] = {"text": fields["m_text"], "size": round(fields["m_fontSize"], 2), "colour": colour(fields["m_fontColor"]),
                                "horizontal": fields.get("m_HorizontalAlignment"), "vertical": fields.get("m_VerticalAlignment"),
                                "auto": [round(fields["m_fontSizeMin"], 2), round(fields["m_fontSizeMax"], 2)] if fields.get("m_enableAutoSizing") else None}
            elif name in ("VerticalLayoutGroup", "HorizontalLayoutGroup"):
                padding = fields["m_Padding"]
                node["layout"] = {"kind": "vertical" if name.startswith("Vertical") else "horizontal",
                                  "padding": [padding["m_Left"], padding["m_Right"], padding["m_Top"], padding["m_Bottom"]],
                                  "spacing": round(fields["m_Spacing"], 3), "alignment": fields["m_ChildAlignment"],
                                  "control": [bool(fields["m_ChildControlWidth"]), bool(fields["m_ChildControlHeight"])],
                                  "expand": [bool(fields["m_ChildForceExpandWidth"]), bool(fields["m_ChildForceExpandHeight"])]}
            elif name == "LayoutElement":
                node["element"] = {key[2].lower() + key[3:]: round(fields[key], 3) for key in
                                   ("m_MinWidth", "m_MinHeight", "m_PreferredWidth", "m_PreferredHeight", "m_FlexibleWidth", "m_FlexibleHeight")}
                node["element"]["ignore"] = bool(fields["m_IgnoreLayout"])
            elif name == "ContentSizeFitter":
                node["fitter"] = [fields["m_HorizontalFit"], fields["m_VerticalFit"]]
            elif name == "Outline":
                node["outline"] = {"colour": colour(fields["m_EffectColor"]), "distance": [round(fields["m_EffectDistance"]["x"], 2), round(fields["m_EffectDistance"]["y"], 2)]}
            elif any(field in fields for field in HUD_COLOUR_FIELDS):
                node["script"] = name
                node["colours"] = {field: colour(fields[field]) for field in HUD_COLOUR_FIELDS if field in fields}
            else:
                node.setdefault("scripts", []).append(name)
        node["children"] = [self.ui_node(child) for child in self.ui_children(game_object) if child.m_IsActive]
        return node

    def ships(self, container):
        """Each ships/<model> prefab's sprite layers (inactive ones, such as the selection glow, are left out)."""
        out = {}
        for path, pointer in container.items():
            if path.startswith("ships/"):
                root = pointer.read()
                out.setdefault(root.m_Name, [layer for layer in self.flatten(root) if layer["kind"] == "sprite"])
        return out

    def cargo_bays(self, container):
        """Each ships/<model> prefab's cargo bay (ShipModel.ShipmentsArea, a TransportShipmentIcon), where the client
        stacks a bar for the shipments and one for each artifact aboard (RecreateShipmentIcons), between the hull's
        lower layers and its top:
          area      the bay object's matrix in the prefab, y up (the parent of the bars)
          x, startY the bar prefab's (ShipmentIconPrefab) local x and y: the first bar's foot sits at startY
          width     its x scale; maxScale its y scale, which the full hold fills
          image     its sprite; box the packed image's centre and size at scale 1, from the sprite's pivot
          order     its sorting order"""
        out = {}
        for path, pointer in container.items():
            if not path.startswith("ships/"):
                continue
            root = pointer.read()
            if root.m_Name in out:
                continue
            bay = self.cargo_bay(root, [1, 0, 0, 1, 0, 0])
            if bay is not None:
                out[root.m_Name] = bay
        return out

    def cargo_bay(self, game_object, parent):
        transform, icon = None, None
        for component in game_object.m_Component:
            pointer = component.component if hasattr(component, "component") else component
            try:
                target = pointer.read()
                reader = target.object_reader
            except Exception:
                target, reader = None, pointer.deref()
            if target is not None and reader.type.name == "Transform":
                transform = target
            elif reader.type.name == "MonoBehaviour":
                try:
                    name, fields = self.script(reader)
                except Exception:
                    continue
                if name == "TransportShipmentIcon":
                    icon = self.resolve(reader, fields["ShipmentIconPrefab"])
        if transform is None:
            return None
        matrix = self.multiply(parent, self.local(transform))
        if icon is not None:
            renderer = icon.read()
            bar = next(target for target in (pointer.read() for pointer in
                                             (c.component if hasattr(c, "component") else c for c in renderer.m_GameObject.read().m_Component)
                                             if pointer.deref().type.name == "Transform"))
            sprite = renderer.m_Sprite.read()
            ppu = sprite.m_PixelsToUnits
            full, packed, offset, pivot = sprite.m_Rect, sprite.m_RD.textureRect, sprite.m_RD.textureRectOffset, sprite.m_Pivot
            return {"area": [round(v, 5) for v in matrix],
                    "x": round(bar.m_LocalPosition.x, 5), "startY": round(bar.m_LocalPosition.y, 5),
                    "width": round(bar.m_LocalScale.x, 5), "maxScale": round(bar.m_LocalScale.y, 5),
                    "image": sprite.m_Name,
                    "box": [round((offset.x + packed.width / 2 - pivot.x * full.width) / ppu, 5), round((offset.y + packed.height / 2 - pivot.y * full.height) / ppu, 5),
                            round(packed.width / ppu, 5), round(packed.height / ppu, 5)],
                    "order": renderer.m_SortingOrder}
        for child in transform.m_Children:
            if child.path_id:
                found = self.cargo_bay(child.read().m_GameObject.read(), matrix)
                if found is not None:
                    return found
        return None

    def bases(self, container):
        """Each cerberusstations/<model> prefab's sprite and quad layers: what ClientCerberusStation draws under its
        ScaleRoot (its hull and shield bars are made at run time)."""
        out = {}
        for path, pointer in container.items():
            if path.startswith("cerberusstations/"):
                root = pointer.read()
                out.setdefault(root.m_Name, [layer for layer in self.flatten(root) if layer["kind"] in ("sprite", "quad")])
        return out

    def beam(self, root):
        """A LineRenderer prefab (weapon beam or route): its first line's texture, colour, blend and width."""
        if root is None:
            return None
        found = []

        def walk(game_object):
            if not game_object.m_IsActive:
                return
            for component in game_object.m_Component:
                pointer = component.component if hasattr(component, "component") else component
                try:
                    target = pointer.read()
                except Exception:
                    continue
                kind = target.object_reader.type.name
                if kind == "LineRenderer" and target.m_Materials:
                    material = self.material(target.m_Materials[0])
                    texture = material["textures"].get("_MainTex")
                    width = getattr(target.m_Parameters, "widthMultiplier", None)
                    found.append({"path": game_object.m_Name, "image": self.texture(texture) if texture is not None else None,
                                  "blend": self.blend(material["shader"]), "colour": [round(v, 4) for v in self.tint(material, [1, 1, 1, 1])],
                                  "width": round(width, 4) if width is not None else None})
                if kind == "Transform":
                    for child in target.m_Children:
                        if child.path_id:
                            walk(child.read().m_GameObject.read())

        walk(root)
        return found

    def skybox(self):
        """The map camera's skybox plane: its material's texture and tint. The client replaces the tint with the star's
        SkyboxTintColor (SolarSystemCamera.SetSkyboxTint). The PC build swaps in its own material (PCAssets), which
        this mobile data does not hold."""
        for obj, fields in self.scripts_named("SolarSystemCamera"):
            camera = self.game_object(obj)
            if camera.m_Name != "Solar System Camera":
                continue
            for layer in self.flatten(camera):
                if layer["kind"] == "quad":
                    return {"image": layer["image"], "blend": layer["blend"], "path": layer["path"]}
        return None

    @staticmethod
    def module_effects(textassets):
        """Module name -> the module_fx prefabs it plays (MODULE_FX_COLUMNS), whether its activation effect stays where
        it was fired (ActivateFXStaysInPlace) and whether its effects scale with the ship (ScaleEffectsWithZoom)."""
        effects = {}
        with open(os.path.join(textassets, "modules.txt"), newline="", encoding="utf-8") as f:
            for row in csv.DictReader(f):
                if not row.get("Name"):
                    continue
                entry = {name: row[column] for column, name in MODULE_FX_COLUMNS.items() if row.get(column)}
                if entry:
                    entry["stays"] = row.get("ActivateFXStaysInPlace") == "1"
                    entry["zoom"] = row.get("ScaleEffectsWithZoom") == "1"
                    effects[row["Name"]] = entry
        return effects

    @staticmethod
    def star_bursts(textassets):
        """Star model -> (SupernovaFX prefab name, SupernovaFXSpawnTimeSec), from the stars table, whose
        AppearanceModels lists a row's models separated by "!"."""
        bursts = {}
        with open(os.path.join(textassets, "stars.txt"), newline="", encoding="utf-8") as f:
            for row in csv.DictReader(f):
                if row.get("AppearanceModels") and row.get("SupernovaFX"):
                    for model in row["AppearanceModels"].split("!"):
                        bursts[model] = (row["SupernovaFX"], int(row.get("SupernovaFXSpawnTimeSec") or 0))
        return bursts

    @staticmethod
    def shield_effects(textassets):
        """Shield module name -> (SustainedFX, SustainedFX_Enemy) prefab names, from the modules table."""
        effects = {}
        with open(os.path.join(textassets, "modules.txt"), newline="", encoding="utf-8") as f:
            for row in csv.DictReader(f):
                if row.get("SlotType") == "Shield" or "Shield" in row["Name"]:
                    if row.get("SustainedFX"):
                        effects[row["Name"]] = (row["SustainedFX"], row.get("SustainedFX_Enemy") or None)
        return effects


if __name__ == "__main__":
    data_dir, binary, metadata, textassets, out_dir = sys.argv[1:6]
    Exporter(data_dir, binary, metadata, out_dir).run(textassets)
