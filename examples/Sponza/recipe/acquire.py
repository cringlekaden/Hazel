"""Check the two original Intel glTF sets before opening any external resource."""

import concurrent.futures
import hashlib
import json
import os
import struct
import subprocess
import tarfile
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
SETS = {
    "Hall": (
        "NewSponza_Main_glTF_003.gltf",
        "e04c4c540c74bdddcbd3f590a85c14119bfd5839702246a23b3a737c0cce2400",
        "7944b96b169ee08713e24f2908435c4cff5b78a2be93685c4c86469544c3ffcd",
        "2de4f0cb9ec256a612b21f41ae6d37df628e46ad66417ef3ba99012be146453b",
    ),
    "Silk": (
        "NewSponza_Curtains_glTF.gltf",
        "b56968aeb691970b63027ae3ffbb0d77f1d736e7bdace5c70be106d6dcfbb516",
        "3dd0d64f5244733784916b808dafa44091124a53f7a96a0b8e686af3d08c897f",
        "1b5bee4f7cda9dd63e0de1e05d05fa7e215bed7a4f2722a228a422a3c61d5a72",
    ),
}


def digest(file):
    return hashlib.sha256(file.read_bytes()).digest()


def check(file, expected):
    if digest(file).hex() != expected:
        raise ValueError(f"SHA-256 mismatch for {file}")


def intel(folder):
    files = {}
    for tag, (name, expected, buffers, images) in SETS.items():
        (file,) = folder.rglob(name)
        check(file, expected)
        doc = json.loads(file.read_text())
        for key, target in [("buffers", buffers), ("images", images)]:
            joined = b"".join(digest(file.parent / item["uri"]) for item in doc[key])
            if hashlib.sha256(joined).hexdigest() != target:
                raise ValueError(f"{file}: {key} differ from the reference download")
        files[tag] = file
    return files


def acquire(cache):
    for name, (expected, url) in json.loads(
        (HERE / "sources.json").read_text()
    ).items():
        dest = cache / name
        if not dest.exists():
            dest.parent.mkdir(parents=True, exist_ok=True)
            with tempfile.TemporaryDirectory(dir=dest.parent) as work:
                temp = Path(work) / dest.name
                subprocess.run(
                    [
                        "curl",
                        "--proto",
                        "=https",
                        "--retry",
                        "3",
                        "-fsSL",
                        url,
                        "-o",
                        temp,
                    ],
                    check=True,
                )
                check(temp, expected)
                os.link(temp, dest)
        check(dest, expected)


def encode(files, cache, work):
    tool = work / "basisu"
    with tarfile.open(cache / "basisu.tgz") as archive:
        tool.write_bytes(archive.extractfile("package/bin/darwin/arm64/basisu").read())
    tool.chmod(0o700)
    jobs = {}
    ledger = json.loads((HERE.parent / "textures.json").read_text())
    for tag, f in files.items():
        d = json.loads(f.read_text())
        srgb = {
            m["pbrMetallicRoughness"]["baseColorTexture"]["index"]
            for m in d["materials"]
            if "baseColorTexture" in m["pbrMetallicRoughness"]
        }
        for i, t in enumerate(d["textures"]):
            src = f.parent / d["images"][t["source"]]["uri"]
            out = cache / (tag + str(i) + ".ktx2")
            if out.name in ledger:
                jobs[out] = (src, i in srgb)

    def run(out):
        expected = ledger[out.name][0]
        if out.exists():
            check(out, expected)
            return
        src, color = jobs[out]
        temp = work / out.name
        cmd = [
            tool,
            "-ktx2",
            "-uastc",
            "-uastc_level",
            "2",
            "-mipmap",
            "-max_threads",
            "4",
            "-file",
            src,
            "-output_file",
            temp,
        ]
        if not color:
            cmd += ["-linear"]
        subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL)
        data = bytearray(temp.read_bytes())
        dfd = struct.unpack_from("<I", data, 48)[0]
        # Match the importer’s linear transfer declaration and UASTC block size.
        if not color:
            data[dfd + 13] = 0
        if data[dfd + 20 : dfd + 28] == bytes(8):
            data[dfd + 20] = 16
        temp.write_bytes(data)
        check(temp, expected)
        os.link(temp, out)
        print("Encoded", out.name, flush=True)

    with concurrent.futures.ThreadPoolExecutor(2) as ex:
        list(ex.map(run, jobs))
