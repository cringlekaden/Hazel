#include "hzpch.h"
#include "GraphInspection.h"
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>

namespace Hazel::GPU
{
namespace
{
using U = unsigned long long;
std::ostream& operator<<(std::ostream& out, const Range& range)
{
    return out << int(range.Plane) << ' ' << range.First << ' ' << range.Count << ' '
               << range.Layer << ' ' << range.Layers;
}
}

std::unique_ptr<GraphInspection> GraphInspection::Open(DescribeImage describe) noexcept
{
    const auto* value=std::getenv("HAZEL_GRAPH_INSPECT");
    if (!value || !describe) return {};
    const auto* end=value+std::strlen(value);
    uint64_t first=0;
    const auto parsed=std::from_chars(value,end,first);
    if (parsed.ec!=std::errc{} || parsed.ptr!=end || !first) return {};
    static std::atomic<uint64_t> sessions{0};
    try {
        auto result=std::make_unique<GraphInspection>();
        result->m_First=first;
        result->m_Describe=describe;
        result->m_Session=++sessions;
        return result;
    } catch (...) { return {}; }
}

void GraphInspection::Failed() noexcept
{
    m_Failed=true;
    std::fprintf(stderr,"HZG1 %llu dropped\n",U(m_Session));
}

uint64_t GraphInspection::Backing(const void* key)
{
    // Local ordinal only. Never serialize a native address or interpret a
    // reused address across device epochs as proof of shared ownership.
    return m_Backings.try_emplace(key,m_Backings.size()+1).first->second;
}

uint64_t GraphInspection::Capture(const Plan& plan, const char* role, uint64_t serial,
                                  uint64_t recording, uint32_t width, uint32_t height, unsigned waits) noexcept
{
    if (!Includes(serial)) return 0;
    try {
        if (m_Packets>=512) { Failed(); return 0; }
        const auto start=std::chrono::steady_clock::now();
        const auto packet=++m_Packets;
        std::ostringstream out;
        out.imbue(std::locale::classic());
        out.exceptions(std::ios::badbit | std::ios::failbit);
        auto row=[&](const char* type) -> std::ostream& {
            return out << "HZG1 " << m_Session << ' ' << type << ' ' << packet << ' ';
        };
        row("plan") << serial << ' ' << recording << ' ' << role << ' ' << width << ' ' << height
                    << ' ' << waits << ' ' << plan.Passes.size() << ' ' << plan.Resources.size()
                    << ' ' << plan.Edges.size() << ' ' << plan.Outputs.size() << '\n';
        for (Index i=0;i<plan.Resources.size();++i) {
            const auto& resource=plan.Resources[i];
            const auto& storage=*resource.Storage;
            const auto& v=storage.ID;
            const auto life=plan.Lifetimes.at(i);
            const auto info=v.Type==Kind::Image ? m_Describe(storage.Backing) : ImageInfo{0,0,storage.Bytes};
            row("resource") << i << ' ' << Backing(storage.Backing) << ' ' << int(v.Type) << ' '
                << v.Scope << ' ' << v.Slot << ' ' << v.Generation << ' ' << v.Content << ' ' << v.Variant
                << ' ' << int(resource.Ready) << ' ' << (resource.Producer ? resource.Producer->Serial : 0)
                << ' ' << resource.Initialized << ' ' << resource.Extent << ' ' << resource.Layers
                << ' ' << int(resource.Plane) << ' ' << resource.Format << ' ' << resource.Samples
                << ' ' << info.Width << ' ' << info.Height << ' ' << info.Bytes
                << ' ' << life.First << ' ' << life.Last << '\n';
            for (size_t j=0;j<resource.References.size();++j) {
                auto& ref=row("reference") << i << ' ' << resource.References[j];
                if (!resource.GeometryRanges.empty()) ref << ' ' << resource.GeometryRanges.at(j);
                ref << '\n';
            }
        }
        for (Index i=0;i<plan.Passes.size();++i) {
            const auto& pass=plan.Passes[i];
            auto label=pass.Name;
            for (auto& c:label) if (static_cast<unsigned char>(c)<32) c=' ';
            row("pass") << i << ' ' << int(pass.Op) << ' ' << pass.Observable << ' '
                        << pass.Uses.size() << ' ' << label << '\n';
            for (const auto& use:pass.Uses)
                row("use") << i << ' ' << use.ResourceIndex << ' ' << int(use.Mode) << ' ' << int(use.Pipeline)
                    << ' ' << int(use.Intent) << ' ' << int(use.Begin) << ' ' << int(use.End)
                    << ' ' << use.Resolve << ' ' << use.Region << '\n';
        }
        for (const auto& e:plan.Edges)
            row("edge") << e.From << ' ' << e.To << ' ' << e.ResourceIndex << ' ' << int(e.Type)
                << ' ' << int(e.Source) << ' ' << int(e.Destination) << ' ' << e.Region << '\n';
        for (const auto& x:plan.Outputs) row("export") << x.ResourceIndex << ' ' << x.Region << '\n';
        const auto bytes=out.str();
        if (std::fwrite(bytes.data(),1,bytes.size(),stderr)!=bytes.size()) { Failed(); return 0; }
        const auto us=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-start);
        std::fprintf(stderr,"HZG1 %llu cost %llu %llu %llu\n",U(m_Session),U(packet),U(us.count()),U(bytes.size()));
        return packet;
    } catch (...) { Failed(); return 0; }
}

void GraphInspection::Encoding(uint64_t packet, uint64_t recording) const noexcept
{
    if (packet) std::fprintf(stderr,"HZG1 %llu encode %llu %llu\n",U(m_Session),U(packet),U(recording));
}

void GraphInspection::Consumer(uint64_t recording, uint32_t host, const void* image) noexcept
{
    try {
        std::fprintf(stderr,"HZG1 %llu ui %llu %u %llu\n",U(m_Session),U(recording),host,U(Backing(image)));
    } catch (...) { Failed(); }
}

void GraphInspection::Commit(uint64_t serial, uint64_t recording, const char* route, uint64_t barriers) const noexcept
{
    if (Includes(serial)) std::fprintf(stderr,"HZG1 %llu commit %llu %llu %s %llu\n",
        U(m_Session),U(serial),U(recording),route,U(barriers));
}

void GraphInspection::Complete(uint64_t serial, uint64_t event, bool valid) const noexcept
{
    if (Includes(serial)) std::fprintf(stderr,"HZG1 %llu complete %llu %llu %d\n",
        U(m_Session),U(serial),U(event),int(valid));
}
}
