#include "RequestBuffer.h"

#include <algorithm>
#include <optional>
#include <utility>

namespace ou::http {

namespace {

	constexpr std::string_view kHeadEnd = "\r\n\r\n";

} // namespace

RequestBuffer::Status RequestBuffer::feed(std::string_view bytes) {
	const size_t capacity = bytes_.capacity();
	bytes_.append(bytes);

	// A parsed head views the old allocation, so parse it again rather than copy every header
	if (bodyStart_ != 0 && bytes_.capacity() != capacity)
		request_ = *parseHead();

	return frame();
}

RequestBuffer::Status RequestBuffer::finish() {
	bytes_.erase(0, bodyEnd_);
	scanFrom_ = bodyStart_ = bodyEnd_ = 0;
	request_ = {};
	return frame();
}

RequestBuffer::Status RequestBuffer::eof() noexcept { return bytes_.empty() ? Status::Incomplete : invalid(408); }

RequestBuffer::Status RequestBuffer::frame() {
	if (bytes_.empty())
		return Status::Incomplete;
	if (bytes_.size() > maxBytes_)
		return invalid(413);

	if (bodyStart_ == 0) {
		const size_t headEnd = bytes_.find(kHeadEnd, scanFrom_);
		if (headEnd == std::string::npos) {
			scanFrom_ = bytes_.size() - std::min(bytes_.size(), kHeadEnd.size() - 1);
			return Status::Incomplete;
		}
		bodyStart_ = headEnd + kHeadEnd.size();

		std::expected<Request, int> head = parseHead();
		if (!head)
			return invalid(head.error());
		request_ = std::move(*head);

		// TE with CL is a smuggling vector per RFC 9112 6.1, and chunked isn't implemented
		if (request_.header("Transfer-Encoding"))
			return invalid(request_.header("Content-Length") ? 400 : 501);

		const std::optional<size_t> length = request_.contentLength();
		if (!length && request_.header("Content-Length"))
			return invalid(400);
		if (length.value_or(0) > maxBytes_ - bodyStart_)
			return invalid(413);
		bodyEnd_ = bodyStart_ + length.value_or(0);
	}

	if (bytes_.size() < bodyEnd_)
		return Status::Incomplete;
	request_.body = std::string_view(bytes_).substr(bodyStart_, bodyEnd_ - bodyStart_);
	return Status::Ready;
}

RequestBuffer::Status RequestBuffer::invalid(int status) noexcept {
	error_ = status;
	bodyStart_ = bodyEnd_ = 0;
	return Status::Invalid;
}

std::expected<Request, int> RequestBuffer::parseHead() const {
	return Request::parse(std::string_view(bytes_).substr(0, bodyStart_ - kHeadEnd.size()));
}

} // namespace ou::http
