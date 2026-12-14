# obj_to_shape.py   usage: python obj_to_shape.py model.obj [scale] [offset]
#
# Input : an .obj whose objects are named "<shape>.<face>", e.g. "ramp.Top", "ramp.Front".
#         <face> is one of top/bottom/left/right/front/back and is TRUSTED as the block face.
#         Objects without a valid suffix are skipped.
#         Normals are read from the OBJ ("vn" lines, referenced by "f v//vn" or "f v/vt/vn").
#         In Blender: export with "Write Normals" ticked.
# Output: shapes/<shape>.json, with everything the loader needs already worked out:
#         flags, normal (a plain vector), integer grid positions and 0..1 UVs.
#
# scale  : OBJ units -> 0..GRID grid units. Default GRID (1 OBJ unit = 1 block).
#          Blockbench-style 0..16 models: 0.25
# offset : added to OBJ coordinates BEFORE scaling. Default "auto":
#          0.5 if any coordinate is negative (model centred on origin), else 0.
#
# Only POSITIONS are scaled. Normals and UVs are not.
import sys, json, os, math

GRID = 4   # must equal Voxel::PRECISION

FACE_DIRS = {
    "top": "y+", "bottom": "y-",
    "right": "x+", "left": "x-",
    "front": "z+", "back": "z-",
}

# Must match the FACE_* constants in VoxelTypes.h
FACE_CULL     = 1 << 0
FACE_CULLABLE = 1 << 1
DIR_BITS = {"x+": 1 << 2, "x-": 1 << 3, "y+": 1 << 4, "y-": 1 << 5,
            "z-": 1 << 6, "z+": 1 << 7}

path  = sys.argv[1]
scale = float(sys.argv[2]) if len(sys.argv) > 2 else float(GRID)
offset_arg = sys.argv[3] if len(sys.argv) > 3 else "auto"

def sub(a, b):   return [a[i] - b[i] for i in range(3)]
def dot(a, b):   return sum(a[i] * b[i] for i in range(3))
def cross(a, b): return [a[1]*b[2]-a[2]*b[1], a[2]*b[0]-a[0]*b[2], a[0]*b[1]-a[1]*b[0]]
def norm(a):
    l = math.sqrt(dot(a, a))
    return [x / l for x in a] if l > 1e-9 else None

# ---- read OBJ ----
verts, normals, objs = [], [], {}
cur = os.path.splitext(os.path.basename(path))[0]
for line in open(path):
    t = line.split()
    if not t:
        continue
    if t[0] == "v":
        verts.append([float(x) for x in t[1:4]])
    elif t[0] == "vn":
        normals.append([float(x) for x in t[1:4]])
    elif t[0] in ("o", "g"):
        cur = t[1]
    elif t[0] == "f":
        poly = []
        for tok in t[1:]:
            parts = tok.split("/")
            vi = int(parts[0])
            vi = vi - 1 if vi > 0 else len(verts) + vi
            ni = None
            if len(parts) > 2 and parts[2]:
                ni = int(parts[2])
                ni = ni - 1 if ni > 0 else len(normals) + ni
            poly.append((verts[vi], normals[ni] if ni is not None else None))
        objs.setdefault(cur, []).append(poly)

if offset_arg == "auto":
    offset = 0.5 if any(c < -0.01 for v in verts for c in v) else 0.0
    print(f"auto offset: {offset}")
else:
    offset = float(offset_arg)

# ---- helpers ----
def snap(p, ctx):
    """OBJ position -> integer grid position (the only place the scalar is applied)."""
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

def face_normal(vertices, indices):
    """Geometric normal, only used to order quad corners (not written to the file)."""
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

def uv_of(d, p):
    """0..1 UV for grid position p on a face pointing along d."""
    x, y, z = p
    G = GRID
    if   d == "x+": u, v = G - z, y
    elif d == "x-": u, v = z,     y
    elif d == "y+": u, v = x,     G - z
    elif d == "y-": u, v = x,     z
    elif d == "z-": u, v = G - x, y
    else:           u, v = x,     y      # z+
    return [u / G, v / G]

def make_flags(d, vertices, indices):
    """Direction bit, plus CULLABLE (flush with the block boundary) and CULL (covers the whole face)."""
    flags = DIR_BITS[d]
    axis = "xyz".index(d[0])
    boundary = GRID if d[1] == "+" else 0
    if any(v[axis] != boundary for v in vertices):
        return flags
    flags |= FACE_CULLABLE

    a, b = (axis + 1) % 3, (axis + 2) % 3
    area = 0.0
    for i in range(0, len(indices) - 2, 3):
        p0, p1, p2 = (vertices[indices[i + k]] for k in range(3))
        ux, uy = p1[a] - p0[a], p1[b] - p0[b]
        vx, vy = p2[a] - p0[a], p2[b] - p0[b]
        area += 0.5 * abs(ux * vy - uy * vx)
    if abs(area - GRID * GRID) < 1e-6:
        flags |= FACE_CULL
    return flags

def axis_normal(d):
    n = [0.0, 0.0, 0.0]
    n["xyz".index(d[0])] = 1.0 if d[1] == "+" else -1.0
    return n

def check_dir(objname, d, vertices):
    """Warn (never change anything) if the suffix disagrees with where the geometry sits."""
    named_axis = "xyz".index(d[0])
    for axis in range(3):
        vals = {v[axis] for v in vertices}
        if len(vals) != 1:
            continue                              # not flat on this axis
        val = next(iter(vals))
        if axis != named_axis:
            print(f"{objname}: suffix says {d} but the face is flat on the {'xyz'[axis]} axis "
                  f"({'xyz'[axis]} = {val}); flags and UVs will be wrong")
        elif val in (0, GRID) and val != (GRID if d[1] == "+" else 0):
            print(f"{objname}: suffix says {d} but the face sits on the opposite side of the block "
                  f"({'xyz'[axis]} = {val}); flags and UVs will be wrong")
        return
    # not flat on any axis: a slope, nothing to check

# ---- build shapes ----
shapes = {}
for objname, polys in objs.items():
    parts = objname.split(".")            # "ramp.Top" or "ramp.Top.001"
    shape = parts[0]
    face  = parts[1].lower() if len(parts) > 1 else ""
    if face not in FACE_DIRS:
        print(f"{objname}: no valid face suffix, skipped")
        continue
    d = FACE_DIRS[face]                   # trusted

    vertices, indices, summed = [], [], [0.0, 0.0, 0.0]
    for poly in polys:
        ids = []
        for pos, nrm in poly:
            key = snap(pos, objname)
            if key not in vertices:
                vertices.append(key)
            ids.append(vertices.index(key))
            if nrm is not None:
                summed = [summed[i] + nrm[i] for i in range(3)]
        for i in range(1, len(ids) - 1):
            indices += [ids[0], ids[i], ids[i + 1]]

    # normal comes from the OBJ (all referenced vn averaged, then normalised)
    normal = norm(summed)
    if normal is None:
        print(f"{objname}: no normals in the OBJ (export with 'Write Normals'); using {d}")
        normal = axis_normal(d)

    check_dir(objname, d, vertices)

    # quads -> ordered loop with the standard index pattern (matches the mesher's AO flip)
    if len(vertices) == 4:
        geo = face_normal(vertices, indices)
        if geo is None:
            print(f"{objname}: degenerate face, skipped")
            continue
        vertices = order_quad_as_loop(vertices, geo)
        indices = [0, 1, 2, 0, 2, 3]

    shapes.setdefault(shape, []).append({
        "flags":    make_flags(d, vertices, indices),
        "normal":   [round(c, 4) for c in normal],
        "vertices": [{"position": list(v), "uv": uv_of(d, v)} for v in vertices],
        "indices":  indices,
    })

os.makedirs("shapes", exist_ok=True)
for name, faces in shapes.items():
    with open(f"shapes/{name}.json", "w") as f:
        json.dump({"name": name, "precision": GRID, "faces": faces}, f, indent=2)
    print(f"wrote shapes/{name}.json ({len(faces)} faces)")