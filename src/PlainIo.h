#pragma once

#include "SocketIo.h"

#include <cerrno>
#include <cstddef>
#include <expected>
#include <span>
#include <string_view>

#include <sys/socket.h>
#include <unistd.h>

namespace ou::http {

class PlainIo final : public SocketIo {
public:
	std::expected<void, IoError> handshake(int /*fd*/) final { return {}; }

	IoResult read(int fd, std::span<char> buffer) final {
		ssize_t n = 0;
		while ((n = ::read(fd, buffer.data(), buffer.size())) < 0 && errno == EINTR) {
		}
		return result(n, IoError::WantRead);
	}

	IoResult write(int fd, std::string_view data) final {
		ssize_t n = 0;
		while ((n = ::send(fd, data.data(), data.size(), 0)) < 0 && errno == EINTR) {
		}
		return result(n, IoError::WantWrite);
	}

	void endSession(int /*fd*/) final {}

private:
	static IoResult result(ssize_t n, IoError wouldBlock) {
		if (n > 0)
			return static_cast<size_t>(n);
		if (n == 0)
			return std::unexpected(IoError::Closed);
		return std::unexpected(errno == EAGAIN || errno == EWOULDBLOCK ? wouldBlock : IoError::Failed);
	}
};

} // namespace ou::http
