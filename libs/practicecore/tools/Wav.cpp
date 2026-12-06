#include "Wav.h"

#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>

namespace wav {

namespace {

uint32_t u32(const unsigned char* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<uint32_t>(p[3]) << 24); }
uint16_t u16(const unsigned char* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }

bool fail(std::string* e, const char* msg) {
    if (e) *e = msg;
    return false;
}

void put32(std::ofstream& f, uint32_t v) {
    const unsigned char b[4] = {static_cast<unsigned char>(v), static_cast<unsigned char>(v >> 8),
                                static_cast<unsigned char>(v >> 16), static_cast<unsigned char>(v >> 24)};
    f.write(reinterpret_cast<const char*>(b), 4);
}
void put16(std::ofstream& f, uint16_t v) {
    const unsigned char b[2] = {static_cast<unsigned char>(v), static_cast<unsigned char>(v >> 8)};
    f.write(reinterpret_cast<const char*>(b), 2);
}

}  // namespace

bool read(const std::string& path, Audio& out, std::string* error) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return fail(error, "cannot open file");
    std::vector<unsigned char> d((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (d.size() < 12 || std::memcmp(d.data(), "RIFF", 4) != 0 || std::memcmp(d.data() + 8, "WAVE", 4) != 0)
        return fail(error, "not a RIFF/WAVE file");
    int format = 0, channels = 0, bits = 0;
    double rate = 0;
    const unsigned char* data = nullptr;
    size_t dataSize = 0;
    size_t pos = 12;
    while (pos + 8 <= d.size()) {
        const unsigned char* c = d.data() + pos;
        size_t size = u32(c + 4);
        const size_t body = pos + 8;
        if (body + size > d.size()) size = d.size() - body;
        if (std::memcmp(c, "fmt ", 4) == 0 && size >= 16) {
            format = u16(c + 8);
            channels = u16(c + 10);
            rate = u32(c + 12);
            bits = u16(c + 22);
            if (format == 0xFFFE && size >= 40) format = u16(c + 8 + 24);  // sub-format GUID's first two bytes
        } else if (std::memcmp(c, "data", 4) == 0) {
            data = d.data() + body;
            dataSize = size;
        }
        pos = body + size + (size & 1);
    }
    if (!data || channels <= 0 || rate <= 0) return fail(error, "missing fmt or data chunk");
    const int bytes = bits / 8;
    if (!((format == 1 && (bits == 16 || bits == 24 || bits == 32)) || (format == 3 && (bits == 32 || bits == 64))))
        return fail(error, "unsupported sample format");
    const size_t frames = dataSize / (static_cast<size_t>(bytes) * channels);
    out.sampleRate = rate;
    out.channels.assign(static_cast<size_t>(channels), std::vector<float>(frames));
    for (size_t i = 0; i < frames; ++i) {
        for (int ch = 0; ch < channels; ++ch) {
            const unsigned char* p = data + (i * channels + ch) * bytes;
            float v = 0.0f;
            if (format == 1) {
                if (bits == 16) v = static_cast<int16_t>(u16(p)) / 32768.0f;
                else if (bits == 24) {
                    int32_t x = p[0] | (p[1] << 8) | (p[2] << 16);
                    if (x & 0x800000) x |= ~0xFFFFFF;
                    v = x / 8388608.0f;
                } else v = static_cast<float>(static_cast<int32_t>(u32(p)) / 2147483648.0);
            } else if (bits == 32) {
                std::memcpy(&v, p, 4);
            } else {
                double x;
                std::memcpy(&x, p, 8);
                v = static_cast<float>(x);
            }
            out.channels[static_cast<size_t>(ch)][i] = v;
        }
    }
    return true;
}

bool write(const std::string& path, const Audio& audio, std::string* error) {
    std::ofstream f(path, std::ios::binary);
    if (!f) return fail(error, "cannot create file");
    const uint16_t ch = static_cast<uint16_t>(audio.channels.size());
    const uint32_t frames = static_cast<uint32_t>(audio.numSamples());
    const uint32_t dataBytes = frames * ch * 4;
    f.write("RIFF", 4);
    put32(f, 36 + dataBytes);
    f.write("WAVEfmt ", 8);
    put32(f, 16);
    put16(f, 3);
    put16(f, ch);
    put32(f, static_cast<uint32_t>(audio.sampleRate));
    put32(f, static_cast<uint32_t>(audio.sampleRate) * ch * 4);
    put16(f, static_cast<uint16_t>(ch * 4));
    put16(f, 32);
    f.write("data", 4);
    put32(f, dataBytes);
    for (uint32_t i = 0; i < frames; ++i)
        for (uint16_t c = 0; c < ch; ++c) {
            const float v = audio.channels[c][i];
            f.write(reinterpret_cast<const char*>(&v), 4);
        }
    return static_cast<bool>(f) || fail(error, "write failed");
}

}  // namespace wav
