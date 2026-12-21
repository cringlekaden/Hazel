"""Run after compile.py and the Release MigrationSceneGPUSmoke build."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

here = Path(__file__).resolve().parent
root = here.parents[2]
out = root/"build/v24"
exe = root/"bin/Release-macos-arm64/MigrationSceneGPUSmoke/MigrationSceneGPUSmoke"
routes = ["glsl", "slang", "dxc"]


def verify(cwd, *args, **env):
    result = subprocess.run(args, cwd=cwd, env={**os.environ, **env}, text=True, timeout=90,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    print(result.stdout, end="", flush=True)
    result.check_returncode()
    if "PASS " not in result.stdout or any(term in result.stdout.lower() for term in
            ("vuid-", "validation error", "validation warning", "error:", "warning:", "gpu fault")):
        raise RuntimeError("Missing PASS or validation diagnostics")
    return result.stdout


def run(temp):
    shutil.copy2(exe, temp/exe.name)
    shutil.copytree(root/"examples/RenderingReference/Assets/Native/Direct_v1", temp/"Native")
    subprocess.run(["c++", "-std=c++17", "-O2", "-Wall", "-Wextra", "-Werror", "-isystem",
                    "/usr/local/include", here/"Translation.cpp", "-o", temp/"translation"], check=True)
    for route in routes:
        artifacts = out/"artifacts"/route
        (temp/route).mkdir()
        for filename, digest in json.loads((artifacts/"hashes.json").read_text()).items():
            if hashlib.sha256((artifacts/filename).read_bytes()).hexdigest() != digest:
                raise RuntimeError("Stale "+filename)
        for entry in ["drawVS", "drawFS", "consumeCS", "traceCS", "pagesCS"]:
            shutil.copy2(artifacts/(entry+".metallib"), temp/route)
        replay = temp/(route+"-scene")
        verify(temp, temp/exe.name, "--shader-eval", temp/route, temp/"Native", replay, MTL_DEBUG_LAYER="1",
               MTL_SHADER_VALIDATION="1", MTL_DEBUG_LAYER_ERROR_MODE="assert", MTL_DEBUG_LAYER_WARNING_MODE="nslog")
        result = verify(temp, temp/"translation", artifacts, replay, VK_INSTANCE_LAYERS="VK_LAYER_KHRONOS_validation",
                        VK_LAYER_VALIDATE_SYNC="1")
        if result.count("PASS translated") != 4 or not all(layer in result for layer in ("MoltenVK", "KosmicKrisp")):
            raise RuntimeError("Expected both translation layers on this SDK")
    for i in range(3):
        for route in routes[i:]+routes[:i]:
            verify(temp, temp/exe.name, "--shader-eval", temp/route, temp/"Native", temp/(route+str(i)),
                   MTL_DEBUG_LAYER="0", MTL_SHADER_VALIDATION="0")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="hazel-shaders-") as folder:
        run(Path(folder))
