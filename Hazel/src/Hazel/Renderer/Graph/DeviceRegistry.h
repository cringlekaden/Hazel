#pragma once
#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <stdexcept>
#include <tuple>
#include <string>
#include <utility>

namespace Hazel::GPU
{
enum class Kind { Buffer, Image, ImageView, Sampler, AccelerationStructure };
template<Kind K> struct Identity
{
    uint64_t Scope, Slot, Generation;
};
struct Version
{
    Kind Type;
    uint64_t Scope, Slot, Generation, Content, Variant;
    auto Key() const { return std::tie(Type, Scope, Slot, Generation, Content, Variant); }
    bool operator<(const Version& other) const { return Key() < other.Key(); }
};
struct Epoch
{
    std::atomic<bool> Failed{false};
    std::atomic<uint64_t> LiveBytes{0}, ImageBytes{0}, StructureBytes{0};
};
struct Receipt;
struct Allocation
{
    Allocation() = default;
    Allocation(const Allocation&) = delete;
    Allocation& operator=(const Allocation&) = delete;
    std::shared_ptr<Epoch> Device;
    Version ID;
    uint64_t Physical = 0, Bytes = 0;
    // Backing object identity is distinct from the registry version. Dedicated
    // allocations only. Suballocation must supply heap intervals before adoption.
    const void* Backing = nullptr;
    // Device thread only. Publish on commit, never while preparing a candidate.
    // Receipts contain no leases, so this cannot keep a frame or allocation alive.
    mutable std::shared_ptr<const Receipt> LastWriter;
    virtual ~Allocation() {
        if (!Bytes) return;
        if (ID.Type == Kind::Image) Device->ImageBytes -= Bytes;
        if (ID.Type == Kind::AccelerationStructure) Device->StructureBytes -= Bytes;
        Device->LiveBytes -= Bytes;
    }
};
using Lease = std::shared_ptr<const Allocation>;

template<Kind K, class T> struct Realization final : Allocation
{
    T Native;
};
template<Kind K, class T> using Handle = std::shared_ptr<const Realization<K,T>>;
template<class T> struct Candidate
{
    T Native;
    uint64_t Allocated, Uploaded;
    const void* Backing;
};

// Device thread owns publication. Last readers (including CPU exports) may
// drop leases elsewhere. A cache entry never pins its accepted source.
class DeviceRegistry
{
public:
    struct Metrics
    {
        uint64_t Created = 0, Reused = 0, Uploaded = 0, PeakBytes = 0, Reserved = 0, Images = 0;
    };
    DeviceRegistry() = default;
    DeviceRegistry(const DeviceRegistry&) = delete;
    DeviceRegistry& operator=(const DeviceRegistry&) = delete;
    ~DeviceRegistry() { Close(); }
    void Close() { m_Epoch->Failed = true; m_Entries.clear(); }
    const std::shared_ptr<Epoch>& Device() const { return m_Epoch; }
    const Metrics& Stats() const { return m_Stats; }
    void Collect()
    {
        for (auto it = m_Entries.begin(); it != m_Entries.end();)
            if (it->second.Source.expired()) it = m_Entries.erase(it);
            else ++it;
    }

    template<Kind K, class T>
    void Validate(const Handle<K,T>& lease, Identity<K> id, uint64_t content) const
    {
        if (!lease || m_Epoch->Failed || lease->Device != m_Epoch ||
            lease->ID.Scope != id.Scope || lease->ID.Slot != id.Slot ||
            lease->ID.Generation != id.Generation || lease->ID.Content != content)
            throw std::invalid_argument("Stale or foreign device resource");
    }

    // Device-thread lookup only. A cache miss must never realize new data
    // while capturing a still. Publication readiness is checked by the caller.
    template<class T, Kind K>
    Handle<K,T> Find(Identity<K> id,uint64_t content,uint64_t variant,
                     const std::shared_ptr<const void>& source) const {
        if (m_Epoch->Failed || !source) return {};
        auto it=m_Entries.find({K,id.Scope,id.Slot,id.Generation,content,variant});
        if (it==m_Entries.end() || it->second.Source.lock()!=source) return {};
        return std::dynamic_pointer_cast<const Realization<K,T>>(it->second.Value);
    }

    // Lease-only allocations. Plans own transient buffers and the acceleration
    // cache owns committed versions. No lookup may discover an unbuilt candidate.
    template<Kind K, class T, class Create>
    Handle<K,T> Allocate(uint64_t bytes, uint64_t available, Create create)
    {
        if (m_Epoch->Failed) throw std::invalid_argument("Invalid device epoch");
        const Version key{K,0,++m_Private,1,1,0};
        return Realize<K,T>(key,bytes,available,std::move(create));
    }

    // The factory receives an exclusive reservation. 'available' excludes
    // all live native allocations, including superseded submitted versions.
    template<class T, Kind K, class Estimate, class Create>
    Handle<K,T> Acquire(Identity<K> id, uint64_t content, uint64_t variant,
                        const std::shared_ptr<const void>& source, Estimate estimate, Create create)
    {
        if (m_Epoch->Failed || !source || !id.Scope || !id.Slot || !id.Generation || !content)
            throw std::invalid_argument("Invalid device epoch or resource version");
        Version key{K, id.Scope, id.Slot, id.Generation, content, variant};
        auto found = m_Entries.find(key);
        if (found != m_Entries.end()) {
            const auto owner = found->second.Source.lock();
            if (owner) {
                auto resource = std::dynamic_pointer_cast<const Realization<K,T>>(found->second.Value);
                if (owner != source || !resource) throw std::invalid_argument("Conflicting immutable resource version");
                ++m_Stats.Reused;
                return resource;
            }
            m_Entries.erase(found);
        }
        const auto [bytes, available] = estimate();
        auto result = Realize<K,T>(key,bytes,available,std::move(create));
        if (!m_Entries.emplace(key, Entry{source, result}).second)
            throw std::logic_error("Reentrant publication of the same resource");
        return result;
    }
private:
    template<Kind K, class T, class Create>
    Handle<K,T> Realize(Version key, uint64_t bytes, uint64_t available, Create create)
    {
        if (!bytes || bytes > available || m_Stats.Reserved > available - bytes)
            throw std::runtime_error("Device reservation denied, requested " + std::to_string(bytes) +
                                     " available " + std::to_string(available));
        struct Reservation {
            uint64_t& Total;
            uint64_t Bytes;
            ~Reservation() { Total -= Bytes; }
        } reservation{m_Stats.Reserved, bytes};
        m_Stats.Reserved += bytes;
        auto candidate = create();
        if (!candidate.Backing || !candidate.Allocated || candidate.Allocated > bytes || m_Epoch->Failed)
            throw std::runtime_error("Invalid allocation or reservation exceeded");
        auto result = std::make_shared<Realization<K,T>>();
        result->Native = std::move(candidate.Native);
        result->Device = m_Epoch;
        result->ID = key;
        result->Physical = ++m_Physical;
        result->Backing = candidate.Backing;
        result->Bytes = candidate.Allocated;
        if constexpr (K == Kind::Image) m_Epoch->ImageBytes += result->Bytes;
        if constexpr (K == Kind::AccelerationStructure) m_Epoch->StructureBytes += result->Bytes;
        const auto live = (m_Epoch->LiveBytes += result->Bytes);
        ++m_Stats.Created;
        if constexpr (K == Kind::Image) ++m_Stats.Images;
        m_Stats.Uploaded += candidate.Uploaded;
        if (live > m_Stats.PeakBytes) m_Stats.PeakBytes = live;
        return result;
    }
    struct Entry { std::weak_ptr<const void> Source; Lease Value; };
    std::map<Version, Entry> m_Entries;
    std::shared_ptr<Epoch> m_Epoch = std::make_shared<Epoch>();
    uint64_t m_Physical = 0, m_Private = 0;
    Metrics m_Stats;
};
}
