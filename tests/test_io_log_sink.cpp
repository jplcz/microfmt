// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

// The sinks that send with a reloco::io reactor.

#include <gtest/gtest.h>

#include <reloco/io/platform.hpp>

#if RELOCO_IO_HAS_DEFAULT_PLATFORM
#include <reloco/io/sockets.hpp>
#endif

#if defined(RELOCO_IO_HAS_SOCKETS)

#include <reloco/optional.hpp>
#include <reloco/scope.hpp>
#include <reloco/thread.hpp>

#include <microfmt/log/logger.hpp>
#include <microfmt/log/scope.hpp>
#include <microfmt/sinks/io_log_sink.hpp>
#include <microfmt/sinks/otlp_http_sink.hpp>

#include <atomic>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace {

namespace io = reloco::io;
namespace net = reloco::net;
namespace mlog = microfmt::log;
using reactor = io::reactor;
using shared_reactor = io::basic_reactor<io::default_platform, io::multi_threaded>;

/** Two ends of a TCP connection; the first does not block. */
struct connection {
  connection() {
    auto l = net::tcp_listener::bind(net::socket_address(net::ipv4_address::loopback(), 0));
    EXPECT_TRUE(l);
    const auto at = l->local_address();
    EXPECT_TRUE(at);
    auto c = net::tcp_stream::connect(*at);
    EXPECT_TRUE(c);
    auto s = l->accept();
    EXPECT_TRUE(s);
    EXPECT_TRUE(c->set_nonblocking(true));
    out_.emplace(std::move(*c));
    in_.emplace(std::move(s->stream));
  }
  std::string read(std::size_t n) const {
    std::string got(n, '\0');
    std::size_t have = 0;
    while (have < n) {
      const auto r = in_.value().read(reloco::span<char>(got).first(n).subspan(have).as_writable_bytes());
      if (!r || *r == 0) {
        break;
      }
      have += *r;
    }
    got.resize(have);
    return got;
  }
  const net::tcp_stream &out() const RELOCO_LIFETIMEBOUND { return out_.value(); }

private:
  reloco::optional<net::tcp_stream> out_;
  reloco::optional<net::tcp_stream> in_;
};

template <typename R, typename S> void drain(const R &r, const S &s) {
  for (int i = 0; s.pending() && i < 10000; ++i) {
    ASSERT_TRUE(r.run_for(reloco::duration::from_millis(1)));
  }
  EXPECT_FALSE(s.pending());
}

} // namespace

TEST(IoLogSinkTest, SendsLinesInOrder) {
  reactor r;
  ASSERT_TRUE(r.open());
  const connection c;
  const mlog::io_log_sink<reactor, net::tcp_stream> out(r, c.out());
  const mlog::logger log("app", out.as_sink());
  log.info("one");
  log.warn("two\nlines");
  EXPECT_TRUE(out.pending());
  drain(r, out);
  const std::string expected = "INFO  app: one\nWARN  app: two lines\n";
  EXPECT_EQ(c.read(expected.size()), expected);
  EXPECT_EQ(out.dropped(), 0U);
}

TEST(IoLogSinkTest, SaysHowManyWereDropped) {
  reactor r;
  ASSERT_TRUE(r.open());
  const connection c;
  const mlog::io_log_sink<reactor, net::tcp_stream, mlog::line_encoder, 128, 64> out(r, c.out());
  const mlog::logger log("", out.as_sink());
  for (int i = 0; i < 10; ++i) {
    log.info("0123456789{}", i); // 18 bytes: a fifth would leave less than 64, the longest record
  }
  EXPECT_EQ(out.dropped(), 6U);
  drain(r, out);
  log.info("x");
  drain(r, out);
  const std::string expected = "INFO  01234567890\nINFO  01234567891\nINFO  01234567892\nINFO  01234567893\n"
                               "WARN  6 log records were dropped\nINFO  x\n";
  EXPECT_EQ(c.read(expected.size()), expected);
}

TEST(IoLogSinkTest, StopsAfterAnError) {
  reactor r;
  ASSERT_TRUE(r.open());
  const connection c;
  ASSERT_TRUE(c.out().shutdown(net::shutdown_mode::write));
  const mlog::io_log_sink<reactor, net::tcp_stream> out(r, c.out());
  const mlog::logger log("app", out.as_sink());
  log.info("one");
  drain(r, out);
  EXPECT_TRUE(out.failed());
  log.info("two");
  EXPECT_FALSE(out.pending());
  EXPECT_EQ(out.dropped(), 1U);
}

TEST(IoLogSinkTest, ManyThreadsLogWhileOthersSend) {
  shared_reactor r;
  ASSERT_TRUE(r.open());
  const connection c;
  constexpr int writers = 4;
  constexpr int each = 2000;
  std::string got;
  std::size_t dropped = 0;
  {
    const mlog::io_log_sink<shared_reactor, net::tcp_stream, mlog::line_encoder, 4096> out(r, c.out());
    const mlog::logger log("", out.as_sink());
    std::atomic<bool> done{false};
    const auto all = reloco::scope([&](reloco::thread_scope &outer) noexcept {
      const auto reader = outer.spawn([&got, &c]() noexcept { got = c.read(std::size_t{1} << 20U); });
      ASSERT_TRUE(reader);
      const auto sent = reloco::scope([&](reloco::thread_scope &senders) noexcept {
        std::vector<reloco::scoped_join_handle<void>> threads; // each joins when it goes
        for (int t = 0; t < 2; ++t) {
          auto one = senders.spawn([&done, &out, &r]() noexcept {
            while (!done.load() || out.pending()) {
              (void)r.run_for(reloco::duration::from_millis(5));
            }
          });
          ASSERT_TRUE(one);
          threads.push_back(std::move(*one));
        }
        const auto logged = reloco::scope([&](reloco::thread_scope &loggers) noexcept {
          std::vector<reloco::scoped_join_handle<void>> writing;
          for (int t = 0; t < writers; ++t) {
            auto one = loggers.spawn([&log, t]() noexcept {
              for (int i = 0; i < each; ++i) {
                log.info("{} {}", t, i);
              }
            });
            ASSERT_TRUE(one);
            writing.push_back(std::move(*one));
          }
        });
        EXPECT_TRUE(logged);
        done.store(true); // before the senders are joined
      });
      EXPECT_TRUE(sent);
      EXPECT_TRUE(c.out().shutdown(net::shutdown_mode::write)); // ends what the reader reads
    });
    ASSERT_TRUE(all);
    dropped = out.dropped();
  }
  std::size_t lines = 0;
  std::vector<int> last(writers, -1);
  for (std::size_t at = 0; at < got.size();) {
    const std::size_t end = got.find('\n', at);
    ASSERT_NE(end, std::string::npos);
    const std::string line = got.substr(at, end - at);
    at = end + 1;
    if (line.find("dropped") != std::string::npos) {
      continue;
    }
    ++lines;
    ASSERT_EQ(line.substr(0, 6), "INFO  ");
    const std::size_t space = line.find(' ', 6);
    ASSERT_NE(space, std::string::npos) << line;
    const int t = std::stoi(line.substr(6, space - 6));
    const int i = std::stoi(line.substr(space).substr(1));
    ASSERT_GT(i, last.at(static_cast<std::size_t>(t)));
    last.at(static_cast<std::size_t>(t)) = i;
  }
  EXPECT_EQ(lines + dropped, static_cast<std::size_t>(writers * each));
}

#ifdef MICROFMT_HAS_OTLP_HTTP

namespace {

mlog::log_msg record(microfmt::string_view text RELOCO_LIFETIMEBOUND) {
  mlog::log_msg m;
  m.logger_name = "net";
  m.lvl = mlog::level::warn;
  m.payload = text;
  return m;
}
reloco::optional<mlog::wall_time> fixed_clock() noexcept { return mlog::wall_time{1'700'000'000, 5}; }

struct received {
  std::vector<std::string> heads{};
  std::vector<std::string> bodies{};
};

/** Answers a request with each status, on a thread of its own, and returns what came. */
reloco::result<reloco::join_handle<received>> collect(net::tcp_listener at, std::vector<int> statuses) {
  return reloco::spawn([on = std::move(at), statuses = std::move(statuses)]() noexcept {
    received all;
    for (const int status : statuses) {
      auto c = on.accept();
      if (!c) {
        ADD_FAILURE() << "no connection";
        break;
      }
      std::string text;
      std::size_t head = std::string::npos;
      std::size_t want = 0;
      while (head == std::string::npos || text.size() < head + want) {
        reloco::array<char, 4096> part{};
        const auto n = c->stream.read(part.as_span().as_writable_bytes());
        if (!n || *n == 0) {
          break;
        }
        text += std::string(microfmt::string_view(reloco::span<const char>(part.as_span().first(*n))).to_std());
        if (head == std::string::npos && text.find("\r\n\r\n") != std::string::npos) {
          head = text.find("\r\n\r\n") + 4;
          const std::size_t length = text.find("Content-Length: ");
          want = length == std::string::npos ? 0 : std::stoul(text.substr(length + 16));
        }
      }
      all.heads.push_back(text.substr(0, head));
      all.bodies.push_back(head < text.size() ? text.substr(head) : std::string());
      const std::string answer =
          "HTTP/1.1 " + std::to_string(status) + " X\r\nContent-Length: 2\r\nConnection: close\r\n\r\n{}";
      (void)c->stream.write_all(reloco::span<const char>(answer.data(), answer.size()).as_bytes());
    }
    return all;
  });
}

} // namespace

TEST(OtlpTest, Records) {
  reloco::array<char, 2048> buffer{};
  const std::string text(mlog::encode_otlp_record(buffer.as_span(), record("a\"b\xFF"), &fixed_clock).to_std());
  const nlohmann::json j = nlohmann::json::parse(text);
  EXPECT_EQ(j["timeUnixNano"], "1700000000000000005");
  EXPECT_EQ(j["severityNumber"], 13);
  EXPECT_EQ(j["body"]["stringValue"], "a\"b?");
  EXPECT_EQ(j["attributes"][0]["key"], "logger.name");
  EXPECT_EQ(j["attributes"][0]["value"]["stringValue"], "net");
  // A small buffer: a shorter message, still valid.
  const std::string text900(900, 'x');
  const std::string cut(mlog::encode_otlp_record(buffer.as_span().first(300), record(text900), nullptr).to_std());
  EXPECT_FALSE(nlohmann::json::parse(cut)["body"]["stringValue"].get<std::string>().empty());
  EXPECT_TRUE(mlog::encode_otlp_record(buffer.as_span().first(20), record("x"), nullptr).empty());
}

TEST(OtlpTest, SendsBatchesAndTriesAgain) {
  auto listener = net::tcp_listener::bind(net::socket_address(net::ipv4_address::loopback(), 0));
  ASSERT_TRUE(listener);
  const auto at = listener->local_address();
  ASSERT_TRUE(at);
  auto server = collect(std::move(*listener), {503, 200, 200});
  ASSERT_TRUE(server);
  reactor r;
  ASSERT_TRUE(r.open());
  io::blocking_pool pool;
  ASSERT_TRUE(pool.start(1));
  const io::tcp_dialer<reactor> dialer(r, pool);
  const io::http_client<io::tcp_dialer<reactor>> client(r, dialer);
  const std::string url = "http://127.0.0.1:" + std::to_string(at->port()) + "/v1/logs";
  const reloco::array<reloco::http::header, 1> key{{{"X-Key", "k"}}};
  mlog::otlp_http_options options;
  options.url = url;
  options.resource.service_name = "ga\"te";
  options.headers = key.as_span();
  options.delay = reloco::duration::from_millis(5);
  options.retry_after = reloco::duration::from_millis(5);
  const mlog::otlp_http_sink<io::tcp_dialer<reactor>> out(client, r, options);
  const mlog::logger logger("net", out.as_sink());
  const mlog::scope conn(logger, "conn", mlog::field("id", 7));
  conn.info("one");
  logger.error("two");
  drain(r, out);
  logger.info("three");
  out.flush();
  drain(r, out);
  const auto [heads, bodies] = std::move(*server).join();
  ASSERT_EQ(bodies.size(), 3U);
  EXPECT_NE(heads.at(0).find("X-Key: k"), std::string::npos);
  EXPECT_NE(heads.at(0).find("Content-Type: application/json"), std::string::npos);
  EXPECT_EQ(bodies.at(0), bodies.at(1));
  const auto first = nlohmann::json::parse(bodies.at(1))["resourceLogs"][0];
  EXPECT_EQ(first["resource"]["attributes"][0]["value"]["stringValue"], "ga\"te");
  const auto records = first["scopeLogs"][0]["logRecords"];
  ASSERT_EQ(records.size(), 2U);
  EXPECT_EQ(records[0]["body"]["stringValue"], "one");
  EXPECT_EQ(records[0]["attributes"].back()["key"], "conn.id");
  EXPECT_EQ(records[0]["attributes"].back()["value"]["intValue"], "7");
  EXPECT_EQ(records[1]["severityNumber"], 17);
  const auto second = nlohmann::json::parse(bodies.at(2))["resourceLogs"][0]["scopeLogs"][0]["logRecords"];
  ASSERT_EQ(second.size(), 1U);
  EXPECT_EQ(out.dropped(), 0U);
  EXPECT_EQ(out.failed_requests(), 0U);
}

#endif // MICROFMT_HAS_OTLP_HTTP

#endif // RELOCO_IO_HAS_SOCKETS
