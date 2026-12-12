#pragma once
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <utility>
#include <vector>

namespace storm_metal {
// A source republishes its live IDs, including their own fade, each frame.
// Publication order and temporary priority must never evict a continuing ID.
// Receivers may draw a cheaper subset but do not shorten this list.
template<class T> class VisibleEffectQueue {
public:
    struct Entry { uint64_t id; T source; bool renewed; };

    void beginFrame(std::size_t limit) {
        if (collecting_) publish(); // a skipped pass must not carry stale IDs
        limit_=limit;
        previous_=entries_.size();
        for (auto& item:entries_) item.renewed=false;
        collecting_=true;
    }

    void offer(uint64_t id, const T& source) {
        if (!id) return;
        const auto found=indices_.find(id);
        if (found!=indices_.end()) {
            auto& item=entries_[found->second];
            if (!item.renewed) { item.source=source; item.renewed=true; }
            return;
        }
        // Candidate slots are independent of renewals, which can arrive last.
        if (limit_ && entries_.size()-previous_>=limit_) return;
        indices_.emplace(id,entries_.size());
        entries_.push_back({id,source,true});
    }

    void publish() {
        if (!collecting_) return;
        std::size_t kept=0;
        for (std::size_t i=0;i<entries_.size();++i) {
            auto& entry=entries_[i];
            if (!entry.renewed || (i>=previous_ && limit_ && kept>=limit_)) {
                indices_.erase(entry.id);
                continue;
            }
            if (i!=kept) {
                indices_.at(entry.id)=kept;
                entries_[kept]=std::move(entry);
            }
            ++kept;
        }
        entries_.resize(kept);
        previous_=0;
        collecting_=false;
    }

    std::size_t size() const { return collecting_?0:entries_.size(); }
    const Entry& operator[](std::size_t i) const { return entries_[i]; }
    Entry& operator[](std::size_t i) { return entries_[i]; }

private:
    std::vector<Entry> entries_;
    std::unordered_map<uint64_t,std::size_t> indices_;
    std::size_t previous_=0,limit_=0;
    bool collecting_=false;
};
}
