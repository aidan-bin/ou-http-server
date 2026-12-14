#pragma once

#include <format>
#include <string>
#include <system_error>

namespace ou::http {

struct Error {
	std::string step;
	std::error_code code; // Empty if no errno applies, in which case step says what went wrong

	[[nodiscard]] std::string message() const {
		return code ? std::format("Failed to {}: {}", step, code.message()) : std::format("Failed to {}", step);
	}
};

} // namespace ou::http
