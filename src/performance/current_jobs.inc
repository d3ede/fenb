// After FENB has advanced a visible model, start work on the exact new
// phase. All indices and D3DX inputs are captured on the owner thread.
// A slow or unavailable worker can only lose an opportunity, never stall a draw.
struct CurrentQueue {
    static constexpr unsigned width = 12, groups = 24, mask = 2047;
    struct Group {
        Batch::Entry entries[width];
        unsigned count = 0;
        std::atomic<bool> pending{false};
        static void CALLBACK work(PTP_CALLBACK_INSTANCE, void *context) {
            auto &g = *static_cast<Group *>(context);
            for (unsigned i = 0; i < g.count; ++i)
                g.entries[i].task.run();
            g.pending.store(false, std::memory_order_release);
        }
        bool launch() {
            pending.store(true, std::memory_order_release);
            if (TrySubmitThreadpoolCallback(work, this, nullptr))
                return true;
            pending.store(false, std::memory_order_release);
            return false;
        }
    };
    struct Ref {
        void *out = nullptr;
        unsigned seen = 0, submitted = 0, index = 0;
    };
    Group chunks[groups];
    Ref recent[mask + 1][2]{};
    unsigned stamp = 0, group = 0, used = 0, queued = 0, ready = 0, accepted = 0;
    unsigned sampleStart = 0, hitStart = 0, coolUntil = 0;
    bool drawing = false;
    Ref &ref(void *out,unsigned serial) {
        auto h = unsigned(uintptr_t(out) >> 4);
        auto &pair=recent[((h ^ (h >> 12)) * 2654435761u) >> 21];
        if (pair[0].out==out) return pair[0];
        if (pair[1].out==out) return pair[1];
        // Collisions must not evict a pose every frame when both characters
        // stay visible. A miss can only replace the older of the two.
        return serial-pair[0].seen >= serial-pair[1].seen ? pair[0] : pair[1];
    }
    void dispatch() {
        if (!used)
            return;
        auto &chunk = chunks[group];
        chunk.count = used;
        if (chunk.launch())
            queued += used;
        else
            chunk.count = 0;
        used = 0;
        ++group;
    }
    void add(const Key &key, unsigned serial) {
        auto &r = ref(key.destination,serial);
        if (r.out != key.destination || r.seen + 1 != serial || r.submitted == serial || serial < coolUntil)
            return;
        if (stamp != serial) {
            if (queued - sampleStart >= 1024) {
                const bool poor = (ready - hitStart) * 4 < queued - sampleStart;
                sampleStart = queued;
                hitStart = ready;
                if (poor) {
                    coolUntil = serial + 180;
                    return;
                }
            }
            stamp = serial;
            group = used = 0;
            drawing = false;
        }
        if (drawing || group >= groups)
            return;
        auto &chunk = chunks[group];
        if (!used && chunk.pending.load(std::memory_order_acquire))
            return;
        auto &row = chunk.entries[used];
        row.key = key;
        row.task.fp = key.fp;
        row.task.t = key.phase - float(int(key.phase));
        row.task.count = key.count;
        if (!input(row.task, key, int(key.phase), false))
            return;
        r.index = group * width + used;
        r.submitted = serial; // a submission never counts as a visible draw
        if (++used == width)
            dispatch();
    }
    Task *visit(const Key &key, unsigned serial) {
        auto &r = ref(key.destination,serial);
        const auto previous = r;
        r = {key.destination, serial, 0, width * groups};
        if (stamp != serial)
            return nullptr;
        if (!drawing) {
            drawing = true;
            dispatch();
        }
        if (previous.submitted != serial || previous.out != key.destination ||
            previous.index >= width * groups)
            return nullptr;
        auto &chunk = chunks[previous.index / width];
        const auto index = previous.index % width;
        if (chunk.pending.load(std::memory_order_acquire) || index >= chunk.count)
            return nullptr;
        auto &row = chunk.entries[index];
        // Hash and pointer matches alone never authorize reuse. Validate the complete
        // key and reread the actual pair of keys, rest transforms and parent indices.
        if (std::memcmp(&row.key, &key, sizeof key) || !input(row.task, key, int(key.phase), true))
            return nullptr;
        ++ready;
        return &row.task;
    }
};
