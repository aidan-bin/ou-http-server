#pragma once

#include "LoopContext.h"
#include "RequestReader.h"
#include "SocketIo.h"
#include "UniqueFd.h"

#include <stop_token>

#include <netinet/in.h>

namespace ou::http {

// Serves one connection at a time until it closes, so threadCount caps concurrent clients
class BlockingLoop {
public:
	explicit BlockingLoop(LoopContext context);

	// Returns within one accept poll timeout of a stop request
	void run(const std::stop_token &stop);

private:
	// Polls rather than blocking in accept() so the worker notices a stop request; empty on timeout or error
	[[nodiscard]] UniqueFd acceptOne(sockaddr_in &clientAddr) const;

	// Never throws, and never closes the socket
	void handleConnection(int clientSocket, const sockaddr_in &clientAddr, const std::stop_token &stop) const;

	// Reads until a request is complete, unacceptable, or the peer stops sending
	[[nodiscard]] RequestReader::Status readRequest(int clientSocket, RequestReader &reader) const;

	LoopContext context_;
};

} // namespace ou::http
