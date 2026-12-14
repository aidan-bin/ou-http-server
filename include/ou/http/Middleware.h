#pragma once

#include "ou/http/Request.h"
#include "ou/http/Response.h"

#include <concepts>
#include <memory>
#include <optional>
#include <utility>

namespace ou::http {

class Middleware {
public:
	Middleware() = default;
	Middleware(const Middleware &) = delete;
	Middleware &operator=(const Middleware &) = delete;
	Middleware(Middleware &&) = delete;
	Middleware &operator=(Middleware &&) = delete;
	virtual ~Middleware() = default;

	// Runs before routing and may modify `request`. Returning a response skips routing
	virtual std::optional<Response> before(Request & /*request*/) { return std::nullopt; }

	// Runs after every request, even short-circuited and rejected ones, and may modify the final `response`
	virtual void after(const Request & /*request*/, Response & /*response*/) {}
};

template <std::invocable<Request &> F>
std::shared_ptr<Middleware> before(F hook) {
	class Before final : public Middleware {
	public:
		explicit Before(F hook) : hook_(std::move(hook)) {}
		std::optional<Response> before(Request &request) final { return hook_(request); }

	private:
		F hook_;
	};
	return std::make_shared<Before>(std::move(hook));
}

template <std::invocable<const Request &, Response &> F>
std::shared_ptr<Middleware> after(F hook) {
	class After final : public Middleware {
	public:
		explicit After(F hook) : hook_(std::move(hook)) {}
		void after(const Request &request, Response &response) final { hook_(request, response); }

	private:
		F hook_;
	};
	return std::make_shared<After>(std::move(hook));
}

} // namespace ou::http
