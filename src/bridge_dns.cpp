#include "bridge_dns.hpp"

#include <stdio.h>
#include <string.h>

namespace {
uint16_t word(const uint8_t *p) {
    return (p[0] << 8) | p[1];
}

// Bound both pointer chasing and output length. An invalid reply simply
// leaves the device unnamed. Never use network-supplied names as URLs.
bool decode(const uint8_t *packet, size_t length, size_t &pos, char (&name)[64]) {
    size_t cursor = pos;
    size_t used = 0;
    bool jumped = false;
    for (unsigned step = 0; step < 48 && cursor < length; ++step) {
        const unsigned n = packet[cursor++];
        if (n == 0) {
            if (!jumped) pos = cursor;
            name[used] = 0;
            return used != 0;
        }
        if ((n & 0xc0) == 0xc0) {
            if (cursor >= length) return false;
            const size_t target = ((n & 63) << 8) | packet[cursor];
            if (target >= cursor - 1) return false;
            if (!jumped) pos = cursor + 1;
            jumped = true;
            cursor = target;
            continue;
        }
        if (n > 63 || n > length - cursor || used + (used ? 1 : 0) + n >= sizeof(name)) return false;
        if (used) name[used++] = '.';
        for (unsigned i = 0; i < n; ++i) {
            const char c = packet[cursor++];
            if (!(('a' <= c && c <= 'z') || ('A' <= c && c <= 'Z') ||
                  ('0' <= c && c <= '9') || c == '-' || c == '_')) return false;
            name[used++] = c;
        }
    }
    return false;
}
}

size_t BridgeDns::query(uint8_t (&packet)[64], uint32_t address, uint16_t id) {
    memset(packet, 0, sizeof(packet));
    packet[0] = id >> 8;
    packet[1] = id;
    packet[2] = 1; // Recursion desired.
    packet[5] = 1; // One question.
    size_t pos = 12;
    for (int i = 0; i < 4; ++i) {
        packet[pos] = snprintf(reinterpret_cast<char *>(packet + pos + 1), 4, "%u",
                               static_cast<unsigned>(address & 255));
        pos += 1 + packet[pos];
        address >>= 8;
    }
    const uint8_t suffix[] = {7,'i','n','-','a','d','d','r',4,'a','r','p','a',0, 0,12, 0,1};
    memcpy(packet + pos, suffix, sizeof(suffix));
    return pos + sizeof(suffix);
}

bool BridgeDns::readName(const uint8_t *packet, size_t length, uint32_t address,
                         uint16_t id, char (&hostname)[64]) {
    if (length < 12 || word(packet) != id || (word(packet + 2) & 0xfa0f) != 0x8000 ||
        word(packet + 4) != 1) return false;
    uint8_t question[64];
    size_t pos = query(question, address, id);
    if (length < pos || memcmp(packet + 12, question + 12, pos - 12) != 0) return false;
    char expected[64];
    size_t start = 12;
    if (!decode(question, pos, start, expected)) return false;
    const unsigned answers = word(packet + 6);
    for (unsigned i = 0; i < answers; ++i) {
        char owner[64];
        if (!decode(packet, length, pos, owner) || pos + 10 > length) return false;
        const bool ptr = word(packet + pos) == 12 && word(packet + pos + 2) == 1;
        const size_t size = word(packet + pos + 8);
        pos += 10;
        if (size > length - pos) return false;
        if (ptr && strcmp(owner, expected) == 0) {
            const size_t end = pos + size;
            char result[64];
            if (!decode(packet, end, pos, result) || pos != end) return false;
            strcpy(hostname, result);
            return true;
        }
        pos += size;
    }
    return false;
}
