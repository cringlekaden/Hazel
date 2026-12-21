#pragma once

#include "Hazel/Renderer/Resources/Framebuffer.h"
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>

namespace Hazel {
struct alignas(16) ExposureMeterParameters {
    glm::vec4 Range; // Accepted percentiles, minimum and maximum gain.
    glm::vec4 Metering; // Top-left spot center, radius in short-edge units, mode.
    glm::vec4 Step; // Brightening, darkening, previous valid, include sky.
};
static_assert(sizeof(ExposureMeterParameters) == 48);

struct ExposureMeterTiming {
    double Milliseconds = 0;
    uint64_t WorkingBytes = 0;
};
// One logical gain version per attempt. Publish its expected queue writer
// independently of the reusable gain attachment's last physical writer.
namespace GPU { struct Receipt; }
class ExposureSubmission {
public:
    void Publish(const std::shared_ptr<const GPU::Receipt>& writer) {
        m_Writer = writer;
        m_Submitted.store(true);
    }
    bool load() const { return m_Submitted.load(); }
    const auto& Writer() const { return m_Writer; } // Read only after a successful load.
private:
    std::shared_ptr<const GPU::Receipt> m_Writer;
    std::atomic<bool> m_Submitted{false};
};

struct ExposureMeterPass {
    Ref<Framebuffer> Histogram, Previous, Current;
    ExposureMeterParameters Parameters;
    std::shared_ptr<ExposureSubmission> Submitted;
    std::shared_ptr<ExposureMeterTiming> Timing;
    std::shared_ptr<ExposureSubmission> Predecessor{};
};
}
