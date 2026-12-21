"""Bound directional energy of the path Charlie fit plus a unit mirror.
Sample projected half vectors, independently of the outgoing table generator.
"""
from pathlib import Path
import numpy as np
from charlie import masking

source = Path('Hazel/Resources/shaders/Slang/CharlieEnergy.slang').read_text()
data = source.split('{')[1].split('}')[0].strip().strip(',')
lut = np.fromstring(data, sep=',').reshape(24, 32)
u = (np.arange(512)+.5)[:, None]/512
cosine = np.cos((np.arange(384)+.5)*np.pi/384)
cases = []
for r in np.geomspace(.045, 1, 25):
    a = r*r
    sh = u**(a/(1+2*a))
    ch = np.sqrt(1-sh*sh)
    row = [np.interp(np.log(r), np.log(np.geomspace(.045, 1, 24)), col) for col in lut.T]

    def energy(c):
        root = np.sqrt(np.maximum(0, c-.001)/.999)
        e = np.interp(root, np.linspace(0, 1, 32), row)
        return e*(1+.02*np.clip((.08-c)/.05, 0, 1))+.001

    for v in np.geomspace(.0005, 1, 24):
        dot = np.sqrt(1-v*v)*sh*cosine+v*ch
        l = 2*dot*ch-v
        denom = max(v,.001)*ch*(1+masking(v,a)+masking(l.clip(0,1),a))
        projected = np.where(l>0, dot/denom*l/np.maximum(.001,l), 0)
        rho = (projected/np.maximum(1,np.maximum(energy(v),energy(l)))).mean()
        cases.append((rho+max(0,1-energy(v)),v,r,rho,projected.mean()))
worst = max(cases)
print(len(cases), 'max total, cosine, roughness, sheen, unbounded', *worst)
print('max unbounded', max(c[-1] for c in cases))
assert all(0 <= c[0] <= 1.003 for c in cases)
