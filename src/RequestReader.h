#pragma once

#include "ou/http/Request.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <variant>

namespace ou::http {

// Accumulates a request across reads
class RequestReader {
public:
	enum class Status : uint8_t { NeedMore, Complete, Rejected };

	static constexpr size_t kChunkBytes = 4096;

	explicit RequestReader(size_t maxRequestBytes) : maxRequestBytes_(maxRequestBytes) {}

	// Appends what was just read and re-evaluates the request's status
	Status consume(std::string_view bytes);

	// The peer stopped sending: a clean close between requests, or a 408 mid-request
	Status endOfInput() noexcept;

	// The status code to answer with; only meaningful after Rejected
	[[nodiscard]] int rejectStatus() const noexcept { return rejectStatus_; }

	// Moves the request out after Complete; its views last until the next consume() or next()
	[[nodiscard]] Request take();

	// Drops the finished request and reports on whatever followed it
	Status next();

private:
	struct Head {
		size_t scanFrom = 0;
	};

	struct Body {
		Request request;
		size_t start;
		size_t end;
	};

	Status reject(int status) noexcept;

	Status parseBuffered();
	[[nodiscard]] std::expected<Request, int> parseHead(size_t bodyStart) const;
	[[nodiscard]] std::expected<Body, int> parseFramedRequest(size_t bodyStart) const;

	size_t maxRequestBytes_;
	std::string raw_;
	std::variant<Head, Body> phase_ = Head{};
	int rejectStatus_ = 400;
};

} // namespace ou::http
