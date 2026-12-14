# ou HTTP Server

[![CI](https://github.com/aidan-bin/ou-http-server/actions/workflows/ci.yml/badge.svg)](https://github.com/aidan-bin/ou-http-server/actions/workflows/ci.yml)

A fast HTTP/1.1 server library in C++23, built on an epoll/kqueue event loop with coroutine handlers and a type-safe routing API:

```cpp
Router router;
router.route("/whoami", get([](Header<"User-Agent"> agent) { return std::move(agent.value); }))
      .route("/sleep", get([](Query<"ms", int> ms) -> Task<std::string> {
          co_await sleepFor(std::chrono::milliseconds(ms.value));
          co_return "OK";
      }));
auto server = Server::start({ .port = 8080 }, std::move(router));
```

Includes TLS, static file serving, and middleware.

## Build and run

Needs Apple clang 16+ or GCC 13+, CMake 3.25+, Ninja, Boost.Test, and OpenSSL.

```
cmake --workflow --preset default         # build and test
./build/default-$(uname)/ou_http_server   # demo on https://localhost:8080 (self-signed, so curl -k)
```

Sanitizer and fuzzer builds run in Docker, e.g. `docker compose run --rm server cmake --workflow --preset asan`.

## Performance

Matches nginx serving a static file:

|                               | req/s   |
|-------------------------------|---------|
| ou-http-server (preloaded)    | 532,117 |
| nginx 1.24 (open_file_cache)  | 421,934 |

Measured with `./bench.py` on an Apple M4 (Linux container, 4 threads, 48 connections).
