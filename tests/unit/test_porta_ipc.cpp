#include <gtest/gtest.h>
#ifdef SUNSHINE_BUILD_PORTA
  #include <filesystem>
  #include <fstream>
  #include <src/porta_ipc.h>
  #include <sys/socket.h>
  #include <sys/stat.h>
  #include <sys/un.h>
  #include <unistd.h>

TEST(PortaIpc, AuthValidationAndExistingOperationDispatch) {
  bool approved = false, rejected = false, removed = false, ended = false;
  const std::string id(32, 'a');
  porta::ipc::dispatcher control({[&] {
                                    return porta::ipc::json::array({{{"id", id}, {"name", "Peer"}}});
                                  },
                                  [] {
                                    return porta::ipc::json::array({{{"uuid", "client"}, {"name", "Peer"}}});
                                  },
                                  [&](const auto &selected, const auto &pin, const auto &name) {
                                    approved = selected == id && pin == "1234" && name == "Peer";
                                    return approved;
                                  },
                                  [&](const auto &selected) {
                                    return rejected = selected == id;
                                  },
                                  [&](const auto &selected) {
                                    return removed = selected == "client";
                                  },
                                  [&] {
                                    ended = true;
                                  }});
  auto request = [&](porta::ipc::json value) {
    return control.request(getuid(), value.dump());
  };
  EXPECT_EQ(control.request(getuid() + 1, "{}")["error"], "unauthorized");
  for (const auto *bad : {"{", "[]", "null", "{}", "{\"action\":1}"}) {
    EXPECT_FALSE(control.request(getuid(), bad)["ok"]);
  }
  EXPECT_FALSE(control.request(getuid(), std::string(4097, 'x'))["ok"]);
  EXPECT_EQ(request({{"action", "state"}})["pairings"].size(), 1);
  EXPECT_EQ(request({{"action", "clients.list"}})["clients"].size(), 1);
  EXPECT_FALSE(request({{"action", "pairing.approve"}, {"id", id}, {"pin", "123x"}, {"name", "Peer"}})["ok"]);
  EXPECT_FALSE(approved);
  const porta::ipc::json approve = {{"action", "pairing.approve"}, {"id", id}, {"pin", "1234"}, {"name", "Peer"}};
  EXPECT_TRUE(request(approve)["ok"]);
  EXPECT_TRUE(approved);
  for (int i = 0; i < 4; ++i) {
    EXPECT_TRUE(request(approve)["ok"]);
  }
  EXPECT_EQ(request(approve)["error"], "rate_limited");
  EXPECT_TRUE(request({{"action", "pairing.reject"}, {"id", id}})["ok"]);
  EXPECT_TRUE(rejected);
  EXPECT_TRUE(request({{"action", "clients.remove"}, {"id", "client"}})["ok"]);
  EXPECT_TRUE(removed);
  EXPECT_TRUE(request({{"action", "session.end"}})["ok"]);
  EXPECT_TRUE(ended);
}

TEST(PortaIpc, SocketOwnershipLifecycleAndStaleSafety) {
  char pattern[] = "/tmp/porta-ipc-XXXXXX";
  auto directory = mkdtemp(pattern);
  ASSERT_NE(directory, nullptr);
  const auto path = std::string(directory) + "/porta-host.sock";
  porta::ipc::handlers handlers {
    [] {
      return porta::ipc::json::array();
    },
    [] {
      return porta::ipc::json::array();
    },
    [](const auto &, const auto &, const auto &) {
      return true;
    },
    [](const auto &) {
      return true;
    },
    [](const auto &) {
      return true;
    },
    [] {
    }
  };
  auto exchange = [&](std::string request) {
    const int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    sockaddr_un address {};
    address.sun_family = AF_UNIX;
    strcpy(address.sun_path, path.c_str());
    EXPECT_EQ(connect(fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)), 0);
    send(fd, request.data(), request.size(), MSG_NOSIGNAL);
    char buffer[4096];
    auto size = recv(fd, buffer, sizeof(buffer), 0);
    close(fd);
    return size > 0 ? porta::ipc::json::parse(std::string(buffer, size)) : porta::ipc::json();
  };
  {
    porta::ipc::server server(directory, handlers);
    struct stat info {};
    ASSERT_EQ(lstat(path.c_str(), &info), 0);
    EXPECT_EQ(info.st_uid, getuid());
    EXPECT_EQ(info.st_mode & 0777, 0600);
    EXPECT_TRUE(exchange("{\"action\":\"state\"}\n")["ok"]);
    EXPECT_FALSE(exchange("not-json\n")["ok"]);
    EXPECT_THROW(porta::ipc::server duplicate(directory, handlers), std::runtime_error);
  }
  handlers.pairings = [] {
    return porta::ipc::json::array({std::string(65536, 'x')});
  };
  {
    porta::ipc::server oversized(directory, handlers);
    EXPECT_EQ(exchange("{\"action\":\"state\"}\n")["error"], "response_too_large");
  }
  handlers.pairings = [] {
    return porta::ipc::json::array();
  };
  EXPECT_FALSE(std::filesystem::exists(path));
  // A crashed listener is reclaimed; a regular file is never removed.
  const int stale = socket(AF_UNIX, SOCK_STREAM, 0);
  sockaddr_un address {};
  address.sun_family = AF_UNIX;
  strcpy(address.sun_path, path.c_str());
  ASSERT_EQ(bind(stale, reinterpret_cast<sockaddr *>(&address), sizeof(address)), 0);
  close(stale);
  {
    porta::ipc::server restarted(directory, handlers);
    EXPECT_TRUE(exchange("{\"action\":\"state\"}\n")["ok"]);
  }
  std::ofstream(path) << "keep";
  EXPECT_THROW(porta::ipc::server unsafe(directory, handlers), std::runtime_error);
  EXPECT_TRUE(std::filesystem::is_regular_file(path));
  std::filesystem::remove_all(directory);
}
#endif
