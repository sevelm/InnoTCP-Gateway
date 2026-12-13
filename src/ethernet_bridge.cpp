#include "ethernet_bridge.hpp"

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <esp_eth.h>
#include <esp_netif.h>
#include <esp_netif_net_stack.h>
#include <lwip/netif.h>
#include <lwip/sys.h>
#include <lwip/tcpip.h>
#include <lwip/timeouts.h>
#include <netif/ethernet.h>

#include "bridge_clients.hpp"
#include "hardware_profile.hpp"

namespace {
using State = IPv4Bridge::State;
using Route = IPv4Bridge::Route;

esp_eth_handle_t ethernet = nullptr;
uint8_t ethernetMac[6]{};
esp_netif_t *wifi = nullptr;
netif *station = nullptr;
netif_linkoutput_fn stationOutput = nullptr;
IPv4Bridge bridge;
std::atomic<State> reportedState{State::Waiting};
std::atomic<unsigned> learnedClients{0};
pbuf *earlyDhcp = nullptr;
unsigned probes = 0;
void refreshLink();

bool sendProbe() {
    uint8_t probe[42];
    bridge.makeProbe(probe);
    return esp_eth_transmit(ethernet, probe, sizeof(probe)) == ESP_OK;
}

// Both receive paths run on lwIP's TCP/IP thread. The station retains its
// normal IP stack (DHCP/static IP, web UI and OTA). The SoftAP is independent.
err_t processWiFi(pbuf *packet, netif *input) {
    if (packet->next || !netif_is_up(input)) {
        return ethernet_input(packet, input);
    }
    const Route route = bridge.fromWiFi(static_cast<uint8_t *>(packet->payload), packet->len);
    if (route == Route::Ethernet || route == Route::LocalAndEthernet) {
        esp_eth_transmit(ethernet, packet->payload, packet->len);
    } else if (route == Route::Resolve) {
        static uint32_t lastProbe = 0;
        const uint32_t now = sys_now();
        if (now - lastProbe >= 250 && sendProbe()) lastProbe = now;
    }
    if (route == Route::Local || route == Route::LocalAndEthernet) {
        return ethernet_input(packet, input);
    }
    pbuf_free(packet);
    return ERR_OK;
}

err_t receiveWiFi(pbuf *packet, netif *input) {
    return tcpip_inpkt(packet, input, processWiFi);
}

err_t processEthernet(pbuf *packet, netif *input) {
    // The first frame can precede the periodic link check.
    if (bridge.state() == State::Waiting) refreshLink();
    if (netif_is_up(input) && bridge.state() != State::Waiting) {
        const Route route = bridge.fromEthernet(static_cast<uint8_t *>(packet->payload), packet->len);
        if (route == Route::DeferDhcp && !earlyDhcp) {
            earlyDhcp = packet;
            return ERR_OK;
        }
        if (route == Route::Local) {
            return ethernet_input(packet, input);
        }
        if (route == Route::WiFi) {
            esp_netif_transmit(wifi, packet->payload, packet->len);
        }
    }
    pbuf_free(packet);
    return ERR_OK;
}

esp_err_t receiveEthernet(esp_eth_handle_t, uint8_t *buffer, uint32_t length, void *) {
    // The EMAC hands ownership of its buffer to this callback. Limit the
    // lifetime of that buffer even when the TCP/IP queue is full.
    if (length >= 14 && length <= 1514 && netif_is_up(station)) {
        pbuf *packet = pbuf_alloc(PBUF_RAW, length, PBUF_RAM);
        if (packet) {
            memcpy(packet->payload, buffer, length);
            if (tcpip_inpkt(packet, station, processEthernet) != ERR_OK) {
                pbuf_free(packet);
            }
        }
    }
    free(buffer);
    return ESP_OK;
}

// A client on the cable can also talk to the gateway's own WiFi address.
// Send those local replies straight back to the client, bypassing the AP.
err_t sendLocal(netif *output, pbuf *packet) {
    uint8_t header[42];
    const size_t length = pbuf_copy_partial(packet, header, sizeof(header), 0);
    if (!bridge.isWiredDestination(header, length)) {
        return stationOutput(output, packet);
    }
    pbuf *frame = packet->next ? pbuf_clone(PBUF_RAW, PBUF_RAM, packet) : packet;
    if (!frame) return ERR_MEM;
    const esp_err_t sent = esp_eth_transmit(ethernet, frame->payload, frame->len);
    if (frame != packet) pbuf_free(frame);
    return sent == ESP_OK ? ERR_OK : ERR_IF;
}

void refreshLink() {
    static uint32_t lastAddress = 0;
    static uint32_t lastRouter = 0;
    static uint32_t lastMask = 0;
    // A WiFi stop/start can recreate the lwIP callbacks on this netif.
    if (station->linkoutput && station->linkoutput != sendLocal) {
        stationOutput = station->linkoutput;
        station->linkoutput = sendLocal;
        station->input = receiveWiFi;
    }
    const uint32_t address = lwip_ntohl(netif_ip4_addr(station)->addr);
    const uint32_t router = lwip_ntohl(netif_ip4_gw(station)->addr);
    const uint32_t mask = lwip_ntohl(netif_ip4_netmask(station)->addr);
    if (!ETH.linkUp() || !netif_is_up(station) || !address || !mask || !stationOutput) {
        if (bridge.state() != State::Waiting) bridge.stop();
    } else if (bridge.state() == State::Waiting || address != lastAddress ||
               router != lastRouter || mask != lastMask) {
        bridge.start(station->hwaddr, ethernetMac, address, mask, router);
        lastAddress = address;
        lastRouter = router;
        lastMask = mask;
        probes = 0;
    } else {
        return;
    }
    if (earlyDhcp) {
        pbuf_free(earlyDhcp);
        earlyDhcp = nullptr;
    }
}

void checkLink(void *) {
    refreshLink();
    if (bridge.state() == State::Checking) {
        if (probes < 2) {
            if (sendProbe()) ++probes;
        } else {
            bridge.finishCheck();
        }
    }
    if (earlyDhcp && bridge.state() != State::Checking) {
        pbuf *pending = earlyDhcp;
        earlyDhcp = nullptr;
        if (bridge.state() == State::Active) processEthernet(pending, station);
        else pbuf_free(pending);
    }
    const uint32_t candidate = BridgeClients::publish(bridge,
        lwip_ntohl(netif_ip4_addr(station)->addr), lwip_ntohl(netif_ip4_netmask(station)->addr),
        lwip_ntohl(netif_ip4_gw(station)->addr));
    uint8_t probe[42];
    if (candidate && bridge.makeClientProbe(candidate, probe)) {
        esp_eth_transmit(ethernet, probe, sizeof(probe));
    }
    reportedState.store(bridge.state());
    learnedClients.store(bridge.state() == State::Active ? bridge.clientCount() : 0);
    sys_timeout(500, checkLink, nullptr);
}
}

bool startEthernetBridge() {
    wifi = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (!wifi) return false;
    station = static_cast<netif *>(esp_netif_get_netif_impl(wifi));
    if (!station) return false;
    BridgeClients::begin();

    // The bridge owns the raw port. Deliberately omit the Ethernet IP stack
    // so only the station and actual wired clients request DHCP leases.
    eth_mac_config_t macConfig = ETH_MAC_DEFAULT_CONFIG();
    macConfig.smi_mdc_gpio_num = Hardware::ethernetMdcPin;
    macConfig.smi_mdio_gpio_num = Hardware::ethernetMdioPin;
    macConfig.sw_reset_timeout_ms = 1000;
    macConfig.clock_config.rmii.clock_mode = EMAC_CLK_EXT_IN;
    macConfig.clock_config.rmii.clock_gpio = EMAC_CLK_IN_GPIO;
    eth_phy_config_t phyConfig = ETH_PHY_DEFAULT_CONFIG();
    phyConfig.phy_addr = Hardware::ethernetPhyAddress;
    phyConfig.reset_gpio_num = -1;
    auto *mac = esp_eth_mac_new_esp32(&macConfig);
    auto *phy = esp_eth_phy_new_lan8720(&phyConfig);
    if (mac && phy) {
        esp_eth_config_t config = ETH_DEFAULT_CONFIG(mac, phy);
        config.stack_input = receiveEthernet;
        config.check_link_period_ms = 500;
        bool acceptUpstreamMacs = true;
        if (esp_eth_driver_install(&config, &ethernet) == ESP_OK &&
            esp_eth_ioctl(ethernet, ETH_CMD_G_MAC_ADDR, ethernetMac) == ESP_OK &&
            esp_eth_ioctl(ethernet, ETH_CMD_S_PROMISCUOUS, &acceptUpstreamMacs) == ESP_OK &&
            esp_eth_start(ethernet) == ESP_OK) {
            if (tcpip_callback(checkLink, nullptr) == ERR_OK) return true;
            esp_eth_stop(ethernet);
        }
    }
    if (ethernet && esp_eth_driver_uninstall(ethernet) != ESP_OK) return false;
    if (phy) phy->del(phy);
    if (mac) mac->del(mac);
    return false;
}

IPv4Bridge::State bridgeState() {
    return reportedState.load();
}

unsigned bridgeClientCount() {
    return learnedClients.load();
}

const char *bridgeStatusText(const NetworkStatus &status) {
    if (!status.ethernetStarted) return "Ethernet initialization failed";
    if (!status.wifiConnected || !status.wifiIp.addr) return "Waiting for WiFi";
    if (!status.ethernetLinked) return "Waiting for an Ethernet cable";
    switch (bridgeState()) {
        case State::Checking: return "Checking Ethernet";
        case State::Active: return "Active";
        case State::Loop: return "Blocked. Disconnect the home LAN from RJ45, then reconnect only the wired devices.";
        default: return "Starting bridge";
    }
}
