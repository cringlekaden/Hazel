"""Independent numerical wavelength-frequency integration of the RGB film model.
Hold the interface model fixed to isolate harmonic truncation. No scene transport.
"""
import numpy as np
from advanced import film

# Midpoint wavenumber grid spans the Gaussian fits to beyond nine sigma.
freq = (np.arange(8192)+.5)*4e6/8192
def receptor(amplitude, center, variance):
    # Inverse transform of A sqrt(2 pi v) exp(-v k^2) has variance 2v.
    return amplitude/np.sqrt(2)*np.exp(-.25*(freq-center)**2/variance)

xyz = np.array([receptor(5.4856e-13,1.681e6,4.3278e9)+receptor(9.747e-14,2.2399e6,4.5282e9),
                receptor(4.4201e-13,1.7953e6,9.3046e9), receptor(5.2481e-13,2.2084e6,6.6121e9)])
rgb = np.array([[3.2404542,-1.5371385,-.4985314],[-.969266,1.8760108,.041556],
                [.0556434,-.2040259,1.0572252]]) @ xyz*(4e6/8192/1.0685e-7)

def response(mu, f0, nm, index):
    substrate = (1+np.sqrt(f0))/(1-np.sqrt(f0))
    inside = np.cos(np.arcsin(np.sqrt(1-mu**2)/index))
    def reflectance(c, n, k):
        return 1-(1-(n-k)**2/(n+k)**2)*(1-(1-c)**5)
    r = reflectance(mu, 1, index)
    t = reflectance(inside, index, substrate)
    # Recover DC and Fourier coefficients from the direct interference
    # quotient at 256 equispaced phases, without fitting the shader output.
    a = np.sqrt(r)
    b = np.copysign(np.sqrt(t), index-substrate)
    def airy(phase):
        wave = b*np.exp(1j*phase)
        return abs((a-wave)/(1-a*wave))**2
    phase = 2*np.pi*np.arange(256)/256
    coeff = np.fft.rfft(airy(phase)).real/256
    optical = 4*np.pi*index*inside*nm*1e-9*freq
    pair = 2*sum(coeff[k]*np.cos(k*optical) for k in (1,2))
    # The RGB model uses a neutral DC term and receptor-weighted AC.
    return [np.clip(coeff[0]+rgb@ac,0,1) for ac in (pair,airy(optical)-coeff[0])]

errors = []
for mu in (1,.8,.4,.1):
    for f0 in (.04,.2,.6,.8):
        for nm in (100,220,300,395,500,800):
            for index in (1.3,1.8,2.3):
                pair, full = response(mu,f0,nm,index)
                errors.append([abs(pair-film(mu,f0,nm,index)).max(),abs(pair-full).max()])
print(len(errors), 'max absolute two-order error, full-series gap', *np.max(errors,axis=0))
assert np.max(errors,axis=0)[0]<1e-8
