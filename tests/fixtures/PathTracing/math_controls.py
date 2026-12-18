"""FP64 projected-density controls, independent of Slang and native scene traversal."""
from math import atan2, cos, pi, sin, sqrt
from random import Random


def check(label, measured, expected):
    print(f'{label} {measured:.7f} expected {expected:.7f}')
    assert abs(measured - expected) < .005


def quadrature(vz, alpha):
    # Integrate f*cos and p over outgoing directions, including rejected mass
    # below the horizon. Smith G2 expressed via Lambda, not shader visibility.
    vx = sqrt(1-vz*vz)
    a2 = alpha*alpha
    lv = (sqrt(1 + a2*(1/vz**2-1))-1)/2
    energy = accepted = moment = 0.
    steps = 512
    for j in range(steps):
        z = (j+.5)/steps
        x = sqrt(1-z*z)
        ll = (sqrt(1 + a2*(1/z**2-1))-1)/2
        for k in range(steps):
            dot = vx*x*cos(2*pi*(k+.5)/steps)+vz*z
            h2 = (z+vz)**2/(2+2*dot)
            ndf = a2/(pi*(1+(a2-1)*h2)**2)
            pdf = ndf/(4*vz*(1+lv))
            accepted += pdf
            moment += z*pdf
            energy += ndf/(4*vz*(1+lv+ll))
    return tuple(x*2*pi/steps**2 for x in (accepted, moment, energy))


def disk_test(vz, alpha):
    vx = sqrt(1-vz*vz)
    norm = sqrt((alpha*vx)**2+vz*vz)
    x, z = alpha*vx/norm, vz/norm
    rng = Random(202624)
    count = 240000
    accepted = moment = energy = 0.
    for _ in range(count):
        r, theta = sqrt(rng.random()), 2*pi*rng.random()
        u, v = r*cos(theta), r*sin(theta)
        v = ((1+z)*v+(1-z)*sqrt(1-u*u))/2
        w = sqrt(max(0, 1-u*u-v*v))
        hx, hy, hz = alpha*(x*w-z*v), alpha*u, z*w+x*v
        lz = 2*(hx*vx+hz*vz)*hz/(hx*hx+hy*hy+hz*hz)-vz
        if lz > 0:
            accepted += 1
            moment += lz
            energy += (vz+norm)*lz/(lz*norm+vz*sqrt(lz*lz+alpha**2*(1-lz*lz)))
    return tuple(x/count for x in (accepted, moment, energy))


def main():
    check('Lambert PDF', sum(2*(i+.5)/4096**2 for i in range(4096)), 1.)
    check('cosine moment', sum(sqrt((i+.5)/4096)/4096 for i in range(4096)), 2/3)
    for cosine, alpha in [(1., .25), (.35, .3), (.06, .7), (.75, 1.)]:
        expected = quadrature(cosine, alpha)
        observed = disk_test(cosine, alpha)
        assert 0 < expected[2] <= 1 and expected[2] <= expected[0]+1.e-6
        for name, estimate, exact in zip(('VNDF support', 'z moment', 'F=1 energy'), observed, expected):
            check(f'v={cosine} alpha={alpha} {name}', estimate, exact)
    # Cube Jacobian at texel centers integrated independently of alias weights.
    n = 256
    area = sum((1+(2*(i+.5)/n-1)**2+(2*(j+.5)/n-1)**2)**(-1.5)
               for i in range(n) for j in range(n))
    check('cube solid angle', 24*area/n**2, 4*pi)
    check('cube corners', 24*atan2(1, sqrt(3)), 4*pi)
    print('PASS FP64 reflection and cube')


if __name__ == '__main__':
    main()
