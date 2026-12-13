#include "BlockingLoop.h"
#include "Sockets.h"
#include "UniqueFd.h"
#include "ou/http/Logging.h"

#include <array>
#include <cerrno>
#include <exception>
#include <expected>
#include <stop_token>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>

namespace ou::http {

namespace {

	bool sWriteAll(SocketIo &io, int fd, std::string_view data) {
		while (!data.empty()) {
			const IoResult written = io.write(fd, data);
			if (!written)
				return false;
			data.remove_prefix(*written);
		}
		return true;
	}

} // namespace

BlockingLoop::BlockingLoop(LoopContext context) : context_(context) {}

UniqueFd BlockingLoop::acceptOne(sockaddr_in &clientAddr) const {
	pollfd descriptor{ .fd = context_.listenSocket, .events = POLLIN, .revents = 0 };

	const int ready = ::poll(&descriptor, 1, static_cast<int>(kPollTimeout.count()));
	if (ready == 0)
		return {};

	if (ready < 0) {
		if (errno != EINTR)
			std::this_thread::sleep_for(kAcceptRetryDelay);
		return {};
	}

	std::expected<UniqueFd, std::error_code> client = acceptClient(context_.listenSocket, clientAddr);
	if (!client) {
		log::warn("Failed to accept connection: {}", client.error().message());
		std::this_thread::sleep_for(kAcceptRetryDelay);
		return {};
	}

	// macOS/BSD accept() copies O_NONBLOCK from the listener; this model needs blocking reads that time out
	(void)setNonBlocking(client->get(), false);
	return std::move(*client);
}

void BlockingLoop::run(const std::stop_token &stop) {
	while (!stop.stop_requested()) {
		sockaddr_in clientAddr{};

		const UniqueFd clientSocket = acceptOne(clientAddr);
		if (!clientSocket)
			continue;

		try {
			handleConnection(clientSocket.get(), clientAddr, stop);
		} catch (const std::exception &e) {
			log::error("Unhandled exception while serving client: {}", e.what());
		} catch (...) {
			log::error("Unhandled exception of unknown type while serving client");
		}

		context_.io.endSession(clientSocket.get());
	}
}

void BlockingLoop::handleConnection(int clientSocket, const sockaddr_in &clientAddr, const std::stop_token &stop) const {
	// Bounds every blocking read and write (a stalled peer releases this thread after idleTimeout)
	const timeval timeout{ .tv_sec = static_cast<time_t>(context_.idleTimeout.count()), .tv_usec = 0 };
	(void)setsockopt(clientSocket, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
	(void)setsockopt(clientSocket, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));

	const std::stop_callback unblock(stop, [clientSocket] { (void)::shutdown(clientSocket, SHUT_RD); });

	if (!context_.io.handshake(clientSocket))
		return;

	RequestReader reader(context_.maxRequestBytes);

	while (!stop.stop_requested()) {
		Response response;
		switch (readRequest(clientSocket, reader)) {
			using enum RequestReader::Status;
		case NeedMore:
			// The peer went away with nothing to answer
			return;
		case Rejected:
			response = context_.dispatcher.reject(reader.rejectStatus(), clientAddr);
			break;
		case Complete: {
			Request request = reader.take();
			response = context_.dispatcher.serve(request, clientAddr).result();
			break;
		}
		}

		if (!sWriteAll(context_.io, clientSocket, response.serialize()))
			return;

		if (!response.keepAlive)
			return;
	}
}

RequestReader::Status BlockingLoop::readRequest(int clientSocket, RequestReader &reader) const {
	std::array<char, RequestReader::kChunkBytes> chunk{};

	RequestReader::Status status = reader.next();

	while (status == RequestReader::Status::NeedMore) {
		const IoResult n = context_.io.read(clientSocket, chunk);
		// WantRead on a blocking socket means SO_RCVTIMEO expired
		if (!n)
			return n.error() == IoError::WantRead ? reader.endOfInput() : RequestReader::Status::NeedMore;

		status = reader.consume({ chunk.data(), *n });
	}

	return status;
}

} // namespace ou::http
