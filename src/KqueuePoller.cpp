#include "Poller.h"

#if defined(__APPLE__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)

#include <algorithm>
#include <array>
#include <cerrno>
#include <span>

#include <sys/event.h>
#include <sys/time.h>

namespace ou::http {

namespace {

	// EVFILT_USER idents don't share a namespace with fds
	constexpr uintptr_t kWakeIdent = 0;

	bool sChange(int queue, uintptr_t ident, int16_t filter, uint16_t flags, uint32_t fflags = 0) {
		struct kevent change{};
		EV_SET(&change, ident, filter, flags, fflags, 0, nullptr);
		return kevent(queue, &change, 1, nullptr, 0, nullptr) == 0;
	}

} // namespace

// EV_CLEAR resets the wake trigger once reported
Poller::Poller() : queue_(kqueue()), valid_(queue_.valid() && sChange(queue_.get(), kWakeIdent, EVFILT_USER, EV_ADD | EV_CLEAR)) {}

bool Poller::add(int fd, Interest interest) {
	const auto ident = static_cast<uintptr_t>(fd);
	const bool read = interest == Interest::Read;
	return sChange(queue_.get(), ident, EVFILT_READ, EV_ADD | (read ? EV_ENABLE : EV_DISABLE))
	       && sChange(queue_.get(), ident, EVFILT_WRITE, EV_ADD | (read ? EV_DISABLE : EV_ENABLE));
}

// EV_ADD on an existing filter updates it
bool Poller::modify(int fd, Interest interest) { return add(fd, interest); }

void Poller::remove(int fd) {
	const auto ident = static_cast<uintptr_t>(fd);
	(void)sChange(queue_.get(), ident, EVFILT_READ, EV_DELETE);
	(void)sChange(queue_.get(), ident, EVFILT_WRITE, EV_DELETE);
}

void Poller::wake() { (void)sChange(queue_.get(), kWakeIdent, EVFILT_USER, 0, NOTE_TRIGGER); }

std::span<const int> Poller::wait(std::chrono::milliseconds timeout) {
	const timespec deadline{ .tv_sec = static_cast<time_t>(timeout.count() / 1000),
		                       .tv_nsec = static_cast<long>(timeout.count() % 1000) * 1000000 };
	std::array<struct kevent, kMaxEvents> events{};

	int count = 0;
	while ((count = kevent(queue_.get(), nullptr, 0, events.data(), static_cast<int>(events.size()), &deadline)) < 0 && errno == EINTR) {
	}

	ready_.clear();
	for (const struct kevent &event : std::span(events).first(static_cast<size_t>(std::max(count, 0)))) {
		const int fd = event.filter == EVFILT_USER ? kWake : static_cast<int>(event.ident);
		// Read and write filters arrive as separate events, so merge them to report each fd once like epoll
		if (!std::ranges::contains(ready_, fd))
			ready_.push_back(fd);
	}
	return ready_;
}

} // namespace ou::http

#endif
