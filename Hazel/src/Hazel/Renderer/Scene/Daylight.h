#pragma once
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <string>
#include <optional>

namespace Hazel
{
struct PreparedEnvironment;

// Angles in degrees. Solar time in hours. Rate in simulated minutes / real second.
struct DaylightSettings
{
    uint64_t Sun = 0;
    bool Linked = false, Manual = false, Run = false, Aerial = false;
    float Time = 7, Rate = 1, Latitude = 38, North = 0, Haze = 1;
    float Azimuth = 90, Elevation = 20;
    int Day = 81;
    void Validate() const;
    bool operator==(const DaylightSettings& b) const;
};

struct SolarPosition
{
    glm::vec3 ToSun{};
    float Azimuth = 0, Elevation = 0, Yaw = 0;
};
bool DaylightTraceEnabled();
double SolarHour(double hours);
SolarPosition EvaluateSun(const DaylightSettings& settings, double hour);

enum class SolarEvent { FirstLight, Noon, Evening, Twilight };
// Local solar hours. A touch at an extremum has no rising or falling crossing.
std::optional<double> SolarEventHour(const DaylightSettings&, SolarEvent);

struct DaylightSample
{
    SolarPosition Sun;
    glm::vec3 Incident{}, AirMean{};
    std::shared_ptr<const PreparedEnvironment> Sky;
    double Hour = 0;
    float Haze = 0;
    uint64_t Generation = 0;
};

class DaylightProvider
{
public:
    DaylightProvider();
    ~DaylightProvider();
    DaylightSample Evaluate(const DaylightSettings& settings, double hour);
private:
    struct Cache;
    std::unique_ptr<Cache> m_Cache;
};

// Direct optical controls, without the disk, approximate higher orders or ground reflection.
void InspectDaylightFilter(glm::vec3 radiance, PreparedEnvironment& result);
struct AtmosphereRay { glm::dvec3 Transmittance, Single; };
AtmosphereRay InspectAtmosphere(double haze, double sun, double view, double azimuth);
}
