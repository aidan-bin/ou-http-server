#pragma once

#include "ou/http/Method.h"

#include <cstddef>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <netinet/in.h>

namespace ou::http {

struct Request {
	Method method{ Method::GET };
	bool http10 = false;
	std::string path;       // Decoded
	std::string_view query; // Still percent-encoded
	std::vector<std::pair<std::string_view, std::string_view>> headers;
	std::string_view body;

	std::optional<sockaddr_in> clientAddr;

	// Capture groups as offsets into path rather than views, so they survive the Request moving
	std::vector<std::pair<size_t, size_t>> pathParams;
	// A {name} route's group names from group 1, viewing the route, which outlives the request
	std::span<const std::string> pathParamNames;

	// Parses the head up to the blank line. Fails with 505 for an unsupported version, else 400
	[[nodiscard]] static std::expected<Request, int> parse(std::string_view head);

	// Matches name case-insensitively, and the last duplicate wins
	[[nodiscard]] std::optional<std::string_view> header(std::string_view name) const;
	[[nodiscard]] std::optional<size_t> contentLength() const;

	// Group 0 is the whole match
	[[nodiscard]] std::optional<std::string_view> pathParam(size_t index) const;
	[[nodiscard]] std::optional<std::string_view> pathParam(std::string_view name) const;

	// False for Connection: close, or HTTP/1.0 without Connection: keep-alive
	[[nodiscard]] bool wantsKeepAlive() const;
};

} // namespace ou::http
