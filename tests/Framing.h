#pragma once

#include "RequestBuffer.h"
#include "ou/http/Request.h"

#include <cstddef>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

namespace ou::test {

inline constexpr size_t kFramingMaxBytes = 1024;

struct Framed {
	http::Method method{};
	std::string path;
	std::string query;
	std::string body;

	bool operator==(const Framed &) const = default;
};

inline std::ostream &operator<<(std::ostream &os, const Framed &framed) {
	return os << http::methodToString(framed.method) << ' ' << framed.path << '?' << framed.query << ' ' << framed.body;
}

struct Framing {
	std::vector<Framed> requests;
	int error = 0; // 0 if the stream ended cleanly

	bool operator==(const Framing &) const = default;
};

// Feeds the stream to a RequestBuffer in reads of chunkBytes, then ends the input
inline Framing frame(std::string_view stream, size_t chunkBytes) {
	using Status = http::RequestBuffer::Status;
	http::RequestBuffer buffer(kFramingMaxBytes);
	Framing framing;

	for (size_t offset = 0;; offset += chunkBytes) {
		const bool more = offset < stream.size();
		Status status = more ? buffer.feed(stream.substr(offset, chunkBytes)) : buffer.eof();
		for (; status == Status::Ready; status = buffer.finish()) {
			const http::Request &request = buffer.request();
			framing.requests.push_back({ request.method, std::string(request.path), std::string(request.query), std::string(request.body) });
		}
		if (status == Status::Invalid) {
			framing.error = buffer.error();
			return framing;
		}
		if (!more)
			return framing;
	}
}

} // namespace ou::test
