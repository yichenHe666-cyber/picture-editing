#include "scrollstitch.h"
#include <QCoreApplication>
#include <QSaveFile>
#include <QtEndian>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <vector>

namespace h2d {
namespace {

constexpr std::array<uint32_t, 256> makeCrc32Table() {
    std::array<uint32_t, 256> table{};
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t c = i;
        for (int k = 0; k < 8; ++k)
            c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        table[i] = c;
    }
    return table;
}

constexpr auto kCrc32Table = makeCrc32Table();

uint32_t crc32Update(uint32_t crc, const void *data, size_t size) {
    const auto *bytes = static_cast<const uint8_t *>(data);
    uint32_t c = ~crc;
    for (size_t i = 0; i < size; ++i)
        c = kCrc32Table[(c ^ bytes[i]) & 0xFFu] ^ (c >> 8);
    return ~c;
}

constexpr uint16_t reverseBits(uint16_t code, int bits) {
    uint16_t rev = 0;
    for (int i = 0; i < bits; ++i) {
        rev = static_cast<uint16_t>((rev << 1) | (code & 1u));
        code >>= 1;
    }
    return rev;
}

struct HuffmanCode {
    uint16_t bits;
    uint8_t length;
};

constexpr std::array<HuffmanCode, 288> makeFixedLitLenCodes() {
    std::array<HuffmanCode, 288> table{};
    for (int i = 0; i <= 143; ++i)
        table[i] = {reverseBits(static_cast<uint16_t>(0x30 + i), 8), 8};
    for (int i = 144; i <= 255; ++i)
        table[i] = {reverseBits(static_cast<uint16_t>(0x190 + (i - 144)), 9), 9};
    for (int i = 256; i <= 279; ++i)
        table[i] = {reverseBits(static_cast<uint16_t>(i - 256), 7), 7};
    for (int i = 280; i <= 287; ++i)
        table[i] = {reverseBits(static_cast<uint16_t>(0xC0 + (i - 280)), 8), 8};
    return table;
}

constexpr std::array<uint8_t, 30> makeFixedDistCodes() {
    std::array<uint8_t, 30> table{};
    for (int i = 0; i < 30; ++i)
        table[i] = static_cast<uint8_t>(reverseBits(static_cast<uint16_t>(i), 5));
    return table;
}

constexpr auto kFixedLitLen = makeFixedLitLenCodes();
constexpr auto kFixedDist = makeFixedDistCodes();

constexpr uint16_t kLengthBase[29] = {
    3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
    35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
};
constexpr uint8_t kLengthExtra[29] = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
    3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
};
constexpr uint16_t kDistBase[30] = {
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
    257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577
};
constexpr uint8_t kDistExtra[30] = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
    7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13
};

// Pure C++20 streaming RFC 1950 (zlib) + RFC 1951 (DEFLATE Fixed-Huffman + LZ77)
// encoder so arbitrarily tall PNGs stream directly to disk with constant memory.
class StreamingZlibWriter {
  public:
    using ChunkEmitter = std::function<bool(const char *, quint32)>;

    explicit StreamingZlibWriter(ChunkEmitter emitter)
        : emitter_(std::move(emitter)), head_(kHashSize, -1), prev_(kWindowCap, -1) {
        out_.reserve(kFlushThreshold + 256);
        window_.reserve(kWindowCap);
        // Zlib header: CMF=0x78 (Deflate, 32 KiB window), FLG=0x01 (FCHECK valid).
        out_.push_back(static_cast<char>(0x78));
        out_.push_back(static_cast<char>(0x01));
        // Single final Fixed-Huffman DEFLATE block: BFINAL=1, BTYPE=01 -> 0b011 LSB-first.
        putBits(0x3u, 3);
    }

    bool write(const uint8_t *data, size_t size) {
        updateAdler32(data, size);
        size_t offset = 0;
        while (offset < size) {
            if (window_.size() >= kWindowCap) {
                if (!compressUpTo(window_.size() - kLookaheadReserve))
                    return false;
                slideWindow();
            }
            const size_t space = kWindowCap - window_.size();
            const size_t take = std::min(space, size - offset);
            window_.insert(window_.end(), data + offset, data + offset + take);
            offset += take;
            if (window_.size() > kLookaheadReserve) {
                if (!compressUpTo(window_.size() - kLookaheadReserve))
                    return false;
            }
        }
        return true;
    }

    bool finish() {
        if (!compressUpTo(window_.size()))
            return false;
        // End-of-block symbol (256)
        const auto &eob = kFixedLitLen[256];
        putBits(eob.bits, eob.length);
        flushBitsToByte();
        // Big-endian Adler-32 trailer
        const uint32_t adler = (adlerS2_ << 16) | adlerS1_;
        out_.push_back(static_cast<char>((adler >> 24) & 0xFFu));
        out_.push_back(static_cast<char>((adler >> 16) & 0xFFu));
        out_.push_back(static_cast<char>((adler >> 8) & 0xFFu));
        out_.push_back(static_cast<char>(adler & 0xFFu));
        return flushOutput(true);
    }

  private:
    static constexpr size_t kWindowSize = 32768;
    static constexpr size_t kWindowCap = 65536;
    static constexpr size_t kLookaheadReserve = 262;
    static constexpr size_t kHashSize = 32768;
    static constexpr size_t kHashMask = kHashSize - 1;
    static constexpr size_t kFlushThreshold = 65536;
    static constexpr int kMaxChain = 12;

    static size_t hash3(const uint8_t *p) {
        return ((static_cast<size_t>(p[0]) << 10) ^
                (static_cast<size_t>(p[1]) << 5) ^
                static_cast<size_t>(p[2])) & kHashMask;
    }

    void updateAdler32(const uint8_t *data, size_t size) {
        constexpr uint32_t kMod = 65521u;
        size_t i = 0;
        while (i < size) {
            const size_t chunk = std::min<size_t>(size - i, 5552);
            for (size_t k = 0; k < chunk; ++k) {
                adlerS1_ += data[i + k];
                adlerS2_ += adlerS1_;
            }
            adlerS1_ %= kMod;
            adlerS2_ %= kMod;
            i += chunk;
        }
    }

    void putBits(uint32_t value, int count) {
        bitBuf_ |= static_cast<uint64_t>(value) << bitCount_;
        bitCount_ += count;
        while (bitCount_ >= 8) {
            out_.push_back(static_cast<char>(bitBuf_ & 0xFFu));
            bitBuf_ >>= 8;
            bitCount_ -= 8;
        }
    }

    void flushBitsToByte() {
        if (bitCount_ > 0) {
            out_.push_back(static_cast<char>(bitBuf_ & 0xFFu));
            bitBuf_ = 0;
            bitCount_ = 0;
        }
    }

    bool flushOutput(bool force) {
        if (out_.size() < kFlushThreshold && (!force || out_.empty()))
            return true;
        const bool ok = emitter_(out_.data(), static_cast<quint32>(out_.size()));
        out_.clear();
        return ok;
    }

    void emitLiteral(uint8_t byte) {
        const auto &code = kFixedLitLen[byte];
        putBits(code.bits, code.length);
    }

    void emitMatch(int length, int distance) {
        int lenIdx = 28;
        if (length < 258) {
            for (int i = 0; i < 28; ++i) {
                if (length < kLengthBase[i + 1]) {
                    lenIdx = i;
                    break;
                }
            }
        }
        const auto &lenCode = kFixedLitLen[257 + lenIdx];
        putBits(lenCode.bits, lenCode.length);
        if (kLengthExtra[lenIdx] > 0)
            putBits(static_cast<uint32_t>(length - kLengthBase[lenIdx]), kLengthExtra[lenIdx]);

        int distIdx = 29;
        for (int i = 0; i < 29; ++i) {
            if (distance < kDistBase[i + 1]) {
                distIdx = i;
                break;
            }
        }
        putBits(kFixedDist[distIdx], 5);
        if (kDistExtra[distIdx] > 0)
            putBits(static_cast<uint32_t>(distance - kDistBase[distIdx]), kDistExtra[distIdx]);
    }

    void insertHash(size_t pos) {
        if (pos + 2 >= window_.size())
            return;
        const size_t h = hash3(window_.data() + pos);
        prev_[pos] = head_[h];
        head_[h] = static_cast<int32_t>(pos);
    }

    void slideWindow() {
        if (pos_ <= kWindowSize)
            return;
        const size_t shift = pos_ - kWindowSize;
        std::memmove(window_.data(), window_.data() + shift, window_.size() - shift);
        window_.resize(window_.size() - shift);
        pos_ -= shift;
        for (int32_t &h : head_)
            h = (h >= static_cast<int32_t>(shift)) ? (h - static_cast<int32_t>(shift)) : -1;
        for (size_t i = 0; i < window_.size(); ++i) {
            const int32_t p = prev_[i + shift];
            prev_[i] = (p >= static_cast<int32_t>(shift)) ? (p - static_cast<int32_t>(shift)) : -1;
        }
        for (size_t i = window_.size(); i < kWindowCap; ++i)
            prev_[i] = -1;
    }

    bool compressUpTo(size_t limit) {
        const uint8_t *buf = window_.data();
        const size_t total = window_.size();
        while (pos_ < limit) {
            int bestLen = 0;
            int bestDist = 0;
            if (pos_ + 3 <= total) {
                const size_t h = hash3(buf + pos_);
                int32_t cand = head_[h];
                prev_[pos_] = cand;
                head_[h] = static_cast<int32_t>(pos_);

                const int maxLen = static_cast<int>(std::min<size_t>(258, total - pos_));
                const int32_t minPos = static_cast<int32_t>(pos_ > kWindowSize ? pos_ - kWindowSize : 0);
                for (int steps = 0; steps < kMaxChain && cand >= minPos; ++steps) {
                    const size_t c = static_cast<size_t>(cand);
                    if (buf[c + bestLen] == buf[pos_ + bestLen] &&
                        buf[c] == buf[pos_] && buf[c + 1] == buf[pos_ + 1] && buf[c + 2] == buf[pos_ + 2]) {
                        int len = 3;
                        while (len < maxLen && buf[c + len] == buf[pos_ + len])
                            ++len;
                        if (len > bestLen) {
                            bestLen = len;
                            bestDist = static_cast<int>(pos_ - c);
                            if (bestLen >= 64)
                                break;
                        }
                    }
                    cand = prev_[c];
                }
            }
            if (bestLen >= 3) {
                emitMatch(bestLen, bestDist);
                const size_t endPos = pos_ + static_cast<size_t>(bestLen);
                for (size_t p = pos_ + 1; p < endPos; ++p)
                    insertHash(p);
                pos_ = endPos;
            } else {
                emitLiteral(buf[pos_]);
                ++pos_;
            }
            if (out_.size() >= kFlushThreshold && !flushOutput(false))
                return false;
        }
        return true;
    }

    ChunkEmitter emitter_;
    std::vector<uint8_t> window_;
    std::vector<int32_t> head_;
    std::vector<int32_t> prev_;
    std::vector<char> out_;
    size_t pos_ = 0;
    uint64_t bitBuf_ = 0;
    int bitCount_ = 0;
    uint32_t adlerS1_ = 1;
    uint32_t adlerS2_ = 0;
};

} // namespace

bool ScrollStitcher::savePng(const QString &path, bool transpose, QString *error) const {
    if (error) error->clear();
    const auto fail = [&] {
        if (error) *error = QCoreApplication::translate("h2d::ScrollCapture",
            "无法保存超长 PNG，请检查磁盘空间和目录权限。");
        return false;
    };
    if (height() <= 0 || lastFrame().isNull() || path.isEmpty()) return fail();
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return fail();
    const auto write = [&](const char *data, qint64 size) {
        return file.write(data, size) == size;
    };
    const auto chunk = [&](const char *type, const char *data, quint32 size) {
        char word[4];
        qToBigEndian(size, word);
        if (!write(word, 4) || !write(type, 4) || (size && !write(data, size))) return false;
        uint32_t crc = crc32Update(0, type, 4);
        if (size) crc = crc32Update(crc, data, size);
        qToBigEndian(quint32(crc), word);
        return write(word, 4);
    };
    const int width = transpose ? height() : lastFrame().width();
    const int outputHeight = transpose ? lastFrame().width() : height();
    const char signature[] = "\x89PNG\r\n\x1a\n";
    char header[13] = {};
    qToBigEndian(quint32(width), header);
    qToBigEndian(quint32(outputHeight), header + 4);
    header[8] = 8;
    header[9] = 6; // Eight-bit RGBA, non-interlaced.
    if (!write(signature, 8) || !chunk("IHDR", header, sizeof(header))) return fail();

    StreamingZlibWriter compressor([&](const char *data, quint32 size) {
        return chunk("IDAT", data, size);
    });
    const qsizetype rowBytes = qsizetype(width) * 4;
    const int stripRows = int(std::max<qsizetype>(1, 4194304 / (rowBytes + 1)));
    for (int y = 0; y < outputHeight;) {
        const QImage strip = readRows(y, std::min(stripRows, outputHeight - y), transpose)
            .convertToFormat(QImage::Format_RGBA8888);
        if (strip.isNull()) return fail();
        QByteArray filtered((rowBytes + 1) * strip.height(), Qt::Uninitialized);
        for (int row = 0; row < strip.height(); ++row) {
            char *target = filtered.data() + (rowBytes + 1) * row;
            *target = 0; // PNG filter "None" preserves arbitrary captured pixels.
            std::memcpy(target + 1, strip.constScanLine(row), size_t(rowBytes));
        }
        if (!compressor.write(reinterpret_cast<const uint8_t *>(filtered.constData()),
                              static_cast<size_t>(filtered.size())))
            return fail();
        y += strip.height();
    }
    if (!compressor.finish() || !chunk("IEND", nullptr, 0) || !file.commit()) return fail();
    return true;
}
} // namespace h2d
