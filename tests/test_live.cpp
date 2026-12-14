#include "Client.h"
#include "TestSupport.h"
#include "ou/http/AccessLog.h"
#include "ou/http/Logging.h"
#include "ou/http/Server.h"

#include <array>
#include <boost/test/data/test_case.hpp>
#include <boost/test/unit_test.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

using namespace ou::http;
using namespace ou::test;
namespace bdata = boost::unit_test::data;

namespace {

constexpr auto kScript = std::to_array<std::string_view>({
		"GET /a.txt HTTP/1.1\r\nHost: x\r\n\r\n",
		"HEAD /a.txt HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n",
		"GET /missing HTTP/1.1\r\nHost: x\r\n\r\n",
		"PUT /echo HTTP/1.1\r\nHost: x\r\nContent-Length: 5\r\n\r\nhello",
		"GET /echo HTTP/1.1\r\nHost: x\r\n\r\n",
		"GET /a.txt HTTP/1.0\r\n\r\n",
		"GET /a.txt HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n",
		"BOGUS / HTTP/1.1\r\nHost: x\r\n\r\n",
		"GET /a.txt HTTP/2.0\r\nHost: x\r\n\r\n",
		"POST / HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n",
});

struct Transcript {
	std::vector<std::string> responses;
	std::vector<std::string> logLines;
};

// Responses and log lines for kScript, then a peer leaving mid-request
Transcript sRecord(Server::Model model, const Router &router) {
	std::vector<std::string> responses;
	const auto logLines = std::make_shared<std::vector<std::string>>();
	log::setSink([logLines](std::string_view line) {
		if (!line.contains("Listening on port")) // The port differs per server
			logLines->emplace_back(line);
	});

	{
		Server::Config config = makeConfig(model);
		config.threadCount = 1; // Keeps the log in request order
		const Server server = startServer(config, router);

		for (const std::string_view request : kScript)
			responses.push_back(roundTrip(server.port(), request));

		Client(server.port()).send("GET /a.txt HTTP/1.1\r\nHost: ");
		responses.push_back(roundTrip(server.port(), kScript[0]));
	}

	log::setSink({});
	return { .responses = std::move(responses), .logLines = *logLines };
}

} // namespace

BOOST_FIXTURE_TEST_SUITE(live, WebRoot)

BOOST_AUTO_TEST_CASE(test_models_match) {
	root.write("a.txt", "aaa");
	Router router = files();
	router.route("/echo", put([](const Request &request) { return Response::plainText(200, std::string(request.body)); }));

	const Transcript blocking = sRecord(Server::Model::ThreadPerConnection, router);
	const Transcript eventLoop = sRecord(Server::Model::EventLoop, router);

	BOOST_TEST(blocking.responses == eventLoop.responses, boost::test_tools::per_element());
	BOOST_TEST(blocking.logLines == eventLoop.logLines, boost::test_tools::per_element());
	BOOST_CHECK(blocking.responses.back().ends_with("aaa"));
}

BOOST_DATA_TEST_CASE(test_round_trip, bdata::make(kModels), model) {
	root.write("hello.txt", "hello socket");
	root.write("large.txt", std::string(200000, 'x'));

	const Server server = startServer(makeConfig(model), files());
	const uint16_t port = server.port();

	const std::string ok = roundTrip(port, "GET /hello.txt HTTP/1.1\r\nHost: x\r\n\r\n");
	BOOST_CHECK(ok.starts_with("HTTP/1.1 200 OK"));
	BOOST_CHECK(ok.ends_with("hello socket"));

	const std::string head = roundTrip(port, "HEAD /hello.txt HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n");
	BOOST_CHECK(head.starts_with("HTTP/1.1 200 OK"));
	BOOST_CHECK(head.contains("Content-Length: 12\r\n"));
	BOOST_CHECK(head.ends_with("\r\n\r\n"));

	const std::string split = roundTrip(port, { "GET /hello.txt HTTP/1.1\r\nHost: ", "x\r\n", "\r\n" });
	BOOST_CHECK(split.ends_with("hello socket"));

	const std::string large = roundTrip(port, "GET /large.txt HTTP/1.1\r\nHost: x\r\n\r\n");
	BOOST_CHECK(large.starts_with("HTTP/1.1 200 OK"));
	BOOST_CHECK_EQUAL(large.size() - large.find("\r\n\r\n") - 4, 200000U);

	BOOST_CHECK(roundTrip(port, "GET /nope.txt HTTP/1.1\r\nHost: x\r\n\r\n").starts_with("HTTP/1.1 404"));
	BOOST_CHECK(roundTrip(port, "BOGUS / HTTP/1.1\r\nHost: x\r\n\r\n").starts_with("HTTP/1.1 400"));
	BOOST_CHECK(roundTrip(port, "GET /hello.txt HTTP/2.0\r\nHost: x\r\n\r\n").starts_with("HTTP/1.1 505"));
	BOOST_CHECK(
			roundTrip(port, "POST /hello.txt HTTP/1.1\r\nHost: x\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n").starts_with("HTTP/1.1 501"));
}

BOOST_DATA_TEST_CASE(test_slow_reader, bdata::make(kModels), model) {
	constexpr size_t kSize = size_t{ 4 } * 1024 * 1024; // Past the socket buffers, forcing partial writes
	root.write("huge.txt", std::string(kSize, 'x'));

	const Server server = startServer(makeConfig(model), files());

	const Client client(server.port());
	client.send("GET /huge.txt HTTP/1.1\r\nHost: x\r\n\r\n");
	std::this_thread::sleep_for(std::chrono::milliseconds(50));
	const std::string response = client.receive();
	BOOST_CHECK(response.starts_with("HTTP/1.1 200 OK"));
	BOOST_CHECK_EQUAL(response.size() - response.find("\r\n\r\n") - 4, kSize);
}

BOOST_AUTO_TEST_CASE(test_port_in_use) {
	const Server first = startServer(makeConfig());

	Server::Config taken = makeConfig();
	taken.port = first.port();
	const auto started = Server::start(taken);
	BOOST_REQUIRE(!started);
	BOOST_CHECK_EQUAL(started.error().step, "bind socket");
	BOOST_CHECK(started.error().code == std::errc::address_in_use);
}

BOOST_AUTO_TEST_CASE(test_moved_server) {
	root.write("hello.txt", "hello");
	Server original = startServer(makeConfig(), files());
	const Server moved = std::move(original);

	BOOST_CHECK(roundTrip(moved.port(), "GET /hello.txt HTTP/1.1\r\nHost: x\r\n\r\n").ends_with("hello"));
}

BOOST_AUTO_TEST_CASE(test_invalid_config) {
	Server::Config noThreads = makeConfig();
	noThreads.threadCount = 0;
	BOOST_CHECK(!Server::start(noThreads));

	Server::Config poolWithoutEventLoop = makeConfig(Server::Model::ThreadPerConnection);
	poolWithoutEventLoop.offloadThreads = 1;
	BOOST_CHECK(!Server::start(poolWithoutEventLoop));
}

BOOST_DATA_TEST_CASE(test_keep_alive, bdata::make(kModels), model) {
	root.write("a.txt", "aaa");
	root.write("b.txt", "bbbb");
	const Server server = startServer(makeConfig(model), files());

	const Client client(server.port());
	client.send("GET /a.txt HTTP/1.1\r\nHost: x\r\n\r\n");
	const std::string first = client.receive();
	BOOST_CHECK(first.starts_with("HTTP/1.1 200 OK"));
	BOOST_CHECK(first.ends_with("aaa"));

	client.send("GET /b.txt HTTP/1.1\r\nHost: x\r\n\r\n");
	BOOST_CHECK(client.receive().ends_with("bbbb"));
}

BOOST_DATA_TEST_CASE(test_pipelining, bdata::make(kModels), model) {
	root.write("a.txt", "aaa");
	root.write("b.txt", "bbbb");
	const Server server = startServer(makeConfig(model), files());

	const Client client(server.port());
	client.send("GET /a.txt HTTP/1.1\r\nHost: x\r\n\r\nGET /b.txt HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n");
	std::string both;
	for (std::string part = client.receive(); !part.empty(); part = client.receive())
		both += part;
	BOOST_CHECK(both.contains("aaaHTTP/1.1 200 OK"));
	BOOST_CHECK(both.ends_with("bbbb"));
}

BOOST_DATA_TEST_CASE(test_connection_close, bdata::make(kModels), model) {
	root.write("a.txt", "aaa");
	const Server server = startServer(makeConfig(model), files());

	const Client client(server.port());
	client.send("GET /a.txt HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n");
	BOOST_CHECK(client.receive().contains("Connection: close"));
	client.checkClosed();
}

BOOST_DATA_TEST_CASE(test_http10_closes, bdata::make(kModels), model) {
	root.write("a.txt", "aaa");
	const Server server = startServer(makeConfig(model), files());

	const Client client(server.port());
	client.send("GET /a.txt HTTP/1.0\r\nHost: x\r\n\r\n");
	BOOST_CHECK(client.receive().contains("Connection: close"));
	client.checkClosed();
}

BOOST_DATA_TEST_CASE(test_keep_alive_disabled, bdata::make(kModels), model) {
	root.write("a.txt", "aaa");

	Server::Config closing = makeConfig(model);
	closing.keepAlive = false;
	const Server server = startServer(closing, files());

	const Client client(server.port());
	client.send("GET /a.txt HTTP/1.1\r\nHost: x\r\n\r\n");
	BOOST_CHECK(client.receive().contains("Connection: close"));
	client.checkClosed();
}

BOOST_DATA_TEST_CASE(test_rejection_logged, bdata::make(kModels), model) {
	const std::filesystem::path logPath = root.path() / "access.log";

	Router router;
	router.use(std::make_shared<AccessLog>(AccessLog::Config{ .path = logPath, .flushBytes = 0 }));

	{ // Destroying the server flushes the log
		const Server server = startServer(makeConfig(model), router);
		BOOST_CHECK(roundTrip(server.port(), "BOGUS / HTTP/1.1\r\nHost: x\r\n\r\n").starts_with("HTTP/1.1 400"));
	}

	const std::vector<std::string> logged = lines(logPath);
	BOOST_REQUIRE_EQUAL(logged.size(), 1U);
	BOOST_CHECK(logged[0].contains(" 400 "));
	BOOST_CHECK(logged[0].contains("\"-\""));
}

BOOST_DATA_TEST_CASE(test_shutdown_skips_idle, bdata::make(kModels), model) {
	root.write("a.txt", "aaa");
	std::optional<Server> server = startServer(makeConfig(model), files());

	const Client silent(server->port());
	const Client keptAlive(server->port());
	keptAlive.send("GET /a.txt HTTP/1.1\r\nHost: x\r\n\r\n");
	BOOST_CHECK(keptAlive.receive().ends_with("aaa"));

	const auto start = std::chrono::steady_clock::now();
	server.reset();
	BOOST_CHECK_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(2)); // idleTimeout is 10s
}

BOOST_AUTO_TEST_CASE(test_idle_timeout) {
	Server::Config idle = makeConfig(Server::Model::EventLoop);
	idle.idleTimeout = std::chrono::seconds(1);
	const Server server = startServer(idle);

	Client(server.port()).checkClosed();
}

BOOST_AUTO_TEST_SUITE_END()
