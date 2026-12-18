#!/usr/bin/env python3
"""Capture shared production 3D scenes and independent oracles on native Metal.

This focused offscreen check never declares the complete M4 milestone qualified.
Real-window, extended lifetime and performance gates remain separate.
"""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import struct
import subprocess
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import hazel as hz
def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--config', choices=('Debug','Release'), required=True)
    parser.add_argument('--resources', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    output=args.output.resolve();output.mkdir(parents=True,exist_ok=True)
    if any(output.iterdir()): raise RuntimeError('Use a fresh evidence directory')
    os.chdir(hz.ROOT)
    env=os.environ.copy()
    env.update(HAZEL_RESOURCES=str(args.resources.resolve()),
               HAZEL_DATA=str(output/'profile'),HAZEL_METAL_TRACE='1',MTL_DEBUG_LAYER='1',MTL_SHADER_VALIDATION='1')
    command=[hz.binaries(args.config)/'MetalRenderer2DQuadSmoke/MetalRenderer2DQuadSmoke',
             args.resources.resolve(),output/'metal','--renderer3d-parity']
    with (output/'metal.log').open('w') as log:
        subprocess.run(command,env=env,stdout=log,stderr=subprocess.STDOUT,timeout=300,check=True)
    captures={}
    for path in sorted((output/'metal').glob('*.bin')):
        data=path.read_bytes()
        if not data or len(data)%24 or any(not all(math.isfinite(v) for v in (*pixel[:4],pixel[5]))
                                            for pixel in struct.iter_unpack('<4fif', data)):
            raise RuntimeError('Invalid production 3D readback: '+path.name)
        captures[path.stem]=dict(pixels=len(data)//24,sha256=hashlib.sha256(data).hexdigest())
    if len(captures)!=135:raise RuntimeError('Incomplete production fixture inventory')
    result=dict(configuration=args.config,head=hz.output(['git','rev-parse','HEAD']),captures=captures,
                independentOracles='PASS in native Metal executable',
                milestone='INCOMPLETE: this runner does not qualify real windows or extended resource stability')
    (output/'results.json').write_text(json.dumps(result,indent=2)+'\n')
    print('PASS focused production captures and independent oracles; full M4 qualification remains separate')


if __name__=='__main__': main()
