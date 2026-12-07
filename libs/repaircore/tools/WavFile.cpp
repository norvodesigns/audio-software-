#include "WavFile.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>

namespace repaircore::tools {

namespace {

bool fail(std::string* error, const std::string& msg) {
    if (error) *error = msg;
    return false;
}

std::uint32_t le32(const unsigned char* p) {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}
std::uint16_t le16(const unsigned char* p) { return static_cast<std::uint16_t>(p[0] | (p[1] << 8)); }

void put32(std::ofstream& f, std::uint32_t v) {
    unsigned char b[4] = {static_cast<unsigned char>(v), static_cast<unsigned char>(v >> 8),
                          static_cast<unsigned char>(v >> 16), static_cast<unsigned char>(v >> 24)};
    f.write(reinterpret_cast<const char*>(b), 4);
}
void put16(std::ofstream& f, std::uint16_t v) {
    unsigned char b[2] = {static_cast<unsigned char>(v), static_cast<unsigned char>(v >> 8)};
    f.write(reinterpret_cast<const char*>(b), 2);
}

}  // namespace

std::vector<const float*> AudioData::pointers() const {
    std::vector<const float*> p;
    for (const auto& c : channels) p.push_back(c.data());
    return p;
}

bool readWav(const std::string& path, AudioData& out, std::string* error) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return fail(error, "Cannot open " + path);
    std::vector<unsigned char> data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (data.size() < 12 || std::memcmp(data.data(), "RIFF", 4) != 0 || std::memcmp(data.data() + 8, "WAVE", 4) != 0)
        return fail(error, "Not a RIFF/WAVE file");
    int format = 0, numChannels = 0, bits = 0;
    double rate = 0;
    const unsigned char* pcm = nullptr;
    std::size_t pcmBytes = 0;
    std::size_t pos = 12;
    while (pos + 8 <= data.size()) {
        const unsigned char* chunk = data.data() + pos;
        const std::uint32_t size = le32(chunk + 4);
        const std::size_t body = pos + 8;
        const std::size_t avail = std::min<std::size_t>(size, data.size() - body);
        if (std::memcmp(chunk, "fmt ", 4) == 0 && avail >= 16) {
            format = le16(data.data() + body);
            numChannels = le16(data.data() + body + 2);
            rate = le32(data.data() + body + 4);
            bits = le16(data.data() + body + 14);
            if (format == 0xFFFE && avail >= 26) format = le16(data.data() + body + 24);
        } else if (std::memcmp(chunk, "data", 4) == 0) {
            pcm = data.data() + body;
            pcmBytes = avail;
        }
        pos = body + size + (size & 1);
    }
    if (!pcm || numChannels <= 0 || rate <= 0) return fail(error, "Missing fmt or data chunk");
    const int bytes = bits / 8;
    if (!((format == 1 && (bits == 16 || bits == 24 || bits == 32)) || (format == 3 && (bits == 32 || bits == 64))))
        return fail(error, "Unsupported WAV sample format");
    const std::size_t frames = pcmBytes / static_cast<std::size_t>(bytes * numChannels);
    out.sampleRate = rate;
    out.channels.assign(static_cast<std::size_t>(numChannels), std::vector<float>(frames));
    for (std::size_t i = 0; i < frames; ++i) {
        for (int c = 0; c < numChannels; ++c) {
            const unsigned char* s = pcm + (i * static_cast<std::size_t>(numChannels) + static_cast<std::size_t>(c)) * static_cast<std::size_t>(bytes);
            float v = 0.0f;
            if (format == 1 && bits == 16) v = static_cast<std::int16_t>(le16(s)) / 32768.0f;
            else if (format == 1 && bits == 24) {
                std::int32_t x = s[0] | (s[1] << 8) | (s[2] << 16);
                if (x & 0x800000) x |= ~0xFFFFFF;
                v = static_cast<float>(x / 8388608.0);
            } else if (format == 1 && bits == 32) v = static_cast<float>(static_cast<std::int32_t>(le32(s)) / 2147483648.0);
            else if (format == 3 && bits == 32) { std::uint32_t u = le32(s); std::memcpy(&v, &u, 4); }
            else {
                std::uint64_t u = static_cast<std::uint64_t>(le32(s)) | (static_cast<std::uint64_t>(le32(s + 4)) << 32);
                double d;
                std::memcpy(&d, &u, 8);
                v = static_cast<float>(d);
            }
            out.channels[static_cast<std::size_t>(c)][i] = v;
        }
    }
    return true;
}

bool writeWav(const std::string& path, const AudioData& audio, int bits, std::string* error) {
    if (bits != 32 && bits != 24) return fail(error, "Only 24-bit PCM or 32-bit float output is supported");
    std::ofstream f(path, std::ios::binary);
    if (!f) return fail(error, "Cannot write " + path);
    const auto nch = static_cast<std::uint16_t>(audio.channels.size());
    const std::size_t frames = audio.numSamples();
    const int bytes = bits / 8;
    const std::uint32_t dataBytes = static_cast<std::uint32_t>(frames * nch * static_cast<std::size_t>(bytes));
    f.write("RIFF", 4);
    put32(f, 36 + dataBytes);
    f.write("WAVE", 4);
    f.write("fmt ", 4);
    put32(f, 16);
    put16(f, bits == 32 ? 3 : 1);
    put16(f, nch);
    put32(f, static_cast<std::uint32_t>(audio.sampleRate));
    put32(f, static_cast<std::uint32_t>(audio.sampleRate) * nch * static_cast<std::uint32_t>(bytes));
    put16(f, static_cast<std::uint16_t>(nch * bytes));
    put16(f, static_cast<std::uint16_t>(bits));
    f.write("data", 4);
    put32(f, dataBytes);
    for (std::size_t i = 0; i < frames; ++i) {
        for (std::size_t c = 0; c < nch; ++c) {
            const float v = audio.channels[c][i];
            if (bits == 32) {
                std::uint32_t u;
                std::memcpy(&u, &v, 4);
                put32(f, u);
            } else {
                const double clamped = std::clamp(static_cast<double>(v), -1.0, 1.0 - 1.0 / 8388608.0);
                const std::int32_t x = static_cast<std::int32_t>(std::lround(clamped * 8388608.0));
                const unsigned char b[3] = {static_cast<unsigned char>(x), static_cast<unsigned char>(x >> 8),
                                            static_cast<unsigned char>(x >> 16)};
                f.write(reinterpret_cast<const char*>(b), 3);
            }
        }
    }
    return static_cast<bool>(f);
}

}  // namespace repaircore::tools
