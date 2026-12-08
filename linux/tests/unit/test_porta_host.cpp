/**
 * @file tests/unit/test_porta_host.cpp
 * @brief Porta defaults, streaming role checks and non-secret atomic status publication.
 */
#include <gtest/gtest.h>
#include <src/config.h>
#include <src/network.h>
#include <src/platform/common.h>
#include <src/utility.h>
#if defined(__linux__) && defined(SUNSHINE_BUILD_CUDA)
  #include <src/platform/linux/cuda.h>
#endif

#ifdef SUNSHINE_BUILD_PORTA
  #include <boost/property_tree/ptree.hpp>
  #include <chrono>
  #include <cstdlib>
  #include <fcntl.h>
  #include <filesystem>
  #include <fstream>
  #include <nlohmann/json.hpp>
  #include <Simple-Web-Server/client_https.hpp>
  #include <src/confighttp.h>
  #include <src/crypto.h>
  #include <src/globals.h>
  #include <src/nvhttp.h>
  #include <src/porta_host.h>
  #include <src/rtsp.h>
  #include <sys/file.h>
  #include <sys/stat.h>
  #include <sys/wait.h>
  #include <thread>
  #include <unistd.h>

namespace rtsp_stream::test_support {
  void expire_launch();
}

TEST(PortaDefaults, WebUiAndTrayAreLocalAndRemoteMicrophoneSwitchesByDefault) {
  EXPECT_EQ(config::nvhttp.origin_web_ui_allowed, "pc");
  EXPECT_EQ(config::nvhttp.file_state, "host-state.json");
  EXPECT_EQ(std::filesystem::path(config::sunshine.log_file).filename(), "host.log");
  EXPECT_FALSE(config::sunshine.system_tray);
  EXPECT_TRUE(config::audio.microphone_switch_default);
  EXPECT_EQ(platf::appdata().filename(), "host");
  EXPECT_EQ(platf::appdata().parent_path().filename(), "porta");
}

/** @brief Restore the status environment and remove only this fixture's files. */
class PortaStatusTest: public testing::Test {
protected:
  /** @brief Create a private directory and preserve an inherited publisher path. */
  void SetUp() override {
    if (const auto value = std::getenv("PORTA_HOST_STATUS_FILE")) {
      saved_path = value;
      had_path = true;
    }
    char pattern[] = "/tmp/porta-status-XXXXXX";
    auto path = mkdtemp(pattern);
    ASSERT_NE(path, nullptr);
    directory = path;
    target = directory / "streaming.json";
    setenv("PORTA_HOST_STATUS_FILE", target.c_str(), 1);
  }

  /** @brief Preserve all environment and files that predate this fixture. */
  void TearDown() override {
    if (had_path) {
      setenv("PORTA_HOST_STATUS_FILE", saved_path.c_str(), 1);
    } else {
      unsetenv("PORTA_HOST_STATUS_FILE");
    }
    std::filesystem::remove_all(directory);
  }

  std::filesystem::path directory;  ///< Task-owned temporary directory.
  std::filesystem::path target;  ///< Status file used only by this fixture.
  std::string saved_path;  ///< Original publisher path, if any.
  bool had_path = false;  ///< Whether the environment must be restored.
};

TEST_F(PortaStatusTest, PublishesEscapedNamesAndProcessIdentityWithoutSecrets) {
  ASSERT_TRUE(porta::publish_status({"fixture-client\n\"name"}));
  std::ifstream file {target};
  auto value = nlohmann::json::parse(file);
  EXPECT_EQ(value["schema_version"], 1);
  EXPECT_EQ(value["pid"], getpid());
  EXPECT_FALSE(value["start_ticks"].get<std::string>().empty());
  EXPECT_EQ(value["clients"][0], "fixture-client\n\"name");
  EXPECT_TRUE(value["camera_ready"].is_boolean());
  EXPECT_TRUE(value["camera_error"].is_null() || value["camera_error"].is_string());
  EXPECT_EQ(value.size(), 6);
  struct stat status {};
  ASSERT_EQ(stat(target.c_str(), &status), 0);
  EXPECT_EQ(status.st_mode & 0777, 0600);
  file.close();
  ASSERT_TRUE(porta::publish_status({}));
  file.open(target);
  EXPECT_TRUE(nlohmann::json::parse(file)["clients"].empty());
}

TEST_F(PortaStatusTest, MissingRuntimeIsSafeAndNoPathMeansNoPublication) {
  auto missing = directory / "missing/status.json";
  setenv("PORTA_HOST_STATUS_FILE", missing.c_str(), 1);
  EXPECT_FALSE(porta::publish_status({"fixture-client"}));
  EXPECT_FALSE(std::filesystem::exists(missing));
  unsetenv("PORTA_HOST_STATUS_FILE");
  EXPECT_TRUE(porta::publish_status({}));
}

TEST_F(PortaStatusTest, NeverFollowsAStatusTargetSymlink) {
  auto other = directory / "other";
  {
    std::ofstream output {other};
    output << "preserve";
  }
  std::filesystem::create_symlink(other, target);
  ASSERT_TRUE(porta::publish_status({}));
  std::ifstream input {other};
  std::string text;
  input >> text;
  EXPECT_EQ(text, "preserve");
  EXPECT_FALSE(std::filesystem::is_symlink(target));
}

/** @brief Use only a private fake client lock, preserving the real runtime environment. */
class PortaOutgoingLockTest: public PortaStatusTest {
protected:
  /** @brief Reuse the private directory without reading or changing a real client lock. */
  void SetUp() override {
    PortaStatusTest::SetUp();
    ASSERT_FALSE(HasFatalFailure());
    if (const auto value = std::getenv("XDG_RUNTIME_DIR")) {
      saved_runtime = value;
      had_runtime = true;
    }
    target = directory / "porta-outgoing.lock";
    setenv("XDG_RUNTIME_DIR", directory.c_str(), 1);
    executable = std::filesystem::read_symlink("/proc/self/exe").filename().string();
  }

  /** @brief Restore the inherited runtime environment and remove the private fixture. */
  void TearDown() override {
    if (had_runtime) {
      setenv("XDG_RUNTIME_DIR", saved_runtime.c_str(), 1);
    } else {
      unsetenv("XDG_RUNTIME_DIR");
    }
    PortaStatusTest::TearDown();
  }

  /** @brief Replace the private fixture with exact QLockFile bytes. */
  void write_lock(const std::string &content) {
    std::ofstream file {target};
    file << content;
    ASSERT_TRUE(file.good());
  }

  /** @brief Format the legacy three-line Qt lock for a selected process. */
  std::string lock_content(pid_t pid) {
    return std::to_string(pid) + "\n" + executable + "\nfixture-host\n";
  }

  std::string saved_runtime;  ///< Original runtime path, if present.
  std::string executable;  ///< Current executable name as recorded by Qt on Linux.
  bool had_runtime = false;  ///< Whether the runtime environment must be restored.
};

TEST_F(PortaOutgoingLockTest, LiveQtLockRefusesBothNewSessionRequestsWithVisibleConflict) {
  std::ifstream boot_file {"/proc/sys/kernel/random/boot_id"};
  std::string boot;
  ASSERT_TRUE(static_cast<bool>(std::getline(boot_file, boot)));
  const auto content = lock_content(getpid()) + "fixture-machine-id\n" + boot + "\n";
  write_lock(content);
  ASSERT_TRUE(porta::outgoing_session_active());
  for (const auto result : {"gamesession", "resume"}) {
    boost::property_tree::ptree response;
    ASSERT_FALSE(porta::reserve_incoming_session(response, result));
    EXPECT_EQ(response.get<int>("root.<xmlattr>.status_code"), 409);
    EXPECT_EQ(response.get<std::string>("root.<xmlattr>.status_message"), "Este equipo está conectado a otro dispositivo");
    EXPECT_EQ(response.get<int>(std::string("root.") + result), 0);
    EXPECT_FALSE(response.get_optional<std::string>("root.sessionUrl0"));
  }
  std::ifstream file {target};
  EXPECT_EQ(std::string(std::istreambuf_iterator<char>(file), {}), content);
}

TEST_F(PortaOutgoingLockTest, IncomingReservationIsSharedAndHeldUntilTheLastOwnerLeaves) {
  boost::property_tree::ptree response;
  auto pending = porta::reserve_incoming_session(response, "gamesession");
  ASSERT_TRUE(pending);
  const auto path = directory / "porta-incoming.lock";
  const int other = open(path.c_str(), O_RDWR | O_CLOEXEC | O_NOFOLLOW);
  ASSERT_GE(other, 0);
  auto cleanup = util::fail_guard([&] {
    close(other);
  });
  struct stat status {};
  ASSERT_EQ(fstat(other, &status), 0);
  EXPECT_EQ(status.st_mode & 0777, 0600);
  EXPECT_EQ(flock(other, LOCK_EX | LOCK_NB), -1);
  auto active = porta::reserve_incoming_session(response, "resume");
  ASSERT_TRUE(active);
  pending.reset();
  EXPECT_EQ(flock(other, LOCK_EX | LOCK_NB), -1);
  active.reset();
  EXPECT_EQ(flock(other, LOCK_EX | LOCK_NB), 0);
  EXPECT_FALSE(porta::reserve_incoming_session(response, "resume"));
  EXPECT_EQ(response.get<int>("root.<xmlattr>.status_code"), 409);
  EXPECT_EQ(flock(other, LOCK_UN), 0);
  EXPECT_TRUE(porta::reserve_incoming_session(response, "resume"));
}

TEST_F(PortaOutgoingLockTest, OutgoingConflictReleasesIncomingAndSymlinkCannotAcquireIt) {
  write_lock(lock_content(getpid()));
  boost::property_tree::ptree response;
  EXPECT_FALSE(porta::reserve_incoming_session(response, "gamesession"));
  const auto incoming = directory / "porta-incoming.lock";
  int fd = open(incoming.c_str(), O_RDWR | O_CLOEXEC);
  ASSERT_GE(fd, 0);
  EXPECT_EQ(flock(fd, LOCK_EX | LOCK_NB), 0);
  close(fd);
  std::filesystem::remove(target);
  std::filesystem::remove(incoming);
  std::filesystem::create_symlink(target, incoming);
  EXPECT_FALSE(porta::reserve_incoming_session(response, "gamesession"));
  EXPECT_FALSE(std::filesystem::exists(target));
}

TEST_F(PortaOutgoingLockTest, RetainedPendingLaunchReleasesRoleOnTimeoutRevocationAndLocalEnd) {
  for (const auto action : {0, 1, 2}) {
    boost::property_tree::ptree response;
    auto launch = std::make_shared<rtsp_stream::launch_session_t>();
    launch->id = 1200 + action;
    launch->client_cert = "fixture-cert";
    launch->incoming = porta::reserve_incoming_session(response, "gamesession");
#if defined(__linux__) && defined(SUNSHINE_BUILD_CUDA)
    launch->cuda_context.store(std::make_shared<cuda::context_ref_t>());
#endif
    ASSERT_TRUE(launch->incoming);
    rtsp_stream::launch_session_raise(launch);
    auto rejected = std::make_shared<rtsp_stream::launch_session_t>();
    rejected->id = 1300 + action;
    rejected->incoming = porta::reserve_incoming_session(response, "resume");
#if defined(__linux__) && defined(SUNSHINE_BUILD_CUDA)
    rejected->cuda_context.store(std::make_shared<cuda::context_ref_t>());
#endif
    rtsp_stream::launch_session_raise(rejected);
    EXPECT_TRUE(rejected->revoked);
    EXPECT_FALSE(rejected->incoming);
#if defined(__linux__) && defined(SUNSHINE_BUILD_CUDA)
    EXPECT_FALSE(rejected->cuda_context.load());
#endif
    const auto path = directory / "porta-incoming.lock";
    const int fd = open(path.c_str(), O_RDWR | O_CLOEXEC);
    ASSERT_GE(fd, 0);
    auto cleanup = util::fail_guard([&] {
      close(fd);
      nvhttp::end_sessions();
    });
    ASSERT_EQ(flock(fd, LOCK_EX | LOCK_NB), -1);
    if (action == 0) {
      rtsp_stream::test_support::expire_launch();
    } else if (action == 1) {
      rtsp_stream::terminate_sessions_by_cert(launch->client_cert);
    } else {
      nvhttp::end_sessions();
    }
    EXPECT_TRUE(launch->revoked);
    EXPECT_FALSE(launch->incoming);
#if defined(__linux__) && defined(SUNSHINE_BUILD_CUDA)
    EXPECT_FALSE(launch->cuda_context.load());
#endif
    EXPECT_EQ(flock(fd, LOCK_EX | LOCK_NB), 0);  // Socket still retains launch.
  }
}

TEST_F(PortaOutgoingLockTest, AcceptsLegacyAndUnavailableBootIdentityWithoutAgeExpiry) {
  for (const auto suffix : {"", "fixture-machine-id\n", "fixture-machine-id\n\n"}) {
    write_lock(lock_content(getpid()) + suffix);
    std::filesystem::last_write_time(target, std::filesystem::file_time_type::clock::now() - std::chrono::hours(24 * 30));
    EXPECT_TRUE(porta::outgoing_session_active());
  }
}

TEST_F(PortaOutgoingLockTest, MissingRuntimeOrFileAllowsRequestsWithoutChangingResponse) {
  for (const auto runtime : {"/does-not-exist/porta-runtime", directory.c_str()}) {
    setenv("XDG_RUNTIME_DIR", runtime, 1);
    EXPECT_FALSE(porta::outgoing_session_active());
  }
  boost::property_tree::ptree prelogin;
  setenv("XDG_RUNTIME_DIR", "/does-not-exist/porta-runtime", 1);
  EXPECT_TRUE(porta::reserve_incoming_session(prelogin, "gamesession"));
  setenv("XDG_RUNTIME_DIR", directory.c_str(), 1);
  for (const auto result : {"gamesession", "resume"}) {
    boost::property_tree::ptree response;
    response.put("root.preserve", "unchanged");
    EXPECT_TRUE(porta::reserve_incoming_session(response, result));
    EXPECT_EQ(response.get<std::string>("root.preserve"), "unchanged");
    EXPECT_EQ(response.get_child("root").size(), 1);
  }
}

TEST_F(PortaOutgoingLockTest, MalformedAndOversizedLocksAllowStartup) {
  const std::vector<std::string> malformed {
    "",
    "garbage\n",
    "1\napp\n",
    "0\napp\nhost\n",
    "-1\napp\nhost\n",
    "9999999999999999999999999999\napp\nhost\n",
    "1junk\napp\nhost\n",
    std::to_string(getpid()) + "\n\nhost\n",
    lock_content(getpid()) + "\n\nextra\n",
    std::string(4096, 'x'),
    lock_content(getpid()) + std::string("\0\n", 2)
  };
  for (const auto &content : malformed) {
    write_lock(content);
    EXPECT_FALSE(porta::outgoing_session_active());
  }
  auto incomplete = lock_content(getpid());
  incomplete.pop_back();
  write_lock(incomplete);
  EXPECT_FALSE(porta::outgoing_session_active());
}

TEST_F(PortaOutgoingLockTest, StaleBootAndReusedPidWithDifferentExecutableAllowStartup) {
  write_lock(lock_content(getpid()) + "fixture-machine-id\nnot-this-boot\n");
  EXPECT_FALSE(porta::outgoing_session_active());
  write_lock(std::to_string(getpid()) + "\na-different-executable\nfixture-host\n");
  EXPECT_FALSE(porta::outgoing_session_active());
}

TEST_F(PortaOutgoingLockTest, DeadProcessAllowsStartup) {
  const auto child = fork();
  ASSERT_GE(child, 0);
  if (child == 0) {
    _exit(0);
  }
  int status;
  ASSERT_EQ(waitpid(child, &status, 0), child);
  write_lock(lock_content(child));
  EXPECT_FALSE(porta::outgoing_session_active());
}

TEST_F(PortaOutgoingLockTest, ProcessOwnedByAnotherUserAllowsStartup) {
  struct stat status {};
  ASSERT_EQ(stat("/proc/1", &status), 0);
  if (status.st_uid == getuid()) {
    GTEST_SKIP() << "PID 1 belongs to this test user";
  }
  write_lock(lock_content(1));
  EXPECT_FALSE(porta::outgoing_session_active());
}

TEST_F(PortaOutgoingLockTest, NonRegularSymlinkAndUnreadableLocksAllowStartup) {
  ASSERT_EQ(mkfifo(target.c_str(), 0600), 0);
  EXPECT_FALSE(porta::outgoing_session_active());
  std::filesystem::remove(target);
  const auto other = directory / "other.lock";
  {
    std::ofstream file {other};
    file << lock_content(getpid());
  }
  std::filesystem::create_symlink(other, target);
  EXPECT_FALSE(porta::outgoing_session_active());
  std::filesystem::remove(target);
  write_lock(lock_content(getpid()));
  ASSERT_EQ(chmod(target.c_str(), 0000), 0);
  if (getuid() != 0) {
    EXPECT_FALSE(porta::outgoing_session_active());
  }
  ASSERT_EQ(chmod(target.c_str(), 0600), 0);
}
#endif

TEST(PortaNetworkPolicy, PcUiBindsLoopbackWhileLanAndTailscaleStreamingRemainRoutable) {
  const auto saved_policy = config::nvhttp.origin_web_ui_allowed;
  const auto saved_bind = config::sunshine.bind_address;
  config::nvhttp.origin_web_ui_allowed = "pc";
  config::sunshine.bind_address.clear();
#ifdef SUNSHINE_BUILD_PORTA
  EXPECT_EQ(net::get_web_bind_address(net::IPV4), "127.0.0.1");
  EXPECT_EQ(net::get_web_bind_address(net::BOTH), "127.0.0.1");
#else
  EXPECT_EQ(net::get_web_bind_address(net::IPV4), "0.0.0.0");
  EXPECT_EQ(net::get_web_bind_address(net::BOTH), "::");
#endif
  EXPECT_EQ(net::get_bind_address(net::IPV4), "0.0.0.0");
  EXPECT_EQ(net::from_address("100.64.1.2"), net::LAN);
  EXPECT_EQ(net::from_address("192.168.1.2"), net::LAN);
  EXPECT_GT(net::from_address("100.64.1.2"), net::from_enum_string(config::nvhttp.origin_web_ui_allowed));
  config::sunshine.bind_address = "100.64.1.2";
#ifdef SUNSHINE_BUILD_PORTA
  EXPECT_EQ(net::get_web_bind_address(net::IPV4), "127.0.0.1");
#else
  EXPECT_EQ(net::get_web_bind_address(net::IPV4), "100.64.1.2");
#endif
  EXPECT_EQ(net::get_bind_address(net::IPV4), "100.64.1.2");
  config::nvhttp.origin_web_ui_allowed = "lan";
  EXPECT_EQ(net::get_web_bind_address(net::IPV4), "100.64.1.2");
  config::nvhttp.origin_web_ui_allowed = saved_policy;
  config::sunshine.bind_address = saved_bind;
}

#ifdef SUNSHINE_BUILD_PORTA
/** @brief Serve the actual admin routes over IPv4 loopback on a private port with address_family=both. */
TEST(PortaNetworkPolicy, DualStackAdminAcceptsHttpsOnIpv4Loopback) {
  using boost::asio::ip::tcp;
  const auto saved_nvhttp = config::nvhttp;
  const auto saved_sunshine = config::sunshine;
  const auto saved_mail = mail::man;
  char pattern[] = "/tmp/porta-admin-XXXXXX";
  const auto directory = mkdtemp(pattern);
  ASSERT_NE(directory, nullptr);
  std::jthread server;
  mail::man = std::make_shared<safe::mail_raw_t>();
  const auto shutdown = mail::man->event<bool>(mail::shutdown);
  auto cleanup = util::fail_guard([&]() {
    shutdown->raise(true);
    if (server.joinable()) {
      server.join();
    }
    mail::man = saved_mail;
    config::nvhttp = saved_nvhttp;
    config::sunshine = saved_sunshine;
    std::filesystem::remove_all(directory);
  });
  const auto credentials = crypto::gen_creds("Porta loopback test", 2048);
  config::nvhttp.cert = std::string(directory) + "/cert.pem";
  config::nvhttp.pkey = std::string(directory) + "/key.pem";
  std::ofstream(config::nvhttp.cert) << credentials.x509;
  std::ofstream(config::nvhttp.pkey) << credentials.pkey;
  config::nvhttp.origin_web_ui_allowed = "pc";
  config::sunshine.address_family = "both";
  config::sunshine.bind_address = "192.0.2.1";  // Streaming binding cannot expose the admin listener.
  config::sunshine.username = "fixture";
  boost::asio::io_context io;
  tcp::acceptor reservation {io, {boost::asio::ip::make_address("127.0.0.1"), 0}};
  const auto port = reservation.local_endpoint().port();
  config::sunshine.port = port - confighttp::PORT_HTTPS;
  reservation.close();
  server = std::jthread {confighttp::start};
  for (const auto &address : {"127.0.0.1"}) {
    const tcp::endpoint endpoint {boost::asio::ip::make_address(address), port};
    boost::system::error_code ec;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    do {
      tcp::socket probe {io};
      probe.connect(endpoint, ec);
      if (!ec || shutdown->peek()) {
        break;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    } while (std::chrono::steady_clock::now() < deadline);
    ASSERT_FALSE(ec) << address << ": " << ec.message();
    SimpleWeb::Client<SimpleWeb::HTTPS> client {
      net::addr_to_url_escaped_string(endpoint.address()) + ":" + std::to_string(port),
      false
    };
    client.config.timeout = 3;
    client.config.timeout_connect = 3;
    const auto response = client.request("GET", "/api/config");
    EXPECT_EQ(response->status_code, "401 Unauthorized");
    ASSERT_NE(response->header.find("WWW-Authenticate"), response->header.end());
    EXPECT_NE(response->header.find("WWW-Authenticate")->second.find("realm=\"Porta Host\""), std::string::npos);
  }
}
#endif

TEST(PortaMicrophonePolicy, ExplicitDefaultSourceOptionParsesWithoutAffectingStreamingAudio) {
  const auto saved_audio = config::audio;
  const auto saved_video = config::video;
  const auto saved_stream = config::stream;
  const auto saved_nvhttp = config::nvhttp;
  const auto saved_input = config::input;
  const auto saved_sunshine = config::sunshine;
  const auto saved_modified = config::modified_config_settings;
  auto restore = util::fail_guard([&]() {
    config::audio = saved_audio;
    config::video = saved_video;
    config::stream = saved_stream;
    config::nvhttp = saved_nvhttp;
    config::input = saved_input;
    config::sunshine = saved_sunshine;
    config::modified_config_settings = saved_modified;
  });
  const auto streaming = config::audio.stream;
  // apply_config also checks that apps.json exists. Use the read-only source
  // fixture so this focused parser test does not depend on an installed asset.
  config::stream.file_apps = std::string(SUNSHINE_SOURCE_DIR) + "/src_assets/linux/assets/apps.json";
  config::apply_config_for_test("microphone_switch_default = disabled\n");
  EXPECT_FALSE(config::audio.microphone_switch_default);
  EXPECT_EQ(config::audio.stream, streaming);
  config::apply_config_for_test("microphone_switch_default = enabled\n");
  EXPECT_TRUE(config::audio.microphone_switch_default);
}
