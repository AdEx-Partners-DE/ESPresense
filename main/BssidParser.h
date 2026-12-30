#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace BssidParser {

inline bool parseSingle(const std::string& token, uint8_t out[6], std::string& norm) {
    if (token.size() != 17) return false;
    unsigned vals[6];
    char tail = 0;
    if (std::sscanf(token.c_str(), "%2x:%2x:%2x:%2x:%2x:%2x%c",
                    &vals[0], &vals[1], &vals[2], &vals[3], &vals[4], &vals[5], &tail) != 6)
        return false;
    // Enforce exact colon positions and hex characters (reject signs/spaces accepted by %x).
    for (int i = 0; i < 17; i++) {
        char c = token[i];
        if ((i % 3) == 2) {
            if (c != ':') return false;
        } else {
            bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
            if (!hex) return false;
        }
    }
    bool allZero = true, allFf = true;
    for (int i = 0; i < 6; i++) {
        if (vals[i] > 0xFF) return false;
        out[i] = static_cast<uint8_t>(vals[i]);
        if (vals[i] != 0) allZero = false;
        if (vals[i] != 0xFF) allFf = false;
    }
    if (allZero || allFf || (out[0] & 0x01)) return false;  // reject zero, broadcast, multicast
    char buf[18];
    std::snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X",
                  vals[0], vals[1], vals[2], vals[3], vals[4], vals[5]);
    norm.assign(buf, 17);
    return true;
}

inline bool parseList(const std::string& raw, std::vector<std::string>& out) {
    out.clear();
    size_t i = 0;
    while (i < raw.size()) {
        while (i < raw.size() && (raw[i] == ' ' || raw[i] == ',' || raw[i] == ';' ||
                                  raw[i] == '\t' || raw[i] == '\r' || raw[i] == '\n'))
            i++;
        if (i >= raw.size()) break;
        size_t start = i;
        while (i < raw.size() && raw[i] != ' ' && raw[i] != ',' && raw[i] != ';' &&
               raw[i] != '\t' && raw[i] != '\r' && raw[i] != '\n')
            i++;
        std::string tok = raw.substr(start, i - start);
        uint8_t b[6];
        std::string norm;
        if (!parseSingle(tok, b, norm)) {
            out.clear();
            return false;
        }
        if (out.size() < 2) out.push_back(norm);
    }
    return true;
}

}  // namespace BssidParser
