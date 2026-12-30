#pragma once
#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>

// One absolute deadline includes the maintenance lock and the controller pause.
class UploadDeadline {
    int64_t (*clock)();
    bool (*idle)();
public:
    const int64_t end;
    UploadDeadline(int64_t (*now)(), int64_t window, bool (*stillIdle)())
        : clock(now), idle(stillIdle), end(now() + window) {}
    bool canStart() const { return valid() && idle(); }
    bool valid() const { return clock() < end; }
    uint32_t waitMs() const {
        const auto left = (end - clock()) / 1000;
        return left <= 0 ? 0 : left > 2000 ? 2000 : uint32_t(left);
    }

    template<class Take, class Claim, class Give, class Pause, class Cancel>
    bool reserve(Take take, Claim claim, Give give, Pause pause, Cancel cancel) const {
        const auto wait = waitMs();
        if (!wait || !take(wait)) return false;
        const bool reserved = valid() && claim();
        give();
        if (!reserved) return false;
        if (valid()) pause();
        if (canStart()) return true;
        cancel();
        return false;
    }
};

// The HTTP task only checks eligibility and hands off ownership. The worker
// must still reserve maintenance after reading the multipart header.
class UploadGate {
    std::atomic<bool> active{false};
public:
    enum class Result { Started, Busy, Unavailable };
    template<class Idle, class Launch>
    Result start(Idle idle, Launch launch) {
        if (!idle() || active.exchange(true)) return Result::Busy;
        if (launch()) return Result::Started;
        finish();
        return Result::Unavailable;
    }
    bool inProgress() const { return active.load(); }
    void finish() { active = false; }
};

enum class UploadResult { Invalid, Busy, Success, Size, Incomplete, WrongImage, Flash, Validation, Boot };

inline const char *uploadError(UploadResult result) {
    switch (result) {
        case UploadResult::Size: return "size";
        case UploadResult::Incomplete: return "incomplete";
        case UploadResult::WrongImage: return "image";
        case UploadResult::Flash: return "flash";
        case UploadResult::Validation: return "validation";
        case UploadResult::Boot: return "boot";
        default: return "format";
    }
}

// The WebUI submits exactly one file. Keep both delimiters outside the image.
struct Upload {
    std::string trailer;
    static constexpr size_t slotSize = 0x370000;
    static constexpr size_t chunk = 2048;
    size_t body = 0, total = 0, size = 0;

    template<class Reader, class Reserve>
    UploadResult prepare(size_t length, std::string_view type, char (&data)[chunk],
                         Reader &reader, Reserve reserve) {
        if (length <= chunk || length > slotSize + 2 * chunk) return UploadResult::Size;
        if (!reader.receive(data, chunk)) return UploadResult::Incomplete;
        if (!parse(type, {data, 1024})) return UploadResult::Invalid;
        total = length - body - trailer.size();
        // ESP app images end on a 16-byte boundary. The last CRLF belongs to multipart.
        const size_t padding = total % 16;
        if (total < chunk || total > slotSize + 2) return UploadResult::Size;
        if (padding && padding != 2) return UploadResult::Invalid;
        size = total - padding;
        return reserve() ? UploadResult::Success : UploadResult::Busy;
    }

    bool parse(std::string_view type, std::string_view head) {
        constexpr std::string_view prefix = "multipart/form-data; boundary=";
        if (type.substr(0, prefix.size()) != prefix) return false;
        type.remove_prefix(prefix.size());
        if (type.empty() || type.size() > 70 ||
            type.find_first_of(" \r\n\";") != type.npos) return false;
        auto delimiter = "--" + std::string(type);
        auto end = head.find("\r\n\r\n");
        if (end == head.npos || head.substr(0, delimiter.size() + 2) != delimiter + "\r\n")
            return false;
        auto headers = head.substr(0, end);
        if (headers.find("Content-Disposition: form-data; name=\"file\"; filename=\"") == headers.npos)
            return false;
        body = end + 4;
        trailer = "\r\n" + delimiter + "--";
        return true;
    }

    bool complete(std::string_view tail) const {
        return tail == trailer || (tail.size() == trailer.size() + 2 &&
               tail.substr(0, trailer.size()) == trailer && tail.substr(trailer.size()) == "\r\n");
    }
};
