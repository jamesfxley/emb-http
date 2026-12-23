// SPDX-License-Identifier: MIT
// The bench routes and the test double, which emb_http::core leaves out, also
// compile and link for a Cortex-M33 with no SDK, exceptions or RTTI (AR-15).
// Nothing runs the image.
#include <cstdint>
#include <memory>
#include <utility>

#include "emb_http/bench/bench.hpp"
#include "emb_http/bench/platform.hpp"
#include "emb_http/http/http_service.hpp"
#include "emb_http/testing/fake_tcp_transport.hpp"

namespace {

class ProbePlatform final : public emb_http::bench::IPlatform {
   public:
    [[nodiscard]] std::uint32_t uptime_ms() const override { return 0; }

    void burn_cpu_us(std::uint32_t /*microseconds*/) override {}

    void reset_counters() override {}

    [[nodiscard]] emb_http::bench::BuildIdentity identity() const override {
        return {.version = "0",
                .board = "probe",
                .profile = "default",
                .build_type = "Release"};
    }

    [[nodiscard]] bool heap_growth_measurable() const override { return false; }

    [[nodiscard]] std::uint32_t post_init_heap_growth_bytes() const override {
        return 0;
    }

    [[nodiscard]] emb_http::bench::TransportStats transport_stats()
        const override {
        return {};
    }

    [[nodiscard]] emb_http::bench::LockHoldStats lock_hold_stats()
        const override {
        return {};
    }

    [[nodiscard]] emb_http::bench::ReceiveStats receive_stats() const override {
        return {};
    }

    void lock_shared_state() override {}

    void unlock_shared_state() override {}
};

}  // namespace

int main() {
    auto owned = std::make_unique<emb_http::testing::FakeTcpTransport>();
    emb_http::testing::FakeTcpTransport& wire = *owned;
    const auto service =
        std::make_unique<emb_http::HttpService>(std::move(owned));
    ProbePlatform platform;
    const auto bench =
        std::make_unique<emb_http::bench::Bench>(*service, platform);
    if (!bench->register_routes() || !service->start(80)) {
        return 1;
    }
    const auto client = wire.connect();
    // The count is discarded on purpose: nothing runs the probe.
    static_cast<void>(
        wire.deliver_text(client, "GET /info HTTP/1.1\r\nHost: p\r\n\r\n"));
    bench->poll();
    return static_cast<int>(wire.sent_text(client).size());
}
