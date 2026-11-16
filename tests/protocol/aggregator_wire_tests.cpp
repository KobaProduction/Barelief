#include "aggregator/packet_codec.h"
#include <cstdio>
#include <cstdlib>

namespace {
void require(bool passed, const char *message) {
    if (!passed) {
        std::fprintf(stderr, "Registry wire test: %s\n", message);
        std::exit(EXIT_FAILURE);
    }
}

void registration_request() {
    const QUuid id("00112233-4455-6677-8899-aabbccddeeff");
    const registration_request_packet_t request{id.toBytes(), ComponentType::core, 0x1234, 0xabcd};
    const auto wire = QByteArray::fromHex("00112233445566778899aabbccddeeff043412cdab");
    require(aggregator_wire::encode(request) == wire, "Registration wire layout changed");

    registration_request_packet_t decoded{};
    require(aggregator_wire::decode(wire, decoded), "Registration wire fixture rejected");
    require(decoded.component_server_port == 0x1234 && decoded.session_token == 0xabcd,
            "Registration port or session token changed");
    require(!aggregator_wire::decode(wire.left(20), decoded), "Truncated registration accepted");

    auto invalid = wire;
    invalid[16] = char(255);
    require(!aggregator_wire::decode(invalid, decoded), "Invalid component type accepted");
}

void registry_snapshot() {
    const QUuid id("00112233-4455-6677-8899-aabbccddeeff");
    const auto address = QHostAddress(QHostAddress::LocalHost).toIPv6Address();
    const component_update_full_packet_t snapshot{id.toBytes(), ComponentType::core, address,
                                                  0x1234, ComponentState::active};
    component_update_full_packet_t decoded{};
    require(aggregator_wire::decode(aggregator_wire::encode(snapshot), decoded),
            "Registry snapshot roundtrip failed");
    require(decoded.component_server_port == 0x1234, "Registry snapshot port changed");
}
} // namespace

int main() {
    registration_request();
    registry_snapshot();
}
