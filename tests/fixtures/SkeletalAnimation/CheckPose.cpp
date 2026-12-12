#include "Hazel/Assets/Geometry.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

int main(int argc, char **argv)
{
    if (argc != 3)
        throw std::runtime_error("Expected analytic strip and rigid marker .hgeom files");
    const auto strip = Hazel::ReadGeometry(argv[1]);
    const auto marker = Hazel::ReadGeometry(argv[2]);
    Hazel::SkeletalPlayback first(strip.Skeleton), second(strip.Skeleton), attachment(marker.Skeleton);
    double maxError = 0, maxAngle = 0;
    for (double time : {0., .25, .5, .75, std::nextafter(1., 0.), 1., 1.5, 2.})
    {
        const double u = time / 2.;
        const double y = 4 * u * (1-u) * (1-u);
        const auto rotation = [time](glm::dvec2 point) {
            return time < 1 ? point : glm::dvec2(-point.y, point.x);
        };
        first.Seek(time);
        attachment.Seek(time);
        const auto &model = first.Sample();
        const glm::dvec3 expectedAxis = time < 1 ? glm::dvec3(1, 0, 0) : glm::dvec3(0, 1, 0);
        const double cosine = glm::dot(glm::normalize(glm::dvec3(model[2][0])), expectedAxis);
        maxAngle = std::max(maxAngle, glm::degrees(std::acos(std::clamp(cosine, -1., 1.))));
        const auto posed = Hazel::DeformGeometry(strip, model);
        const auto rigid = Hazel::DeformGeometry(marker, attachment.Sample());
        for (size_t i = 0; i < posed.Vertices.size(); ++i)
        {
            const auto &vertex = strip.Vertices[i];
            glm::dvec2 point(vertex.Position);
            const auto a = point + glm::dvec2(0, y);
            const auto b = rotation(point - glm::dvec2(1, 0)) + glm::dvec2(1 + time, y);
            const auto expected = (point.y > 0 ? b : point.x > 0 ? (a+b)/2. : a);
            const auto &actual = posed.Vertices[i];
            maxError = std::max(maxError, glm::length(glm::dvec3(actual.Position) - glm::dvec3(expected, 0)));
            if (std::abs(glm::dot(actual.Normal, glm::vec3(actual.Tangent))) > 1e-5 ||
                actual.Position.x < posed.Bounds.Min.x || actual.Position.x > posed.Bounds.Max.x)
                throw std::runtime_error("Deformed tangent or bounds mismatch");
        }
        for (size_t i = 0; i < rigid.Vertices.size(); ++i)
        {
            const auto expected = rotation(glm::dvec2(marker.Vertices[i].Position) + glm::dvec2(0, 1)) +
                glm::dvec2(1 + time, y);
            maxError = std::max(maxError, glm::length(glm::dvec3(rigid.Vertices[i].Position) - glm::dvec3(expected, 0)));
        }
        if (second.Time() != 0 || std::abs(second.Sample()[2][3].x - 1) > 1e-5)
            throw std::runtime_error("Shared immutable animation leaked another instance's time or sample");
    }

    const auto start = std::chrono::steady_clock::now();
    volatile float result = 0;
    for (unsigned i = 0; i < 12000; ++i)
    {
        first.Advance(1./60.);
        result = first.Sample()[2][3].x;
    }
    const auto elapsed = std::chrono::steady_clock::now() - start;
    std::cout << "max vertex error (m) " << maxError
              << "\nmax model axis error (degrees) " << maxAngle
              << "\ngeometry-embedded skeletal payloads (bytes) " << strip.SkeletalBytes.size()
              << " + " << marker.SkeletalBytes.size()
              << "\nsample + local-to-model mean (microseconds) "
              << std::chrono::duration<double, std::micro>(elapsed).count()/12000.
              << "\nsink " << result << '\n';
    return maxError <= 1e-5 && maxAngle <= .01 ? 0 : 1;
}
