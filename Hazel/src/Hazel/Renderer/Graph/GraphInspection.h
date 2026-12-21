#pragma once
#include "RenderGraph.h"

namespace Hazel::GPU
{
// Device-thread observer. A packet describes one successful compilation,
// which can still be superseded or abandoned before encoding. Never owns a lease.
class GraphInspection
{
public:
    struct ImageInfo { uint64_t Width, Height, Bytes; };
    using DescribeImage = ImageInfo (*)(const void*);
    static std::unique_ptr<GraphInspection> Open(DescribeImage describe) noexcept;
    bool Includes(uint64_t serial) const { return serial>=m_First && serial-m_First<3 && !m_Failed; }
    uint64_t Capture(const Plan&, const char* role, uint64_t serial, uint64_t recording,
                     uint32_t width=0, uint32_t height=0, unsigned waits=0) noexcept;
    void Encoding(uint64_t packet, uint64_t recording) const noexcept;
    void Consumer(uint64_t recording, uint32_t host, const void* image) noexcept;
    void Commit(uint64_t serial, uint64_t recording, const char* route, uint64_t barriers) const noexcept;
    void Complete(uint64_t serial, uint64_t event, bool valid) const noexcept;
private:
    uint64_t Backing(const void*);
    void Failed() noexcept;
    uint64_t m_First=0, m_Packets=0, m_Session=0;
    bool m_Failed=false;
    DescribeImage m_Describe=nullptr;
    std::map<const void*,uint64_t> m_Backings;
};
}
