/**
 * @file tests/unit/test_control_peer_drain.cpp
 * @brief Verify termination delivery and bounded ENet teardown on loopback.
 */

#include "../tests_common.h"

// standard includes
#include <chrono>
#include <cstring>

// local includes
#include <src/control_peer_drain.h>
#include <src/network.h>

using namespace std::chrono_literals;

/**
 * @brief Connected ENet endpoints bound only to loopback ephemeral ports.
 */
class ControlPeerDrainTest: public testing::Test {
protected:
  /**
   * @brief Connect both endpoints before testing the termination sequence.
   */
  void SetUp() override {
    ASSERT_EQ(enet_initialize(), 0);
    ENetAddress address {};
    ASSERT_EQ(enet_address_set_host(&address, "127.0.0.1"), 0);
    enet_address_set_port(&address, 0);
    server.reset(enet_host_create(AF_INET, &address, 1, 1, 0, 0));
    client.reset(enet_host_create(AF_INET, &address, 1, 1, 0, 0));
    ASSERT_TRUE(server);
    ASSERT_TRUE(client);
    ASSERT_EQ(enet_socket_get_address(server->socket, &address), 0);
    ASSERT_NE(enet_host_connect(client.get(), &address, 1, 0), nullptr);

    bool client_connected = false;
    const auto deadline = std::chrono::steady_clock::now() + 2s;
    while ((!peer || !client_connected) && std::chrono::steady_clock::now() < deadline) {
      ENetEvent event {};
      if (enet_host_service(client.get(), &event, 1) > 0 && event.type == ENET_EVENT_TYPE_CONNECT) {
        client_connected = true;
      }
      if (enet_host_service(server.get(), &event, 1) > 0 && event.type == ENET_EVENT_TYPE_CONNECT) {
        peer = event.peer;
      }
    }
    ASSERT_TRUE(client_connected);
    ASSERT_NE(peer, nullptr);
  }

  /**
   * @brief Release sockets and balance this fixture's ENet initialization.
   */
  void TearDown() override {
    client.reset();
    server.reset();
    enet_deinitialize();
  }

  /**
   * @brief Queue the standard unencrypted video failure termination message.
   */
  void queue_termination() {
    net::packet_t packet {enet_packet_create(termination, sizeof(termination), ENET_PACKET_FLAG_RELIABLE)};
    ASSERT_TRUE(packet);
    ASSERT_EQ(enet_peer_send(peer, 0, packet.get()), 0);
    packet.release();
    enet_host_flush(server.get());
  }

  util::safe_ptr<ENetHost, enet_host_destroy> server;  ///< Server endpoint.
  util::safe_ptr<ENetHost, enet_host_destroy> client;  ///< Client endpoint.
  ENetPeer *peer = nullptr;  ///< Connected server peer.
  const unsigned char termination[8] {0x09, 0x01, 0x04, 0x00, 0x80, 0x0e, 0x94, 0x03};  ///< Termination type, length and HRESULT.
};

TEST_F(ControlPeerDrainTest, GracefulCloseDeliversTerminationBeforeDisconnect) {
  ASSERT_NO_FATAL_FAILURE(queue_termination());
  stream::control_peer_drain_t drain;
  const auto now = std::chrono::steady_clock::now();
  drain.start(peer, now);
  EXPECT_TRUE(drain.pending(peer, now));
  // Service the server repeatedly before the client reads either datagram.
  ENetEvent event {};
  EXPECT_EQ(enet_host_service(server.get(), &event, 5), 0);
  enet_host_flush(server.get());

  ASSERT_EQ(enet_host_service(client.get(), &event, 100), 1);
  ASSERT_EQ(event.type, ENET_EVENT_TYPE_RECEIVE);
  net::packet_t received {event.packet};
  ASSERT_EQ(received->dataLength, sizeof(termination));
  EXPECT_EQ(std::memcmp(received->data, termination, sizeof(termination)), 0);

  bool disconnected = false;
  const auto deadline = std::chrono::steady_clock::now() + 2s;
  while (!disconnected && std::chrono::steady_clock::now() < deadline) {
    if (enet_host_service(client.get(), &event, 1) > 0) {
      disconnected = event.type == ENET_EVENT_TYPE_DISCONNECT;
      if (event.type == ENET_EVENT_TYPE_RECEIVE) {
        enet_packet_destroy(event.packet);
      }
    }
    enet_host_service(server.get(), &event, 1);
  }
  EXPECT_TRUE(disconnected);
  EXPECT_FALSE(drain.pending(peer, now));
}

TEST_F(ControlPeerDrainTest, ImmediateCloseDiscardsTerminationBeforeClientServicesIt) {
  ASSERT_NO_FATAL_FAILURE(queue_termination());
  enet_peer_disconnect_now(peer, 0);
  ENetEvent event {};
  ASSERT_EQ(enet_host_service(client.get(), &event, 100), 1);
  if (event.type == ENET_EVENT_TYPE_RECEIVE) {
    enet_packet_destroy(event.packet);
  }
  EXPECT_EQ(event.type, ENET_EVENT_TYPE_DISCONNECT);
}

TEST_F(ControlPeerDrainTest, UnresponsiveClientCannotExtendDrainDeadline) {
  ASSERT_NO_FATAL_FAILURE(queue_termination());
  stream::control_peer_drain_t drain;
  const auto now = std::chrono::steady_clock::now();
  EXPECT_FALSE(drain.pending(peer, now));
  drain.start(peer, now);
  EXPECT_TRUE(drain.pending(peer, now + 249ms));
  EXPECT_FALSE(drain.pending(peer, now + 250ms));
  EXPECT_FALSE(drain.pending(peer, now + 1s));
  EXPECT_FALSE(drain.pending(nullptr, now));
  enet_peer_reset(peer);
  EXPECT_FALSE(drain.pending(peer, now));
}
