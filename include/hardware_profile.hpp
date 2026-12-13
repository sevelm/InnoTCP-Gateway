#pragma once

#include <ETH.h>

namespace Hardware {
// The ESP32 core supplied with Canopus configures the LAN8720 PHY at address 1.
constexpr int ethernetEnablePin = 14;
constexpr uint8_t ethernetPhyAddress = 1;
constexpr int ethernetMdcPin = 23;
constexpr int ethernetMdioPin = 18;
constexpr eth_phy_type_t ethernetPhyType = ETH_PHY_LAN8720;
constexpr eth_clock_mode_t ethernetClockMode = ETH_CLOCK_GPIO0_IN;
// Canopus uses UART2 with automatic RS485 direction control.
constexpr int rs485Rx = 16;
constexpr int rs485Tx = 17;
}
