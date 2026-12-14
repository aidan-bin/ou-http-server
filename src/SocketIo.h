#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>

namespace ou::http {

enum class IoError : uint8_t { WantRead, WantWrite, Closed, Failed };

using IoResult = std::expected<size_t, IoError>;

// Plain or TLS reads and writes on a client socket. Non-blocking sockets report WantRead/WantWrite
class SocketIo {
public:
	SocketIo() = default;
	SocketIo(const SocketIo &) = delete;
	SocketIo &operator=(const SocketIo &) = delete;
	SocketIo(SocketIo &&) = delete;
	SocketIo &operator=(SocketIo &&) = delete;
	virtual ~SocketIo() = default;

	// Call until it succeeds before the first read
	virtual std::expected<void, IoError> handshake(int fd) = 0;
	virtual IoResult read(int fd, std::span<char> buffer) = 0;
	// May write less than asked
	virtual IoResult write(int fd, std::string_view data) = 0;

	// Bytes already decrypted, which the poller won't report as readable
	[[nodiscard]] virtual bool pending(int /*fd*/) { return false; }

	// Frees per-connection state. The caller still owns and closes the fd
	virtual void endSession(int fd) = 0;
};

} // namespace ou::http
