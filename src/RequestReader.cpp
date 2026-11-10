#include "RequestReader.h"

#include <algorithm>
#include <expected>
#include <optional>
#include <utility>

namespace ou::http {

namespace {

	constexpr std::string_view kHeaderTerminator = "\r\n\r\n";

} // namespace

RequestReader::Status RequestReader::reject(int status) noexcept {
	rejectStatus_ = status;
	return Status::Rejected;
}

RequestReader::Status RequestReader::consume(std::string_view bytes) {
	const size_t capacity = raw_.capacity();
	raw_.append(bytes);

	// Re-point the request's views if the append reallocated
	if (auto *body = std::get_if<Body>(&phase_); body != nullptr && raw_.capacity() != capacity)
		body->request = *parseHead(body->start);

	return parseBuffered();
}

RequestReader::Status RequestReader::endOfInput() noexcept { return raw_.empty() ? Status::NeedMore : reject(408); }

RequestReader::Status RequestReader::next() {
	// Keep any pipelined bytes after the finished request and parse them now
	if (const auto *body = std::get_if<Body>(&phase_))
		raw_.erase(0, std::min(body->end, raw_.size()));
	phase_ = Head{};

	return parseBuffered();
}

RequestReader::Status RequestReader::parseBuffered() {
	if (raw_.empty())
		return Status::NeedMore;

	if (raw_.size() > maxRequestBytes_)
		return reject(413);

	if (auto *head = std::get_if<Head>(&phase_)) {
		const size_t headerEnd = raw_.find(kHeaderTerminator, head->scanFrom);
		if (headerEnd == std::string::npos) {
			head->scanFrom = raw_.size() - std::min(raw_.size(), kHeaderTerminator.size() - 1);
			return Status::NeedMore;
		}
		const size_t bodyStart = headerEnd + kHeaderTerminator.size();

		std::expected<Body, int> body = parseFramedRequest(bodyStart);
		if (!body)
			return reject(body.error());
		phase_ = std::move(*body);
	}

	return raw_.size() < std::get<Body>(phase_).end ? Status::NeedMore : Status::Complete;
}

std::expected<RequestReader::Body, int> RequestReader::parseFramedRequest(size_t bodyStart) const {
	std::expected<Request, int> request = parseHead(bodyStart);
	if (!request)
		return std::unexpected(request.error());

	// TE with CL is a smuggling vector (RFC 9112 6.1); chunked isn't implemented
	if (request->header("Transfer-Encoding"))
		return std::unexpected(request->header("Content-Length") ? 400 : 501);

	const std::optional<size_t> contentLength = request->contentLength();
	if (!contentLength && request->header("Content-Length"))
		return std::unexpected(400);

	if (contentLength.value_or(0) > maxRequestBytes_ - bodyStart)
		return std::unexpected(413);
	return Body{ .request = std::move(*request), .start = bodyStart, .end = bodyStart + contentLength.value_or(0) };
}

std::expected<Request, int> RequestReader::parseHead(size_t bodyStart) const {
	return Request::parse(std::string_view(raw_).substr(0, bodyStart - kHeaderTerminator.size()));
}

Request RequestReader::take() {
	auto *body = std::get_if<Body>(&phase_);
	if (body == nullptr)
		return {};

	// Whatever follows the body (given by Content-Length) stays in raw_ for next()
	body->request.body = std::string_view(raw_).substr(body->start, body->end - body->start);

	return std::move(body->request);
}

} // namespace ou::http
