#pragma once

#include "CompletionQueue.h"
#include "LoopContext.h"
#include "Poller.h"
#include "RequestReader.h"
#include "SocketIo.h"
#include "ThreadPool.h"
#include "UniqueFd.h"
#include "ou/http/Request.h"
#include "ou/http/Response.h"
#include "ou/http/Task.h"

#include <array>
#include <chrono>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <optional>
#include <stop_token>
#include <string>
#include <unordered_map>
#include <utility>

#include <netinet/in.h>

namespace ou::http {

class EventLoop {
public:
	explicit EventLoop(LoopContext context);

	// Returns within one poll timeout of a stop request
	void run(const std::stop_token &stop);

	// The loop running on this thread, or null
	[[nodiscard]] static EventLoop *current() noexcept;

	// These resume the current request's coroutine later, unless the request has ended by then
	void resumeAt(std::chrono::steady_clock::time_point deadline, std::coroutine_handle<> coroutine);
	void offload(std::function<void()> work, std::coroutine_handle<> coroutine);

	[[nodiscard]] bool hasPool() const noexcept { return context_.pool != nullptr; }

private:
	enum class State : uint8_t { Handshaking, Reading, Suspended, Writing };

	struct Connection {
		Connection(UniqueFd socket, const sockaddr_in &clientAddr, size_t maxRequestBytes)
				: fd(std::move(socket)), clientAddr(clientAddr), reader(maxRequestBytes), lastActivity(std::chrono::steady_clock::now()) {}

		UniqueFd fd;
		sockaddr_in clientAddr{};
		RequestReader reader;
		std::chrono::steady_clock::time_point lastActivity;
		State state = State::Handshaking;
		std::optional<Interest> interest = Interest::Read; // Null while out of the poller
		std::string out;
		size_t written = 0;
		bool keepAlive = false;

		// Declared before task, which may hold a reference to it
		Request request;
		std::optional<Task<Response>> task;
		uint64_t generation = 0;
	};

	using Connections = std::unordered_map<int, Connection>;

	void acceptConnections();

	void serve(Connections::iterator connection);
	[[nodiscard]] bool drive(Connection &connection);
	[[nodiscard]] bool nextRequest(Connection &connection, RequestReader::Status status);
	void startHandler(Connection &connection);
	static void respond(Connection &connection, const Response &response);
	std::expected<void, IoError> flush(Connection &connection);
	[[nodiscard]] bool waitOn(Connection &connection, Interest interest);
	[[nodiscard]] bool waitOn(Connection &connection, IoError error);

	void resume(const Resumption &resumption);
	void runTimers();
	void runCompletions();
	[[nodiscard]] std::chrono::milliseconds pollTimeout() const;

	Connections::iterator close(Connections::iterator connection);
	void closeIdle();

	void pauseAccepting();
	void resumeAccepting();

	LoopContext context_;

	Poller poller_;
	CompletionQueue completions_{ poller_ };
	std::multimap<std::chrono::steady_clock::time_point, Resumption> timers_;
	Connections connections_;
	std::optional<std::chrono::steady_clock::time_point> acceptPausedUntil_;
	uint64_t nextGeneration_ = 0;
	// Tags resumptions requested while a handler runs; fd is -1 otherwise
	RequestId currentRequest_;
	std::array<char, RequestReader::kChunkBytes> scratch_{};
};

} // namespace ou::http
