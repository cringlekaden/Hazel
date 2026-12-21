"""T5b FP64 receptor integrals and angular measure, independent of Slang."""
from collections import defaultdict
from math import asin, cos, pi, sin
import sys
import numpy as np
from rough import fresnel, jacobians


def film(c, q, nm=395., strength=1., glass=1.5):
    # Snell invariant through the actual incident, film and target media.
    n0, n2 = (glass, 1.) if q > 1 else (1., glass)
    p = n0*np.sqrt(np.maximum(0., 1-c*c))
    bare = np.where(p >= n2, 1., fresnel(c, q))
    u = min(1., nm/30.)
    n1 = 1+u*u*(3-2*u)
    if n1 == 1 or not strength:
        return np.array([bare]*3)
    cf = np.sqrt(np.maximum(0., 1-(p/n1)**2))
    first = fresnel(c, n0/n1)
    second = fresnel(cf, n1/n2)
    # Symmetric DC and round-trip amplitude, sign changes on odd orders.
    rt = np.sqrt(first*second)*np.sign((n1-n0)*(n1-n2))
    dc_transmit = (1-first)*(1-second)/np.maximum(1e-14, 1-first*second)
    rgb = 1.
    for order in (1, 2):
        omega = 4*pi*order*n1*nm*1e-9*cf

        def response(a, center, variance):
            return a*np.sqrt(2*pi*variance)*np.cos(center*omega)*np.exp(-variance*omega**2)/1.0685e-7

        xyz = [response(5.4856e-13, 1.681e6, 4.3278e9)+response(9.747e-14, 2.2399e6, 4.5282e9),
               response(4.4201e-13, 1.7953e6, 9.3046e9), response(5.2481e-13, 2.2084e6, 6.6121e9)]
        matrix = [[3.2404542, -1.5371385, -.4985314], [-.969266, 1.8760108, .041556],
                  [.0556434, -.2040259, 1.0572252]]
        rgb += 2*rt**order*np.einsum('ij,j...->i...', matrix, xyz)
    coated = np.clip(1-rgb*dc_transmit, 0., 1.)
    return np.where(p >= n2, 1., strength*coated+(1-strength)*bare)


def reference(name):
    if name == 'lamp':
        rgb = film(cos(.6), 1/1.6, glass=1.6)
        return np.r_[rgb, max(rgb), 1-max(rgb)]
    angle = dict(critical=asin(2/3)-.0001, tir=asin(2/3)+.0001, smoothExit=asin(sin(.6)/1.5),
                 roughExit=.65).get(name, 0 if name in ('roughT', 'roulette', 'absorb', 'plain', 'limit') else .6)
    q = 1.5 if name in ('smoothExit', 'critical', 'tir', 'roughExit') else 2/3
    nm = dict(zero=0, limit=0, partial=23, thick=6000).get(name, 395)
    strength = dict(off=0, plain=0, partial=.5).get(name, 1)
    nv = cos(angle)
    if name not in ('roughR', 'roughT', 'roughExit', 'absorb', 'roulette', 'plain', 'limit'):
        rgb = film(nv, q, nm, strength)
        pr = max(rgb)
        if name in ('smoothExit', 'smoothT', 'critical', 'tir'):
            rgb = np.full(3, (1-pr)*q*q)
        return np.r_[rgb, pr, 1-pr]
    # Direct normal-space quadrature. Integrating here avoids the production
    # disk warp, half-vector reconstruction and direction-space PDF.
    n, m = (768, 512) if angle else (8192, 1)
    theta = (np.arange(n)[:, None]+.5)*pi/(2*n)
    phi = (np.arange(m)+.5)*2*pi/m
    z = np.cos(theta)
    a = np.maximum(0., nv*z+sin(angle)*np.sin(theta)*np.cos(phi))
    alpha = .36

    def lam(c):
        return .5*(np.hypot(1., alpha*np.tan(np.arccos(np.clip(c, 0, 1))))-1)

    d = alpha**2/(pi*(1+(alpha**2-1)*z*z)**2)
    mass = a*d*np.sin(theta)*pi*pi/(m*n*nv*(1+lam(nv)))
    assert abs(mass.sum()-1) < 3e-5
    rz = 2*a*z-nv
    tz = q*nv+(np.sqrt(np.maximum(0., 1-q*q*(1-a*a)))-q*a)*z
    rgb = film(a, q, nm, strength)
    pr = rgb.max(axis=0)
    reflected, transmitted = mass*(rz > 0), mass*(tz > 0)*(1-pr)
    if name == 'roughR':
        value = reflected*rgb*(1+lam(nv))/(1+lam(nv)+lam(rz))
    else:
        value = np.array([transmitted*q*q*(1+lam(nv))/(1+lam(nv)+lam(tz))]*3)
        if name == 'absorb':
            value *= np.array([.8, .6, 1])[:, None, None]*np.array(
                [.25, .64, .81])[:, None, None]**(.5/np.maximum(tz, 1e-10))
    return np.r_[value.sum((1, 2)), (reflected*pr).sum(), transmitted.sum()]


def check_orders():
    # Recover the interference coefficients numerically from the Airy
    # quotient. Integrate its AC over the same receptor fits as T4.
    wave = (np.arange(8192)+.5)*4e6/8192

    def gaussian(amplitude, center, variance):
        return amplitude/np.sqrt(2)*np.exp(-.25*(wave-center)**2/variance)

    xyz = np.array([gaussian(5.4856e-13, 1.681e6, 4.3278e9)+gaussian(9.747e-14, 2.2399e6, 4.5282e9),
                    gaussian(4.4201e-13, 1.7953e6, 9.3046e9), gaussian(5.2481e-13, 2.2084e6, 6.6121e9)])
    rgb = np.array([[3.2404542, -1.5371385, -.4985314], [-.969266, 1.8760108, .041556],
                    [.0556434, -.2040259, 1.0572252]]) @ xyz*(4e6/8192/1.0685e-7)
    errors = []
    for c in (1., .8, .4, .1, .01):
        for nm in (5., 23., 385., 395., 405., 800.):
            for glass in (1.5, 1.6):
                u = min(1., nm/30)
                index = 1+u**2*(3-2*u)
                cf = np.sqrt(1-(1-c*c)/index**2)
                a = np.sqrt(fresnel(c, 1/index))
                b = np.copysign(np.sqrt(fresnel(cf, index/glass)), index-glass)

                def airy(phase):
                    back = b*np.exp(1j*phase)
                    return abs((a-back)/(1-a*back))**2

                coeff = np.fft.rfft(airy(np.arange(512)*2*pi/512)).real/512
                phase = 4*pi*index*cf*nm*1e-9*wave
                pair = 2*sum(coeff[k]*np.cos(k*phase) for k in (1, 2))
                first = np.clip(coeff[0]+rgb@pair, 0, 1)
                full = np.clip(coeff[0]+rgb@(airy(phase)-coeff[0]), 0, 1)
                errors.append([max(abs(first-film(c, 1/glass, nm, glass=glass))), max(abs(first-full))])
    peak = np.max(errors, axis=0)
    print(len(errors), 'Airy two-order error and full series gap', peak)
    assert peak[0] < 1e-8


def score(path):
    jacobians()
    check_orders()
    ci = np.linspace(.001, .99999, 8192)
    ct = np.sqrt(1-(1-ci**2)/2.25)
    for nm in (0, 1, 15, 23, 30, 385, 395, 405, 6000):
        r = film(ci, 2/3, nm)
        np.testing.assert_allclose(r, film(ct, 1.5, nm), atol=2e-9)
        loss = r.max(0)-r
        assert np.all((loss >= 0) & (loss <= 1))
        print('nm', nm, 'mean reserved loss', loss.mean(), 'peak', loss.max())
    data = defaultdict(list)
    for line in open(path):
        if line.startswith('BULK '):
            _, name, hit, seed, spp, *values = line.split()
            data[name, int(hit), int(spp)].append(list(map(float, values)))
    for name in 'mirror lamp smoothT smoothExit critical tir zero off partial thick roughR roughT roughExit roulette absorb plain limit'.split():
        expected = reference(name)
        for hit in (1, 0):
            rows = np.array(data[name, hit, 1])
            assert rows.shape == (8, 9)
            x = rows.mean(0)
            observed = np.r_[x[:3], x[6:8]]
            var = np.r_[x[3:6]-x[:3]**2, expected[3:]*(1-expected[3:])]
            print(name, 'BSDF' if hit else 'MIS', observed.round(6), 'vs', expected.round(6))
            assert np.all(abs(observed-expected) < .002+5*np.sqrt(np.maximum(0, var)/(8*9216)))
        if name in ('roughR', 'roughT', 'roughExit'):
            def mse(count):
                a = np.array(data[name, 0, count])
                assert a.shape == (8, 9)
                return (a[:, 3:6]-2*expected[:3]*a[:, :3]+expected[:3]**2).mean()
            ratio = mse(1)/mse(16)
            print(name, 'MSE ratio', ratio)
            assert 12 < ratio < 21
    for hit in (1, 0):
        for a, b in [('off', 'zero'), ('plain', 'limit')]:
            np.testing.assert_array_equal(np.array(data[a, hit, 1])[:, :8], np.array(data[b, hit, 1])[:, :8])
    print('PASS bulk film')


if __name__ == '__main__':
    score(sys.argv[1])
