#pragma once

// Minimal WAV reader/writer for the offline tools: PCM 16/24/32 and float 32, any channel count.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace wav {

struct Audio {
	int sample_rate = 48000;
	int channels = 1;
	std::vector<std::vector<float>> data; // planar
	size_t frames() const { return data.empty() ? 0 : data[0].size(); }
};

inline bool read(const std::string &path, Audio &out, std::string &err)
{
	FILE *f = std::fopen(path.c_str(), "rb");
	if (!f) {
		err = "cannot open " + path;
		return false;
	}
	std::vector<uint8_t> bytes;
	uint8_t buf[65536];
	size_t n;
	while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0)
		bytes.insert(bytes.end(), buf, buf + n);
	std::fclose(f);

	auto u16 = [&](size_t o) {
		return uint16_t(bytes[o] | bytes[o + 1] << 8);
	};
	auto u32 = [&](size_t o) {
		return uint32_t(bytes[o] | bytes[o + 1] << 8 | bytes[o + 2] << 16 | bytes[o + 3] << 24);
	};

	if (bytes.size() < 12 || std::memcmp(bytes.data(), "RIFF", 4) || std::memcmp(bytes.data() + 8, "WAVE", 4)) {
		err = "not a WAV file";
		return false;
	}
	int format = 0, bits = 0;
	size_t pos = 12, data_pos = 0, data_size = 0;
	while (pos + 8 <= bytes.size()) {
		const uint32_t size = u32(pos + 4);
		if (!std::memcmp(bytes.data() + pos, "fmt ", 4)) {
			format = u16(pos + 8);
			out.channels = u16(pos + 10);
			out.sample_rate = int(u32(pos + 12));
			bits = u16(pos + 22);
			if (format == 0xFFFE && size >= 40)
				format = u16(pos + 32); // WAVE_FORMAT_EXTENSIBLE: subformat GUID starts with the tag
		} else if (!std::memcmp(bytes.data() + pos, "data", 4)) {
			data_pos = pos + 8;
			data_size = std::min<size_t>(size, bytes.size() - data_pos);
			break;
		}
		pos += 8 + size + (size & 1);
	}
	if (!data_pos || out.channels < 1) {
		err = "no data chunk";
		return false;
	}
	const int bps = bits / 8;
	if (!((format == 1 && (bits == 16 || bits == 24 || bits == 32)) || (format == 3 && bits == 32))) {
		err = "unsupported format " + std::to_string(format) + "/" + std::to_string(bits);
		return false;
	}
	const size_t frames = data_size / (size_t(bps) * out.channels);
	out.data.assign(out.channels, std::vector<float>(frames));
	for (size_t i = 0; i < frames; ++i) {
		for (int c = 0; c < out.channels; ++c) {
			const size_t o = data_pos + (i * out.channels + c) * bps;
			float v = 0;
			if (format == 3) {
				uint32_t u = u32(o);
				std::memcpy(&v, &u, 4);
			} else if (bits == 16) {
				v = int16_t(u16(o)) / 32768.0f;
			} else if (bits == 24) {
				int32_t s = int32_t(bytes[o] << 8 | bytes[o + 1] << 16 | bytes[o + 2] << 24) >> 8;
				v = s / 8388608.0f;
			} else {
				v = int32_t(u32(o)) / 2147483648.0f;
			}
			out.data[c][i] = v;
		}
	}
	return true;
}

// Writes float 32
inline bool write(const std::string &path, const Audio &a)
{
	FILE *f = std::fopen(path.c_str(), "wb");
	if (!f)
		return false;
	const uint32_t frames = uint32_t(a.frames());
	const uint32_t data_size = frames * a.channels * 4;
	auto w32 = [&](uint32_t v) {
		std::fwrite(&v, 4, 1, f);
	};
	auto w16 = [&](uint16_t v) {
		std::fwrite(&v, 2, 1, f);
	};
	std::fwrite("RIFF", 1, 4, f);
	w32(36 + data_size);
	std::fwrite("WAVEfmt ", 1, 8, f);
	w32(16);
	w16(3);
	w16(uint16_t(a.channels));
	w32(uint32_t(a.sample_rate));
	w32(uint32_t(a.sample_rate * a.channels * 4));
	w16(uint16_t(a.channels * 4));
	w16(32);
	std::fwrite("data", 1, 4, f);
	w32(data_size);
	for (uint32_t i = 0; i < frames; ++i)
		for (int c = 0; c < a.channels; ++c)
			std::fwrite(&a.data[c][i], 4, 1, f);
	std::fclose(f);
	return true;
}

} // namespace wav
