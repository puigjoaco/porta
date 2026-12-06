/**
 * @file tests/unit/test_http_wire_opt.cpp
 * @brief Unit and loopback tests for HTTP keep-alive, mTLS re-authorization, ETag/304 and gzip, plus idle-polling wire benches.
 */

#include "../tests_common.h"

// standard includes
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <sstream>
#include <future>
#include <memory>
#include <string>
#include <thread>

// lib includes
#include <boost/asio.hpp>
#include <zlib.h>
#include <boost/asio/ssl.hpp>
#include <Simple-Web-Server/client_http.hpp>
#include <Simple-Web-Server/client_https.hpp>
#include <Simple-Web-Server/crypto.hpp>
#include <Simple-Web-Server/server_http.hpp>
#include <Simple-Web-Server/server_https.hpp>

// local includes
#include <src/config.h>
#include <src/confighttp.h>
#include <src/crypto.h>
#include <src/http_compression.h>
#include <src/network.h>
#include <src/nvhttp.h>
#include <src/utility.h>

namespace fs = std::filesystem;
using namespace std::literals;

namespace {

  std::optional<std::string> gzip_decompress(std::string_view input) {
    z_stream zs {};
    if (input.empty() || inflateInit2(&zs, 15 + 16) != Z_OK) {
      return std::nullopt;
    }
    std::string output(std::max<std::size_t>(input.size() * 4, 256), '\0');
    zs.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(input.data()));
    zs.avail_in = static_cast<uInt>(input.size());
    int ret = Z_OK;
    while (ret == Z_OK) {
      if (zs.total_out >= output.size()) {
        output.resize(output.size() * 2);
      }
      zs.next_out = reinterpret_cast<Bytef *>(output.data() + zs.total_out);
      zs.avail_out = static_cast<uInt>(output.size() - zs.total_out);
      ret = inflate(&zs, Z_NO_FLUSH);
    }
    output.resize(zs.total_out);
    inflateEnd(&zs);
    return ret == Z_STREAM_END ? std::optional<std::string>(std::move(output)) : std::nullopt;
  }

  struct RawHttpResponse {
    int status_code = 0;
    SimpleWeb::CaseInsensitiveMultimap headers;
    std::string body;
  };

  template<class Stream>
  RawHttpResponse read_raw_http_response(Stream &socket) {
    boost::asio::streambuf buf;
    boost::asio::read_until(socket, buf, "\r\n\r\n");

    std::istream stream(&buf);
    std::string http_version;
    RawHttpResponse resp;
    stream >> http_version >> resp.status_code;
    std::string status_line_rest;
    std::getline(stream, status_line_rest);

    std::string line;
    std::size_t content_length = 0;
    bool has_content_length = false;
    while (std::getline(stream, line) && line != "\r") {
      if (!line.empty() && line.back() == '\r') {
        line.pop_back();
      }
      const auto colon = line.find(':');
      if (colon == std::string::npos) {
        continue;
      }
      std::string key = line.substr(0, colon);
      std::string val = std::string(http_opt::trim_ascii(std::string_view(line).substr(colon + 1)));
      if (http_opt::iequals_ascii(key, "Content-Length")) {
        content_length = std::stoull(val);
        has_content_length = true;
      }
      resp.headers.emplace(std::move(key), std::move(val));
    }

    if (resp.status_code != 204 && resp.status_code != 304 && has_content_length && content_length > 0) {
      std::string body;
      body.resize(content_length);
      std::size_t already = std::min<std::size_t>(buf.size(), content_length);
      if (already > 0) {
        stream.read(body.data(), static_cast<std::streamsize>(already));
      }
      if (already < content_length) {
        boost::asio::read(socket, boost::asio::buffer(body.data() + already, content_length - already));
      }
      resp.body = std::move(body);
    } else if (resp.status_code == 200 && !has_content_length) {
      // Close-delimited body.
      boost::system::error_code ec;
      boost::asio::read(socket, buf, boost::asio::transfer_all(), ec);
      resp.body.assign(std::istreambuf_iterator<char>(&buf), {});
    }

    return resp;
  }

}  // namespace

TEST(HttpCompressionTest, EtagComputationAndMatching) {
  const std::string body_a = "<root status_code=\"200\"><hostname>porta-host</hostname></root>";
  const std::string body_b = "<root status_code=\"200\"><hostname>porta-host-2</hostname></root>";

  const std::string etag_a1 = http_opt::compute_etag(body_a);
  const std::string etag_a2 = http_opt::compute_etag(body_a);
  const std::string etag_b = http_opt::compute_etag(body_b);

  EXPECT_EQ(etag_a1, etag_a2);
  EXPECT_NE(etag_a1, etag_b);
  EXPECT_TRUE(etag_a1.size() >= 10 && etag_a1.front() == '"' && etag_a1.back() == '"');

  SimpleWeb::CaseInsensitiveMultimap headers;
  headers.emplace("If-None-Match", etag_a1);
  EXPECT_TRUE(http_opt::etag_matches(headers, etag_a1));
  EXPECT_FALSE(http_opt::etag_matches(headers, etag_b));

  SimpleWeb::CaseInsensitiveMultimap weak_headers;
  weak_headers.emplace("If-None-Match", "W/" + etag_a1);
  EXPECT_TRUE(http_opt::etag_matches(weak_headers, etag_a1));

  SimpleWeb::CaseInsensitiveMultimap list_headers;
  list_headers.emplace("If-None-Match", "\"deadbeef\", " + etag_a1 + ", \"cafebabe\"");
  EXPECT_TRUE(http_opt::etag_matches(list_headers, etag_a1));

  SimpleWeb::CaseInsensitiveMultimap wildcard_headers;
  wildcard_headers.emplace("If-None-Match", "*");
  EXPECT_TRUE(http_opt::etag_matches(wildcard_headers, etag_a1));
}

TEST(HttpCompressionTest, AcceptEncodingNegotiation) {
  SimpleWeb::CaseInsensitiveMultimap headers;
  EXPECT_FALSE(http_opt::accepts_gzip(headers));

  headers.emplace("Accept-Encoding", "deflate, gzip, br");
  EXPECT_TRUE(http_opt::accepts_gzip(headers));

  SimpleWeb::CaseInsensitiveMultimap rejected;
  rejected.emplace("Accept-Encoding", "gzip;q=0, identity;q=1");
  EXPECT_FALSE(http_opt::accepts_gzip(rejected));

  SimpleWeb::CaseInsensitiveMultimap xgzip;
  xgzip.emplace("Accept-Encoding", "x-gzip;q=0.8");
  EXPECT_TRUE(http_opt::accepts_gzip(xgzip));

  EXPECT_TRUE(http_opt::is_compressible_mime("application/json; charset=utf-8"));
  EXPECT_TRUE(http_opt::is_compressible_mime("text/plain"));
  EXPECT_TRUE(http_opt::is_compressible_mime("image/svg+xml"));
  EXPECT_FALSE(http_opt::is_compressible_mime("image/png"));
  EXPECT_FALSE(http_opt::is_compressible_mime("font/woff2"));
}

TEST(HttpCompressionTest, GzipRoundTripAndCompressionRatio) {
  std::string payload = "<?xml version=\"1.0\" encoding=\"utf-8\"?><root status_code=\"200\">";
  for (int i = 0; i < 30; ++i) {
    payload += "<App><AppTitle>Sample Application " + std::to_string(i) + "</AppTitle><ID>" + std::to_string(1000 + i) + "</ID><IsHdrSupported>1</IsHdrSupported></App>";
  }
  payload += "</root>";

  auto compressed = http_opt::gzip_compress(payload);
  ASSERT_TRUE(compressed.has_value());
  EXPECT_LT(compressed->size(), payload.size() / 2);

  auto decompressed = gzip_decompress(*compressed);
  ASSERT_TRUE(decompressed.has_value());
  EXPECT_EQ(*decompressed, payload);
}

TEST(NvHttpKeepAliveTest, ReusesSingleTcpSocketAndSupportsEtagAndGzip) {
  SimpleWeb::Server<SimpleWeb::HTTP> server;
  server.config.address = "127.0.0.1";
  server.config.port = 0;
  server.config.timeout_request = 10;
  server.resource["^/serverinfo$"]["GET"] = nvhttp::test_support::serverinfo_http;

  std::promise<unsigned short> port_promise;
  auto port_future = port_promise.get_future();
  std::jthread server_thread([&]() {
    server.start([&](unsigned short bound_port) {
      port_promise.set_value(bound_port);
    });
  });

  const unsigned short port = port_future.get();
  boost::asio::io_context ioc;
  boost::asio::ip::tcp::socket sock(ioc);
  sock.connect({boost::asio::ip::make_address("127.0.0.1"), port});

  // 1. Plain HTTP/1.1 request (no Accept-Encoding, no If-None-Match) -> 200 uncompressed + ETag + Content-Length
  const std::string req1 =
    "GET /serverinfo HTTP/1.1\r\n"
    "Host: 127.0.0.1\r\n"
    "\r\n";
  boost::asio::write(sock, boost::asio::buffer(req1));
  const auto resp1 = read_raw_http_response(sock);
  ASSERT_EQ(resp1.status_code, 200);
  EXPECT_EQ(resp1.headers.find("Content-Encoding"), resp1.headers.end());
  ASSERT_NE(resp1.headers.find("ETag"), resp1.headers.end());
  EXPECT_NE(resp1.body.find("<hostname>"), std::string::npos);
  const std::string etag = resp1.headers.find("ETag")->second;

  // 2. Second request on the SAME keep-alive TCP socket with Accept-Encoding: gzip -> 200 gzipped!
  const std::string req2 =
    "GET /serverinfo HTTP/1.1\r\n"
    "Host: 127.0.0.1\r\n"
    "Accept-Encoding: gzip\r\n"
    "\r\n";
  boost::asio::write(sock, boost::asio::buffer(req2));
  const auto resp2 = read_raw_http_response(sock);
  ASSERT_EQ(resp2.status_code, 200);
  ASSERT_NE(resp2.headers.find("Content-Encoding"), resp2.headers.end());
  EXPECT_EQ(resp2.headers.find("Content-Encoding")->second, "gzip");
  // Each representation has its own validator, and both vary on Accept-Encoding.
  ASSERT_NE(resp2.headers.find("ETag"), resp2.headers.end());
  const std::string gzip_etag = resp2.headers.find("ETag")->second;
  EXPECT_NE(gzip_etag, etag);
  ASSERT_NE(resp1.headers.find("Vary"), resp1.headers.end());
  ASSERT_NE(resp2.headers.find("Vary"), resp2.headers.end());
  EXPECT_LT(resp2.body.size(), resp1.body.size());
  const auto unzipped = gzip_decompress(resp2.body);
  ASSERT_TRUE(unzipped.has_value());
  EXPECT_EQ(*unzipped, resp1.body);

  // 3. Third request on the SAME keep-alive TCP socket with If-None-Match -> 304 Not Modified!
  const std::string req3 =
    "GET /serverinfo HTTP/1.1\r\n"
    "Host: 127.0.0.1\r\n"
    "Accept-Encoding: gzip\r\n"
    "If-None-Match: " + gzip_etag + "\r\n"
    "\r\n";
  boost::asio::write(sock, boost::asio::buffer(req3));
  const auto resp3 = read_raw_http_response(sock);
  ASSERT_EQ(resp3.status_code, 304);
  EXPECT_TRUE(resp3.body.empty());
  EXPECT_EQ(resp3.headers.find("Content-Length"), resp3.headers.end());
  ASSERT_NE(resp3.headers.find("Vary"), resp3.headers.end());
  EXPECT_EQ(resp3.headers.find("ETag")->second, gzip_etag);

  // The identity validator does not match the gzip representation (and vice versa).
  const std::string req3b =
    "GET /serverinfo HTTP/1.1\r\n"
    "Host: 127.0.0.1\r\n"
    "If-None-Match: " + gzip_etag + "\r\n"
    "\r\n";
  boost::asio::write(sock, boost::asio::buffer(req3b));
  const auto resp3b = read_raw_http_response(sock);
  ASSERT_EQ(resp3b.status_code, 200);
  EXPECT_EQ(resp3b.body, resp1.body);

  // 4. Fourth request explicitly requesting Connection: close -> server closes socket after response
  const std::string req4 =
    "GET /serverinfo HTTP/1.1\r\n"
    "Host: 127.0.0.1\r\n"
    "Connection: close\r\n"
    "\r\n";
  boost::asio::write(sock, boost::asio::buffer(req4));
  const auto resp4 = read_raw_http_response(sock);
  ASSERT_EQ(resp4.status_code, 200);

  char extra = 0;
  boost::system::error_code ec;
  const std::size_t n = sock.read_some(boost::asio::buffer(&extra, 1), ec);
  EXPECT_EQ(n, 0u);
  EXPECT_TRUE(ec == boost::asio::error::eof || ec == boost::asio::error::connection_reset);

  server.stop();
}

class ConfigHttpWireOptTest: public BaseTest {
protected:
  void SetUp() override {
    BaseTest::SetUp();
    saved_username = config::sunshine.username;
    saved_password = config::sunshine.password;
    saved_salt = config::sunshine.salt;

    config::sunshine.username = "wireuser";
    config::sunshine.salt = "wiresalt";
    config::sunshine.password = util::hex(crypto::hash("wirepass" + config::sunshine.salt)).to_string();

    temp_dir = fs::temp_directory_path() / "porta_http_wire_opt_test";
    fs::create_directories(temp_dir);

    auto creds = crypto::gen_creds("PortaWireOptTest", 2048);
    cert_path = temp_dir / "cert.pem";
    key_path = temp_dir / "key.pem";
    {
      std::ofstream out(cert_path);
      out << creds.x509;
    }
    {
      std::ofstream out(key_path);
      out << creds.pkey;
    }

    // Create a static asset under WEB_DIR/assets for Cache-Control / ETag / gzip testing
    asset_dir = fs::path(WEB_DIR) / "assets";
    fs::create_directories(asset_dir);
    asset_path = asset_dir / "wire_opt_test.js";
    {
      std::ofstream out(asset_path);
      for (int i = 0; i < 40; ++i) {
        out << "console.log('porta web ui asset line " << i << "');\n";
      }
    }

    server = std::make_unique<SimpleWeb::Server<SimpleWeb::HTTPS>>(cert_path.string(), key_path.string());
    server->config.address = "127.0.0.1";
    server->config.port = 0;
    server->config.timeout_request = 10;
    server->resource["^/assets\\/.+$"]["GET"] = confighttp::getAsset;
    server->resource["^/api/configLocale$"]["GET"] = confighttp::getLocale;

    std::promise<unsigned short> port_promise;
    auto port_future = port_promise.get_future();
    server_thread = std::jthread([&]() {
      server->start([&](unsigned short bound_port) {
        port_promise.set_value(bound_port);
      });
    });
    port = port_future.get();
    client = std::make_unique<SimpleWeb::Client<SimpleWeb::HTTPS>>("127.0.0.1:" + std::to_string(port), false);
    auth_header = "Basic " + SimpleWeb::Crypto::Base64::encode("wireuser:wirepass");
  }

  void TearDown() override {
    if (server) {
      server->stop();
    }
    if (server_thread.joinable()) {
      server_thread.join();
    }
    std::error_code ec;
    fs::remove(asset_path, ec);
    fs::remove_all(temp_dir, ec);

    config::sunshine.username = saved_username;
    config::sunshine.password = saved_password;
    config::sunshine.salt = saved_salt;
    BaseTest::TearDown();
  }

  std::string saved_username;
  std::string saved_password;
  std::string saved_salt;
  fs::path temp_dir;
  fs::path cert_path;
  fs::path key_path;
  fs::path asset_dir;
  fs::path asset_path;
  std::unique_ptr<SimpleWeb::Server<SimpleWeb::HTTPS>> server;
  std::unique_ptr<SimpleWeb::Client<SimpleWeb::HTTPS>> client;
  std::jthread server_thread;
  unsigned short port = 0;
  std::string auth_header;
};

TEST_F(ConfigHttpWireOptTest, StaticAssetsAndApiSupportCacheControlEtagAndGzip) {
  SimpleWeb::CaseInsensitiveMultimap gzip_hdr {{"Accept-Encoding", "gzip"}};
  auto r1 = client->request("GET", "/assets/wire_opt_test.js", "", gzip_hdr);
  ASSERT_EQ(r1->status_code, "200 OK");
  ASSERT_NE(r1->header.find("Cache-Control"), r1->header.end());
  EXPECT_EQ(r1->header.find("Cache-Control")->second, "no-cache");
  ASSERT_NE(r1->header.find("ETag"), r1->header.end());
  ASSERT_NE(r1->header.find("Content-Encoding"), r1->header.end());
  EXPECT_EQ(r1->header.find("Content-Encoding")->second, "gzip");

  const std::string etag = r1->header.find("ETag")->second;
  SimpleWeb::CaseInsensitiveMultimap reval_hdr {{"Accept-Encoding", "gzip"}, {"If-None-Match", etag}};
  auto r2 = client->request("GET", "/assets/wire_opt_test.js", "", reval_hdr);
  ASSERT_EQ(r2->status_code, "304 Not Modified");
  EXPECT_TRUE(r2->content.string().empty());

  // API endpoint ETag + 304
  auto a1 = client->request("GET", "/api/configLocale");
  ASSERT_EQ(a1->status_code, "200 OK");
  ASSERT_NE(a1->header.find("ETag"), a1->header.end());
  SimpleWeb::CaseInsensitiveMultimap api_reval {{"If-None-Match", a1->header.find("ETag")->second}};
  auto a2 = client->request("GET", "/api/configLocale", "", api_reval);
  ASSERT_EQ(a2->status_code, "304 Not Modified");
  EXPECT_TRUE(a2->content.string().empty());

  // Authenticated JSON is never compressed.
  SimpleWeb::CaseInsensitiveMultimap api_gzip {{"Accept-Encoding", "gzip"}};
  auto a3 = client->request("GET", "/api/configLocale", "", api_gzip);
  ASSERT_EQ(a3->status_code, "200 OK");
  EXPECT_EQ(a3->header.find("Content-Encoding"), a3->header.end());
}

TEST(NvHttpKeepAliveTest, PairedHttpsConnectionIsReauthorizedOnEveryRequest) {
  const auto dir = fs::temp_directory_path() / "porta_http_wire_opt_paired";
  fs::create_directories(dir);
  auto cleanup = util::fail_guard([&] {
    nvhttp::test_support::reset_client_state();
    std::error_code ec;
    fs::remove_all(dir, ec);
  });
  const auto server_creds = crypto::gen_creds("PortaWireHost", 2048);
  const auto client_creds = crypto::gen_creds("PortaWireClient", 2048);
  const auto write_file = [&](const char *name, const std::string &content) {
    const auto path = (dir / name).string();
    std::ofstream(path) << content;
    return path;
  };
  const auto server_cert = write_file("server-cert.pem", server_creds.x509);
  const auto server_key = write_file("server-key.pem", server_creds.pkey);

  nvhttp::test_support::reset_client_state();
  ASSERT_FALSE(nvhttp::test_support::add_client("wire", client_creds.x509, true).empty());

  auto server = nvhttp::test_support::paired_poll_server(server_cert, server_key);
  std::promise<unsigned short> port_promise;
  auto port_future = port_promise.get_future();
  std::jthread server_thread([&] {
    server->start([&](unsigned short bound) {
      port_promise.set_value(bound);
    });
  });
  auto stop = util::fail_guard([&] {
    server->stop();
  });
  const unsigned short port = port_future.get();

  boost::asio::io_context ioc;
  boost::asio::ssl::context ctx(boost::asio::ssl::context::tls_client);
  ctx.use_certificate(boost::asio::buffer(client_creds.x509), boost::asio::ssl::context::pem);
  ctx.use_private_key(boost::asio::buffer(client_creds.pkey), boost::asio::ssl::context::pem);
  ctx.set_verify_mode(boost::asio::ssl::verify_none);

  const auto connect = [&](auto &stream) {
    stream.lowest_layer().connect({boost::asio::ip::make_address("127.0.0.1"), port});
    stream.handshake(boost::asio::ssl::stream_base::client);
  };
  const auto get = [](auto &stream, const std::string &extra_headers) {
    const std::string request =
      "GET /serverinfo?uniqueid=0123456789ABCDEF HTTP/1.1\r\n"
      "Host: 127.0.0.1\r\n" +
      extra_headers + "\r\n";
    boost::asio::write(stream, boost::asio::buffer(request));
    return read_raw_http_response(stream);
  };

  boost::asio::ssl::stream<boost::asio::ip::tcp::socket> stream(ioc, ctx);
  connect(stream);

  // A paired client polls twice on one TLS connection: full body, then 304.
  const auto first = get(stream, "Accept-Encoding: gzip\r\n");
  ASSERT_EQ(first.status_code, 200);
  const auto etag = first.headers.find("ETag");
  ASSERT_NE(etag, first.headers.end());
  std::string xml = first.body;
  if (const auto encoding = first.headers.find("Content-Encoding"); encoding != first.headers.end()) {
    const auto plain = gzip_decompress(first.body);
    ASSERT_TRUE(plain.has_value());
    xml = *plain;
  }
  EXPECT_NE(xml.find("<PairStatus>1</PairStatus>"), std::string::npos);
  const auto gzip_size = http_opt::gzip_compress(xml);
  std::cout << "[wire] serverinfo body " << xml.size() << " B, gzip " << (gzip_size ? gzip_size->size() : 0) << " B, sent " << first.body.size() << " B" << std::endl;

  const auto second = get(stream, "Accept-Encoding: gzip\r\nIf-None-Match: " + etag->second + "\r\n");
  ASSERT_EQ(second.status_code, 304);
  EXPECT_TRUE(second.body.empty());

  // Unpairing while the connection is open: the very next request on it gets
  // the same 401 a new handshake would get, and the server closes it.
  nvhttp::test_support::reset_client_state();
  const auto revoked = get(stream, "If-None-Match: " + etag->second + "\r\n");
  ASSERT_EQ(revoked.status_code, 200);
  EXPECT_NE(revoked.body.find("status_code=\"401\""), std::string::npos);
  EXPECT_EQ(revoked.headers.find("ETag"), revoked.headers.end());
  char extra = 0;
  boost::system::error_code ec;
  EXPECT_EQ(stream.read_some(boost::asio::buffer(&extra, 1), ec), 0u);
  EXPECT_TRUE(ec);
  // The single-threaded server finishes its TLS shutdown when the client closes.
  stream.lowest_layer().close();

  // A new handshake from the unpaired client is refused the same way.
  boost::asio::ssl::stream<boost::asio::ip::tcp::socket> fresh(ioc, ctx);
  connect(fresh);
  const auto refused = get(fresh, "");
  ASSERT_EQ(refused.status_code, 200);
  EXPECT_NE(refused.body.find("status_code=\"401\""), std::string::npos);
  fresh.lowest_layer().close();
}

// A client that keeps one TLS context (Android since keep-alive) offers the
// previous session on its next connection. The host must resume it, or at
// least complete a handshake, instead of sending an internal_error alert, and
// a resumed connection must still be authorized against the paired clients.
class NvHttpTlsResumptionTest: public ::testing::TestWithParam<int> {};

TEST_P(NvHttpTlsResumptionTest, PairedClientResumesAndStaysAuthorized) {
  const int tls_version = GetParam();
  const auto dir = fs::temp_directory_path() / ("porta_http_tls_resume_" + std::to_string(tls_version));
  fs::create_directories(dir);
  auto cleanup = util::fail_guard([&] {
    nvhttp::test_support::reset_client_state();
    std::error_code ec;
    fs::remove_all(dir, ec);
  });
  const auto server_creds = crypto::gen_creds("PortaResumeHost", 2048);
  const auto client_creds = crypto::gen_creds("PortaResumeClient", 2048);
  const auto write_file = [&](const char *name, const std::string &content) {
    const auto path = (dir / name).string();
    std::ofstream(path) << content;
    return path;
  };
  const auto server_cert = write_file("server-cert.pem", server_creds.x509);
  const auto server_key = write_file("server-key.pem", server_creds.pkey);

  nvhttp::test_support::reset_client_state();
  ASSERT_FALSE(nvhttp::test_support::add_client("resume", client_creds.x509, true).empty());

  auto server = nvhttp::test_support::paired_poll_server(server_cert, server_key);
  std::promise<unsigned short> port_promise;
  auto port_future = port_promise.get_future();
  std::jthread server_thread([&] {
    server->start([&](unsigned short bound) {
      port_promise.set_value(bound);
    });
  });
  auto stop = util::fail_guard([&] {
    server->stop();
  });
  const unsigned short port = port_future.get();

  boost::asio::io_context ioc;
  boost::asio::ssl::context ctx(boost::asio::ssl::context::tls_client);
  ctx.use_certificate(boost::asio::buffer(client_creds.x509), boost::asio::ssl::context::pem);
  ctx.use_private_key(boost::asio::buffer(client_creds.pkey), boost::asio::ssl::context::pem);
  ctx.set_verify_mode(boost::asio::ssl::verify_none);
  SSL_CTX_set_min_proto_version(ctx.native_handle(), tls_version);
  SSL_CTX_set_max_proto_version(ctx.native_handle(), tls_version);

  using stream_t = boost::asio::ssl::stream<boost::asio::ip::tcp::socket>;
  const auto serverinfo = [](stream_t &stream) {
    const std::string request =
      "GET /serverinfo?uniqueid=0123456789ABCDEF HTTP/1.1\r\n"
      "Host: 127.0.0.1\r\n"
      "Connection: close\r\n\r\n";
    boost::asio::write(stream, boost::asio::buffer(request));
    return read_raw_http_response(stream);
  };
  // One request per connection, like launch/resume; returns the session to offer next.
  const auto request_with = [&](SSL_SESSION *offer, bool &reused, boost::system::error_code &handshake_error) {
    stream_t stream(ioc, ctx);
    stream.lowest_layer().connect({boost::asio::ip::make_address("127.0.0.1"), port});
    if (offer) {
      SSL_set_session(stream.native_handle(), offer);
    }
    stream.handshake(boost::asio::ssl::stream_base::client, handshake_error);
    RawHttpResponse response;
    SSL_SESSION *next = nullptr;
    if (!handshake_error) {
      reused = SSL_session_reused(stream.native_handle()) == 1;
      response = serverinfo(stream);
      // TLS 1.3 tickets arrive after the handshake; read them before saving the session.
      next = SSL_get1_session(stream.native_handle());
    }
    boost::system::error_code ignored;
    // A clean close_notify keeps the session resumable (OpenSSL drops sessions of
    // connections freed without one).
    stream.shutdown(ignored);
    stream.lowest_layer().close(ignored);
    return std::make_pair(response, next);
  };

  bool reused = false;
  boost::system::error_code error;
  auto [first, session] = request_with(nullptr, reused, error);
  ASSERT_FALSE(error) << error.message();
  ASSERT_EQ(first.status_code, 200);
  EXPECT_NE(first.body.find("<PairStatus>1</PairStatus>"), std::string::npos);
  ASSERT_NE(session, nullptr);
  auto free_session = util::fail_guard([&] {
    SSL_SESSION_free(session);
  });
  ASSERT_TRUE(SSL_SESSION_is_resumable(session));

  // Without a session ID context the host aborts here with alert 80 (internal_error).
  auto [resumed, ignored_session] = request_with(session, reused, error);
  SSL_SESSION_free(ignored_session);
  ASSERT_FALSE(error) << "resumed handshake failed: " << error.message();
  EXPECT_TRUE(reused);
  ASSERT_EQ(resumed.status_code, 200);
  EXPECT_NE(resumed.body.find("<PairStatus>1</PairStatus>"), std::string::npos);

  // The resumed session carries the client certificate, so unpairing still
  // refuses the next resumed connection.
  nvhttp::test_support::reset_client_state();
  auto [refused, refused_session] = request_with(session, reused, error);
  SSL_SESSION_free(refused_session);
  ASSERT_FALSE(error) << error.message();
  ASSERT_EQ(refused.status_code, 200);
  EXPECT_NE(refused.body.find("status_code=\"401\""), std::string::npos);
  EXPECT_EQ(refused.body.find("<PairStatus>1</PairStatus>"), std::string::npos);
}

INSTANTIATE_TEST_SUITE_P(TlsVersions, NvHttpTlsResumptionTest, ::testing::Values(TLS1_2_VERSION, TLS1_3_VERSION), [](const auto &info) {
  return info.param == TLS1_3_VERSION ? std::string {"Tls13"} : std::string {"Tls12"};
});

namespace {
  /// Loopback transmit bytes of this process's network namespace (each packet counted once).
  std::uint64_t loopback_tx_bytes() {
    std::ifstream dev("/proc/self/net/dev");
    std::string line;
    while (std::getline(dev, line)) {
      const auto colon = line.find(':');
      if (colon == std::string::npos || http_opt::trim_ascii(std::string_view(line).substr(0, colon)) != "lo") {
        continue;
      }
      std::istringstream fields(line.substr(colon + 1));
      std::uint64_t value = 0;
      for (int i = 0; i < 9; ++i) {
        fields >> value;
      }
      return value;  // 9th field: transmit bytes
    }
    return 0;
  }

  /// Bytes an old host would not have sent: ETag, Vary and Content-Length header lines.
  std::size_t new_host_header_bytes(const RawHttpResponse &response) {
    std::size_t bytes = 0;
    for (const auto &[key, value] : response.headers) {
      if (http_opt::iequals_ascii(key, "ETag") || http_opt::iequals_ascii(key, "Content-Length") || http_opt::iequals_ascii(key, "Vary")) {
        bytes += key.size() + 2 + value.size() + 2;
      }
    }
    return bytes;
  }
}  // namespace

// Idle polling cost per known, paired, online host, measured as loopback bytes
// (IP + TCP + TLS + HTTP) in a private network namespace:
//   unshare -rn sh -c 'ip link set lo up mtu 1500; test_sunshine
//     --gtest_also_run_disabled_tests --gtest_filter=DISABLED_WireBench.*'
// "Before" replays the old request pattern against the production handlers:
// one new connection per request (the old host closed every response), no
// If-None-Match, no Accept-Encoding (old hosts never compressed). The header
// lines the old host did not send (ETag, Vary, Content-Length) are subtracted, the request header text the
// old clients did send is added, so "before" matches the old wire exactly.
TEST(DISABLED_WireBench, IdleHttpPollingPerKnownHost) {
  const auto dir = fs::temp_directory_path() / "porta_http_wire_bench";
  fs::create_directories(dir);
  auto cleanup = util::fail_guard([&] {
    nvhttp::test_support::reset_client_state();
    std::error_code ec;
    fs::remove_all(dir, ec);
  });
  const auto server_creds = crypto::gen_creds("Porta Gamestream Host", 2048);
  const auto client_creds = crypto::gen_creds("NVIDIA GameStream Client", 2048);
  std::ofstream(dir / "c.pem") << server_creds.x509;
  std::ofstream(dir / "k.pem") << server_creds.pkey;
  nvhttp::test_support::reset_client_state();
  ASSERT_FALSE(nvhttp::test_support::add_client("bench", client_creds.x509, true).empty());

  auto https = nvhttp::test_support::paired_poll_server((dir / "c.pem").string(), (dir / "k.pem").string());
  SimpleWeb::Server<SimpleWeb::HTTP> http;
  http.config.address = "127.0.0.1";
  http.config.port = 0;
  http.config.timeout_request = http_opt::KEEP_ALIVE_TIMEOUT_SECONDS;
  http.resource["^/serverinfo$"]["GET"] = nvhttp::test_support::serverinfo_http;
  std::promise<unsigned short> https_port_promise, http_port_promise;
  auto https_port_future = https_port_promise.get_future();
  auto http_port_future = http_port_promise.get_future();
  std::jthread https_thread([&] {
    https->start([&](unsigned short p) {
      https_port_promise.set_value(p);
    });
  });
  std::jthread http_thread([&] {
    http.start([&](unsigned short p) {
      http_port_promise.set_value(p);
    });
  });
  auto stop = util::fail_guard([&] {
    https->stop();
    http.stop();
  });
  const unsigned short https_port = https_port_future.get();
  const unsigned short http_port = http_port_future.get();

  boost::asio::io_context ioc;
  boost::asio::ssl::context ctx(boost::asio::ssl::context::tls_client);
  ctx.use_certificate(boost::asio::buffer(client_creds.x509), boost::asio::ssl::context::pem);
  ctx.use_private_key(boost::asio::buffer(client_creds.pkey), boost::asio::ssl::context::pem);
  ctx.set_verify_mode(boost::asio::ssl::verify_none);

  using tls_stream = boost::asio::ssl::stream<boost::asio::ip::tcp::socket>;
  const auto endpoint = [](unsigned short port) {
    return boost::asio::ip::tcp::endpoint(boost::asio::ip::make_address("127.0.0.1"), port);
  };
  const std::string query = "?uniqueid=0123456789ABCDEF&uuid=3f0c9b1e-5d2a-4c1b-9a7e-2b8d6f4e1a90";
  struct Client {
    std::string name;
    std::string headers;  // Exactly as the real client sends them (minus Host, If-None-Match).
    std::string accept_encoding;  // Header line the real client sends, or empty.
  };
  const Client desktop {"desktop (Qt)", "Connection: Keep-Alive\r\nAccept-Language: en-US,*\r\nUser-Agent: Mozilla/5.0\r\n", "Accept-Encoding: gzip, deflate\r\n"};
  const Client android {"android (OkHttp)", "Connection: Keep-Alive\r\nUser-Agent: okhttp/5.5.0\r\n", "Accept-Encoding: gzip\r\n"};

  struct Result {
    std::int64_t bytes = 0;
    int requests = 0;
    int not_modified = 0;
    int connections = 0;
  };
  const auto request_text = [&](const Client &client, const std::string &path, unsigned short port, bool old_wire, const std::string &etag) {
    std::string text = "GET /" + path + query + " HTTP/1.1\r\nHost: 192.168.1.20:" + std::to_string(port) + "\r\n";
    std::string headers = client.headers;
    if (old_wire) {
      // Ask the new host to close like an old host did; account for the text difference below.
      headers.replace(headers.find("Keep-Alive"), 10, "close");
    } else {
      headers += client.accept_encoding;
      if (!etag.empty()) {
        headers += "If-None-Match: " + etag + "\r\n";
      }
    }
    return text + headers + "\r\n";
  };
  const auto old_wire_correction = [&](const Client &client, const RawHttpResponse &response) {
    return static_cast<std::int64_t>(std::string("Keep-Alive").size() - std::string("close").size() + client.accept_encoding.size()) -
           static_cast<std::int64_t>(new_host_header_bytes(response));
  };
  const auto settle = [] {
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
  };

  // Old pattern: one fresh connection per request, closed by the host.
  const auto old_request = [&](Result &result, const Client &client, const std::string &path, bool tls) {
    const auto port = tls ? https_port : http_port;
    const auto text = request_text(client, path, port, true, {});
    RawHttpResponse response;
    if (tls) {
      tls_stream stream(ioc, ctx);
      stream.lowest_layer().connect(endpoint(port));
      stream.handshake(boost::asio::ssl::stream_base::client);
      boost::asio::write(stream, boost::asio::buffer(text));
      response = read_raw_http_response(stream);
      stream.lowest_layer().close();
    } else {
      boost::asio::ip::tcp::socket socket(ioc);
      socket.connect(endpoint(port));
      boost::asio::write(socket, boost::asio::buffer(text));
      response = read_raw_http_response(socket);
      socket.close();
    }
    EXPECT_EQ(response.status_code, 200);
    result.bytes += old_wire_correction(client, response);
    ++result.requests;
    ++result.connections;
  };

  struct Persistent {
    std::unique_ptr<tls_stream> stream;
    std::map<std::string, std::string> etags;
  };
  const auto new_request = [&](Result &result, Persistent &state, const Client &client, const std::string &path) {
    if (!state.stream) {
      state.stream = std::make_unique<tls_stream>(ioc, ctx);
      state.stream->lowest_layer().connect(endpoint(https_port));
      state.stream->handshake(boost::asio::ssl::stream_base::client);
      ++result.connections;
    }
    const auto text = request_text(client, path, https_port, false, state.etags[path]);
    boost::asio::write(*state.stream, boost::asio::buffer(text));
    const auto response = read_raw_http_response(*state.stream);
    ASSERT_TRUE(response.status_code == 200 || response.status_code == 304) << response.status_code;
    if (const auto etag = response.headers.find("ETag"); etag != response.headers.end()) {
      state.etags[path] = etag->second;
    }
    result.not_modified += response.status_code == 304;
    ++result.requests;
  };

  const auto run = [&](auto &&body) {
    Result result;
    settle();
    const auto before = loopback_tx_bytes();
    body(result);
    settle();
    result.bytes += static_cast<std::int64_t>(loopback_tx_bytes() - before);
    return result;
  };
  // The test runtime does not show stdout/stderr: write results to a file.
  const char *out_path = std::getenv("PORTA_WIRE_BENCH_OUT");
  std::FILE *out = std::fopen(out_path ? out_path : "/dev/null", "w");
  ASSERT_NE(out, nullptr);
  auto close_out = util::fail_guard([&] {
    std::fclose(out);
  });
  const auto report = [&](const std::string &label, const Result &result, double seconds) {
    std::fprintf(out, "[wire] %-44s %8.1f B/s  (%lld B over %.0f s, %d requests, %d x 304, %d connections)\n", label.c_str(), result.bytes / seconds, static_cast<long long>(result.bytes), seconds, result.requests, result.not_modified, result.connections);
  };

  // Desktop: one poll per 3 s; applist on the first poll and every 10th.
  // Old: plain HTTP /serverinfo then pinned HTTPS /serverinfo, new connections.
  constexpr int desktop_polls = 100;
  constexpr double desktop_seconds = desktop_polls * 3.0;
  const auto desktop_old = run([&](Result &r) {
    for (int i = 0; i < desktop_polls; ++i) {
      old_request(r, desktop, "serverinfo", false);
      old_request(r, desktop, "serverinfo", true);
      if (i % 10 == 0) {
        old_request(r, desktop, "applist", true);
      }
    }
  });
  const auto desktop_new = run([&](Result &r) {
    Persistent state;
    for (int i = 0; i < desktop_polls; ++i) {
      new_request(r, state, desktop, "serverinfo");
      if (i % 10 == 0) {
        new_request(r, state, desktop, "applist");
      }
    }
    state.stream->lowest_layer().close();
  });

  // Android: one poll per 1.5 s per reachable address (old: every address in
  // parallel; new: the active preferred address only); applist every 30 s.
  constexpr int android_polls = 200;
  constexpr double android_seconds = android_polls * 1.5;
  const auto android_old = run([&](Result &r) {
    for (int i = 0; i < android_polls; ++i) {
      old_request(r, android, "serverinfo", true);
      if (i % 20 == 0) {
        old_request(r, android, "applist", true);
      }
    }
  });
  const auto android_new = run([&](Result &r) {
    Persistent state;
    for (int i = 0; i < android_polls; ++i) {
      new_request(r, state, android, "serverinfo");
      if (i % 20 == 0) {
        new_request(r, state, android, "applist");
      }
    }
    state.stream->lowest_layer().close();
  });

  report("desktop before (per host)", desktop_old, desktop_seconds);
  report("desktop after (per host)", desktop_new, desktop_seconds);
  report("android before (per reachable address)", android_old, android_seconds);
  report("android after (per host)", android_new, android_seconds);

  // Response body sizes, to judge gzip.
  for (const auto *path : {"serverinfo", "applist"}) {
    tls_stream stream(ioc, ctx);
    stream.lowest_layer().connect(endpoint(https_port));
    stream.handshake(boost::asio::ssl::stream_base::client);
    const std::string text = "GET /" + std::string(path) + query + " HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n";
    boost::asio::write(stream, boost::asio::buffer(text));
    const auto response = read_raw_http_response(stream);
    stream.lowest_layer().close();
    const auto gz = http_opt::gzip_compress(response.body);
    std::fprintf(out, "[wire] /%s body %zu B, gzip %zu B\n", path, response.body.size(), gz ? gz->size() : 0);
  }
  EXPECT_LT(desktop_new.bytes, desktop_old.bytes);
  EXPECT_LT(android_new.bytes, android_old.bytes);
}

// Serves the production paired-host routes on the default ports for a real
// client to poll, inside a private network namespace (see IdleHttpPollingPerKnownHost):
//   PORTA_WIRE_BENCH_DIR=<dir with client.pem> PORTA_WIRE_BENCH_SECONDS=<n>
// Writes the host certificate to <dir>/host.pem and <dir>/ready once listening.
TEST(DISABLED_WireBench, ServePairedHost) {
  const char *dir_env = std::getenv("PORTA_WIRE_BENCH_DIR");
  const char *seconds_env = std::getenv("PORTA_WIRE_BENCH_SECONDS");
  ASSERT_NE(dir_env, nullptr);
  const fs::path dir(dir_env);
  std::ifstream client_file(dir / "client.pem");
  const std::string client_cert((std::istreambuf_iterator<char>(client_file)), {});
  ASSERT_FALSE(client_cert.empty());

  const auto host_creds = crypto::gen_creds("Porta Gamestream Host", 2048);
  std::ofstream(dir / "host.pem") << host_creds.x509;
  std::ofstream(dir / "host-key.pem") << host_creds.pkey;
  nvhttp::test_support::reset_client_state();
  auto reset = util::fail_guard([] {
    nvhttp::test_support::reset_client_state();
  });
  ASSERT_FALSE(nvhttp::test_support::add_client("bench", client_cert, true).empty());

  auto https = nvhttp::test_support::paired_poll_server((dir / "host.pem").string(), (dir / "host-key.pem").string(), net::map_port(nvhttp::PORT_HTTPS));
  SimpleWeb::Server<SimpleWeb::HTTP> http;
  http.config.address = "127.0.0.1";
  http.config.port = net::map_port(nvhttp::PORT_HTTP);
  http.config.timeout_request = http_opt::KEEP_ALIVE_TIMEOUT_SECONDS;
  http.resource["^/serverinfo$"]["GET"] = nvhttp::test_support::serverinfo_http;
  std::promise<void> https_ready, http_ready;
  std::jthread https_thread([&] {
    https->start([&](unsigned short) {
      https_ready.set_value();
    });
  });
  std::jthread http_thread([&] {
    http.start([&](unsigned short) {
      http_ready.set_value();
    });
  });
  auto stop = util::fail_guard([&] {
    https->stop();
    http.stop();
  });
  https_ready.get_future().wait();
  http_ready.get_future().wait();
  std::ofstream(dir / "ready") << "1";
  std::this_thread::sleep_for(std::chrono::seconds(seconds_env ? std::atoi(seconds_env) : 60));
}
