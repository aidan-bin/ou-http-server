#pragma once

#include "ou/http/Request.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>

namespace ou::http {

// Holds a connection's unread bytes and frames them into requests, which view into the buffer
class RequestBuffer {
public:
	enum class Status : uint8_t { Incomplete, Ready, Invalid };

	static constexpr size_t kChunkBytes = 4096;

	explicit RequestBuffer(size_t maxBytes) : maxBytes_(maxBytes) {}

	Status feed(std::string_view bytes);

	// Drops the ready request and frames whatever was pipelined after it
	Status finish();

	// The peer stopped sending: Incomplete between requests, a 408 mid-request
	Status eof() noexcept;

	// Valid after Ready until finish()
	[[nodiscard]] Request &request() noexcept { return request_; }

	// The status to reject with after Invalid
	[[nodiscard]] int error() const noexcept { return error_; }

private:
	Status frame();
	Status invalid(int status) noexcept;
	[[nodiscard]] std::expected<Request, int> parseHead() const;

	size_t maxBytes_;
	std::string bytes_;
	size_t scanFrom_ = 0;
	size_t bodyStart_ = 0; // 0 until the head is parsed
	size_t bodyEnd_ = 0;
	Request request_;
	int error_ = 400;
};

} // namespace ou::http
