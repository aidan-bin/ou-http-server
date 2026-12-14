#pragma once

#include "UniqueFd.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace ou::http {

enum class Interest : uint8_t { Read, Write };

// Level-triggered epoll or kqueue
class Poller {
public:
	// Reported by wait() after another thread calls wake()
	static constexpr int kWake = -1;

	Poller();

	[[nodiscard]] bool valid() const noexcept { return valid_; }

	bool add(int fd, Interest interest);
	bool modify(int fd, Interest interest);
	void remove(int fd);

	// Callable from any thread. Wakes before the next wait() collapse into one kWake
	void wake();

	// The ready fds, valid until the next call
	[[nodiscard]] std::span<const int> wait(std::chrono::milliseconds timeout);

private:
	static constexpr size_t kMaxEvents = 64;

	UniqueFd queue_;
	UniqueFd wakeFd_; // epoll only
	bool valid_ = false;
	std::vector<int> ready_;
};

} // namespace ou::http
