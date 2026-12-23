#pragma once
#include <cstring>
#include <string_view>

// Decode a bounded application/x-www-form-urlencoded body in place. Reject
// duplicate keys, embedded NULs and truncated values before dispatching.
class Form {
    struct Field { char *key, *value; };
    Field fields[32];
    size_t count = 0;

    static int hex(char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        return -1;
    }
    static bool decode(char *p) {
        char *out = p;
        while (*p) {
            if (*p == '%') {
                int hi = hex(p[1]);
                if (hi < 0) return false;
                int lo = hex(p[2]);
                if (lo < 0 || !(hi || lo)) return false;
                *out++ = char(hi * 16 + lo);
                p += 3;
            } else {
                *out++ = *p == '+' ? ' ' : *p;
                ++p;
            }
        }
        *out = 0;
        return true;
    }
public:
    const char *get(const char *key) const {
        for (size_t i = 0; i < count; ++i)
            if (!strcmp(fields[i].key, key)) return fields[i].value;
        return nullptr;
    }
    bool parse(char *body, size_t length) {
        count = 0;
        if (memchr(body, 0, length)) return false;
        body[length] = 0;
        while (*body) {
            if (count == 32) return false;
            char *next = strchr(body, '&');
            if (next) *next++ = 0;
            char *value = strchr(body, '=');
            if (!value) return false;
            *value++ = 0;
            if (!decode(body) || !*body || get(body) || !decode(value)) return false;
            fields[count++] = {body, value};
            if (!next) break;
            body = next;
        }
        return true;
    }
};

inline int number(std::string_view text, int limit) {
    if (text.empty() || text.size() > 9) return -1;
    int value = 0;
    for (char c : text) {
        if (c < '0' || c > '9') return -1;
        value = value * 10 + c - '0';
        if (value > limit) return -1;
    }
    return value;
}

inline bool validName(std::string_view name) {
    return name.size() >= 3 && name.size() <= 63 &&
           name.find_first_of("/#+") == std::string_view::npos;
}
