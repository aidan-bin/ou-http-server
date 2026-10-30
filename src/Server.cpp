#include "ou/http/Server.h"
#include "ServerImpl.h"

#include <expected>
#include <memory>
#include <utility>

namespace ou::http {

Server::Server(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

Server::Server(Server &&) noexcept = default;

Server::~Server() = default;

std::expected<Server, Error> Server::start(const Config &config, Router router) {
	std::expected<std::unique_ptr<Impl>, Error> impl = Impl::start(config, std::move(router));
	if (!impl)
		return std::unexpected(std::move(impl).error());

	return Server(*std::move(impl));
}

uint16_t Server::port() const noexcept { return impl_->port(); }

} // namespace ou::http
