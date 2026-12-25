"""Keep the pinned guest Wi-Fi peripheral, with optional host transport."""
from hashlib import sha256

WIFI_SHA256 = "acb0b3e26861d1a73a0f09e5f1c021440f6df056346a65b40609c104fb2ea104"
# Unmodified ndsrecomp f6f13677, before the desktop transport patches.
UPSTREAM_WIFI_SHA256 = "b91e4afbc190de2af6c96135119f6166e0554f187b7053bb3fd43d56a8926902"
HOST_SOURCES = ("src/wifi_net.cpp", "src/net/net_replay.cpp",
                "vendor/melonds/net/Net.cpp", "vendor/melonds/net/PacketDispatcher.cpp",
                "vendor/melonds/net/Net_Slirp.cpp")


def offline_bridge(source):
    # Preserve the actual scheduler, MMIO, firmware, IRQ and guard implementation.
    # The unmodified wifi_net.cpp remains available to the full configuration.
    if sha256(source.encode()).hexdigest() not in (WIFI_SHA256, UPSTREAM_WIFI_SHA256):
        raise ValueError("Review the Wi-Fi device boundary for this runner revision")

    def section(start, end):
        first = source.index(start)
        return source[first:source.index(end, first)]

    headers = source[:source.index('#include "../vendor/melonds/net/Net.h"')]
    headers = headers.replace('#include "net/net_replay.h"', '#include "../vendor/melonds/Platform.h"')
    scheduler = section("namespace melonDS {", "// melonDS::Platform::MP_")
    guard = section("namespace {\n\nNdsNetworkSavestateGuard", "constexpr int kNetInstance")
    attach = section("melonDS::Wifi* nds_wifi3d_attach()", "    g_bridge->network_state.network_enabled")
    firmware = section("    g_bridge->nds.SPI.SetFirmwareSource", "    g_bridge->net.RegisterInstance")
    events = section("void nds_wifi_configure_network", "bool nds_wifi_local_mp_stats")
    device = source[source.index("namespace {", source.index("void nds_wifi3d_detach()")):]
    return headers + scheduler + "} // namespace melonDS::Platform\n" + guard + """
NdsWifiNetworkConfig g_network_config{};
struct WifiBridgeState {
    melonDS::NDS nds;
    std::unique_ptr<melonDS::Wifi> wifi;
    NdsWifiNetworkState network_state{};
};
std::unique_ptr<WifiBridgeState> g_bridge;
}

namespace melonDS::Platform {
// Same return values as network off with no local peers.
int Net_SendPacket(u8*, int len, void*) { return g_bridge && len > 0 ? len : 0; }
int Net_RecvPacket(u8*, void*) { return 0; }
void MP_Begin(void*) { g_savestate_network_guard.SetWifiDeviceActive(true); }
void MP_End(void*) { g_savestate_network_guard.SetWifiDeviceActive(false); }
int MP_SendPacket(u8*, int, u64, void*) { return 0; }
int MP_RecvPacket(u8*, u64*, void*) { return 0; }
int MP_SendCmd(u8*, int, u64, void*) { return 0; }
int MP_SendReply(u8*, int, u64, u16, void*) { return 0; }
int MP_SendAck(u8*, int, u64, void*) { return 0; }
int MP_RecvHostPacket(u8*, u64*, void*) { return 0; }
u16 MP_RecvReplies(u8*, u64, u16, void*) { return 0; }
}

bool nds_net_platform_init() { return true; }
void nds_net_platform_shutdown() {}
""" + attach + firmware + """
    g_bridge->wifi = std::make_unique<melonDS::Wifi>(g_bridge->nds);
    g_savestate_network_guard.SetBackendState(false, false);
    g_savestate_network_guard.FinishAttach();
    return g_bridge->wifi.get();
}
bool nds_wifi_network_state(NdsWifiNetworkState* out) {
    if (!out || !g_bridge) return false;
    *out = g_bridge->network_state;
    return true;
}
bool nds_wifi_replay_status(NdsNetReplayStatus*) { return false; }
bool nds_wifi_local_mp_stats(NdsLocalMpStats* out) {
    if (!out || !g_bridge) return false;
    *out = {};
    return true;
}
void nds_wifi3d_detach() {
    if (!g_bridge) return;
    g_savestate_network_guard.BeginDetach();
    g_bridge.reset();
    g_savestate_network_guard.FinishDetach();
}
""" + events + device


def configure(runner, cmake):
    if 'option(RESCREENED_HOST_NETWORK ' in cmake:
        return cmake
    src = runner / 'src'
    bridge = offline_bridge((src/'wifi_net.cpp').read_text(encoding='utf8'))
    start = cmake.index('add_subdirectory(vendor/melonds/net/libslirp')
    end = cmake.index('if(DEFINED ENV{RECOMP_UI_ROOT})', start)
    cmake = cmake[:start] + """option(RESCREENED_HOST_NETWORK "Compile upstream host network transports" OFF)
if(NDS_ENABLE_PCAP_BACKEND AND NOT RESCREENED_HOST_NETWORK)
    message(FATAL_ERROR "PCAP requires RESCREENED_HOST_NETWORK")
endif()
if(RESCREENED_HOST_NETWORK)
""" + cmake[start:end] + "endif()\n" + cmake[end:]
    for path in HOST_SOURCES:
        if '    ' + path not in cmake:
            raise ValueError("Missing expected runner input " + path)
        cmake = cmake.replace('    ' + path, '', 1)
    link = 'target_link_libraries(nds_runner PRIVATE nds_banks nds_support nds_armv4t slirp)'
    if cmake.count(link) != 1:
        raise ValueError("Review runner link libraries")
    (src/'wifi_offline.cpp').write_text(bridge, encoding='utf8')
    return cmake.replace(link, """target_link_libraries(nds_runner PRIVATE nds_banks nds_support nds_armv4t)
if(RESCREENED_HOST_NETWORK)
    target_sources(nds_runner PRIVATE """ + ' '.join(HOST_SOURCES) + """)
    target_link_libraries(nds_runner PRIVATE slirp)
else()
    target_sources(nds_runner PRIVATE src/wifi_offline.cpp)
endif()""")
