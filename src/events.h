#pragma once
#include <ArduinoJson.h>
#include <string>

inline bool encodeEvent(const char *event, const JsonDocument &doc, std::string &out) {
    if (doc.overflowed() || !serializeJson(doc, out)) return false;
    out.insert(0, "\ndata: ");
    out.insert(0, event);
    out.insert(0, "event: ");
    out += "\n\n";
    return true;
}
