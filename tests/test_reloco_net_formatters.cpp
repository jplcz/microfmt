// SPDX-FileCopyrightText: 2026 Jarosław Pelczar
//
// SPDX-License-Identifier: BSD-2-Clause

#include <gtest/gtest.h>

#include <microfmt/formatters/reloco_histogram.hpp>
#include <microfmt/formatters/reloco_http.hpp>
#include <microfmt/formatters/reloco_net.hpp>

#include <string>

namespace {

template <typename... Args> std::string fmt(microfmt::string_view f, const Args &...args) {
  std::string s;
  microfmt::format_to(std::back_inserter(s), f, args...);
  return s;
}

} // namespace

TEST(RelocoNetFormatTest, Addresses) {
  using reloco::net::ipv4_address;
  using reloco::net::ipv6_address;
  using reloco::net::socket_address;
  EXPECT_EQ(fmt("{}", ipv4_address(192, 0, 2, 1)), "192.0.2.1");
  for (const char *text : {"::", "::1", "2001:db8::1", "1:2:3:4:5:6:7:8", "1::", "1:0:0:2::3", "::ffff:192.0.2.1",
                           "2001:db8:0:1:1:1:1:1", "fe80::1:0:0:1", "1:2:3:4:5:6:7:0"}) {
    const auto a = ipv6_address::parse(text);
    ASSERT_TRUE(a) << text;
    const auto expected = a->try_to_string();
    ASSERT_TRUE(expected);
    EXPECT_EQ(fmt("{}", *a), std::string(microfmt::string_view(*expected).to_std())) << text;
  }
  EXPECT_EQ(fmt("{}", socket_address(ipv4_address(10, 0, 0, 1), 80)), "10.0.0.1:80");
  EXPECT_EQ(fmt("{}", socket_address(ipv6_address::loopback(), 443, 2)), "[::1%2]:443");
}

TEST(RelocoNetFormatTest, Events) {
  using reloco::io::io_events;
  EXPECT_EQ(fmt("{}", io_events::none()), "none");
  EXPECT_EQ(fmt("{}", io_events::readable() | io_events::hangup()), "readable|hangup");
}

TEST(RelocoNetFormatTest, UrlsHidePasswords) {
  const auto u = reloco::url_view::parse("https://joe:secret@example.org:8443/a?x=1#top");
  ASSERT_TRUE(u);
  EXPECT_EQ(fmt("{}", *u), "https://joe:***@example.org:8443/a?x=1#top");
  EXPECT_EQ(fmt("{:o}", *u), "https://example.org:8443");
  EXPECT_EQ(fmt("{:r}", *u), "https://joe:secret@example.org:8443/a?x=1#top");
  const auto plain = reloco::url_view::parse("http://joe@h");
  ASSERT_TRUE(plain);
  EXPECT_EQ(fmt("{}", *plain), "http://joe@h");
}

TEST(RelocoNetFormatTest, Dates) {
  const auto t = reloco::civil_time::from_parts(2026, 12, 26, 17, 21, 14);
  ASSERT_TRUE(t);
  EXPECT_EQ(fmt("{}", *t), "2026-12-26T17:21:14Z");
  EXPECT_EQ(fmt("{:h}", *t), "Sat, 26 Dec 2026 17:21:14 GMT");
}

TEST(RelocoHttpFormatTest, HeadsHideSecrets) {
  const reloco::array<reloco::http::header, 2> headers{{{"Host", "example.org"}, {"AUTHORIZATION", "Bearer abc"}}};
  reloco::http::request_head q;
  q.method = "GET";
  q.target = "/x\n?y";
  q.headers = reloco::http::header_list(headers.as_span());
  EXPECT_EQ(fmt("{}", q), "GET /x.?y HTTP/1.1");
  EXPECT_EQ(fmt("{:h}", q), "GET /x.?y HTTP/1.1\nHost: example.org\nAUTHORIZATION: ***");
  EXPECT_EQ(fmt("{:H}", q), "GET /x.?y HTTP/1.1\nHost: example.org\nAUTHORIZATION: Bearer abc");
  EXPECT_EQ(fmt("{}", headers[1]), "AUTHORIZATION: ***");
  reloco::http::response_head r;
  r.status = 404;
  EXPECT_EQ(fmt("{}", r), "HTTP/1.1 404 Not Found");
}

TEST(RelocoHistogramFormatTest, PercentilesAndChart) {
  const reloco::histogram<> h;
  EXPECT_EQ(fmt("{}", h), "n=0");
  EXPECT_EQ(fmt("{:b}", h), "");
  for (std::uint64_t i = 1; i <= 10; ++i) {
    h.record(i);
  }
  EXPECT_EQ(fmt("{}", h), "n=10 min=1 p50=5 p90=9 p99=10 p99.9=10 max=10");
  EXPECT_EQ(fmt("{:b4}", h), ">= 1            #    1\n"
                             ">= 2            ##   2\n"
                             ">= 4            #### 4\n"
                             ">= 8            ###  3\n");
  const reloco::histogram<> t;
  t.record(reloco::duration::from_nanos(16));
  EXPECT_EQ(fmt("{:d}", t), "n=1 min=16 ns p50=16 ns p90=16 ns p99=16 ns p99.9=16 ns max=16 ns");
}
