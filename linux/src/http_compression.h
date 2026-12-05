/**
 * @file src/http_compression.h
 * @brief Helpers for ETag conditional responses and gzip compression.
 */
#pragma once

// standard includes
#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

// lib includes
#include <openssl/evp.h>
#include <Simple-Web-Server/server_http.hpp>
#include <zlib.h>

namespace http_opt {

  /// Minimum uncompressed payload size (in bytes) eligible for gzip compression.
  inline constexpr std::size_t MIN_GZIP_BYTES = 256;

  /// Idle keep-alive timeout (seconds): longer than every client poll interval (1.5-5 s), short enough to free idle sockets.
  inline constexpr long KEEP_ALIVE_TIMEOUT_SECONDS = 15;

  /**
   * @brief Trim leading and trailing ASCII whitespace from a string view.
   */
  inline std::string_view trim_ascii(std::string_view value) {
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.front()))) {
      value.remove_prefix(1);
    }
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back()))) {
      value.remove_suffix(1);
    }
    return value;
  }

  /**
   * @brief ASCII case-insensitive equality check.
   */
  inline bool iequals_ascii(std::string_view lhs, std::string_view rhs) {
    if (lhs.size() != rhs.size()) {
      return false;
    }
    for (std::size_t i = 0; i < lhs.size(); ++i) {
      if (std::tolower(static_cast<unsigned char>(lhs[i])) != std::tolower(static_cast<unsigned char>(rhs[i]))) {
        return false;
      }
    }
    return true;
  }

  /**
   * @brief Compute a strong quoted ETag from response content using SHA-256 (128-bit hex).
   */
  inline std::string compute_etag(std::string_view content) {
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest {};
    unsigned int digest_len = 0;
    if (EVP_Digest(content.data(), content.size(), digest.data(), &digest_len, EVP_sha256(), nullptr) != 1 || digest_len < 16) {
      // Fallback: FNV-1a 64-bit + length
      std::uint64_t hash = 14695981039346656037ULL;
      for (const char ch : content) {
        hash ^= static_cast<unsigned char>(ch);
        hash *= 1099511628211ULL;
      }
      static constexpr char kHex[] = "0123456789abcdef";
      std::string out;
      out.reserve(18);
      out.push_back('"');
      for (int shift = 60; shift >= 0; shift -= 4) {
        out.push_back(kHex[(hash >> shift) & 0xF]);
      }
      out.push_back('"');
      return out;
    }

    static constexpr char kHex[] = "0123456789abcdef";
    std::string etag;
    etag.reserve(34);
    etag.push_back('"');
    for (std::size_t i = 0; i < 16; ++i) {
      etag.push_back(kHex[(digest[i] >> 4) & 0xF]);
      etag.push_back(kHex[digest[i] & 0xF]);
    }
    etag.push_back('"');
    return etag;
  }

  /**
   * @brief Strip optional RFC 9110 weak indicator (`W/`) for weak ETag comparison.
   */
  inline std::string_view strip_weak_etag_prefix(std::string_view tag) {
    tag = trim_ascii(tag);
    if (tag.size() >= 2 && (tag[0] == 'W' || tag[0] == 'w') && tag[1] == '/') {
      tag.remove_prefix(2);
    }
    return tag;
  }

  /**
   * @brief Check whether any `If-None-Match` header matches the given ETag.
   */
  inline bool etag_matches(const SimpleWeb::CaseInsensitiveMultimap &headers, std::string_view etag) {
    const auto normalized_target = strip_weak_etag_prefix(etag);
    if (normalized_target.empty()) {
      return false;
    }

    const auto range = headers.equal_range("If-None-Match");
    for (auto it = range.first; it != range.second; ++it) {
      std::string_view header_val = it->second;
      while (!header_val.empty()) {
        // Parse comma-separated entity-tags, respecting quoted strings.
        bool in_quotes = false;
        std::size_t split_pos = std::string_view::npos;
        for (std::size_t i = 0; i < header_val.size(); ++i) {
          if (header_val[i] == '"' && (i == 0 || header_val[i - 1] != '\\')) {
            in_quotes = !in_quotes;
          } else if (header_val[i] == ',' && !in_quotes) {
            split_pos = i;
            break;
          }
        }
        const auto token = trim_ascii(split_pos == std::string_view::npos ? header_val : header_val.substr(0, split_pos));
        if (token == "*" || strip_weak_etag_prefix(token) == normalized_target) {
          return true;
        }
        if (split_pos == std::string_view::npos) {
          break;
        }
        header_val.remove_prefix(split_pos + 1);
      }
    }
    return false;
  }

  /**
   * @brief Check whether a request's `Accept-Encoding` header permits gzip.
   */
  inline bool accepts_gzip(const SimpleWeb::CaseInsensitiveMultimap &headers) {
    const auto range = headers.equal_range("Accept-Encoding");
    for (auto it = range.first; it != range.second; ++it) {
      std::string_view value = it->second;
      while (!value.empty()) {
        const auto comma = value.find(',');
        const auto item = trim_ascii(comma == std::string_view::npos ? value : value.substr(0, comma));
        const auto semi = item.find(';');
        const auto coding = trim_ascii(semi == std::string_view::npos ? item : item.substr(0, semi));
        if (iequals_ascii(coding, "gzip") || iequals_ascii(coding, "x-gzip")) {
          bool rejected = false;
          if (semi != std::string_view::npos) {
            std::string_view params = item.substr(semi + 1);
            while (!params.empty()) {
              const auto next_semi = params.find(';');
              const auto param = trim_ascii(next_semi == std::string_view::npos ? params : params.substr(0, next_semi));
              const auto eq = param.find('=');
              if (eq != std::string_view::npos) {
                const auto key = trim_ascii(param.substr(0, eq));
                const auto qval = trim_ascii(param.substr(eq + 1));
                if (iequals_ascii(key, "q")) {
                  bool any_nonzero_digit = false;
                  for (const char ch : qval) {
                    if (ch >= '1' && ch <= '9') {
                      any_nonzero_digit = true;
                      break;
                    }
                  }
                  if (!any_nonzero_digit && !qval.empty()) {
                    rejected = true;
                  }
                }
              }
              if (next_semi == std::string_view::npos) {
                break;
              }
              params.remove_prefix(next_semi + 1);
            }
          }
          if (!rejected) {
            return true;
          }
        }
        if (comma == std::string_view::npos) {
          break;
        }
        value.remove_prefix(comma + 1);
      }
    }
    return false;
  }

  /**
   * @brief Check whether a MIME content type benefits from gzip compression.
   */
  inline bool is_compressible_mime(std::string_view content_type) {
    if (content_type.empty()) {
      return true;
    }
    const auto semi = content_type.find(';');
    const auto mime = trim_ascii(semi == std::string_view::npos ? content_type : content_type.substr(0, semi));
    auto starts_with_ci = [](std::string_view text, std::string_view prefix) {
      return text.size() >= prefix.size() && iequals_ascii(text.substr(0, prefix.size()), prefix);
    };
    if (starts_with_ci(mime, "text/")) {
      return true;
    }
    if (iequals_ascii(mime, "application/json") ||
        iequals_ascii(mime, "application/xml") ||
        iequals_ascii(mime, "application/javascript") ||
        iequals_ascii(mime, "application/x-javascript") ||
        iequals_ascii(mime, "application/xhtml+xml") ||
        iequals_ascii(mime, "image/svg+xml")) {
      return true;
    }
    return false;
  }

  /**
   * @brief Compress bytes in RFC 1952 gzip format using zlib.
   */
  inline std::optional<std::string> gzip_compress(std::string_view input, int level = Z_DEFAULT_COMPRESSION) {
    // One deflate call: zlib's input length is a uInt.
    if (input.size() > std::numeric_limits<uInt>::max() / 2) {
      return std::nullopt;
    }
    z_stream zs {};
    if (deflateInit2(&zs, level, Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY) != Z_OK) {
      return std::nullopt;
    }

    std::string output;
    output.resize(deflateBound(&zs, static_cast<uLong>(input.size())) + 32);

    zs.next_in = reinterpret_cast<Bytef *>(const_cast<char *>(input.data()));
    zs.avail_in = static_cast<uInt>(input.size());
    zs.next_out = reinterpret_cast<Bytef *>(output.data());
    zs.avail_out = static_cast<uInt>(output.size());

    int ret = Z_OK;
    while (ret == Z_OK) {
      if (zs.avail_out == 0) {
        const std::size_t current = zs.total_out;
        output.resize(output.size() * 2);
        zs.next_out = reinterpret_cast<Bytef *>(output.data() + current);
        zs.avail_out = static_cast<uInt>(output.size() - current);
      }
      ret = deflate(&zs, Z_FINISH);
    }

    const std::size_t final_size = zs.total_out;
    deflateEnd(&zs);
    if (ret != Z_STREAM_END) {
      return std::nullopt;
    }

    output.resize(final_size);
    return output;
  }

  /**
   * @brief Write a complete response with an optional ETag (304 on match) and optional gzip.
   *
   * Each representation has its own strong validator: the gzip body's ETag is the
   * identity ETag with a "-gzip" suffix. Responses whose encoding depends on
   * Accept-Encoding carry `Vary: Accept-Encoding` on 200 and 304 alike. A 304
   * carries the validator and cache headers only (no body, no Content-Length).
   * The caller must not set `close_connection_after_response`, so Simple-Web-Server
   * keeps HTTP/1.1 connections open unless the client asked to close them.
   */
  template<class ResponsePtr, class RequestPtr>
  void write_optimized_response(
    const ResponsePtr &response,
    const RequestPtr &request,
    SimpleWeb::StatusCode status_code,
    std::string_view body,
    SimpleWeb::CaseInsensitiveMultimap headers = {},
    bool enable_etag = true,
    bool enable_gzip = true
  ) {
    const bool ok = status_code == SimpleWeb::StatusCode::success_ok;
    bool negotiated = false;
    if (enable_gzip && ok && body.size() >= MIN_GZIP_BYTES) {
      const auto ct_it = headers.find("Content-Type");
      negotiated = is_compressible_mime(ct_it != headers.end() ? std::string_view(ct_it->second) : std::string_view {});
    }
    if (negotiated && headers.find("Vary") == headers.end()) {
      headers.emplace("Vary", "Accept-Encoding");
    }
    // Compress before choosing the validator, so a tag always names one exact body.
    std::string compressed_storage;
    if (negotiated && request && accepts_gzip(request->header)) {
      if (auto compressed = gzip_compress(body); compressed && compressed->size() < body.size()) {
        compressed_storage = std::move(*compressed);
      }
    }
    const bool use_gzip = !compressed_storage.empty();

    if (enable_etag && ok) {
      std::string etag = compute_etag(body);
      if (use_gzip) {
        etag.insert(etag.size() - 1, "-gzip");
      }
      headers.emplace("ETag", etag);
      if (request && etag_matches(request->header, etag)) {
        // Written by hand: Simple-Web-Server would add "Content-Length: 0",
        // which is wrong for a 304 of a non-empty representation.
        *response << "HTTP/1.1 304 Not Modified\r\n";
        for (const auto &[name, value] : headers) {
          if (!iequals_ascii(name, "Content-Type") && !iequals_ascii(name, "Content-Length")) {
            *response << name << ": " << value << "\r\n";
          }
        }
        *response << "\r\n";
        return;
      }
    }

    if (use_gzip) {
      headers.emplace("Content-Encoding", "gzip");
    }
    response->write(status_code, use_gzip ? std::string_view(compressed_storage) : body, headers);
  }

}  // namespace http_opt
