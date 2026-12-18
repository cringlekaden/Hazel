"""Independent FP64 angular quadrature over GGX normals, no path tracing."""
import sys
from collections import defaultdict
from math import asin, atan, sqrt, pi, sin, cos
import numpy as np


def fresnel(c, q):
    a = np.arccos(np.clip(c, 1e-12, 1-1e-12))
    b = np.arcsin(np.minimum(1., q*np.sin(a)))
    return .5*((np.sin(a-b)/np.sin(a+b))**2 + (np.tan(a-b)/np.tan(a+b))**2)


def integral(label):
    # Integrate the density of visible normals directly in polar coordinates.
    # No disk warp, generalized half vector or direction PDF in this reference.
    thin = label in ('Haze', 'Mixture', 'Mapped', 'Coverage', 'grazing')
    inside = label in ('exit', 'critical', 'TIR')
    angle = {'grazing': 1.32, 'TIR': .88, 'critical': asin(2/3)+.0001,
             'Mapped': atan(sqrt(35**2+1)/253)}.get(label, 0.)
    tint, metal, t = {'Mixture': (.5, .25, .75), 'Mapped': (.94, 0, .75*128/255)}.get(label, (1, 0, 1))
    q = 1.5 if inside else 2/3
    alpha = .6**2
    nv, vx = cos(angle), sin(angle)
    n, m = (1024, 768) if angle else (32768, 1)
    theta = (np.arange(n)[:, None]+.5)*pi/(2*n)
    phi = (np.arange(m)+.5)*2*pi/m
    z = np.cos(theta)
    x = np.sin(theta)*np.cos(phi)
    a = np.maximum(0., nv*z+vx*x)
    d = alpha**2/(pi*(1+(alpha**2-1)*z*z)**2)

    def lam(mu):
        return .5*(np.sqrt(1+alpha**2*(1/np.maximum(mu, 1e-12)**2-1))-1)

    def project(lz, lx):
        if label != 'Mapped':
            return np.ones_like(lz)
        # Shading-frame v coincides with the geometric normal in this fixture.
        return nv*np.clip((nv*lz+vx*lx)/np.maximum(lz, 1e-12), 0., 1.)

    mass = a*d*np.sin(theta)*pi*pi/(m*n*nv*(1+lam(nv)))
    assert abs(mass.sum()-1) < 2e-5
    f = np.where(q*q*(1-a*a) >= 1, 1., fresnel(a, q))
    rz, rx = 2*a*z-nv, 2*a*x-vx
    if thin:
        tz, tx = rz, -rx
    else:
        tz = q*nv-(q*a-np.sqrt(np.maximum(0., 1-q*q*(1-a*a))))*z
        tx = 0.
    rg, tg = project(rz, rx), project(tz, tx)
    rm = mass*(rz > 0)*(rg > 0)
    tm = mass*(tz > 0)*(tg > 0)
    pr = np.sum(rm*(metal+(1-metal)*(t*f+(1-t)*.5)))
    pt = np.sum(tm*(1-metal)*t*(1-f))
    if label == 'Haze':
        # Independent azimuthal fraction subtended by each square sky bin.
        expected = []
        for split in (f, 1-f):
            for width in (1, .5):
                half = np.clip(width*rz/np.sqrt(np.maximum(1e-20, 1-rz*rz)), 0, 1)
                expected.append(np.sum(rm*split*np.maximum(0, 1-4*np.arccos(half)/pi)))
        return_bins = np.array(expected)
    color = metal*(tint+(1-tint)*(1-a)**5)+(1-metal)*f
    # The independent reflected ray may encounter the square veil again.
    # Average the square acceptance over azimuth at fixed inclination.
    visibility = 1.
    if label == 'Coverage':
        half = np.clip(2*rz/np.sqrt(np.maximum(1e-20, 1-rz*rz)), 0, 1)
        visibility = 1-.4*np.maximum(0, 1-4*np.arccos(half)/pi)
    reflected = np.sum(rm*color*rg*visibility*(1+lam(nv))/(1+lam(nv)+lam(rz)))
    g = 1/(1+lam(tz)) if thin else (1+lam(nv))/(1+lam(nv)+lam(tz))
    transmitted = tm*(1-metal)*t*(1-f)*g*tg*tint*(1 if thin else q*q)
    if label == 'bulk':
        transmitted *= .64**(.5/np.maximum(1e-10, tz))
    diffuse = 0
    if t < 1:
        mu = (np.arange(n)[:, None]+.5)/n
        scale = project(mu, np.sqrt(1-mu*mu)*np.cos(phi))
        diffuse = tint*(1-metal)*(1-t)*(1-fresnel(nv, q))*np.mean(2*mu*(1-fresnel(mu, q))*scale)
    coverage = .6 if label == 'Coverage' else 1
    values = coverage*np.array([transmitted.sum()+(reflected if thin else 0)+diffuse, pr, pt])
    return (values, return_bins) if label == 'Haze' else values


def jacobians():
    # Numerically differentiate facet -> direction on a unit tangent patch.
    for q in (2/3, 1.5):
        for theta in (.01, .24, .61):
            v = np.array([sin(theta), 0, cos(theta)])
            for bend in (False, True):
                def direction(u, w):
                    h = np.array([u, w, sqrt(1-u*u-w*w)])
                    ci = v@h
                    if not bend:
                        return 2*ci*h-v
                    return (q*ci-sqrt(1-q*q*(1-ci*ci)))*h-q*v
                e = 1e-6
                du = (direction(e, 0)-direction(-e, 0))/(2*e)
                dw = (direction(0, e)-direction(0, -e))/(2*e)
                l = direction(0, 0)
                j = abs(l[2])/(l[2]+q*v[2])**2 if bend else .25/v[2]
                assert abs(j*np.linalg.norm(np.cross(du, dw))-1) < 1e-8
    print('PASS reflection and refraction solid-angle Jacobians')


def check(path):
    data = defaultdict(list)
    for line in open(path):
        if line.startswith('VNDF '):
            bins = np.array(list(map(int, line.split()[1:])))/(8*9216)
        if line.startswith('ROUGH '):
            _, label, hit, seed, spp, *numbers = line.split()
            data[label, int(hit), int(spp)].append(list(map(float, numbers)))
    falloff = (1-.0004**2)**2*.04**2/.0401**3
    point = .01*falloff*.8*.96*4/(pi*.6**4)
    refs = {k: integral(k) for k in ('Haze', 'Mixture', 'Mapped', 'Coverage', 'grazing', 'entry',
                                     'roulette', 'exit', 'critical', 'TIR', 'bulk')}
    refs['Haze'], expected = refs['Haze']
    print('VNDF', bins, 'ref', expected)
    assert np.all(abs(bins-expected) < .002+5*np.sqrt(expected*(1-expected)/(8*9216)))
    refs.update(equal=(1, 0, 1), polish=(.96/2.25, .04, .96),
                point=(point, *refs['entry'][1:]), blocked=(0, *refs['entry'][1:]))
    failures = []
    for label, (value, r, t) in refs.items():
        for hit in (1, 0):
            rows = data[label, hit, 1]
            assert len(rows) == 8, label
            mean, second, pr, pt, vis = np.mean(rows, axis=0)
            var = np.maximum(0, [second-mean**2, r*(1-r), t*(1-t)])
            limit = .002+5*np.sqrt(var/(8*9216))
            err = abs(np.array([mean, pr, pt])-[value, r, t])
            print(label, 'hit' if hit else 'MIS', 'L,R,T', np.round([mean, pr, pt], 6),
                  'ref', np.round([value, r, t], 6), 'vis', round(vis, 4))
            if np.any(err > limit):
                failures.append((label, hit, err, limit))
    mse = []
    for count in (1, 16):
        assert len(data['Haze', 0, count]) == 8
        mu, second = np.mean(data['Haze', 0, count], axis=0)[:2]
        f = refs['Haze'][0]
        mse.append(second-2*f*mu+f*f)
    print('MSE', mse, 'ratio', mse[0]/mse[1])
    assert 12 < mse[0]/mse[1] < 21
    assert not failures, failures
    print('PASS rough transport')


if __name__ == '__main__':
    jacobians()
    check(sys.argv[1])
