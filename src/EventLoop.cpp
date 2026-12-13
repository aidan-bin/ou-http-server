#include "EventLoop.h"
#include "Sockets.h"
#include "ou/http/Logging.h"

#include <algorithm>
#include <expected>
#include <string_view>
#include <system_error>
#include <utility>

namespace ou::http {

namespace {

	thread_local EventLoop *g_currentLoop = nullptr;

} // namespace

EventLoop::EventLoop(LoopContext context) : context_(context) {}

EventLoop *EventLoop::current() noexcept { return g_currentLoop; }

void EventLoop::run(const std::stop_token &stop) {
	if (!poller_.valid()) {
		log::error("Failed to create the event poller");
		return;
	}
	if (!poller_.add(context_.listenSocket, Interest::Read)) {
		log::error("Failed to watch listening socket {}", context_.listenSocket);
		return;
	}

	g_currentLoop = this;
	while (!stop.stop_requested()) {
		for (const int fd : poller_.wait(pollTimeout())) {
			if (fd == Poller::kWake) {
				runCompletions();
			} else if (fd == context_.listenSocket) {
				acceptConnections();
			} else if (const auto connection = connections_.find(fd); connection != connections_.end()) {
				serve(connection);
			}
		}

		runTimers();
		closeIdle();
		resumeAccepting();
	}

	while (!connections_.empty())
		close(connections_.begin());
	g_currentLoop = nullptr;
	poller_.remove(context_.listenSocket);
}

void EventLoop::acceptConnections() {
	while (true) {
		sockaddr_in clientAddr{};
		std::expected<UniqueFd, std::error_code> client = acceptClient(context_.listenSocket, clientAddr);
		if (!client) {
			log::warn("Failed to accept connection: {}", client.error().message());
			pauseAccepting();
			return;
		}
		if (!client->valid())
			return;

		const int fd = client->get();
		if (!setNonBlocking(fd, true) || !poller_.add(fd, Interest::Read)) {
			log::warn("Failed to set up connection from {}", addressToString(clientAddr));
			continue;
		}

		// A TLS client waits for the server's handshake reply, so don't wait for it to send first
		serve(connections_.try_emplace(fd, std::move(*client), clientAddr, context_.maxRequestBytes).first);
	}
}

void EventLoop::serve(Connections::iterator connection) {
	connection->second.lastActivity = std::chrono::steady_clock::now();

	bool keepOpen = false;
	try {
		keepOpen = drive(connection->second);
	} catch (const std::exception &e) {
		log::error("Unhandled exception while serving client: {}", e.what());
	} catch (...) {
		log::error("Unhandled exception of unknown type while serving client");
	}

	if (!keepOpen)
		close(connection);
}

// Runs the connection until it has to wait on the socket or its handler; false means close it
bool EventLoop::drive(Connection &connection) {
	const int fd = connection.fd.get();

	while (true) {
		switch (connection.state) {
		case State::Handshaking:
			if (const auto done = context_.io.handshake(fd); !done)
				return waitOn(connection, done.error());
			connection.state = State::Reading;
			break;

		case State::Reading: {
			const IoResult n = context_.io.read(fd, scratch_);
			if (!n)
				return waitOn(connection, n.error());
			if (!nextRequest(connection, connection.reader.consume({ scratch_.data(), *n })))
				return waitOn(connection, Interest::Read);
			break;
		}

		case State::Suspended:
			if (!connection.task || !connection.task->done())
				return true;
			respond(connection, connection.task->result());
			connection.task.reset();
			break;

		case State::Writing:
			if (const auto sent = flush(connection); !sent)
				return waitOn(connection, sent.error());
			if (!connection.keepAlive)
				return false;
			if (!nextRequest(connection, connection.reader.next()))
				return waitOn(connection, Interest::Read);
			break;
		}
	}
}

// False when the next request needs more bytes from the socket
bool EventLoop::nextRequest(Connection &connection, RequestReader::Status status) {
	switch (status) {
	case RequestReader::Status::NeedMore:
		connection.state = State::Reading;
		// TLS may already hold decrypted bytes, which the poller won't report
		return context_.io.pending(connection.fd.get());
	case RequestReader::Status::Rejected:
		respond(connection, context_.dispatcher.reject(connection.reader.rejectStatus(), connection.clientAddr));
		return true;
	case RequestReader::Status::Complete:
		startHandler(connection);
		return true;
	}
	std::unreachable();
}

void EventLoop::startHandler(Connection &connection) {
	connection.request = connection.reader.take();
	connection.generation = nextGeneration_++;

	currentRequest_ = { .fd = connection.fd.get(), .generation = connection.generation };
	Task<Response> task = context_.dispatcher.serve(connection.request, connection.clientAddr);
	currentRequest_ = {};

	if (task.done()) {
		respond(connection, task.result());
		return;
	}

	// Level-triggered, so pipelined bytes or a hangup would keep waking the loop until the handler finishes
	poller_.remove(connection.fd.get());
	connection.interest.reset();
	connection.state = State::Suspended;
	connection.task.emplace(std::move(task));
}

void EventLoop::respond(Connection &connection, const Response &response) {
	connection.out = response.serialize();
	connection.written = 0;
	connection.keepAlive = response.keepAlive;
	connection.state = State::Writing;
}

std::expected<void, IoError> EventLoop::flush(Connection &connection) {
	while (connection.written < connection.out.size()) {
		const IoResult n = context_.io.write(connection.fd.get(), std::string_view(connection.out).substr(connection.written));
		if (!n)
			return std::unexpected(n.error());
		connection.written += *n;
	}
	return {};
}

bool EventLoop::waitOn(Connection &connection, Interest interest) {
	if (connection.interest == interest)
		return true;
	const bool watched = connection.interest ? poller_.modify(connection.fd.get(), interest) : poller_.add(connection.fd.get(), interest);
	connection.interest = interest;
	return watched;
}

bool EventLoop::waitOn(Connection &connection, IoError error) {
	if (error == IoError::WantRead)
		return waitOn(connection, Interest::Read);
	if (error == IoError::WantWrite)
		return waitOn(connection, Interest::Write);
	return false;
}

void EventLoop::resumeAt(std::chrono::steady_clock::time_point deadline, std::coroutine_handle<> coroutine) {
	timers_.emplace(deadline, Resumption{ .request = currentRequest_, .coroutine = coroutine });
}

void EventLoop::offload(std::function<void()> work, std::coroutine_handle<> coroutine) {
	context_.pool->submit([this, work = std::move(work), resumption = Resumption{ .request = currentRequest_, .coroutine = coroutine }] {
		work();
		completions_.push(resumption);
	});
}

void EventLoop::resume(const Resumption &resumption) {
	// The connection may be gone, its fd reused, or already past this request
	const auto connection = connections_.find(resumption.request.fd);
	if (connection == connections_.end() || connection->second.state != State::Suspended
	    || connection->second.generation != resumption.request.generation)
		return;

	currentRequest_ = resumption.request;
	resumption.coroutine.resume();
	currentRequest_ = {};
	serve(connection);
}

void EventLoop::runTimers() {
	const auto now = std::chrono::steady_clock::now();
	while (!timers_.empty() && timers_.begin()->first <= now) {
		const Resumption due = timers_.begin()->second;
		timers_.erase(timers_.begin());
		resume(due);
	}
}

void EventLoop::runCompletions() {
	for (const Resumption &finished : completions_.takeAll())
		resume(finished);
}

std::chrono::milliseconds EventLoop::pollTimeout() const {
	if (timers_.empty())
		return kPollTimeout;
	const auto untilDue = std::chrono::ceil<std::chrono::milliseconds>(timers_.begin()->first - std::chrono::steady_clock::now());
	return std::clamp(untilDue, std::chrono::milliseconds(0), kPollTimeout);
}

EventLoop::Connections::iterator EventLoop::close(Connections::iterator connection) {
	const int fd = connection->second.fd.get();
	poller_.remove(fd);
	context_.io.endSession(fd);
	return connections_.erase(connection);
}

void EventLoop::closeIdle() {
	// TODO: linear scan every wakeup; a timer wheel if connection counts make it show up
	const auto now = std::chrono::steady_clock::now();
	for (auto connection = connections_.begin(); connection != connections_.end();) {
		Connection &c = connection->second;
		if (c.state == State::Suspended || now - c.lastActivity < context_.idleTimeout) {
			++connection;
			continue;
		}
		if (c.reader.endOfInput() == RequestReader::Status::Rejected)
			log::warn("Closing idle connection from {}", addressToString(c.clientAddr));
		connection = close(connection);
	}
}

void EventLoop::pauseAccepting() {
	poller_.remove(context_.listenSocket);
	acceptPausedUntil_ = std::chrono::steady_clock::now() + kAcceptRetryDelay;
}

void EventLoop::resumeAccepting() {
	if (!acceptPausedUntil_ || std::chrono::steady_clock::now() < *acceptPausedUntil_)
		return;
	if (poller_.add(context_.listenSocket, Interest::Read))
		acceptPausedUntil_.reset();
}

} // namespace ou::http
