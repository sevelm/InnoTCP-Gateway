#pragma once

#include "ipv4_bridge.hpp"
#include "network_manager.hpp"

bool startEthernetBridge();
IPv4Bridge::State bridgeState();
unsigned bridgeClientCount();
const char *bridgeStatusText(const NetworkStatus &status);
