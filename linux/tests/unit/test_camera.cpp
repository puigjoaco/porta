/** @file tests/unit/test_camera.cpp
 * @brief Bounds, reassembly, sequence and decoder recovery checks for camera v1.
 */
#include <gtest/gtest.h>
#include <src/camera.h>

#if defined(__linux__) && defined(SUNSHINE_BUILD_PORTA)
  #include <filesystem>
  #include <fstream>
  #include <nlohmann/json.hpp>
  #include <sys/stat.h>
  #include <unistd.h>

/** @brief Private sysfs/runtime fixture; /dev/null is statted but never opened. */
TEST(Camera, ReadinessRecoversAndRejectsStaleManifestWithoutDeviceIoInAvailable) {
  char pattern[] = "/tmp/porta-camera-test-XXXXXX";
  const auto temporary = mkdtemp(pattern);
  ASSERT_NE(temporary, nullptr);
  const std::filesystem::path root = temporary;

  struct cleanup_t {
    std::filesystem::path path;  ///< Fixture directory to remove.

    /** @brief Remove only this fixture and restore the production cache. */
    ~cleanup_t() {
      std::filesystem::remove_all(path);
      camera::refresh();
    }
  } cleanup {root};

  auto refresh = [&](const std::string &ffmpeg = "/usr/bin/true") {
    camera::refresh_for_test(root.string(), (root / "sys").string(), (root / "dev").string(), ffmpeg, getuid());
  };
  refresh();
  EXPECT_FALSE(camera::available());
  auto receiver = camera::create();
  ASSERT_NE(receiver, nullptr);  // A first lookup failure must not kill this session's receiver.
  std::filesystem::create_directories(root / "sys/video7");
  std::filesystem::create_directory(root / "dev");
  std::filesystem::create_symlink("/dev/null", root / "dev/video7");
  std::ofstream(root / "sys/video7/name") << "Porta Camera\n";
  struct stat sysfs {}, node {};
  ASSERT_EQ(stat((root / "sys/video7").c_str(), &sysfs), 0);
  ASSERT_EQ(stat("/dev/null", &node), 0);
  auto manifest = nlohmann::json {{"number", 7}, {"sysfs_inode", sysfs.st_ino}, {"rdev", node.st_rdev}};
  std::ofstream(root / "device.json") << manifest;
  ASSERT_EQ(chmod((root / "device.json").c_str(), 0644), 0);
  refresh("/missing/ffmpeg");
  EXPECT_FALSE(camera::available());
  EXPECT_EQ(camera::status().error, "ffmpeg_missing");
  refresh();
  EXPECT_TRUE(camera::available());
  EXPECT_TRUE(camera::status().error.empty());
  std::filesystem::remove(root / "device.json");
  EXPECT_TRUE(camera::available());  // The callback consults only the cache.
  refresh();
  EXPECT_FALSE(camera::available());
  manifest["sysfs_inode"] = 0;
  std::ofstream(root / "device.json") << manifest;
  ASSERT_EQ(chmod((root / "device.json").c_str(), 0644), 0);
  refresh();
  EXPECT_EQ(camera::status().error, "device_identity_mismatch");
  std::ofstream(root / "status.json") << R"({"ready":false,"error":"module_unavailable"})";
  ASSERT_EQ(chmod((root / "status.json").c_str(), 0644), 0);
  refresh();
  EXPECT_EQ(camera::status().error, "module_unavailable");
  receiver.reset();
}
#endif

namespace {
  /** @brief Build a canonical two-chunk frame. */
  camera::chunk_t chunk(uint32_t seq, int index = 0, bool key = true) {
    return {key, false, 0, seq, uint16_t(index), 2, 1000, std::string(index ? 5 : camera::chunk_bytes, char('a' + index))};
  }
}  // namespace

TEST(Camera, WireBoundsAndLittleEndianMetadata) {
  EXPECT_FALSE(camera::parse(""));
  std::string p(24, 0);
  p[0] = 1;
  p[1] = 2;
  ASSERT_TRUE(camera::parse(p));
  p[1] = 3;
  EXPECT_FALSE(camera::parse(p));
  p[1] = 0;
  EXPECT_FALSE(camera::parse(p));
  p[14] = 1;
  p += 'x';
  p[2] = 90;
  p[8] = char(0xfe);
  p[11] = char(0x80);
  p[23] = 1;
  auto c = camera::parse(p);
  ASSERT_TRUE(c);
  EXPECT_EQ(c->sequence, 0x800000feu);
  EXPECT_EQ(c->timestamp, 1ull << 56);
  EXPECT_EQ(c->rotation, 90);
  p[2] = 91;
  EXPECT_FALSE(camera::parse(p));
  p[2] = 90;
  p[4] = 1;
  EXPECT_FALSE(camera::parse(p));
  p[4] = 0;
  p[12] = 1;
  EXPECT_FALSE(camera::parse(p));
  p[12] = 0;
  p[15] = 3;
  EXPECT_FALSE(camera::parse(p));
  p[15] = 0;
  p[14] = 2;
  EXPECT_FALSE(camera::parse(p));
  p.resize(24 + 768, 'x');
  EXPECT_TRUE(camera::parse(p));
  p += 'x';
  EXPECT_FALSE(camera::parse(p));
}

TEST(Camera, ReordersChunksAndRejectsDuplicatesAndReplays) {
  camera::assembler_t q;
  EXPECT_FALSE(q.push(chunk(4, 1)));
  EXPECT_FALSE(q.push(chunk(4, 1)));
  auto f = q.push(chunk(4));
  ASSERT_TRUE(f);
  EXPECT_EQ(f->data, std::string(768, 'a') + std::string(5, 'b'));
  EXPECT_FALSE(q.push(chunk(4)));
  EXPECT_FALSE(q.push(chunk(3)));
  EXPECT_FALSE(q.push(chunk(5, 0, false)));
  EXPECT_TRUE(q.push(chunk(5, 1, false)));
}

TEST(Camera, LostChunkOrWholeFrameFreezesUntilCompleteIdr) {
  camera::assembler_t q;
  q.push(chunk(0));
  ASSERT_TRUE(q.push(chunk(0, 1)));
  q.push(chunk(1));  // Last chunk is lost.
  EXPECT_FALSE(q.push(chunk(2, 0, false)));
  EXPECT_FALSE(q.push(chunk(2, 1, false)));
  EXPECT_FALSE(q.push(chunk(3)));
  EXPECT_TRUE(q.push(chunk(3, 1)));
  EXPECT_FALSE(q.push(chunk(5, 0, false)));
  EXPECT_FALSE(q.push(chunk(5, 1, false)));
  q.push(chunk(6));
  EXPECT_TRUE(q.push(chunk(6, 1)));
}

TEST(Camera, StopBeforeFirstFrameRetainsReplayBoundaryAcrossWrap) {
  camera::assembler_t q;
  auto stop = q.push({false, true, 0, 0xffffffffu, 0, 0, 0, {}});
  ASSERT_TRUE(stop);
  EXPECT_TRUE(stop->stop);
  EXPECT_FALSE(q.push(chunk(0xfffffffeu)));
  EXPECT_FALSE(q.push(chunk(0xffffffffu)));
  EXPECT_FALSE(q.push(chunk(0, 0, false)));
  EXPECT_FALSE(q.push(chunk(0, 1, false)));
  q.push(chunk(1));
  EXPECT_TRUE(q.push(chunk(1, 1)));
  EXPECT_FALSE(q.push({false, true, 0, 0xffffffffu, 0, 0, 0, {}}));
}

TEST(Camera, InconsistentMetadataCannotProduceCorruptAccessUnit) {
  camera::assembler_t q;
  q.push(chunk(0));
  auto c = chunk(0, 1);
  c.rotation = 90;
  EXPECT_FALSE(q.push(c));
  EXPECT_FALSE(q.push(chunk(0, 1)));
  EXPECT_FALSE(q.push(chunk(1, 0, false)));
  EXPECT_FALSE(q.push(chunk(1, 1, false)));
  q.push(chunk(2));
  EXPECT_TRUE(q.push(chunk(2, 1)));
}

TEST(Camera, ExplicitQueueInvalidationRequiresFreshIdr) {
  camera::assembler_t q;
  q.push(chunk(0));
  ASSERT_TRUE(q.push(chunk(0, 1)));
  q.invalidate();
  EXPECT_FALSE(q.push(chunk(1, 0, false)));
  EXPECT_FALSE(q.push(chunk(1, 1, false)));
  q.push(chunk(2));
  EXPECT_TRUE(q.push(chunk(2, 1)));
}

/** @brief A STOP reordered behind a camera restart must not disarm capture demand. */
TEST(Camera, ReorderedStopBehindRestartKeepsDemandArmed) {
  using namespace std::chrono_literals;
  camera::assembler_t assembler;
  capture_demand::gate_t gate {3s};
  auto t = capture_demand::clock::now();
  auto data = [](uint32_t sequence) {
    camera::chunk_t c;
    c.keyframe = true;
    c.sequence = sequence;
    c.count = 1;
    c.data = "idr";
    return c;
  };
  camera::chunk_t stop;
  stop.stop = true;
  stop.sequence = 5;
  gate.consumers(false, t);
  ASSERT_TRUE(camera::push_with_demand(assembler, gate, data(4), t));
  camera::push_with_demand(assembler, gate, data(6), t);  // Restart overtakes the old STOP.
  EXPECT_EQ(gate.take(t), false);
  EXPECT_FALSE(camera::push_with_demand(assembler, gate, stop, t + 10ms));  // Late STOP is stale.
  EXPECT_TRUE(gate.is_armed());
  gate.consumers(true, t + 1s);  // An app opens the camera later: it must resume.
  EXPECT_EQ(gate.take(t + 1s), true);
}

/** @brief Old clients can keep sending without reactivating a paused decoder. */
TEST(Camera, LegacyContinuousSenderIsIgnoredUntilResumeIdr) {
  using namespace std::chrono_literals;
  camera::assembler_t assembler;
  capture_demand::gate_t gate {3s};
  auto t = capture_demand::clock::now();
  gate.consumers(false, t);
  EXPECT_FALSE(camera::push_with_demand(assembler, gate, chunk(0), t));
  EXPECT_TRUE(camera::push_with_demand(assembler, gate, chunk(0, 1), t));
  EXPECT_EQ(gate.take(t), false);
  for (unsigned sequence = 1; sequence < 10; ++sequence) {
    EXPECT_FALSE(camera::push_with_demand(assembler, gate, chunk(sequence), t));
    EXPECT_FALSE(camera::push_with_demand(assembler, gate, chunk(sequence, 1), t));
  }
  EXPECT_TRUE(gate.is_paused());
  gate.consumers(true, t + 4s);
  EXPECT_EQ(gate.take(t + 4s), true);
  EXPECT_FALSE(camera::push_with_demand(assembler, gate, chunk(10, 0, false), t));
  EXPECT_FALSE(camera::push_with_demand(assembler, gate, chunk(10, 1, false), t));
  EXPECT_FALSE(camera::push_with_demand(assembler, gate, chunk(11), t));
  EXPECT_TRUE(camera::push_with_demand(assembler, gate, chunk(11, 1), t));
}
