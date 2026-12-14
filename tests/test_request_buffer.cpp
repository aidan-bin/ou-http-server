#include "Framing.h"
#include "RequestBuffer.h"
#include "TestSupport.h"
#include "ou/http/Request.h"

#include <array>
#include <boost/test/unit_test.hpp>
#include <chrono>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace ou::http;
using namespace ou::test;

#if defined(__SANITIZE_ADDRESS__)
constexpr bool kAddressSanitizer = true;
#elif defined(__has_feature)
constexpr bool kAddressSanitizer = __has_feature(address_sanitizer);
#else
constexpr bool kAddressSanitizer = false;
#endif

BOOST_AUTO_TEST_SUITE(request_buffer)

// Each case is fed at every read size from 1 byte to the whole stream
BOOST_AUTO_TEST_CASE(test_framing) {
	const std::vector<std::pair<std::string_view, std::vector<Framed>>> cases{
		{ "POST /a?q=1 HTTP/1.1\r\nHost: h\r\nContent-Length: 5\r\n\r\nHELLOGET /b HTTP/1.1\r\nHost: h\r\n\r\n",
		  { { Method::POST, "/a", "q=1", "HELLO" }, { Method::GET, "/b", "", "" } } },
		{ "POST /a HTTP/1.1\r\nHost: h\r\nContent-Length: 1\r\nContent-Length: 1\r\n\r\nx", { { Method::POST, "/a", "", "x" } } },
		{ "GET /a HTTP/1.0\r\n\r\n", { { Method::GET, "/a", "", "" } } },
	};

	for (const auto &[stream, expected] : cases) {
		for (size_t chunk = 1; chunk <= stream.size(); ++chunk) {
			BOOST_TEST_CONTEXT(stream << " in reads of " << chunk) {
				const Framing framing = frame(stream, chunk);
				BOOST_TEST(framing.requests == expected, boost::test_tools::per_element());
				BOOST_CHECK_EQUAL(framing.error, 0);
			}
		}
	}
}

BOOST_AUTO_TEST_CASE(test_rejections) {
	struct Case {
		std::string_view stream;
		size_t served; // Requests framed before the rejection
		int status;
	};
	constexpr std::array kCases{
		Case{ "GET /a HTTP/1.1\r\nHost: h\r\n\r\nGET /c HTTP/1.1\r\nHost: ", 1, 408 },
		Case{ "GET /a HTTP/1.1\r\nHost: h\r\n\r\nBOGUS / HTTP/1.1\r\nHost: h\r\n\r\n", 1, 400 },
		Case{ "GET / HTTP/1.1\r\nHost: h\r\nContent-Length: 18446744073709551560\r\n\r\n", 0, 413 },
		Case{ "POST /a HTTP/1.1\r\nHost: h\r\nContent-Length: 5x\r\n\r\nGET /b HTTP/1.1\r\nHost: h\r\n\r\n", 0, 400 },
		Case{ "POST /a HTTP/1.1\r\nHost: h\r\nContent-Length: -1\r\n\r\nGET /b HTTP/1.1\r\nHost: h\r\n\r\n", 0, 400 },
		Case{ "POST /a HTTP/1.1\r\nHost: h\r\nContent-Length: 99999999999999999999999\r\n\r\n", 0, 400 },
		Case{ "GET /a HTTP/1.1\r\n\r\n", 0, 400 },
		Case{ "GET /a HTTP/1.1\r\nHost: h\r\nhost: i\r\n\r\n", 0, 400 },
		Case{ "POST /a HTTP/1.1\r\nHost: h\r\nContent-Length: 3\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n", 0, 400 },
		Case{ "POST /a HTTP/1.1\r\nHost: h\r\nTransfer-Encoding: chunked\r\nContent-Length: 3\r\n\r\nabc", 0, 400 },
		Case{ "POST /a HTTP/1.1\r\nHost: h\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n", 0, 501 },
	};

	for (const auto &[stream, served, status] : kCases) {
		for (size_t chunk = 1; chunk <= stream.size(); ++chunk) {
			BOOST_TEST_CONTEXT(stream << " in reads of " << chunk) {
				const Framing framing = frame(stream, chunk);
				BOOST_CHECK_EQUAL(framing.requests.size(), served);
				BOOST_CHECK_EQUAL(framing.error, status);
			}
		}
	}
}

BOOST_AUTO_TEST_CASE(test_size_limit) {
	const std::string head = "POST / HTTP/1.1\r\nHost: h\r\nContent-Length: 10\r\n\r\n";

	RequestBuffer fits(head.size() + 10);
	BOOST_CHECK(fits.feed(head + std::string(10, 'a')) == RequestBuffer::Status::Ready);

	RequestBuffer over(head.size() + 9);
	BOOST_CHECK(over.feed(head) == RequestBuffer::Status::Invalid);
	BOOST_CHECK_EQUAL(over.error(), 413);
}

BOOST_AUTO_TEST_CASE(test_endless_head) {
	RequestBuffer buffer(1024);
	BOOST_CHECK(buffer.feed("GET / HTTP/1.1\r\nX: " + std::string(1024, 'a')) == RequestBuffer::Status::Invalid);
	BOOST_CHECK_EQUAL(buffer.error(), 413);
}

BOOST_AUTO_TEST_CASE(test_views_survive_reallocation) {
	const std::string body(3000, 'b');
	RequestBuffer buffer(4096);
	BOOST_REQUIRE(buffer.feed("POST /upload HTTP/1.1\r\nHost: x\r\nContent-Length: 3000\r\n\r\n") == RequestBuffer::Status::Incomplete);
	for (size_t offset = 0; offset < body.size(); offset += 100)
		(void)buffer.feed(std::string_view(body).substr(offset, 100));

	const Request &request = buffer.request();
	BOOST_CHECK(request.header("Host") == "x");
	BOOST_CHECK_EQUAL(request.body, body);
}

BOOST_AUTO_TEST_CASE(test_views_survive_pipelined_bytes) {
	RequestBuffer buffer(8192);
	BOOST_REQUIRE(buffer.feed("POST /kv?key=a HTTP/1.1\r\nHost: x\r\nContent-Length: 5\r\n\r\n") == RequestBuffer::Status::Incomplete);
	const std::string next = "hello" + std::string("GET /next HTTP/1.1\r\nHost: ") + std::string(4000, 'y') + "\r\n\r\n";
	BOOST_REQUIRE(buffer.feed(next) == RequestBuffer::Status::Ready);

	const Request &request = buffer.request();
	BOOST_CHECK_EQUAL(request.query, "key=a");
	BOOST_CHECK(request.header("Host") == "x");
	BOOST_CHECK_EQUAL(request.body, "hello");
}

BOOST_AUTO_TEST_CASE(test_byte_at_a_time_is_linear) {
	std::string stream = "GET / HTTP/1.1\r\nHost: h\r\n";
	while (stream.size() < 64 * size_t{ 1024 })
		stream += "a:b\r\n";
	stream += "\r\n";

	RequestBuffer buffer(stream.size());
	const auto start = std::chrono::steady_clock::now();
	RequestBuffer::Status status{};
	for (const char byte : stream)
		status = buffer.feed({ &byte, 1 });
	BOOST_CHECK(status == RequestBuffer::Status::Ready);
	// Linear takes ~10ms, a rescan from the start ~10s. ASan takes ~4s even when linear
	if constexpr (!kAddressSanitizer)
		BOOST_CHECK_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(2));
}

BOOST_AUTO_TEST_SUITE_END()
