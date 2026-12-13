#pragma once

#include "RequestBuffer.h"
#include "ou/http/Request.h"
#include "ou/http/Response.h"

#include <cstddef>
#include <format>
#include <string>
#include <string_view>
#include <vector>

namespace ou::test {

using http::Request;
using http::RequestBuffer;

inline constexpr size_t kReadStreamMaxBytes = 1024;

// Feeds the stream to a RequestBuffer in chunkSize reads; one event per request or rejection
inline std::vector<std::string> readStream(std::string_view stream, size_t chunkSize) {
	RequestBuffer buffer(kReadStreamMaxBytes);
	std::vector<std::string> events;

	auto drain = [&](RequestBuffer::Status status) {
		while (status == RequestBuffer::Status::Ready) {
			const Request request = buffer.request();
			events.push_back(
					std::format("{} {} {} {} {}", request.method, request.path, request.query, request.header("Host").value_or(""), request.body));
			status = buffer.finish();
		}
		if (status == RequestBuffer::Status::Invalid)
			events.push_back(std::format("reject {}", buffer.error()));
		return status != RequestBuffer::Status::Invalid;
	};

	for (size_t offset = 0; offset < stream.size(); offset += chunkSize) {
		if (!drain(buffer.feed(stream.substr(offset, chunkSize))))
			return events;
	}
	drain(buffer.eof());
	return events;
}

} // namespace ou::test
