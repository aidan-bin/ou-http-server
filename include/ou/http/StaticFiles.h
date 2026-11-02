#pragma once

#include "ou/http/Error.h"
#include "ou/http/Request.h"
#include "ou/http/Response.h"

#include <cstddef>
#include <expected>
#include <filesystem>
#include <memory>
#include <utility>

namespace ou::http {

// Serves files under a directory
class StaticFiles {
public:
	struct Config {
		std::filesystem::path directory;
		bool enableDirectoryIndexing = false;

		// Total bytes of files loaded into memory at creation, which then ignore changes on disk; 0 disables
		size_t preloadBytes = 0;

		// Skips resolving symlinks on each disk request; ".." is still rejected, but a symlink inside can point anywhere
		bool skipSymlinkCheck = false;
	};

	// Fails if directory is not a directory
	[[nodiscard]] static std::expected<StaticFiles, Error> create(Config config);

	// Serves the file the path names, a listing of the directory it names, or an error status
	[[nodiscard]] Response operator()(const Request &request) const;

private:
	struct State;

	explicit StaticFiles(std::shared_ptr<const State> state) : state_(std::move(state)) {}

	std::shared_ptr<const State> state_;
};

} // namespace ou::http
