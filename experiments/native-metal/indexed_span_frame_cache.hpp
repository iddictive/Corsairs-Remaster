#pragma once

#include "indexed_geometry.hpp"
#include "conservative_animated_bounds.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <utility>
#include <vector>

namespace sm {

// DrawIndexedPrimitive validates the complete source index range before any
// vertex access. Identity/revision keys remain valid across Present, avoiding
// the same full scan every frame as well as across shadow cube faces.
//
// Index revisions invalidate addressing/topology; vertex content revisions only
// invalidate derived bone boxes. Capacity and draw bounds remain part of the
// address key, so updating a dynamic VB does not rescan its unchanged indices.
// Each identity keeps its own span list for exact eviction and bounded metadata.
struct IndexedSpanFrameCache {
    using Key = std::array<std::uint64_t, 10>;
    static constexpr std::uint32_t kNone = ~std::uint32_t(0);
    static constexpr std::size_t kMaxEntries = 8192;
    static constexpr std::size_t kBuckets = 16384;
    static constexpr std::size_t kBucketMask = kBuckets - 1;

    struct RevisionValue {
        std::uint64_t revision = 0;
        std::uint32_t head = kNone;
    };

    class RevisionMap {
        struct Slot {
            std::uint64_t key = 0;
            RevisionValue value{};
            bool occupied = false;
        };
        std::vector<Slot> slots_;
        std::size_t count_ = 0;

        static std::uint64_t mix(std::uint64_t x) noexcept
        {
            x ^= x >> 33;
            x *= 0xff51afd7ed558ccdULL;
            x ^= x >> 33;
            x *= 0xc4ceb9fe1a85ec53ULL;
            x ^= x >> 33;
            return x;
        }

        void rehash(std::size_t newCap)
        {
            std::vector<Slot> next(newCap);
            const std::size_t mask = newCap - 1;
            for (const auto &s : slots_) {
                if (!s.occupied)
                    continue;
                std::size_t idx = std::size_t(mix(s.key)) & mask;
                while (next[idx].occupied)
                    idx = (idx + 1) & mask;
                next[idx] = s;
            }
            slots_.swap(next);
        }

      public:
        explicit RevisionMap(std::size_t initialCap = 1024) : slots_(initialCap) {}

        std::size_t size() const noexcept { return count_; }

        RevisionValue *find(std::uint64_t key) noexcept
        {
            const std::size_t mask = slots_.size() - 1;
            std::size_t idx = std::size_t(mix(key)) & mask;
            while (slots_[idx].occupied) {
                if (slots_[idx].key == key)
                    return &slots_[idx].value;
                idx = (idx + 1) & mask;
            }
            return nullptr;
        }

        RevisionValue &ensure(std::uint64_t key)
        {
            if ((count_ + 1) * 2 > slots_.size())
                rehash(slots_.size() * 2);
            const std::size_t mask = slots_.size() - 1;
            std::size_t idx = std::size_t(mix(key)) & mask;
            while (slots_[idx].occupied) {
                if (slots_[idx].key == key)
                    return slots_[idx].value;
                idx = (idx + 1) & mask;
            }
            slots_[idx].key = key;
            slots_[idx].value = {};
            slots_[idx].occupied = true;
            ++count_;
            return slots_[idx].value;
        }

        void erase(std::uint64_t key) noexcept
        {
            const std::size_t mask = slots_.size() - 1;
            std::size_t idx = std::size_t(mix(key)) & mask;
            while (slots_[idx].occupied && slots_[idx].key != key)
                idx = (idx + 1) & mask;
            if (!slots_[idx].occupied)
                return;
            std::size_t cur = idx;
            for (std::size_t nxt = (cur + 1) & mask; slots_[nxt].occupied; nxt = (nxt + 1) & mask) {
                const std::size_t home = std::size_t(mix(slots_[nxt].key)) & mask;
                if (((cur - home) & mask) < ((nxt - home) & mask)) {
                    slots_[cur] = slots_[nxt];
                    cur = nxt;
                }
            }
            slots_[cur] = {};
            --count_;
        }

        void clear() noexcept
        {
            for (auto &s : slots_)
                s.occupied = false;
            count_ = 0;
        }
    };

    struct Slot {
        Key key{};
        IndexedSpan span{};
        std::vector<std::uint32_t> topology;
        std::vector<storm_metal::animated_bounds::BoneBox> boneBoxes;
        std::uint64_t boneVertexOffset = 0, boneVertexRevision = 0;
        std::uint32_t boneStride = 0, boneCount = 0;
        bool bonePrepared = false;
        std::uint32_t lruPrev = kNone, lruNext = kNone;
        std::uint32_t ownerPrev[2]{kNone, kNone}, ownerNext[2]{kNone, kNone};
        std::uint32_t nextFree = kNone;
    };

    std::vector<Slot> pool;
    std::vector<std::uint32_t> buckets;
    RevisionMap indexRevisions, vertexRevisions;
    std::uint32_t lruHead = kNone, lruTail = kNone, freeHead = kNone;
    std::size_t activeCount = 0;
    static constexpr std::size_t topologyBudget = 4 * 1024 * 1024;
    std::size_t topologyBytes = 0;

    IndexedSpanFrameCache() : buckets(kBuckets, kNone) { pool.reserve(kMaxEntries); }

    void observe(const Key &key)
    {
        if (const auto *index = indexRevisions.find(key[0]); index && index->revision != key[1])
            evict(0, key[0]);
        if (auto *vertex = vertexRevisions.find(key[2]))
            vertex->revision = key[3];
    }

    const IndexedSpan *find(const Key &key)
    {
        const std::uint32_t idx = findSlot(addressKey(key));
        if (idx == kNone)
            return nullptr;
        touchLru(idx);
        return &pool[idx].span;
    }

    void insert(const Key &sourceKey, IndexedSpan span)
    {
        const Key key = addressKey(sourceKey);
        if (findSlot(key) != kNone)
            return;
        // Old locations cannot permanently prevent later spans from caching.
        // Keep the established bound and replace only the least-recent hit.
        if (activeCount >= kMaxEntries && lruHead != kNone)
            eraseSlot(lruHead, true, true);
        const std::uint32_t idx = allocSlot();
        auto &s = pool[idx];
        s.key = key;
        s.span = span;
        s.topology.clear();
        s.boneBoxes.clear();
        s.boneVertexOffset = 0;
        s.boneVertexRevision = 0;
        s.boneStride = 0;
        s.boneCount = 0;
        s.bonePrepared = false;
        s.ownerPrev[0] = s.ownerPrev[1] = s.ownerNext[0] = s.ownerNext[1] = kNone;
        linkLruTail(idx);
        insertBucket(idx, key);
        linkOwner(indexRevisions, key[0], key[1], idx, 0);
        linkOwner(vertexRevisions, key[2], sourceKey[3], idx, 1);
    }

    // Poses change bounds, never validated index addressing. Keep this derived
    // list with its span so revisions, identity recycling and LRU eviction have
    // one owner; ordinary static draws do not allocate topology payloads.
    template<class ReadIndex>
    const std::vector<std::uint32_t> *unique(const Key &key, ReadIndex read)
    {
        const std::uint32_t idx = findSlot(addressKey(key));
        if (idx == kNone)
            return nullptr;
        auto &entry = pool[idx];
        const auto span = entry.span;
        if (span.last < span.first || std::uint64_t(span.last) - span.first + 1 > 4096 || !key[5])
            return nullptr;
        touchLru(idx);
        if (!entry.topology.empty())
            return &entry.topology;
        std::array<std::uint8_t, 4096> seen{};
        std::vector<std::uint32_t> unique;
        unique.reserve(span.vertices());
        for (std::uint64_t i = 0; i < key[5]; ++i) {
            const auto vertex = read(i);
            if (vertex < span.first || vertex > span.last)
                return nullptr;
            if (!seen[vertex - span.first]) {
                seen[vertex - span.first] = 1;
                unique.push_back(vertex);
            }
        }
        const auto bytes = unique.capacity() * sizeof(std::uint32_t);
        if (bytes > topologyBudget)
            return nullptr;
        // The current entry is most recent and its bounded list fits alone.
        while (topologyBytes + bytes > topologyBudget && lruHead != kNone)
            eraseSlot(lruHead, true, true);
        entry.topology = std::move(unique);
        topologyBytes += bytes;
        return &entry.topology;
    }

    template<class ReadVertex>
    const std::vector<storm_metal::animated_bounds::BoneBox> *animatedBoxes(
        const Key &key, std::uint64_t vertexOffset, std::uint32_t stride,
        std::uint32_t bones, ReadVertex read)
    {
        const std::uint32_t idx = findSlot(addressKey(key));
        if (idx == kNone || pool[idx].topology.empty())
            return nullptr;
        touchLru(idx);
        auto &value = pool[idx];
        if (value.bonePrepared && value.boneVertexRevision == key[3] &&
            value.boneVertexOffset == vertexOffset && value.boneStride == stride && value.boneCount == bones)
            return value.boneBoxes.empty() ? nullptr : &value.boneBoxes;
        topologyBytes -= value.boneBoxes.capacity() * sizeof(storm_metal::animated_bounds::BoneBox);
        std::vector<storm_metal::animated_bounds::BoneBox>().swap(value.boneBoxes);
        value.boneVertexOffset = vertexOffset;
        value.boneVertexRevision = key[3];
        value.boneStride = stride;
        value.boneCount = bones;
        value.bonePrepared = true;
        std::vector<storm_metal::animated_bounds::BoneBox> boxes;
        if (!storm_metal::animated_bounds::prepare(value.topology.size(), bones,
                [&](std::size_t i) { return read(value.topology[i]); }, boxes))
            return nullptr;
        const auto bytes = boxes.capacity() * sizeof(storm_metal::animated_bounds::BoneBox);
        if (bytes + value.topology.capacity() * sizeof(std::uint32_t) > topologyBudget)
            return nullptr;
        while (topologyBytes + bytes > topologyBudget && lruHead != kNone)
            eraseSlot(lruHead, true, true);
        value.boneBoxes = std::move(boxes);
        topologyBytes += bytes;
        return &value.boneBoxes;
    }

    void clear()
    {
        pool.clear();
        std::fill(buckets.begin(), buckets.end(), kNone);
        indexRevisions.clear();
        vertexRevisions.clear();
        lruHead = lruTail = freeHead = kNone;
        activeCount = 0;
        topologyBytes = 0;
    }

  private:
    static Key addressKey(Key key) noexcept
    {
        key[3] = 0;
        return key;
    }

    static std::uint64_t hashKey(const Key &key) noexcept
    {
        std::uint64_t h = 0xcbf29ce484222325ULL;
        for (const auto w : key) {
            h ^= w;
            h *= 0x100000001b3ULL;
        }
        h ^= h >> 33;
        h *= 0xff51afd7ed558ccdULL;
        h ^= h >> 33;
        return h;
    }

    std::uint32_t findSlot(const Key &key) const noexcept
    {
        std::size_t idx = std::size_t(hashKey(key)) & kBucketMask;
        while (buckets[idx] != kNone) {
            const std::uint32_t slot = buckets[idx];
            if (pool[slot].key == key)
                return slot;
            idx = (idx + 1) & kBucketMask;
        }
        return kNone;
    }

    void insertBucket(std::uint32_t slot, const Key &key) noexcept
    {
        std::size_t idx = std::size_t(hashKey(key)) & kBucketMask;
        while (buckets[idx] != kNone)
            idx = (idx + 1) & kBucketMask;
        buckets[idx] = slot;
    }

    void removeBucket(const Key &key) noexcept
    {
        std::size_t idx = std::size_t(hashKey(key)) & kBucketMask;
        while (buckets[idx] != kNone && pool[buckets[idx]].key != key)
            idx = (idx + 1) & kBucketMask;
        if (buckets[idx] == kNone)
            return;
        std::size_t cur = idx;
        for (std::size_t nxt = (cur + 1) & kBucketMask; buckets[nxt] != kNone; nxt = (nxt + 1) & kBucketMask) {
            const std::size_t home = std::size_t(hashKey(pool[buckets[nxt]].key)) & kBucketMask;
            if (((cur - home) & kBucketMask) < ((nxt - home) & kBucketMask)) {
                buckets[cur] = buckets[nxt];
                cur = nxt;
            }
        }
        buckets[cur] = kNone;
    }

    std::uint32_t allocSlot()
    {
        ++activeCount;
        if (freeHead != kNone) {
            const std::uint32_t idx = freeHead;
            freeHead = pool[idx].nextFree;
            pool[idx].nextFree = kNone;
            return idx;
        }
        const std::uint32_t idx = static_cast<std::uint32_t>(pool.size());
        pool.emplace_back();
        return idx;
    }

    void linkLruTail(std::uint32_t idx) noexcept
    {
        auto &s = pool[idx];
        s.lruPrev = lruTail;
        s.lruNext = kNone;
        if (lruTail != kNone)
            pool[lruTail].lruNext = idx;
        else
            lruHead = idx;
        lruTail = idx;
    }

    void unlinkLru(std::uint32_t idx) noexcept
    {
        auto &s = pool[idx];
        if (s.lruPrev != kNone)
            pool[s.lruPrev].lruNext = s.lruNext;
        else
            lruHead = s.lruNext;
        if (s.lruNext != kNone)
            pool[s.lruNext].lruPrev = s.lruPrev;
        else
            lruTail = s.lruPrev;
        s.lruPrev = s.lruNext = kNone;
    }

    void touchLru(std::uint32_t idx) noexcept
    {
        if (idx == lruTail)
            return;
        unlinkLru(idx);
        linkLruTail(idx);
    }

    void linkOwner(RevisionMap &owners, std::uint64_t identity, std::uint64_t revision,
                   std::uint32_t idx, unsigned w)
    {
        auto &rev = owners.ensure(identity);
        rev.revision = revision;
        auto &s = pool[idx];
        s.ownerPrev[w] = kNone;
        s.ownerNext[w] = rev.head;
        if (rev.head != kNone)
            pool[rev.head].ownerPrev[w] = idx;
        rev.head = idx;
    }

    void unlinkOwner(RevisionMap &owners, std::uint64_t identity, std::uint32_t idx, unsigned w) noexcept
    {
        auto &s = pool[idx];
        auto *rev = owners.find(identity);
        if (s.ownerPrev[w] != kNone)
            pool[s.ownerPrev[w]].ownerNext[w] = s.ownerNext[w];
        else if (rev)
            rev->head = s.ownerNext[w];
        if (s.ownerNext[w] != kNone)
            pool[s.ownerNext[w]].ownerPrev[w] = s.ownerPrev[w];
        s.ownerPrev[w] = s.ownerNext[w] = kNone;
        if (rev && rev->head == kNone)
            owners.erase(identity);
    }

    void eraseSlot(std::uint32_t idx, bool unlinkIb, bool unlinkVb) noexcept
    {
        auto &s = pool[idx];
        const Key key = s.key;
        topologyBytes -= s.topology.capacity() * sizeof(std::uint32_t);
        topologyBytes -= s.boneBoxes.capacity() * sizeof(storm_metal::animated_bounds::BoneBox);
        std::vector<std::uint32_t>().swap(s.topology);
        std::vector<storm_metal::animated_bounds::BoneBox>().swap(s.boneBoxes);
        unlinkLru(idx);
        removeBucket(key);
        if (unlinkIb)
            unlinkOwner(indexRevisions, key[0], idx, 0);
        if (unlinkVb)
            unlinkOwner(vertexRevisions, key[2], idx, 1);
        s.ownerPrev[0] = s.ownerPrev[1] = s.ownerNext[0] = s.ownerNext[1] = kNone;
        s.nextFree = freeHead;
        freeHead = idx;
        --activeCount;
    }

    // Slot 0 owns the index identity, slot 2 the vertex identity. Removing a span
    // through one owner unlinks it from the other and drops the peer revision
    // once that buffer has no admitted span left.
    void evict(unsigned slot, std::uint64_t identity) noexcept
    {
        RevisionMap &owners = slot == 0 ? indexRevisions : vertexRevisions;
        const unsigned w = slot == 0 ? 0u : 1u;
        const auto *owner = owners.find(identity);
        if (!owner)
            return;
        std::uint32_t head = owner->head;
        owners.erase(identity);
        while (head != kNone) {
            const std::uint32_t next = pool[head].ownerNext[w];
            eraseSlot(head, w != 0u, w == 0u);
            head = next;
        }
    }
};

} // namespace sm
