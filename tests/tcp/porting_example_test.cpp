// SPDX-License-Identifier: MIT
#include <cstddef>
#include <cstdint>
#include <span>

#include <gtest/gtest.h>

#include "emb_http/config/limits.hpp"
#include "emb_http/config/profile.hpp"
#include "emb_http/config/sizing.hpp"
#include "emb_http/tcp/tcp_transport.hpp"
#include "emb_http/tcp/transport_base.hpp"

/// \file porting_example_test.cpp
/// This copies the transport and profile examples in docs/usage-guide.md,
/// Porting. An edit here needs the same edit there.

namespace {

struct MySlot {
    bool close_pending = false;
};

class MyTransport
    : public emb_http::tcp::TransportBase<MySlot, emb_http::MAX_CONNECTIONS> {
   protected:
    [[nodiscard]] std::uint32_t clock_ms() const override { return now_ms_; }

    [[nodiscard]] bool slot_drained(const MySlot& /*slot*/) const override {
        return true;
    }

    void set_close_pending(MySlot& slot) override { slot.close_pending = true; }

    void release_slot_resources(
        ConnectionId /*client*/, MySlot& /*slot*/,
        emb_http::DisconnectReason /*reason*/) override {}

   public:
    bool listen(std::uint16_t port) override {
        port_ = port;
        return true;
    }

    std::size_t send(ConnectionId /*client*/,
                     std::span<const std::uint8_t> data) override {
        return data.size();
    }

    void consume(ConnectionId /*client*/, std::size_t /*bytes*/) override {}

    void close_server() override { close_all_clients(); }

    [[nodiscard]] std::uint16_t port() const { return port_; }

   private:
    std::uint32_t now_ms_ = 0;
    std::uint16_t port_ = 0;
};

struct MyProfile {
    using Limits = emb_http::DefaultHttpLimits;
    static constexpr std::size_t MAX_CONNECTIONS = emb_http::MAX_CONNECTIONS;
    static constexpr std::size_t MAX_PENDING_RESPONSES =
        emb_http::MAX_PENDING_RESPONSES;
    static constexpr std::size_t HEAD_CAPACITY = 1024;
    static constexpr std::size_t GENERATOR_CHUNK = 512;
    static constexpr std::size_t RX_CAPACITY = emb_http::ADVERTISED_RX_WINDOW;
};

static_assert(emb_http::HttpProfile<MyProfile>,
              "the profile documented in the porting guide must satisfy the "
              "concept the guide names");

}  // namespace

TEST(PortingExampleTest, DocumentedTransportSatisfiesTheInterface) {
    MyTransport transport;
    EXPECT_TRUE(transport.listen(80));
    EXPECT_EQ(transport.port(), 80);

    // The base supplies every ITcpTransport member beyond these hooks.
    emb_http::ITcpTransport& as_interface = transport;
    EXPECT_FALSE(as_interface.is_open(emb_http::tcp::ConnectionId{}));
    as_interface.close_server();
}
