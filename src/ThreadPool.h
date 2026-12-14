#pragma once

#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <stop_token>
#include <thread>
#include <vector>

namespace ou::http {

class ThreadPool {
public:
	explicit ThreadPool(unsigned threadCount);
	ThreadPool(const ThreadPool &) = delete;
	ThreadPool &operator=(const ThreadPool &) = delete;
	ThreadPool(ThreadPool &&) = delete;
	ThreadPool &operator=(ThreadPool &&) = delete;
	~ThreadPool();

	// Queues job for a pool thread, or drops it after stop()
	void submit(std::function<void()> job);

	// Discards queued jobs, lets running ones finish, and joins. Later calls do nothing
	void stop();

private:
	void work(const std::stop_token &stop);

	std::mutex mutex_;
	bool stopped_ = false;
	std::condition_variable_any ready_;
	std::deque<std::function<void()>> jobs_;
	std::vector<std::jthread> threads_;
};

} // namespace ou::http
