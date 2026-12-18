#pragma once
#include <array>
namespace performance {
// Predict only whether to try starting a new packet. Never reject a part
// of one already in progress. No shader, pointer or material result is kept.
template<class Key> class OutfitHistory {
    struct Entry {
        Key key{};
        unsigned last=0;
        bool seen=false, repeated=false, grouped=false;
    };
    std::array<Entry,2048> table{};
    Entry &at(const Key &k) {
        auto h=unsigned(k.vertex) ^ unsigned(k.index*31u) ^ k.start ^ (k.count<<12);
        return table[(h*2654435761u)>>21];
    }
  public:
    void clear() { table.fill({}); }
    void record(const Key &k,unsigned frame,bool grouped) {
        auto &e=at(k);
        const bool same=e.seen && e.key==k;
        if (same && frame==e.last) {
            if (grouped) { e.grouped=true; e.repeated=false; }
            return;
        }
        // Require independent frames. Recheck periodically, even if the
        // geometry keeps appearing in isolation. Prefer a known good group.
        bool again=same && !grouped && !e.grouped && frame-e.last<=8;
        e={k,frame,true,again,grouped};
    }
    bool isolated(const Key &k,unsigned frame) {
        const auto &e=at(k);
        return e.repeated && e.key==k && frame!=e.last && frame-e.last<8;
    }
};
}
