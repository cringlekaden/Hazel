// Rebuild Hazel/Resources/BRDF/CharlieSheen-v1.bin (little-endian RGB16 UNORM).
// clang++ -O3 -std=c++20 scripts/generate-sheen-albedo.cpp -o /tmp/hz-sheen
// /tmp/hz-sheen > Hazel/Resources/BRDF/CharlieSheen-v1.bin
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <numbers>

namespace {
constexpr int roughnessCount = 16;
constexpr int viewCount = 24;
constexpr double minRoughness = .045;
constexpr double minCosine = .001;
constexpr double pi = std::numbers::pi;

// Conty Estevez and Kulla's correlated masking fit.
double lambda(double cosine, double alpha)
{
    const double t = (1-alpha)*(1-alpha);
    const auto fit = [t](double x) {
        return std::lerp(21.5473, 25.3245, t) /
            (1 + std::lerp(3.82987, 3.32435, t)*std::pow(x, std::lerp(.19823, .16801, t))) +
            std::lerp(-1.97760, -1.27393, t)*x + std::lerp(-4.32054, -4.85967, t);
    };
    return std::exp(cosine < .5 ? fit(cosine) : 2*fit(.5) - fit(1-cosine));
}

struct Integral
{
    double Energy = 0, Tangent = 0, Normal = 0;
};

Integral integrate(double nv, double roughness)
{
    constexpr int elevations = 512, azimuths = 512;
    const double alpha = roughness*roughness;
    const double vx = std::sqrt(1-nv*nv), lambdaV = lambda(nv, alpha);
    Integral result;
    for (int i = 0; i < elevations; ++i)
    {
        // Use the projected Charlie NDF as the sampling density for H.
        const double sin2H = std::pow((i+.5)/elevations, 2*alpha/(1+2*alpha));
        const double hz = std::sqrt(1-sin2H), sinH = std::sqrt(sin2H);
        for (int j = 0; j < azimuths; ++j)
        {
            const double hx = sinH*std::cos(pi*(j+.5)/azimuths);
            const double vh = vx*hx + nv*hz;
            const double nl = 2*vh*hz-nv;
            if (nl <= 0)
                continue;
            const double weight = vh/(nv*hz*(1+lambdaV+lambda(nl, alpha)));
            result.Energy += weight;
            result.Tangent += weight*(2*vh*hx-vx);
            result.Normal += weight*nl;
        }
    }
    const double normalization = 1.0/(elevations*azimuths);
    return {result.Energy*normalization, result.Tangent*normalization, result.Normal*normalization};
}
}

int main()
{
    const auto write = [](double value) {
        const auto bits = uint16_t(std::lround(std::clamp(value, 0., 1.)*65535));
        const char bytes[]{char(bits & 255), char(bits >> 8)};
        std::cout.write(bytes, sizeof(bytes));
    };
    for (int y = 0; y < roughnessCount; ++y)
    {
        const double roughness = std::lerp(minRoughness, 1.0, y/double(roughnessCount-1));
        for (int x = 0; x < viewCount; ++x)
        {
            const double rootCosine = x/double(viewCount-1);
            const double cosine = std::lerp(minCosine, 1.0, rootCosine*rootCosine);
            const auto sample = integrate(cosine, roughness);
            write(sample.Energy);
            write(sample.Tangent*.5+.5);
            write(sample.Normal);
        }
    }
}
