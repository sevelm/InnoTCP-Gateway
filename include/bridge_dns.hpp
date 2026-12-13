#pragma once

#include <stddef.h>
#include <stdint.h>

namespace BridgeDns {
// IPv4 addresses are in host byte order. No network I/O in the codec.
size_t query(uint8_t (&packet)[64], uint32_t address, uint16_t id);
bool readName(const uint8_t *packet, size_t length, uint32_t address, uint16_t id,
              char (&hostname)[64]);
}
