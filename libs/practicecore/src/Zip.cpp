#include "Zip.h"

#include <array>
#include <cstdint>
#include <cstring>

namespace practicecore::zip {

namespace {

std::uint32_t rd16(std::string_view s, std::size_t p) {
    return static_cast<std::uint32_t>(static_cast<unsigned char>(s[p])) |
           (static_cast<std::uint32_t>(static_cast<unsigned char>(s[p + 1])) << 8);
}
std::uint32_t rd32(std::string_view s, std::size_t p) { return rd16(s, p) | (rd16(s, p + 2) << 16); }

// ---- DEFLATE (after Mark Adler's "puff" reference decoder) ----

struct BitReader {
    std::string_view in;
    std::size_t pos = 0;
    std::uint32_t bitBuf = 0;
    int bitCnt = 0;

    int bits(int need) {
        std::uint32_t val = bitBuf;
        while (bitCnt < need) {
            if (pos >= in.size()) throw 1;
            val |= static_cast<std::uint32_t>(static_cast<unsigned char>(in[pos++])) << bitCnt;
            bitCnt += 8;
        }
        bitBuf = val >> need;
        bitCnt -= need;
        return static_cast<int>(val & ((1u << need) - 1u));
    }
};

struct Huffman {
    std::array<short, 16> count{};
    std::vector<short> symbol;
};

constexpr int kMaxBits = 15;

int buildHuffman(Huffman& h, const short* lengths, int n) {
    h.count.fill(0);
    h.symbol.assign(static_cast<std::size_t>(n), 0);
    for (int s = 0; s < n; ++s) h.count[lengths[s]]++;
    if (h.count[0] == n) return 0;
    int left = 1;
    for (int len = 1; len <= kMaxBits; ++len) {
        left <<= 1;
        left -= h.count[len];
        if (left < 0) return left;
    }
    std::array<short, kMaxBits + 1> offs{};
    for (int len = 1; len < kMaxBits; ++len) offs[len + 1] = static_cast<short>(offs[len] + h.count[len]);
    for (int s = 0; s < n; ++s)
        if (lengths[s] != 0) h.symbol[offs[lengths[s]]++] = static_cast<short>(s);
    return left;
}

int decodeSym(BitReader& br, const Huffman& h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= kMaxBits; ++len) {
        code |= br.bits(1);
        const int count = h.count[len];
        if (code - count < first) return h.symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    throw 2;
}

const short kLenBase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
                            35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
const short kLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
const short kDistBase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129,
                             193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
const short kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

void inflateCodes(BitReader& br, std::string& out, const Huffman& lencode, const Huffman& distcode) {
    for (;;) {
        int sym = decodeSym(br, lencode);
        if (sym < 256) {
            out += static_cast<char>(sym);
        } else if (sym == 256) {
            return;
        } else {
            sym -= 257;
            if (sym >= 29) throw 3;
            const int len = kLenBase[sym] + br.bits(kLenExtra[sym]);
            const int dsym = decodeSym(br, distcode);
            if (dsym >= 30) throw 3;
            const std::size_t dist = static_cast<std::size_t>(kDistBase[dsym] + br.bits(kDistExtra[dsym]));
            if (dist > out.size()) throw 4;
            const std::size_t from = out.size() - dist;
            for (int i = 0; i < len; ++i) out += out[from + static_cast<std::size_t>(i)];
        }
    }
}

void inflateStored(BitReader& br, std::string& out) {
    br.bitBuf = 0;
    br.bitCnt = 0;
    if (br.pos + 4 > br.in.size()) throw 1;
    const std::uint32_t len = rd16(br.in, br.pos);
    const std::uint32_t nlen = rd16(br.in, br.pos + 2);
    br.pos += 4;
    if (len != (~nlen & 0xFFFFu)) throw 5;
    if (br.pos + len > br.in.size()) throw 1;
    out.append(br.in.substr(br.pos, len));
    br.pos += len;
}

void inflateFixed(BitReader& br, std::string& out) {
    static Huffman lencode, distcode;
    static bool built = false;
    if (!built) {
        short lengths[288];
        int s = 0;
        for (; s < 144; ++s) lengths[s] = 8;
        for (; s < 256; ++s) lengths[s] = 9;
        for (; s < 280; ++s) lengths[s] = 7;
        for (; s < 288; ++s) lengths[s] = 8;
        buildHuffman(lencode, lengths, 288);
        for (s = 0; s < 30; ++s) lengths[s] = 5;
        buildHuffman(distcode, lengths, 30);
        built = true;
    }
    inflateCodes(br, out, lencode, distcode);
}

void inflateDynamic(BitReader& br, std::string& out) {
    static const short order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    short lengths[320];
    const int nlen = br.bits(5) + 257;
    const int ndist = br.bits(5) + 1;
    const int ncode = br.bits(4) + 4;
    if (nlen > 286 || ndist > 30) throw 6;
    int index = 0;
    for (; index < ncode; ++index) lengths[order[index]] = static_cast<short>(br.bits(3));
    for (; index < 19; ++index) lengths[order[index]] = 0;
    Huffman lencode, distcode;
    if (buildHuffman(lencode, lengths, 19) != 0) throw 7;
    index = 0;
    while (index < nlen + ndist) {
        int sym = decodeSym(br, lencode);
        if (sym < 16) {
            lengths[index++] = static_cast<short>(sym);
        } else {
            short len = 0;
            int rep;
            if (sym == 16) {
                if (index == 0) throw 8;
                len = lengths[index - 1];
                rep = 3 + br.bits(2);
            } else if (sym == 17) {
                rep = 3 + br.bits(3);
            } else {
                rep = 11 + br.bits(7);
            }
            if (index + rep > nlen + ndist) throw 9;
            while (rep--) lengths[index++] = len;
        }
    }
    if (lengths[256] == 0) throw 10;
    int err = buildHuffman(lencode, lengths, nlen);
    if (err < 0 || (err > 0 && nlen - lencode.count[0] != 1)) throw 11;
    err = buildHuffman(distcode, lengths + nlen, ndist);
    if (err < 0 || (err > 0 && ndist - distcode.count[0] != 1)) throw 12;
    inflateCodes(br, out, lencode, distcode);
}

}  // namespace

bool inflate(std::string_view compressed, std::string& out, std::size_t expectedSize, std::string* error) {
    out.clear();
    if (expectedSize) out.reserve(expectedSize);
    BitReader br;
    br.in = compressed;
    try {
        int last;
        do {
            last = br.bits(1);
            const int type = br.bits(2);
            if (type == 0) inflateStored(br, out);
            else if (type == 1) inflateFixed(br, out);
            else if (type == 2) inflateDynamic(br, out);
            else throw 13;
        } while (!last);
    } catch (int code) {
        if (error) *error = "corrupt deflate stream (code " + std::to_string(code) + ")";
        return false;
    }
    return true;
}

bool listEntries(std::string_view a, std::vector<Entry>& out, std::string* error) {
    out.clear();
    if (a.size() < 22 || rd32(a, 0) != 0x04034b50u) {
        if (error) *error = "not a ZIP archive";
        return false;
    }
    // Find the end-of-central-directory record (it may be followed by a comment).
    std::size_t eocd = std::string_view::npos;
    const std::size_t minPos = a.size() > 22 + 65535 ? a.size() - 22 - 65535 : 0;
    for (std::size_t p = a.size() - 22 + 1; p-- > minPos;) {
        if (rd32(a, p) == 0x06054b50u) {
            eocd = p;
            break;
        }
    }
    if (eocd == std::string_view::npos) {
        if (error) *error = "ZIP end of central directory not found";
        return false;
    }
    const std::uint32_t count = rd16(a, eocd + 10);
    std::size_t p = rd32(a, eocd + 16);
    for (std::uint32_t i = 0; i < count; ++i) {
        if (p + 46 > a.size() || rd32(a, p) != 0x02014b50u) {
            if (error) *error = "corrupt ZIP central directory";
            return false;
        }
        Entry e;
        e.method = static_cast<int>(rd16(a, p + 10));
        e.compressedSize = rd32(a, p + 20);
        e.uncompressedSize = rd32(a, p + 24);
        const std::uint32_t nameLen = rd16(a, p + 28);
        const std::uint32_t extraLen = rd16(a, p + 30);
        const std::uint32_t commentLen = rd16(a, p + 32);
        e.offset = rd32(a, p + 42);
        if (p + 46 + nameLen > a.size()) return false;
        e.name = std::string(a.substr(p + 46, nameLen));
        out.push_back(std::move(e));
        p += 46 + nameLen + extraLen + commentLen;
    }
    return true;
}

bool extract(std::string_view a, const Entry& e, std::string& out, std::string* error) {
    if (e.offset + 30 > a.size() || rd32(a, e.offset) != 0x04034b50u) {
        if (error) *error = "corrupt ZIP local header";
        return false;
    }
    const std::size_t data = e.offset + 30 + rd16(a, e.offset + 26) + rd16(a, e.offset + 28);
    if (data + e.compressedSize > a.size()) {
        if (error) *error = "truncated ZIP entry";
        return false;
    }
    const std::string_view payload = a.substr(data, e.compressedSize);
    if (e.method == 0) {
        out.assign(payload);
        return true;
    }
    if (e.method == 8) return inflate(payload, out, e.uncompressedSize, error);
    if (error) *error = "unsupported ZIP compression method " + std::to_string(e.method);
    return false;
}

}  // namespace practicecore::zip
