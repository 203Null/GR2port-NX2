# SPDX-License-Identifier: GPL-2.0-or-later
"""Pack the user's exported GR2 mesh and its matching colour map for world-pass verification."""
import math
from pathlib import Path
import struct
import sys

from PIL import Image


def packed_normal(normal):
    bits = [struct.unpack("<H", struct.pack("<e", max(0, min(1, (n + 1) / 2))))[0]
            for n in normal]
    return (bits[0] >> 4) | ((bits[1] >> 4) << 11) | ((bits[2] >> 5) << 22)


def pack(mesh_path, texture_path, output):
    positions, texcoords, normals = [], [], []
    vertices, indices, remap = [], [], {}
    for row in mesh_path.read_text().splitlines():
        fields = row.split()
        if not fields:
            continue
        kind, *words = fields
        if kind == "v":
            positions.append(tuple(map(float, words[:3])))
        elif kind == "vt":
            u, v = map(float, words[:2])
            texcoords.append((u, -v))
        elif kind == "vn":
            normals.append(tuple(map(float, words[:3])))
        elif kind == "f":
            if len(words) != 3:
                raise ValueError("Expected triangulated OBJ")
            for word in words:
                if word not in remap:
                    p, t, n = (int(v) - 1 for v in word.split("/"))
                    remap[word] = len(vertices)
                    vertices.append((*positions[p], *texcoords[t], packed_normal(normals[n])))
                indices.append(remap[word])
    if not vertices or not indices or len(vertices) > 65536:
        raise ValueError("Expected an indexed mesh in the 16-bit GR2port vertex-index range")

    yaw, tilt = math.radians(-32), math.radians(24)
    c, s = math.cos(yaw), math.sin(yaw)
    a, b = math.cos(tilt), math.sin(tilt)
    rotation = ((c, 0, s), (-b * s, a, b * c), (-a * s, -b, a * c))
    projected = [[sum(x * y for x, y in zip(v, row)) for v in positions]
                 for row in rotation]
    limits = [(min(v), max(v)) for v in projected]
    xy_scale = 1.72 / max(high - low for low, high in limits[:2])
    scales = (xy_scale, xy_scale, 1.5 / (limits[2][1] - limits[2][0]))
    matrix = tuple(rotation[j][i] * scales[j] for i in range(3) for j in range(3))
    clip = (*(matrix[0:3]), 0, *(matrix[3:6]), 0, *(matrix[6:9]), 0,
            *(-scales[i] * (limits[i][0] + limits[i][1]) * 0.5 for i in range(3)), 1)
    view = (*(rotation[j][0] for j in range(3)), 0,
            *(rotation[j][1] for j in range(3)), 0,
            *(rotation[j][2] for j in range(3)), 0, 0, 0, -2, 1)
    with Image.open(texture_path) as source:
        texture = source.convert("RGBA")
    with output.open("wb") as f:
        f.write(struct.pack("<8s4I32f", b"GR2MW01!", len(vertices), len(indices),
                            texture.width, texture.height, *view, *clip))
        for vertex in vertices:
            f.write(struct.pack("<5fI", *vertex))
        f.write(struct.pack(f"<{len(indices)}H", *indices))
        f.write(texture.tobytes())
    print(f"{len(vertices)} vertices / {len(indices) // 3} triangles / {texture.width}x{texture.height} texels")


if __name__ == "__main__":
    if len(sys.argv) != 4:
        sys.exit("Usage: pack-musicbox.py mesh.obj diffuse.png gr2port-musicbox.gpu")
    pack(*(Path(arg) for arg in sys.argv[1:]))
