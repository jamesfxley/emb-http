// SPDX-License-Identifier: MIT
// The service, a route, its responses and a transport built on TransportBase
// compile and link for a Cortex-M33 with no SDK, exceptions or RTTI (AR-15).
// Inclusion alone would link nothing. Nothing runs the image.
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <utility>

#include "emb_http/config/sizing.hpp"
#include "emb_http/emb_http.hpp"
#include "emb_http/tcp/transport_base.hpp"
#include "emb_util/bytes/as_bytes.hpp"

namespace {

struct ProbeSlot {
    bool close_pending = false;
};

class ProbeTransport final
    : public emb_http::tcp::TransportBase<ProbeSlot,
                                          emb_http::MAX_CONNECTIONS> {
   public:
    [[nodiscard]] bool listen(std::uint16_t port) override { return port != 0; }

    [[nodiscard]] std::size_t send(
        ConnectionId /*client*/, std::span<const std::uint8_t> data) override {
        return data.size();
    }

    void consume(ConnectionId /*client*/, std::size_t /*bytes*/) override {}

    void close_server() override { close_all_clients(); }

    // Reaches the members of the base that only a derived transport calls.
    void turn(std::span<const std::uint8_t> data) {
        const CallbackScope scope(*this);
        const ConnectionId client = clients_.acquire();
        notify_connect(client);
        notify_receive(client, data);
        notify_writable(client, data.size());
        notify_refused();
        notify_poll();
        fire_expired_timeouts();
        ProbeSlot* const slot = clients_.get(client);
        if (slot != nullptr) {
            finish_close_if_drained(client, *slot);
        }
        teardown(client, emb_http::DisconnectReason::PEER_CLOSED);
    }

   protected:
    [[nodiscard]] std::uint32_t clock_ms() const override { return 0; }

    [[nodiscard]] bool slot_drained(const ProbeSlot& /*slot*/) const override {
        return true;
    }

    void set_close_pending(ProbeSlot& slot) override {
        slot.close_pending = true;
    }

    void release_slot_resources(
        ConnectionId /*client*/, ProbeSlot& /*slot*/,
        emb_http::DisconnectReason /*reason*/) override {}
};

constexpr std::string_view REQUEST = "GET /probe HTTP/1.1\r\nHost: p\r\n\r\n";
constexpr std::array<std::uint8_t, 2> STATIC_BODY{'o', 'k'};

}  // namespace

int main() {
    // The transport and the service live on the heap, so that the probe's own
    // storage stays out of the static-RAM budget.
    auto owned = std::make_unique<ProbeTransport>();
    ProbeTransport& transport = *owned;
    const auto service =
        std::make_unique<emb_http::HttpService>(std::move(owned));

    const bool routed = service->add_route(
        "GET", "/probe",
        [](const emb_http::HttpRequestView& request,
           emb_http::HttpResponse& response) {
            if (request.uri.empty()) {
                // The result is discarded on purpose: nothing runs the probe.
                static_cast<void>(response.set_body_static(
                    emb_http::StaticBody::outliving_response(STATIC_BODY)));
            } else {
                // The result is discarded on purpose: nothing runs the probe.
                static_cast<void>(response.set_body("ok"));
            }
            return emb_http::Disposition::COMPLETE;
        });
    if (!routed || !service->start(80)) {
        return 1;
    }
    transport.turn(emb_util::as_bytes(REQUEST));
    const bool completed = service->respond(
        emb_http::RequestId{},
        [](void* /*ctx*/, emb_http::HttpResponse& response) {
            static_cast<void>(response.set_body("late"));
        },
        nullptr);
    service->stop();
    // The values are returned so that the calls cannot be optimised away
    // before the linker has had to resolve them.
    return static_cast<int>(completed) +
           static_cast<int>(service->statistics().accepts);
}
