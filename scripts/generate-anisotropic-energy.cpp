// Standalone offline generator. See docs/design/anisotropic-materials.md.
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <thread>
#include <vector>

namespace
{
constexpr unsigned ViewNodes = 32, AngleNodes = 16, RoughnessNodes = 16, StrengthNodes = 16;
constexpr unsigned Samples = 8192;
constexpr double Pi = 3.14159265358979323846;
struct Vec
{
    double X, Y, Z;
    Vec operator+(Vec b) const { return {X + b.X, Y + b.Y, Z + b.Z}; }
    Vec operator*(double a) const { return {X * a, Y * a, Z * a}; }
    double Dot(Vec b) const { return X * b.X + Y * b.Y + Z * b.Z; }
    Vec Cross(Vec b) const { return {Y*b.Z-Z*b.Y, Z*b.X-X*b.Z, X*b.Y-Y*b.X}; }
    Vec Unit() const { return *this * (1 / std::sqrt(Dot(*this))); }
};
double RadicalInverse(uint32_t bits)
{
    bits = (bits << 16) | (bits >> 16);
    bits = ((bits & 0x55555555u) << 1) | ((bits & 0xaaaaaaaau) >> 1);
    bits = ((bits & 0x33333333u) << 2) | ((bits & 0xccccccccu) >> 2);
    bits = ((bits & 0x0f0f0f0fu) << 4) | ((bits & 0xf0f0f0f0u) >> 4);
    bits = ((bits & 0x00ff00ffu) << 8) | ((bits & 0xff00ff00u) >> 8);
    return double(bits) / 4294967296.;
}
using Disk = std::array<double, 2>;
std::array<double, 2> Integrate(double at, double ab, Vec v, const std::vector<Disk>& disk)
{
    // Heitz 2018 visible-normal sampling in stretched coordinates. Under this
    // proposal, the reflected integral has weight G2(v,l) / G1(v).
    const Vec stretched{at*v.X, ab*v.Y, v.Z};
    const double viewLength = std::sqrt(stretched.Dot(stretched));
    const Vec vh = stretched * (1 / viewLength);
    const Vec t = vh.X*vh.X + vh.Y*vh.Y > 0 ? Vec{-vh.Y, vh.X, 0}.Unit() : Vec{1, 0, 0};
    const Vec b = vh.Cross(t);
    const double blend = .5 * (1 + vh.Z);
    std::array<double, 2> result{};
    for (const auto& sample : disk)
    {
        const double x = sample[0];
        const double y = std::sqrt(std::max(0., 1 - x*x)) * (1 - blend) + sample[1] * blend;
        const Vec normal = t*x + b*y + vh*std::sqrt(std::max(0., 1 - x*x - y*y));
        const Vec h = Vec{at*normal.X, ab*normal.Y, std::max(0., normal.Z)}.Unit();
        const double vhCosine = std::clamp(v.Dot(h), 0., 1.);
        const Vec l = h * (2 * vhCosine) + v * -1;
        if (l.Z <= 0)
            continue;
        const Vec stretchedLight{at*l.X, ab*l.Y, l.Z};
        const double lightLength = std::sqrt(stretchedLight.Dot(stretchedLight));
        const double weight = (viewLength + v.Z)*l.Z / (l.Z*viewLength + v.Z*lightLength);
        const double m = 1 - vhCosine, m2 = m*m, schlick = m2*m2*m;
        result[0] += (1 - schlick) * weight;
        result[1] += schlick * weight;
    }
    for (auto& value : result)
        value /= disk.size();
    return result;
}
using Tile = std::array<std::array<double, 4>, ViewNodes * AngleNodes>;

Tile Generate(unsigned roughIndex, unsigned strengthIndex, const std::vector<Disk>& disk)
{
    const double roughness = .045 + .955 * roughIndex / (RoughnessNodes-1);
    const double strength = double(strengthIndex) / (StrengthNodes-1);
    const double ab = roughness*roughness, at = ab + (1-ab)*strength*strength;
    Tile tile{};
    std::array<double, 2> mean{};
    for (unsigned angle = 0; angle < AngleNodes; ++angle)
    {
        const double phi = (Pi/2) * angle / (AngleNodes-1);
        for (unsigned view = 0; view < ViewNodes; ++view)
        {
            const double t = double(view) / (ViewNodes-1);
            const double mu = t*t*t*t, sine = std::sqrt(1 - mu*mu);
            auto abValue = Integrate(at, ab, {sine*std::cos(phi), sine*std::sin(phi), mu}, disk);
            auto& texel = tile[angle*ViewNodes + view];
            texel[0] = abValue[0];
            texel[1] = abValue[1];
            if (view == 0)
                continue;
            const auto& left = tile[angle*ViewNodes + view-1];
            const double step = 1. / (ViewNodes-1), x = t-step;
            const double area = std::pow(t, 8) - std::pow(x, 8);
            const double weight = ((8./9)*(std::pow(t, 9)-std::pow(x, 9)) - x*area) / step;
            const double angleWeight = (angle == 0 || angle == AngleNodes-1 ? .5 : 1) / (AngleNodes-1);
            for (unsigned channel = 0; channel < mean.size(); ++channel)
                mean[channel] += angleWeight * ((area-weight)*left[channel] + weight*texel[channel]);
        }
    }
    for (auto& texel : tile)
    {
        texel[2] = mean[0];
        texel[3] = mean[1];
    }
    return tile;
}
}

int main(int argc, char** argv)
{
    if (argc != 2)
    {
        std::cerr << "Usage: generate-anisotropic-energy OUTPUT\n";
        return 2;
    }
    std::vector<Disk> disk;
    for (unsigned i = 0; i < Samples; ++i)
    {
        const double radius = std::sqrt((i + .5) / Samples);
        const double phi = 2 * Pi * RadicalInverse(i);
        disk.push_back({radius*std::cos(phi), radius*std::sin(phi)});
    }
    constexpr unsigned count = RoughnessNodes * StrengthNodes;
    std::vector<Tile> tiles(count);
    std::atomic<unsigned> next{0};
    std::vector<std::thread> workers;
    for (unsigned i = 0; i < std::clamp(std::thread::hardware_concurrency(), 1u, 16u); ++i)
        workers.emplace_back([&] {
            for (auto tile = next++; tile < count; tile = next++)
                tiles[tile] = Generate(tile % RoughnessNodes, tile / RoughnessNodes, disk);
        });
    for (auto& worker : workers)
        worker.join();
    std::ofstream output(argv[1], std::ios::binary);
    for (const auto& tile : tiles)
        for (const auto& texel : tile)
            for (const auto value : texel)
            {
                const auto v = uint16_t(std::lround(65535 * std::clamp(value, 0., 1.)));
                output.put(char(v & 255));
                output.put(char(v >> 8));
            }
    return output ? 0 : 1;
}
