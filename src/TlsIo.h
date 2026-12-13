#pragma once

#include "SocketIo.h"

#include <expected>
#include <filesystem>
#include <memory>
#include <span>
#include <string_view>

#include <openssl/ssl.h>

namespace ou::http {

class TlsIo final : public SocketIo {
public:
	TlsIo(const std::filesystem::path &certPath, const std::filesystem::path &keyPath);

	std::expected<void, IoError> handshake(int fd) final;
	IoResult read(int fd, std::span<char> buffer) final;
	IoResult write(int fd, std::string_view data) final;
	bool pending(int fd) final;
	void endSession(int fd) final;

private:
	std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)> ctx_;
};

} // namespace ou::http
