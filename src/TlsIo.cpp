#include "TlsIo.h"

#include <algorithm>
#include <array>
#include <format>
#include <limits>
#include <stdexcept>
#include <unordered_map>

#include <openssl/err.h>

namespace ou::http {

namespace {

	// SSL_read() and SSL_write() take an int length
	constexpr size_t kMaxTransfer = std::numeric_limits<int>::max();

	struct SslFree {
		void operator()(SSL *ssl) const { SSL_free(ssl); }
	};

	// A connection stays on the thread that accepted it, so this needs no lock
	thread_local std::unordered_map<int, std::unique_ptr<SSL, SslFree>> g_sessions;

	SSL *sSession(int fd) {
		const auto session = g_sessions.find(fd);
		return session != g_sessions.end() ? session->second.get() : nullptr;
	}

	IoError sError(SSL *ssl, int result) {
		const int error = SSL_get_error(ssl, result);
		// A stale entry in the thread's error queue would confuse the next SSL_get_error()
		ERR_clear_error();

		switch (error) {
		case SSL_ERROR_WANT_READ:
			return IoError::WantRead;
		case SSL_ERROR_WANT_WRITE:
			return IoError::WantWrite;
		case SSL_ERROR_ZERO_RETURN:
			return IoError::Closed;
		default:
			return IoError::Failed;
		}
	}

} // namespace

TlsIo::TlsIo(const std::filesystem::path &certPath, const std::filesystem::path &keyPath)
		: ctx_(SSL_CTX_new(TLS_server_method()), SSL_CTX_free) {
	// TLS 1.2 is limited to ECDHE with AES-GCM; the TLS 1.3 defaults are all AEAD already
	SSL_CTX *ctx = ctx_.get();
	if (ctx == nullptr || SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION) != 1 || SSL_CTX_set_cipher_list(ctx, "ECDHE+AESGCM") != 1
	    || SSL_CTX_set1_groups_list(ctx, "X25519:prime256v1:secp384r1") != 1
	    || SSL_CTX_use_certificate_file(ctx, certPath.c_str(), SSL_FILETYPE_PEM) <= 0
	    || SSL_CTX_use_PrivateKey_file(ctx, keyPath.c_str(), SSL_FILETYPE_PEM) <= 0) {
		std::array<char, 256> reason{};
		ERR_error_string_n(ERR_get_error(), reason.data(), reason.size());
		throw std::runtime_error(std::format("Failed to initialize SSL ({})", reason.data()));
	}
	SSL_CTX_set_options(ctx, SSL_OP_NO_RENEGOTIATION);
	SSL_CTX_set_mode(ctx, SSL_MODE_RELEASE_BUFFERS);
}

std::expected<void, IoError> TlsIo::handshake(int fd) {
	SSL *ssl = sSession(fd);
	if (ssl == nullptr) {
		ssl = SSL_new(ctx_.get());
		if (ssl == nullptr)
			return std::unexpected(IoError::Failed);
		SSL_set_fd(ssl, fd);
		g_sessions.emplace(fd, ssl);
	}

	const int result = SSL_accept(ssl);
	if (result == 1)
		return {};

	const IoError error = sError(ssl, result);
	if (error != IoError::WantRead && error != IoError::WantWrite)
		g_sessions.erase(fd);
	return std::unexpected(error);
}

IoResult TlsIo::read(int fd, std::span<char> buffer) {
	SSL *ssl = sSession(fd);
	if (ssl == nullptr)
		return std::unexpected(IoError::Failed);

	const int n = SSL_read(ssl, buffer.data(), static_cast<int>(std::min(buffer.size(), kMaxTransfer)));
	if (n > 0)
		return static_cast<size_t>(n);
	return std::unexpected(sError(ssl, n));
}

IoResult TlsIo::write(int fd, std::string_view data) {
	SSL *ssl = sSession(fd);
	if (ssl == nullptr)
		return std::unexpected(IoError::Failed);

	// Without SSL_MODE_ENABLE_PARTIAL_WRITE, each call sends all it was given or nothing
	const int n = SSL_write(ssl, data.data(), static_cast<int>(std::min(data.size(), kMaxTransfer)));
	if (n > 0)
		return static_cast<size_t>(n);
	return std::unexpected(sError(ssl, n));
}

bool TlsIo::pending(int fd) {
	SSL *ssl = sSession(fd);
	return ssl != nullptr && SSL_has_pending(ssl) == 1;
}

void TlsIo::endSession(int fd) {
	const auto session = g_sessions.find(fd);
	if (session == g_sessions.end())
		return;

	SSL_shutdown(session->second.get());
	ERR_clear_error();
	g_sessions.erase(session);
}

} // namespace ou::http
