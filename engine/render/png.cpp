#include "render/png.hpp"

#include <cstdio>
#include <cstring>
#include <vector>
#include <zlib.h>

namespace ron {

bool write_png_rgba(const std::string& path, int w, int h, const uint8_t* rgba) {
	std::vector<uint8_t> raw;
	raw.reserve(size_t(h) * (size_t(w) * 4 + 1));
	for (int y = 0; y < h; y++) {
		raw.push_back(0);
		raw.insert(raw.end(), rgba + size_t(y) * size_t(w) * 4, rgba + size_t(y + 1) * size_t(w) * 4);
	}
	uLongf zlen = compressBound(uLong(raw.size()));
	std::vector<uint8_t> z(zlen);
	if (compress(z.data(), &zlen, raw.data(), uLong(raw.size())) != Z_OK) return false;
	z.resize(zlen);
	FILE* f = std::fopen(path.c_str(), "wb");
	if (!f) return false;
	auto be32 = [](uint32_t v, uint8_t* o) { o[0] = uint8_t(v >> 24), o[1] = uint8_t(v >> 16), o[2] = uint8_t(v >> 8), o[3] = uint8_t(v); };
	auto chunk = [&](const char* type, const uint8_t* data, size_t n) {
		uint8_t hdr[8];
		be32(uint32_t(n), hdr);
		std::memcpy(hdr + 4, type, 4);
		std::fwrite(hdr, 1, 8, f);
		if (n) std::fwrite(data, 1, n, f);
		uLong crc = crc32(0, hdr + 4, 4);
		if (n) crc = crc32(crc, data, uInt(n));
		uint8_t c[4];
		be32(uint32_t(crc), c);
		std::fwrite(c, 1, 4, f);
	};
	static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
	std::fwrite(sig, 1, 8, f);
	uint8_t ihdr[13];
	be32(uint32_t(w), ihdr);
	be32(uint32_t(h), ihdr + 4);
	ihdr[8] = 8, ihdr[9] = 6, ihdr[10] = 0, ihdr[11] = 0, ihdr[12] = 0;
	chunk("IHDR", ihdr, 13);
	chunk("IDAT", z.data(), z.size());
	chunk("IEND", nullptr, 0);
	std::fclose(f);
	return true;
}

}  // namespace ron
