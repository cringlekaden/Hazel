"""Score advanced-? native logs against independent FP64 angular integrals."""
from collections import defaultdict
from functools import lru_cache
from pathlib import Path
import sys
import numpy as np

pi = np.pi
base = np.array([.8, .45, .2])
# Gauss-Legendre elevation and periodic azimuth. V lies in the XZ plane
# after rotating the tangent frame through 45 degrees.
z, w = np.polynomial.legendre.leggauss(192)
z, w = (z[:, None]+1)/2, w[:, None]*pi/512
phi = (np.arange(512)+.5)*2*pi/512
x, y = np.sqrt(1-z*z)*np.cos(phi), np.sqrt(1-z*z)*np.sin(phi)


def integrate(value):
    return np.sum(np.broadcast_to(value, x.shape)*w)


def film(ci, f0, nm, index=1.8):
    """Fourier transform of Gaussian receptor functions. Express phase
    reversals as signs on odd harmonics, independently of shader phase code."""
    n = (1+np.sqrt(f0))/(1-np.sqrt(f0))
    ct = np.sqrt(1-(1-ci*ci)/index**2)
    a = ((index-1)/(index+1))**2
    r = a+(1-a)*(1-ci)**5
    s = ((n-index)/(n+index))**2
    t = s+(1-s)*(1-ct)**5
    product = r*t
    back = (1-r)**2*t/(1-product)
    out = r+back
    for order in [1, 2]:
        freq = 4*pi*order*index*nm*1e-9*ct

        def receptor(amplitude, center, variance):
            return (amplitude*np.sqrt(2*pi*variance)*np.exp(-variance*freq**2)
                    * np.cos(center*freq)/1.0685e-7)

        xx = receptor(5.4856e-13, 1.681e6, 4.3278e9)+receptor(9.747e-14, 2.2399e6, 4.5282e9)
        yy = receptor(4.4201e-13, 1.7953e6, 9.3046e9)
        zz = receptor(5.2481e-13, 2.2084e6, 6.6121e9)
        rgb = np.array([3.2404542*xx-1.5371385*yy-.4985314*zz,
                        -.969266*xx+1.8760108*yy+.041556*zz,
                        .0556434*xx-.2040259*yy+1.0572252*zz])
        out = out+2*(back+r-1)*(np.where(n < index, 1, -1)*np.sqrt(product))**order*rgb
    return np.clip(out, 0, 1)


def glass(c):
    a = np.arccos(c)
    b = np.arcsin(np.sin(a)/1.5)
    return .5*((np.sin(a-b)/np.sin(a+b))**2+(np.tan(a-b)/np.tan(a+b))**2)


def ggx(v, ax, ay):
    vx = np.sqrt(1-v*v)
    vh = np.sqrt((1+vx*x+v*z)/2)
    hx, hy, hz = (vx+x)/(2*vh), y/(2*vh), (z+v)/(2*vh)
    d = 1/(pi*ax*ay*((hx/ax)**2+(hy/ay)**2+hz**2)**2)
    gv = np.hypot(vx*ax, v)/v
    gl = np.sqrt((ax*x)**2+(ay*y)**2+z*z)/z
    pdf = d/(2*v*(1+gv))
    # Independent projected NDF and visible normal integrals including
    # half vectors that reflect below the geometric plane.
    ndf = 1/(pi*ax*ay*((x/ax)**2+(y/ay)**2+z*z)**2)
    total = integrate(ndf*np.maximum(vx*x+v*z, 0)*2/(v*(1+gv)))
    assert abs(total-1) < .0005 and abs(integrate(ndf*z)-1) < .0005
    return vh, d/(2*v*(gv+gl)), d/(v*(1+gv)*(1+gl)), integrate(pdf)


def schlick(c):
    return .04+.96*(1-c)**5


def charlie(v, r):
    a = r*r

    def masking(mu):
        t = (1-a)**2
        p, q, h, j, k = ((1-t)*np.array([21.5473, 3.82987, .19823, -1.97760, -4.32054])
                         + t*np.array([25.3245, 3.32435, .16801, -1.27393, -4.85967]))
        def fit(c):
            return p/(1+q*c**h)+j*c+k
        return np.exp(np.where(mu < .5, fit(mu), 2*fit(.5)-fit(1-mu)))

    # Integrate projected H independently for directional albedo.
    def energy(c):
        u = (np.arange(512)+.5)[:, None]/512
        sh = u**(a/(1+2*a))
        ch = np.sqrt(1-sh*sh)
        dot = np.sqrt(1-c*c)*sh*np.cos(phi)+c*ch
        l = 2*dot*ch-c
        return np.mean(np.where(l>0, dot/(c*ch*(1+masking(c)+masking(l.clip(0, 1)))), 0))

    sin2 = 1-(v+z)**2/(2*(1+v*z+np.sqrt(1-v*v)*x))
    lobe = (2+1/a)*sin2**(.5/a)/(8*pi*max(.001, v)*(1+masking(v)+masking(z)))
    ev = energy(v)
    assert abs(integrate(lobe)-ev) < .003
    c = .001+.999*np.linspace(0, 1, 60)**2
    el = np.interp(z, c, [energy(i) for i in c])
    # Same documented reserve, applied to independent albedos.
    def reserve(e, mu):
        return e*(1+.02*np.clip((.08-mu)/.05, 0, 1))+.001
    ev = reserve(ev, v)
    return ev, np.maximum(reserve(el, z), ev), lobe


@lru_cache(None)
def reference(name):
    brush = name in ('brush','mirror','texture','rotated','iso','limit','lamp')
    cloth = name in ('cloth','sheenMaps','edge','varnish','clothDelta')
    thin = name in ('coatGlass','coatFrost','filmThin','filmCoat','filmSmooth','film300','zeroThickness','zeroWeight')
    smooth = name in ('bothDelta','coatGlass','clothDelta','filmSmooth','film300','zeroThickness','zeroWeight')
    coated = name in ('coat','coatMaps','lamp','deltaCoat','bothDelta','coatGlass','coatFrost','varnish','clothDelta','filmCoat')
    v = .28 if brush else .065 if name=='edge' else 1. if name=='filmFace' else .4
    if name=='emissionMapped':
        # Independent coat normal tilted toward +Y, unrelated to the base normal.
        n = np.array([1/255, 1, 1])
        c = n @ np.array([np.sqrt(.42), np.sqrt(.42), .4])/np.linalg.norm(n)
        return np.full(3, 1-.8*128/255*schlick(c)), 0
    if name=='emission':
        return np.full(3, 1-.8*schlick(v)), 0
    ax = ay = .25
    if brush and name not in ('iso','limit'):
        if name in ('brush','lamp'):
            ax += .75*.95**2
        else:
            ay += .75*.95**2
    h, refl, trans, accepted = ggx(v, ax, ay)
    if smooth:
        accepted = 1.
    if not brush and not thin and name!='filmMetal':
        accepted = (1+accepted)/2
    if brush:
        rgb = np.full(3, integrate(refl))
    else:
        film_on = name.startswith('film')
        def fres(c):
            if film_on:
                f0 = base[:, None, None] if name=='filmMetal' else .04
                value = film(c, f0, 300 if name=='film300' else 500)
                if name=='filmMaps':
                    value = (128*value+127*schlick(c))/255
                return value
            return np.array([glass(c) if thin else schlick(c)]*3)

        budget = 1-fres(v).max()
        spec = fres(v if smooth else h)
        if thin:
            transmission = base if smooth else base[:, None, None]*trans
            value = spec*(1 if smooth else refl)+transmission*(1-spec.max(axis=0))
            rgb = value if smooth else np.array([integrate(i) for i in value])
        else:
            attenuation = 1
            sheen = 0
            mirror = spec if smooth else 0
            if cloth:
                ev, es, d = charlie(v, .8)
                tint = np.array([1,.32,.1])
                if name=='sheenMaps':
                    tint[0] = ((128/255+.055)/1.055)**2.4
                attenuation = 1-tint.max()*es
                mirror *= 1-ev
                sheen = tint*integrate(d)
                accepted += .5*tint.max()*(1-accepted)
            diffuse = 0 if name=='filmMetal' else base[:, None, None]*budget*(1-fres(z).max(axis=0))*z/pi
            value = diffuse if smooth else diffuse+spec*refl
            rgb = np.array([integrate(i*attenuation) for i in value])+mirror+sheen
    if coated:
        fraction = (.25 if name=='lamp' else .8)*schlick(v)
        if name=='coatMaps':
            fraction *= 128/255
        coat, p = 1., 1.
        if name not in ('deltaCoat','bothDelta'):
            _, kernel, _, p = ggx(v,.45**2,.45**2)
            coat = integrate(kernel)
        rgb = (1-fraction)*rgb+fraction*coat
        accepted = (1-fraction)*accepted+fraction*p
    assert np.all((rgb>=0) & (rgb<=1.003))
    return rgb, accepted


def score(path):
    groups = defaultdict(list)
    log = Path(path).read_text()
    assert 'PASS path drain' in log
    for line in log.splitlines():
        if line.startswith('ADV '):
            _, name, mode, seed, spp, *fields = line.split()
            groups[name, int(mode), int(spp)].append((int(seed), list(map(float,fields))))
    stages = [
        'brush mirror texture rotated iso limit',
        'coat coatMaps emissionMapped lamp emission deltaCoat bothDelta coatGlass coatFrost',
        'cloth sheenMaps edge varnish clothDelta',
        'film filmMaps filmFace filmMetal filmThin filmCoat filmSmooth film300 zeroThickness zeroWeight',
    ]
    names = {key[0] for key in groups}
    assert names in [set(row.split()) for row in stages], 'Missing or unknown advanced case'
    expected = {(name, hit, 1) for name in names for hit in (0, 1)}
    expected.update((name, 0, 16) for name in names & {'brush','coat','cloth','filmThin'})
    assert groups.keys()==expected, 'Missing estimator or convergence window'
    errors = []
    for (name, hit, spp), rows in groups.items():
        assert sorted(i for i, _ in rows)==list(range(8))
        rgb, prob = reference(name)
        mean = np.mean([r for _, r in rows], axis=0)
        assert mean.shape==(7,) and np.isfinite(mean).all()
        var = np.maximum(0, mean[3:6]-mean[:3]**2)
        err = np.abs(mean[:3]-rgb)
        print(name, 'hit' if hit else 'MIS', spp, 'RGB', mean[:3], 'ref', rgb, 'valid', mean[6], prob)
        if np.any(err>5*np.sqrt(var/73728)+.003) or abs(mean[6]-prob)>5*np.sqrt(prob*(1-prob)/73728)+.003:
            errors.append(name)
        if spp==16:
            def mse(n):
                values = np.mean([r for _, r in groups[name, hit, n]], axis=0)
                return (values[3:6]-2*values[:3]*rgb+rgb**2).mean()
            ratio = mse(1)/mse(16)
            print('MSE', name, mse(1), mse(16), ratio)
            if not 11 <= ratio <= 22:
                errors.append(name)
    assert not errors, errors
    print('PASS', path)


if __name__=='__main__':
    for path in sys.argv[1:]:
        score(path)
