#pragma once

#include "Dispatcher.h"
#include "LoopContext.h"
#include "SocketIo.h"
#include "Sockets.h"
#include "ThreadPool.h"
#include "UniqueFd.h"
#include "ou/http/Router.h"
#include "ou/http/Server.h"

#include <cstdint>
#include <expected>
#include <memory>
#include <thread>
#include <vector>

namespace ou::http {

class Server::Impl {
public:
	[[nodiscard]] static std::expected<std::unique_ptr<Impl>, Error> start(const Config &config, Router router);

	// Use start(): this takes the resources it has already opened
	Impl(const Config &config, std::unique_ptr<SocketIo> io, Listener listener, Dispatcher dispatcher);
	Impl(const Impl &) = delete;
	Impl &operator=(const Impl &) = delete;
	Impl(Impl &&) = delete;
	Impl &operator=(Impl &&) = delete;

	// The pool goes first, while the loops it wakes still exist
	~Impl();

	[[nodiscard]] uint16_t port() const noexcept { return port_; }

private:
	void run(const std::stop_token &stop);

	UniqueFd listenSocket_;
	uint16_t port_;
	std::unique_ptr<SocketIo> io_;
	std::unique_ptr<ThreadPool> pool_; // Event loop only
	Dispatcher dispatcher_;
	Model model_;
	LoopContext context_;
	std::vector<std::jthread> threads_; // Last, so they join before anything they use is destroyed
};

} // namespace ou::http
