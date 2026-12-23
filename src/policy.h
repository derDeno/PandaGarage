#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>

namespace policy {
constexpr int64_t second = 1000000;
constexpr int64_t recoveryWindow = 600 * second;
constexpr int64_t validationWindow = 10 * second;
constexpr int64_t uploadWindow = 120 * second;

inline int percent(float position) {
    // Round half-percent samples consistently despite binary float representation.
    return position <= 0 ? 0 : position >= 1 ? 100 : (int(position * 200 + 0.5f) + 1) / 2;
}

template<class Clear>
bool clearHistory(bool mounted, Clear clear) {
    // An unmounted VFS can return ENOENT for every path.
    if (!mounted) return false;
    const bool debug = clear(false);
    const bool access = clear(true);
    return debug && access;
}

// Maintenance is the only temporary write barrier. Generations invalidate
// queued entries even if a later settings erase aborts a factory reset.
struct LogHistory {
    std::atomic<uint32_t> generation[2]{};
    bool accessDisabled = false;
    template<class Remove>
    bool clear(bool mounted, bool access, Remove remove) {
        if (!mounted) return false;
        ++generation[access];
        return remove();
    }
    template<class Clear>
    bool disableAccess(bool mounted, Clear clearFiles) {
        if (!mounted) return false;
        accessDisabled = true;
        return clearFiles(true);
    }
    bool writable(bool maintenance, bool access, uint32_t queued) const {
        return !maintenance && !(access && accessDisabled) && queued == generation[access];
    }
};

// The journal lives outside all four erased namespaces. Missing means a
// normal boot. Read errors and unknown markers must never authorize erasure.
constexpr uint8_t resetPending = 0xa5;

template<class Store, class Resume>
bool resumeReset(Store &journal, Resume resume) {
    uint8_t marker;
    if (!journal.optionalByte("pending", marker)) return false;
    return !marker || (marker == resetPending && resume());
}

struct ResetState {
    std::atomic<bool> pending{false};

    // Keep control and logging available between failed attempts. Only a
    // reset retry may reserve maintenance while settings would be erased.
    bool allowsMaintenance(bool retry) const { return retry || !pending.load(); }

    template<class ClearLogs, class Store>
    bool run(ClearLogs clearLogs, Store &journal, Store &wifi, Store &ha, Store &device, Store &security) {
        journal.setByte("pending", resetPending);
        if (!journal.commit()) return false;
        pending = true;
        if (!clearLogs() || !wifi.clear() || !ha.clear() || !device.clear() ||
            !security.clear() || !journal.clear()) return false;
        pending = false;
        return true;
    }
};

enum class LinkEvent { Connected, Disconnected, LostAddress };
struct LinkAction { bool online, reconnect, disassociate; };
inline LinkAction linkEvent(bool online, LinkEvent event) {
    if (event == LinkEvent::Connected) return {true, false, false};
    if (event == LinkEvent::Disconnected) return {false, true, false};
    return {false, online, online};
}

struct Progress {
    uint32_t previous = 0;
    int64_t lastProgress;
    explicit Progress(int64_t start) : lastProgress(start) {}
    bool sample(uint32_t value, int64_t now) {
        if (!advance(value)) return false;
        lastProgress = now;
        return true;
    }
    bool responsive(int64_t now) const { return now - lastProgress < 3 * second; }
    bool advance(uint32_t value) {
        const bool ok = value && previous && value != previous;
        previous = value;
        return ok;
    }
};

// The same deadline applies to every partial receive, including the final delimiter.
template<class Read, class Clock>
bool receive(char *out, size_t count, int64_t deadline, Read read, Clock now) {
    while (count) {
        if (now() >= deadline) return false;
        int n = read(out, count);
        if (n <= 0 || size_t(n) > count) return false;
        out += n;
        count -= n;
    }
    return now() < deadline;
}

inline int sensorPeriod(int type, int requested) {
    if (type == 2 || type == 3) return requested < 5000 ? 5000 : requested;
    if (type == 4) return requested < 1000 ? 1000 : requested;
    return requested;
}

enum class Transfer { Success, MissingDevice, BusTimeout };
inline bool shouldResetBus(Transfer result) {
    return result == Transfer::BusTimeout;
}

inline float externalTemperature(int type, bool fahrenheit, float celsius) {
    // The existing dashboard always labels the CCS811 auxiliary reading in Celsius.
    return fahrenheit && type != 4 ? celsius * 1.8f + 32 : celsius;
}

inline bool validToken(const char *token) {
    size_t i = 0;
    for (; token[i]; ++i) {
        const char c = token[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
              (c >= 'A' && c <= 'F'))) return false;
    }
    return i == 64;
}


struct Button {
    bool armed = false;
    int64_t pressed = -1;
    bool releasedAfterHold(bool down, int64_t now) {
        if (down) {
            if (armed && pressed < 0) pressed = now;
            return false;
        }
        armed = true;
        const bool fire = pressed >= 0 && now - pressed >= 5 * second;
        pressed = -1;
        return fire;
    }
};

struct Retained {
    std::string last;
    template<class Send>
    bool update(const char *value, bool force, Send send) {
        if (force) last.clear();
        if (last == value) return true;
        if (!send(value)) return false;
        last = value;
        return true;
    }
};

struct CpuSample {
    int64_t at = 0;
    uint32_t ticks = 0;
    uint32_t measure(uint32_t counter, int64_t now) {
        const uint32_t delta = counter - ticks; // wrapping counter within one task
        const uint32_t usage = at && now > at ? delta * 1000ULL / (now - at) : 0;
        ticks = counter;
        at = now;
        return usage;
    }
};

struct Backoff {
    unsigned seconds = 1;
    int64_t due = 0;
    void failed(int64_t now) {
        due = now + seconds * second;
        seconds = seconds < 30 ? seconds * 2 : 60;
    }
    void reset() { *this = {}; }
};

inline bool stale(int64_t now, int64_t since, int intervalMs) {
    const int64_t limit = intervalMs > 5000 ? intervalMs * 3000LL : 15 * second;
    return now - since >= limit;
}

constexpr size_t logLimit = 192 * 1024;
inline bool rotate(size_t used, size_t line) {
    return used >= logLimit || line >= logLimit - used;
}

enum class Boot { Wait, Accept, Reject };
inline Boot validate(int64_t elapsed, bool http, bool controller, bool driverReady) {
    if (elapsed < validationWindow) return Boot::Wait;
    if (http && controller && driverReady) return Boot::Accept;
    return elapsed >= 2 * validationWindow ? Boot::Reject : Boot::Wait;
}
} // namespace policy
