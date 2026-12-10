# obj2shape.py   usage: python obj2shape.py model.obj [scale] [offset]
# scale  : OBJ units -> 0..4 grid units. Default 4 (1 OBJ unit = 1 block).
#          Blockbench-style 0..16 models: 0.25
# offset : added to OBJ coordinates BEFORE scaling. Default "auto":
#          0.5 if any coordinate is negative (model centred on origin), else 0.
#
# Each face is written with:
#   "dir"    : the block face the polygon belongs to (culling, AO, texture)
#   "normal" : the shading normal, snapped to one of the 26 directions the
#              shader's 2-bits-per-axis format can represent (components -1..1)
import sys, json, os, math

FACE_DIRS = {   # only used as a fallback for sloped faces
    "top": "y+", "bottom": "y-",
    "right": "x+", "left": "x-",
    "front": "z+", "back": "z-",
}
GRID = 4

path  = sys.argv[1]
scale = float(sys.argv[2]) if len(sys.argv) > 2 else 4.0
offset_arg = sys.argv[3] if len(sys.argv) > 3 else "auto"

def sub(a, b):   return [a[i] - b[i] for i in range(3)]
def dot(a, b):   return sum(a[i] * b[i] for i in range(3))
def cross(a, b): return [a[1]*b[2]-a[2]*b[1], a[2]*b[0]-a[0]*b[2], a[0]*b[1]-a[1]*b[0]]
def norm(a):
    l = math.sqrt(dot(a, a))
    return [x / l for x in a] if l > 1e-9 else None

# All 26 directions the shader's 2-bit-per-axis normal can represent.
CANDIDATES = [(x, y, z) for x in (-1, 0, 1) for y in (-1, 0, 1) for z in (-1, 0, 1)
              if (x, y, z) != (0, 0, 0)]

def snap_normal(n):
    """Nearest encodable direction. A 2:1 slope snaps to the closest one, not to an exact angle."""
    best, best_d = None, -2.0
    for c in CANDIDATES:
        l = math.sqrt(dot(c, c))
        d = dot(n, c) / l
        if d > best_d:
            best, best_d = c, d
    return list(best), best_d

# ---- read OBJ ----
verts, objs = [], {}
cur = os.path.splitext(os.path.basename(path))[0]
for line in open(path):
    t = line.split()
    if not t:
        continue
    if t[0] == "v":
        verts.append([float(x) for x in t[1:4]])
    elif t[0] in ("o", "g"):
        cur = t[1]
    elif t[0] == "f":
        ids = [int(p.split("/")[0]) for p in t[1:]]
        ids = [i - 1 if i > 0 else len(verts) + i for i in ids]
        objs.setdefault(cur, []).append([verts[i] for i in ids])

if offset_arg == "auto":
    offset = 0.5 if any(c < -0.01 for v in verts for c in v) else 0.0
    print(f"auto offset: {offset}")
else:
    offset = float(offset_arg)

def snap(p, ctx):
    out = []
    for x in p:
        s = (x + offset) * scale
        r = round(s)
        if abs(s - r) > 0.01:
            print(f"{ctx}: coordinate {s:.3f} is off the 0..{GRID} grid, snapped to {r}")
        if r < 0 or r > GRID:
            print(f"{ctx}: coordinate {r} outside 0..{GRID}")
        out.append(int(r))
    return tuple(out)

def dir_of(n):
    ax = max(range(3), key=lambda i: abs(n[i]))
    if abs(n[ax]) < 0.99:
        return None                       # sloped
    return "xyz"[ax] + ("+" if n[ax] > 0 else "-")

def face_normal(vertices, indices):
    for i in range(0, len(indices) - 2, 3):
        a, b, c = (vertices[indices[i + k]] for k in range(3))
        n = norm(cross(sub(b, a), sub(c, a)))
        if n:
            return n
    return None

def order_quad_as_loop(vertices, n):
    """Sort 4 coplanar points counter-clockwise about normal n (keeps the original winding)."""
    c = [sum(v[i] for v in vertices) / 4 for i in range(3)]
    u = norm(sub(vertices[0], c))
    w = cross(n, u)
    def angle(v):
        d = sub(v, c)
        return math.atan2(dot(d, w), dot(d, u))
    return sorted(vertices, key=angle)

# ---- build shapes ----
shapes = {}
for objname, polys in objs.items():
    parts = objname.split(".")            # "cube.Top" or "cube.Top.001"
    shape = parts[0]
    face  = parts[1].lower() if len(parts) > 1 else ""
    if face not in FACE_DIRS:
        print(f"{objname}: unknown face suffix '{face}', skipped")
        continue
    named_dir = FACE_DIRS[face]

    vertices, indices = [], []
    for poly in polys:
        ids = []
        for p in poly:
            key = snap(p, objname)
            if key not in vertices:
                vertices.append(key)
            ids.append(vertices.index(key))
        for i in range(1, len(ids) - 1):
            indices += [ids[0], ids[i], ids[i + 1]]

    n = face_normal(vertices, indices)
    if n is None:
        print(f"{objname}: degenerate face, skipped")
        continue

    real = dir_of(n)
    if real is None:
        d = named_dir                      # sloped: trust the name
    else:
        d = real                           # axis-aligned: trust the geometry
        if real != named_dir:
            print(f"{objname}: named {named_dir}, geometry says {real}; using {real}")

    # ---- shading normal ----
    normal, similarity = snap_normal(n)

    # sanity check: the normal must agree with the face's named direction
    ax = "xyz".index(d[0])
    sign = 1 if d[1] == "+" else -1
    if normal[ax] * sign <= 0:
        print(f"{objname}: normal {normal} disagrees with dir {d}, winding may be flipped; using dir")
        normal = [0, 0, 0]
        normal[ax] = sign
    elif similarity < 0.99:
        print(f"{objname}: normal is not exactly representable (closest match {normal}, "
              f"similarity {similarity:.3f})")

    # quads -> ordered loop with the standard index pattern (matches the AO flip)
    if len(vertices) == 4:
        vertices = order_quad_as_loop(vertices, n)
        indices = [0, 1, 2, 0, 2, 3]

    shapes.setdefault(shape, []).append({
        "dir": d,
        "texture": d,
        "normal": normal,
        "vertices": [list(v) for v in vertices],
        "indices": indices,
    })

os.makedirs("shapes", exist_ok=True)
for name, faces in shapes.items():
    with open(f"shapes/{name}.json", "w") as f:
        json.dump({"name": name, "faces": faces}, f, indent=2)
    print(f"wrote shapes/{name}.json ({len(faces)} faces)")