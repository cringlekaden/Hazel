#!/usr/bin/env python3
"""Directional CSM analytic visibility, and deterministic native Metal captures."""
import argparse
import csv
import statistics
import math
import json
import os
from pathlib import Path
import subprocess
import sys
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
import hazel as hz
from macos.qualification import forward_source_sha256
from macos.xegtao import pixels,png

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--config',choices=('Debug','Release'),required=True)
    parser.add_argument('--output',type=Path,required=True)
    parser.add_argument('--resources',type=Path,required=True)
    parser.add_argument('--benchmark',action='store_true')
    parser.add_argument('--backend',choices=('metal',),default='metal')
    args=parser.parse_args();out=args.output.resolve();out.mkdir(parents=True,exist_ok=True)
    if any(out.iterdir()):raise RuntimeError('Use a fresh evidence directory')
    env=os.environ.copy();env.update(
        HAZEL_RESOURCES=str(args.resources.resolve()),HAZEL_RENDERING_REFERENCE_PROJECT=str(hz.ROOT/'examples/RenderingReference/RenderingReference.hproj'),
        HAZEL_DATA=str(out/'profile'),MTL_DEBUG_LAYER='1',MTL_SHADER_VALIDATION='1')
    if args.benchmark:
        env['HAZEL_SHADOW_BENCHMARK']='1';env.pop('MTL_DEBUG_LAYER',None);env.pop('MTL_SHADER_VALIDATION',None)
    report=dict(sourceSHA256=forward_source_sha256(args.resources),benchmark=args.benchmark,head=hz.output(['git','rev-parse','HEAD']),configuration=args.config,commands={},backends={})
    try:
        for backend in (args.backend,):
            folder=out/backend
            cmd=[hz.binaries(args.config)/'MetalRenderer2DQuadSmoke/MetalRenderer2DQuadSmoke',args.resources.resolve(),folder,'--shadows']
            report['commands'][backend]=list(map(str,cmd))
            with (out/(backend+'.log')).open('w') as log:
                result=subprocess.run(list(map(str,cmd)),cwd=hz.ROOT,env=env,stdout=log,stderr=subprocess.STDOUT,timeout=600)
            if result.returncode:raise RuntimeError(backend+' failed; inspect '+str(out/(backend+'.log')))
            if backend=='metal' and not args.benchmark:
                temporal=[hz.binaries(args.config)/'MetalRenderer2DQuadSmoke/MetalRenderer2DQuadSmoke',args.resources.resolve(),folder/'temporal','--shadow-temporal-lifetime']
                report['commands']['temporalLifetime']=list(map(str,temporal))
                with (out/'temporal-lifetime.log').open('w') as log:
                    checked=subprocess.run(list(map(str,temporal)),cwd=hz.ROOT,env=env,stdout=log,stderr=subprocess.STDOUT,timeout=120)
                if checked.returncode:raise RuntimeError('Shadow + TAA lifetime failed')
                atlas=[hz.binaries(args.config)/'MetalRenderer2DQuadSmoke/MetalRenderer2DQuadSmoke',args.resources.resolve(),folder/'atlas-lifetime','--shadow-atlas-lifetime']
                report['commands']['atlasLifetime']=list(map(str,atlas))
                with (out/'atlas-lifetime.log').open('w') as log:
                    checked=subprocess.run(list(map(str,atlas)),cwd=hz.ROOT,env=env,stdout=log,stderr=subprocess.STDOUT,timeout=120)
                if checked.returncode:raise RuntimeError('Lit private shadow atlas lifetime failed')
                atlasTemporal=[*atlas[:-1],'--shadow-atlas-taa-lifetime']
                report['commands']['atlasTemporalLifetime']=list(map(str,atlasTemporal))
                with (out/'atlas-taa-lifetime.log').open('w') as log:
                    checked=subprocess.run(list(map(str,atlasTemporal)),cwd=hz.ROOT,env=env,stdout=log,stderr=subprocess.STDOUT,timeout=120)
                if checked.returncode:raise RuntimeError('Lit private shadow atlas + TAA lifetime failed')
            if args.benchmark:
                groups={}
                for row in csv.DictReader((folder/'benchmark.csv').open()):
                    groups.setdefault('/'.join(row[k] for k in ('width','height','resolution','enabled')),[]).append(row)
                summary={}
                for key,rows in groups.items():
                    summary[key]={}
                    for field in ('shadowGPUms','forwardGPUms','serializedFrameMs'):
                        values=sorted(float(r[field]) for r in rows)
                        summary[key][field]=dict(median=statistics.median(values),p95=values[math.ceil(.95*len(values))-1])
                report['backends'][backend]=dict(samples=20,warmup=5,cases=summary,scope='32 cube casters plus ground; serialized offscreen readback. GPU generation/forward counters available only on native Metal; forward-on minus forward-off includes PCF. Not presentation or frame pacing.')
                continue
            captures=sorted(folder.glob('case-*.bin'));report['backends'][backend]=dict(cases=len(captures))
            for file in captures:png(file.with_suffix('.png'),384,256,pixels(file))
            png(folder/'study.png',1280,720,pixels(folder/'study.bin'))
        report['status']='MEASURED scoped native pass timing; not presentation or a performance acceptance gate' if args.benchmark else 'PASS scoped analytic visibility and deterministic captures; full milestone gates separate'
    except Exception as error:
        report['status']='INCOMPLETE';report['error']=str(error);raise
    finally:(out/'results.json').write_text(json.dumps(report,indent=2)+'\n')
    print(report['status'])
if __name__=='__main__':main()
