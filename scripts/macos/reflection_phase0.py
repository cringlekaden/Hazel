#!/usr/bin/env python3
"""Run the native Phase 0 reflection diagnostic through the Metal smoke host."""
import argparse
import os
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import hazel


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('mode', choices=('fixture', 'pavilion', 'timing', 'trace', 'temporal', 'sweep'))
    parser.add_argument('--project', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--resources', type=Path, default=hazel.ROOT/'Hazel/Resources')
    parser.add_argument('--config', choices=('Debug', 'Release'), default='Release')
    parser.add_argument('--backend', choices=('metal',), default='metal')
    args = parser.parse_args()
    output = args.output.resolve()
    if output.exists() and any(output.iterdir()):
        parser.error('Choose an empty evidence directory')
    output.mkdir(parents=True, exist_ok=True)
    resources = args.resources.resolve()
    project = args.project.resolve()
    for backend in (args.backend,):
        folder = output/backend
        folder.mkdir()
        host = 'MetalRenderer2DQuadSmoke'
        command = [hazel.binaries(args.config)/host/host, resources]
        command += [folder, '--reflection-probes']
        env = {k:v for k,v in os.environ.items() if not k.startswith(('HAZEL_', 'DYLD_', 'MTL_'))}
        env.update(HAZEL_REFLECTION_PHASE0=args.mode, HAZEL_REFLECTION_DIAGNOSTIC='1', HAZEL_RESOURCES=str(resources),
                   HAZEL_RENDERING_REFERENCE_PROJECT=str(project), HAZEL_DATA=str(folder/'profile'),
                   HAZEL_METAL_TRACE='1', HAZEL_METAL_MEMORY_TRACE='1')
        if args.mode != 'timing':
            env.update(MTL_DEBUG_LAYER='1', MTL_SHADER_VALIDATION='1')
        print(' '.join(map(str, command)), flush=True)
        with (folder/'run.log').open('w') as log:
            subprocess.run(command, cwd=hazel.ROOT, env=env, stdout=log, stderr=subprocess.STDOUT,
                           check=True, timeout=1200)


if __name__ == '__main__':
    main()
