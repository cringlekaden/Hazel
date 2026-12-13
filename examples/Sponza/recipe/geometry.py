"""Bake static transforms and group material draws within Hazel import limits."""

import collections
import json

import numpy as np


def rotate(q):
    x, y, z, w = np.array(q) / np.linalg.norm(q)
    return np.array(
        [
            [1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
            [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
            [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)],
        ]
    )


def unit(a):
    return a / np.maximum(1e-20, np.linalg.norm(a, axis=1, keepdims=True))


def partition(files, base):
    for tag, f in files.items():
        d = json.loads(f.read_text())
        src = (f.parent / d["buffers"][0]["uri"]).read_bytes()

        def read(index):
            a = d["accessors"][index]
            v = d["bufferViews"][a["bufferView"]]
            n = a["count"]
            return np.frombuffer(
                src,
                {5123: "<u2", 5125: "<u4", 5126: "<f4"}[a["componentType"]],
                count=n * (1 if a["type"] == "SCALAR" else int(a["type"][-1])),
                offset=v.get("byteOffset", 0) + a.get("byteOffset", 0),
            ).reshape(n, -1)

        for i, material in enumerate(d["materials"]):
            chunks = [[]]
            total = 0
            for node in d["nodes"]:
                if "mesh" not in node:
                    continue
                for p in d["meshes"][node["mesh"]]["primitives"]:
                    if p["material"] != i:
                        continue
                    idx = read(p["indices"]).flatten().astype("<u4")
                    if total + len(idx) > 1200000:
                        chunks.append([])
                        total = 0
                    total += len(idx)
                    a = {k: read(v) for k, v in p["attributes"].items()}
                    if tag == "Hall":
                        a.setdefault("TEXCOORD_1", np.zeros_like(a["TEXCOORD_0"]))
                    a.setdefault("COLOR_0", np.ones((len(a["POSITION"]), 4)))
                    b = rotate(node.get("rotation", [0, 0, 0, 1])) * node.get(
                        "scale", [1, 1, 1]
                    )
                    a["POSITION"] = a["POSITION"] @ b.T + node.get(
                        "translation", [0, 0, 0]
                    )
                    a["NORMAL"] = unit(a["NORMAL"] @ np.linalg.inv(b))
                    t = a["TANGENT"].copy()
                    t[:, :3] = unit(t[:, :3] @ b.T)
                    if np.linalg.det(b) < 0:
                        idx = idx.reshape(-1, 3)[:, ::-1].flatten()
                        t[:, 3] *= -1
                    n = a["NORMAL"]
                    invalid = np.abs((n * t[:, :3]).sum(1)) > 0.999999
                    if invalid.any():
                        bad = n[invalid]
                        t[invalid, :3] = unit(
                            np.cross(bad, np.eye(3)[np.argmin(abs(bad), axis=1)])
                        )
                    # Preserve the reference tangent basis on the first 19 hall materials.
                    if tag != "Hall" or i >= 19:
                        t[:, :3] = unit(
                            t[:, :3] - n * (t[:, :3] * n).sum(1, keepdims=True)
                        )
                    t[t[:, 3] == 0, 3] = 1
                    a["TANGENT"] = t
                    xyz = a["POSITION"].astype("f")[idx.reshape(-1, 3)]
                    area = np.linalg.norm(
                        np.cross(xyz[:, 1] - xyz[:, 0], xyz[:, 2] - xyz[:, 0]), axis=1
                    )
                    idx = idx.reshape(-1, 3)[area > 1.1e-10].flatten()
                    chunks[-1].append((idx, a))
            for start in range(0, len(chunks), 2):
                name = tag + str(i).zfill(2) + ("b" if start else "")
                folder = base / name
                folder.mkdir(exist_ok=True)
                mat = json.loads(json.dumps(material))
                mat.pop("extras", None)
                doc = dict(
                    asset=dict(
                        version="2.0",
                        copyright="Intel Sample Library 2022, Frank Meinl and Anton Kaplanyan, CC BY 4.0",
                    ),
                    scene=0,
                    scenes=[dict(nodes=[])],
                    nodes=[],
                    meshes=[],
                    materials=[mat],
                    accessors=[],
                    bufferViews=[],
                )
                if tag == "Hall" and i == 12:
                    mat["emissiveFactor"] = [1, 0.60, 0.24]
                if tag == "Hall" and i == 11:
                    mat["alphaMode"] = "BLEND"
                    mat["pbrMetallicRoughness"]["baseColorFactor"][3] = 0.28
                if tag == "Hall" and i == 19:
                    mat["pbrMetallicRoughness"]["roughnessFactor"] = 0.59
                if tag == "Hall" and i == 21:
                    mat["alphaMode"] = "BLEND"
                    mat["pbrMetallicRoughness"]["metallicFactor"] = 0
                    mat["pbrMetallicRoughness"]["baseColorFactor"][3] = 0.350000024
                imgs = []
                for obj in (mat["pbrMetallicRoughness"], mat):
                    for key, val in obj.items():
                        if not key.endswith("Texture"):
                            continue
                        tex = tag + str(val["index"]) + ".ktx2"
                        val["index"] = len(imgs)
                        imgs.append(tex)
                if imgs:
                    doc.update(
                        images=[dict(uri=x) for x in imgs],
                        textures=[
                            dict(
                                sampler=0,
                                extensions={"KHR_texture_basisu": dict(source=j)},
                            )
                            for j in range(len(imgs))
                        ],
                        samplers=d["samplers"],
                        extensionsUsed=["KHR_texture_basisu"],
                        extensionsRequired=["KHR_texture_basisu"],
                    )
                buf = bytearray()

                def add(data, k):
                    length = len(data)
                    shape = data.shape[1] if data.ndim > 1 else 1
                    block = data.astype("<f4" if k else "<u4").tobytes()
                    j = len(doc["accessors"])
                    doc["bufferViews"].append(
                        dict(buffer=0, byteOffset=len(buf), byteLength=len(block))
                    )
                    buf.extend(block)
                    acc = dict(
                        bufferView=j,
                        componentType=5126 if k else 5125,
                        count=length,
                        type="VEC" + str(shape) if k else "SCALAR",
                    )
                    if k == "POSITION":
                        acc.update(
                            min=data.astype("f").min(0).tolist(),
                            max=data.astype("f").max(0).tolist(),
                        )
                    doc["accessors"].append(acc)
                    return j

                for parts in chunks[start : start + 2]:
                    offset = 0
                    idx = []
                    streams = collections.defaultdict(list)
                    for indices, attrs in parts:
                        idx.append(indices + offset)
                        offset += len(attrs["POSITION"])
                        for k, v in attrs.items():
                            streams[k].append(v)
                    for k, v in streams.items():
                        assert sum(map(len, v)) == offset, k
                    prim = dict(
                        indices=add(np.concatenate(idx), None),
                        attributes={
                            k: add(np.concatenate(v), k) for k, v in streams.items()
                        },
                        material=0,
                    )
                    title = mat["name"] + " " + str(start + len(doc["nodes"]) + 1)
                    doc["scenes"][0]["nodes"].append(len(doc["nodes"]))
                    doc["nodes"].append(dict(name=title, mesh=len(doc["nodes"])))
                    doc["meshes"].append(dict(name=title, primitives=[prim]))
                doc["buffers"] = [dict(uri="Mesh.bin", byteLength=len(buf))]
                (folder / "Mesh.bin").write_bytes(buf)
                (folder / (name + ".gltf")).write_text(json.dumps(doc))
                print(name, len(buf), imgs)
