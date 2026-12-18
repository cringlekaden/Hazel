#!/usr/bin/env python3
"""Measure native one-frame reflection replay against analytic and rendered controls."""
import argparse
from collections import defaultdict
import csv
import json
from pathlib import Path
import sys

import numpy as np
from PIL import Image, ImageDraw

import reflection_hit_replay as replay
import reflection_phase0_metrics as phase0

MODES = ('fixed', 'receiver', 'hit')
LUMA = np.array([.2126,.7152,.0722], dtype=np.float32)


def radiance(image):
    return (image['color'][:,:,:3]*LUMA).sum(axis=2)


def srgb(scene):
    color = np.clip(.5*scene, 0, 1)
    return 255*np.where(color<=.0031308, 12.92*color, 1.055*np.power(color,1/2.4)-.055)


def stripe_oracle(row, scene, extent, moving):
    """FP64 planar ray and direct box intersection using authored fixture geometry."""
    index = int(row['frame'])
    vp = replay.matrix(row, 'vp')
    inverse = np.linalg.inv(vp)
    y, x = np.indices(scene.shape)
    pixels = np.column_stack((x.ravel()+.5,y.ravel()+.5))
    near = replay.unproject(pixels, np.zeros(len(pixels)), inverse, extent)
    far = replay.unproject(pixels, np.ones(len(pixels)), inverse, extent)
    direction = far-near
    with np.errstate(divide='ignore', invalid='ignore'):
        receiver = near+direction*((float(row['height'])-near[:,1])/direction[:,1])[:,None]
        direction[:,1] *= -1
        t = (-3-receiver[:,2])/direction[:,2]
        hit = receiver + direction*t[:,None]
    left = -1.25 + (.035*index if moving else 0)
    stripe = np.rint((hit[:,0]-left)/.25)
    inside = ((stripe>=0)&(stripe<11)&(np.abs(hit[:,0]-left-.25*stripe)<.026)&
              (hit[:,1]>.18)&(hit[:,1]<2.22)&(t>0)&(direction[:,2]<0))
    segment = hit-receiver
    blocker = np.array([.08 + (.1*(index-4) if moving else 0),2.1,-2.51])
    half_box = np.array([.14,.6,.01])
    parallel = np.abs(segment)<1e-12
    denominator = np.where(parallel,1,segment)
    a,b = (blocker-half_box-receiver)/denominator,(blocker+half_box-receiver)/denominator
    entry = np.where(parallel,-np.inf,np.minimum(a,b)).max(axis=1)
    end = np.where(parallel,np.inf,np.maximum(a,b)).min(axis=1)
    outside = (parallel&(np.abs(receiver-blocker)>half_box)).any(axis=1)
    blocked = (~outside)&(np.maximum(0,entry)<=np.minimum(1,end))
    source_pixel, onscreen = replay.project(hit, vp, extent)
    source, _ = replay.point_sample(scene, source_pixel)
    source_interior = np.abs(hit[:,0]-left-.25*stripe)<.026
    # The resolved main-view surface must reconstruct to the front stripe plane.
    with np.errstate(divide='ignore', invalid='ignore'):
        visible = replay.unproject(source_pixel, source['depth'], inverse, extent)
    source_visible = onscreen & source_interior & (np.linalg.norm(visible-hit,axis=1)<.045)
    floor = scene['id']==int(row['floor'])
    supported = floor & (inside & ~blocked & source_visible).reshape(scene.shape)
    vacated = floor & ((inside & blocked).reshape(scene.shape) | (12<=index<15))
    return supported, vacated


def fixture(root, label):
    capture, native, maps = root/label/'metal', root/(label+'-replay')/'metal', root/label/'maps'
    extent = np.array([320,180])
    groups = defaultdict(list)
    with (capture/'study.csv').open() as stream:
        for row in csv.DictReader(stream):
            groups[row['clip']].append(row)
    report = {}
    for projection, rows in groups.items():
        errors = {mode: [] for mode in MODES}
        contrast = defaultdict(list)
        ref_contrast = []
        effects = defaultdict(lambda: defaultdict(int))
        ghosts = defaultdict(float)
        accepted_outside = defaultdict(int)
        for row in rows:
            index = int(row['frame'])
            stem = f'{projection}-{1000+index}'
            trace = replay.trace_file(capture, stem, extent)
            ref = radiance(phase0.raw(capture, stem+'-reference', *extent))
            current = {mode:radiance(phase0.raw(native, stem+'-'+mode, *extent)) for mode in MODES}
            supported, vacated = stripe_oracle(row, trace, extent, label=='moving')
            floor = trace['id']==int(row['floor'])
            confirmed_miss = floor & ((trace['reason']!=9) | (trace['hit'][:,:,3]<=0))
            guarded = supported if index<12 else np.zeros_like(supported)
            stencil = floor[1:-1,1:-1]&floor[:-2,1:-1]&floor[2:,1:-1]&floor[1:-1,:-2]&floor[1:-1,2:]
            reference_edge = phase0.gradient(ref[None])[0]
            contour = stencil&(reference_edge>=.0005) if index<12 else np.zeros_like(stencil)
            ref_contrast.append(reference_edge[contour])
            for mode, value in current.items():
                errors[mode].append((value[guarded]-ref[guarded])**2)
                contrast[mode].append(phase0.gradient(value[None])[0][contour])
                if mode=='fixed':
                    continue
                upload = np.fromfile(maps/(stem+'-'+mode+'.half'), '<f2').reshape(*trace.shape,4)
                accepted = upload[:,:,3]>0
                changed = value!=current['fixed']
                accepted_outside[mode] += int((accepted & confirmed_miss).sum())
                effects[mode]['changed'] += int(changed.sum())
                effects[mode]['changed_outside_map'] += int((changed & ~accepted).sum())
                effects[mode]['changed_confirmed_miss'] += int((changed & confirmed_miss).sum())
                if 12<=index<15 or index in (16,17):
                    effects[mode]['changed_vacated_or_reset'] += int(changed.sum())
                if vacated.any():
                    delta = np.abs(srgb(value[vacated])-srgb(current['fixed'][vacated]))
                    ghosts[mode] = max(ghosts[mode],float(delta.max(initial=0)))
        edge = np.concatenate(ref_contrast).mean()
        report[projection] = {mode:{
            'samples':int(sum(len(section) for section in errors[mode])),
            'radiance_rmse':float(np.sqrt(np.concatenate(errors[mode]).mean())),
            'contrast_error_percent':float(100*(np.concatenate(contrast[mode]).mean()/edge-1)),
            'ghost_max_display_code':ghosts[mode],
            'accepted_confirmed_miss':accepted_outside[mode],
            **effects[mode],
        } for mode in MODES}
    return report


def cameras(folder, accepted_modes):
    return {(row['clip'],int(row['frame']),row['mode']):
            (tuple(row[f'vp{c}{r}'] for c in range(4) for r in range(4)),int(row['taa_phase']))
            for row in phase0.rows(folder) if int(row['frame'])>=0 and row['mode'] in accepted_modes}


def pavilion(root, taa):
    original = Path('build/reflection-phase0')
    replay_name = 'jitter-replay' if taa else 'flat-replay'
    native = root/replay_name/'metal'
    legacy_camera = cameras(original/('temporal' if taa else 'pavilion')/'metal', ('ssr',))
    if not taa:
        legacy_camera.update(cameras(original/'sweep'/'metal', ('ssr',)))
    candidate_camera = cameras(native, MODES)
    results = {}
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]/'examples/RenderingShowcase/tools'))
    from temporal_metrics import FLOOR_REGION, TOUR_REGIONS, load, measure

    refs = Path('build/pavilion-temporal/runs')
    for clip in ('arrival','exhibit','exit','floor'):
        sweep = clip=='floor'
        fixed_folder = original/('sweep' if sweep else 'temporal' if taa else 'pavilion')/'metal'
        shape = (540,960)
        region = FLOOR_REGION['sample'] if sweep else TOUR_REGIONS[clip]
        expected = load(refs/('same-grid-floor-reference' if sweep else 'same-grid-reference'),
                        'sample' if sweep else clip,region,shape)
        index_set = range(len(expected))
        matched = None if sweep and taa else 0
        mask = []
        colors = {mode:[] for mode in (*MODES, 'probe','reference')}
        for index in index_set:
            stem = f'{clip}-{1000+index}-'
            current_camera = candidate_camera[clip,index,'fixed']
            if any(candidate_camera[clip,index,mode]!=current_camera for mode in MODES):
                raise RuntimeError(f'Replay camera or TAA phase differs in {stem}')
            if matched is not None:
                if legacy_camera[clip,index,'ssr'] != current_camera:
                    raise RuntimeError(f'Replay differs from the Phase 0 camera or TAA phase in {stem}')
                if (native/(stem+'fixed.ppm')).read_bytes() == (fixed_folder/(stem+'ssr.ppm')).read_bytes():
                    matched += 1
            with Image.open(original/('sweep' if sweep else 'pavilion')/'metal'/(stem+'floor.pgm')) as floor_image:
                mask.append(np.asarray(floor_image)>0)
            for mode in MODES:
                colors[mode].append(phase0.capture(native,stem+mode))
            for mode in ('probe','reference'):
                colors[mode].append(phase0.capture(fixed_folder,stem+mode))
        mask = np.stack(mask)
        images = {mode:np.stack(value) for mode,value in colors.items()}
        ref_edge = phase0.gradient(images['reference']-images['probe'])
        floor = mask[:,1:-1,1:-1]&mask[:,:-2,1:-1]&mask[:,2:,1:-1]&mask[:,1:-1,:-2]&mask[:,1:-1,2:]
        contour = floor & (ref_edge>=1)
        shared = mask[1:]&mask[:-1]
        contour_pairs = shared[:,1:-1,1:-1] & (contour[1:]|contour[:-1])
        y0,y1,x0,x1 = region
        bounds = np.s_[..., int(y0*shape[0]):int(y1*shape[0]), int(x0*shape[1]):int(x1*shape[1])]
        results[clip] = {'fixed_byte_exact_frames':matched, 'frames':len(expected), 'floor_contours':int(contour.sum())}
        for mode in MODES:
            img = images[mode]
            status = measure(img[bounds],expected)
            changed = np.abs(img-images['fixed'])
            status.update(changed_pixels_luma_over_one=int((changed>1).sum()),max_luma_change=float(changed.max()))
            if contour_pairs.any():
                status.update(mirror_mean_luma_error_percent=float(100*(img[mask].mean()/images['reference'][mask].mean()-1)),
                              mirror_contrast_error_percent=float(100*(phase0.gradient(img-images['probe'])[contour].mean()/ref_edge[contour].mean()-1)),
                              mirror_contour_residual=phase0.rms(np.diff(img-images['reference'],axis=0)[:,1:-1,1:-1][contour_pairs]))
            results[clip][mode] = status
        make_motion(root,native,fixed_folder,clip,len(expected),taa)
    return results


def make_motion(root,native,reference,clip,frames,taa):
    labels = ('Fixed-step SSR','Receiver-only history','Hit-aware history','Mirrored reference')
    strips = []
    for index in range(frames):
        image = Image.new('RGB',(4*320,204),(24,24,24))
        text = ImageDraw.Draw(image)
        for column, (label,mode) in enumerate(zip(labels,(*MODES,'reference'),strict=True)):
            folder = reference if mode=='reference' else native
            with Image.open(folder/f'{clip}-{1000+index}-{mode}.ppm') as frame:
                image.paste(frame.resize((320,180),Image.Resampling.LANCZOS),(320*column,24))
            text.text((320*column+6,5),label,fill='white')
        strips.append(image)
    strips[0].save(root/(clip+('-taa.png' if taa else '-spatial.png')),save_all=True,
                   append_images=strips[1:],duration=33,loop=0)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('root',type=Path)
    parser.add_argument('mode',choices=('static','moving','flat','jitter'))
    args = parser.parse_args()
    result = fixture(args.root,args.mode) if args.mode in ('static','moving') else pavilion(args.root,args.mode=='jitter')
    print(json.dumps(result,indent=2))


if __name__=='__main__':
    main()
