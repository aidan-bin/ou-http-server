#include "Framing.h"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string_view>

using namespace ou::test;

// The first byte picks the read size. Reading N bytes at a time must frame exactly like one whole read
extern "C" int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
	if (size == 0 || size - 1 > kFramingMaxBytes)
		return 0;

	const size_t chunkSize = data[0] + 1;
	const std::string_view stream(reinterpret_cast<const char *>(data + 1), size - 1);

	if (frame(stream, chunkSize) != frame(stream, stream.size()))
		std::abort();
	return 0;
}
