/** @file tests/unit/test_capture_demand.cpp
 * @brief Pause/resume decisions for reverse microphone and camera (capture demand v1).
 */
#include <gtest/gtest.h>
#include <src/capture_demand.h>

using namespace std::chrono_literals;
using capture_demand::gate_t;

TEST(CaptureDemand, PayloadIsVersionKindWantedReserved) {
  auto pause = capture_demand::payload(capture_demand::kind_e::camera, false);
  EXPECT_EQ(pause, (std::array<char, 4> {1, 1, 0, 0}));
  auto resume = capture_demand::payload(capture_demand::kind_e::microphone, true);
  EXPECT_EQ(resume, (std::array<char, 4> {1, 0, 1, 0}));
}

TEST(CaptureDemand, NothingIsSentUntilConsumersAreKnownAndClientArmed) {
  gate_t gate {3s};
  auto t = capture_demand::clock::now();
  EXPECT_FALSE(gate.take(t));
  gate.data(false, t);  // Client armed, but no monitor: legacy behavior, never pause.
  EXPECT_FALSE(gate.take(t + 10s));
  gate.consumers(false, t + 10s);
  EXPECT_EQ(gate.take(t + 10s), false);  // Nobody ever read it: pause at once.
  EXPECT_FALSE(gate.take(t + 11s));
}

TEST(CaptureDemand, ResumeIsImmediateAndPauseWaitsForHangover) {
  gate_t gate {3s};
  auto t = capture_demand::clock::now();
  gate.consumers(false, t);
  gate.data(false, t);
  EXPECT_EQ(gate.take(t), false);
  gate.consumers(true, t + 1s);
  EXPECT_EQ(gate.take(t + 1s), true);
  gate.consumers(false, t + 2s);
  EXPECT_FALSE(gate.take(t + 4s));  // Within the hangover.
  gate.consumers(true, t + 4s);  // Reopened: no message, no resume cost.
  EXPECT_FALSE(gate.take(t + 4s));
  gate.consumers(false, t + 5s);
  EXPECT_FALSE(gate.take(t + 7s));
  EXPECT_EQ(gate.take(t + 8s), false);
}

TEST(CaptureDemand, EveryRearmResendsTheCurrentState) {
  gate_t gate {3s};
  auto t = capture_demand::clock::now();
  gate.consumers(false, t);
  gate.data(false, t);
  EXPECT_EQ(gate.take(t), false);
  gate.data(true, t + 1s);  // STOP: client resets to sending.
  EXPECT_FALSE(gate.is_armed());
  EXPECT_FALSE(gate.take(t + 1s));
  gate.data(false, t + 2s);  // Re-armed.
  EXPECT_EQ(gate.take(t + 2s), false);
  gate.consumers(true, t + 3s);
  gate.data(true, t + 3s);
  gate.data(false, t + 4s);
  EXPECT_EQ(gate.take(t + 4s), true);
}

TEST(CaptureDemand, DataWhilePausedRepeatsPauseAtMostOncePerSecond) {
  gate_t gate {3s};
  auto t = capture_demand::clock::now();
  gate.consumers(false, t);
  gate.data(false, t);
  EXPECT_EQ(gate.take(t), false);
  gate.data(false, t + 100ms);  // In flight before the client applied the pause.
  EXPECT_FALSE(gate.take(t + 100ms));
  gate.data(false, t + 1100ms);  // Still arriving a second later: repeat.
  EXPECT_EQ(gate.take(t + 1100ms), false);
  gate.data(false, t + 1200ms);
  EXPECT_FALSE(gate.take(t + 1200ms));
}

TEST(CaptureDemand, MicrophonePauseStopKeepsCaptureArmedForResume) {
  gate_t microphone {3s, true}, camera {3s};
  auto t = capture_demand::clock::now();
  for (auto *gate : {&microphone, &camera}) {
    gate->consumers(false, t);
    gate->data(false, t);
    EXPECT_EQ(gate->take(t), false);
    gate->data(true, t + 10ms);  // Microphone: pause acknowledgement. Camera: user turned it off.
  }
  EXPECT_TRUE(microphone.is_armed());
  EXPECT_FALSE(camera.is_armed());
  microphone.consumers(true, t + 1s);
  camera.consumers(true, t + 1s);
  EXPECT_EQ(microphone.take(t + 1s), true);
  EXPECT_FALSE(camera.take(t + 1s));  // An off camera is never resumed.
  microphone.data(true, t + 2s);  // A STOP while sending is a real mute.
  EXPECT_FALSE(microphone.is_armed());
}

TEST(CaptureDemand, PauseWaitsUntilTheDeviceIsDiscoverableButResumeNeverWaits) {
  gate_t gate {3s};
  auto t = capture_demand::clock::now();
  gate.consumers(false, t);
  gate.data(false, t);
  EXPECT_FALSE(gate.take(t, false));  // First IDR not published yet: keep sending.
  EXPECT_EQ(gate.take(t + 100ms, true), false);
  gate.consumers(true, t + 2s);
  EXPECT_EQ(gate.take(t + 2s, false), true);
}

TEST(CaptureDemand, AutomaticCameraNegotiationWaitsForConsumersAndSurvivesEveryStop) {
  gate_t gate {3s};
  auto t = capture_demand::clock::now();
  gate.negotiate();
  EXPECT_FALSE(gate.take(t));  // No observation yet, never open the client blindly.
  gate.consumers(false, t);
  EXPECT_EQ(gate.take(t), false);  // No client frame needed to pause.
  for (int cycle = 0; cycle < 5; ++cycle) {
    gate.data(true, t);  // Released PipeWire stream answers with STOP.
    EXPECT_TRUE(gate.is_armed());
    gate.consumers(true, t += 4s);
    EXPECT_EQ(gate.take(t), true);
    gate.data(false, t);  // IDR from a restarted client.
    gate.data(true, t);  // User/system block during active demand.
    EXPECT_TRUE(gate.is_armed());
    EXPECT_FALSE(gate.take(t));  // No demand change caused by user block.
    gate.consumers(false, t += 1s);
    EXPECT_EQ(gate.take(t += 3s), false);
    EXPECT_TRUE(gate.is_paused());
  }
}
