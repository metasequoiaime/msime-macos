// GIF 解析与 LZW 解码。帧保持 ImageIO GIF 解码器的语义：每帧是图像描述符给出的矩形，不与前面的帧合成。
#include "imageio_internal.h"

#include <cstring>

namespace msimeui::apple::imageio
{
namespace
{
struct Reader
{
    const std::uint8_t *data;
    size_t size;
    size_t pos = 0;

    bool Has(size_t count) const
    {
        return pos + count <= size;
    }
    std::uint8_t U8()
    {
        return pos < size ? data[pos++] : 0;
    }
    std::uint16_t U16()
    {
        const std::uint16_t lo = U8();
        const std::uint16_t hi = U8();
        return static_cast<std::uint16_t>(lo | (hi << 8));
    }
};

// 读取一串数据子块（长度 + 数据），直到 0 结束块。keepLengths 时把长度字节也放进 out。
bool ReadSubBlocks(Reader &reader, std::vector<std::uint8_t> *out, bool keepLengths)
{
    while (reader.Has(1))
    {
        const std::uint8_t length = reader.U8();
        if (length == 0)
        {
            return true;
        }
        if (!reader.Has(length))
        {
            if (out)
            {
                const size_t rest = reader.size - reader.pos;
                if (keepLengths)
                {
                    out->push_back(length);
                }
                out->insert(out->end(), reader.data + reader.pos, reader.data + reader.size);
                (void)rest;
            }
            reader.pos = reader.size;
            return false;
        }
        if (out)
        {
            if (keepLengths)
            {
                out->push_back(length);
            }
            out->insert(out->end(), reader.data + reader.pos, reader.data + reader.pos + length);
        }
        reader.pos += length;
    }
    return false;
}

// 把 LZW 数据解成 count 个索引；数据不足时剩下的保持 0。
void DecodeLzw(const std::vector<std::uint8_t> &input, int minCodeSize, std::vector<std::uint8_t> &indices,
               size_t count)
{
    indices.assign(count, 0);
    if (minCodeSize < 1 || minCodeSize > 11)
    {
        return;
    }
    constexpr int kMaxCodes = 4096;
    std::uint16_t prefix[kMaxCodes];
    std::uint8_t suffix[kMaxCodes];
    std::uint8_t first[kMaxCodes];
    std::uint8_t stack[kMaxCodes + 1];

    const int clearCode = 1 << minCodeSize;
    const int endCode = clearCode + 1;
    int codeSize = minCodeSize + 1;
    int nextCode = endCode + 1;
    int previous = -1;
    for (int i = 0; i < clearCode; ++i)
    {
        prefix[i] = 0xFFFF;
        suffix[i] = static_cast<std::uint8_t>(i);
        first[i] = static_cast<std::uint8_t>(i);
    }

    size_t out = 0;
    std::uint32_t bits = 0;
    int bitCount = 0;
    size_t in = 0;
    while (out < count)
    {
        while (bitCount < codeSize)
        {
            if (in >= input.size())
            {
                return;
            }
            bits |= static_cast<std::uint32_t>(input[in++]) << bitCount;
            bitCount += 8;
        }
        int code = static_cast<int>(bits & ((1u << codeSize) - 1));
        bits >>= codeSize;
        bitCount -= codeSize;

        if (code == clearCode)
        {
            codeSize = minCodeSize + 1;
            nextCode = endCode + 1;
            previous = -1;
            continue;
        }
        if (code == endCode)
        {
            return;
        }

        int emit = code;
        int sp = 0;
        std::uint8_t firstByte;
        if (previous < 0)
        {
            if (code >= clearCode)
            {
                return; // 第一个码必须是字面量
            }
            indices[out++] = static_cast<std::uint8_t>(code);
            previous = code;
            continue;
        }
        if (code < nextCode)
        {
            firstByte = first[code];
        }
        else if (code == nextCode)
        {
            // KwKwK：新串 = 上一串 + 上一串的首字节
            firstByte = first[previous];
            stack[sp++] = firstByte;
            emit = previous;
        }
        else
        {
            return; // 损坏
        }
        while (emit >= clearCode && sp < kMaxCodes)
        {
            stack[sp++] = suffix[emit];
            emit = prefix[emit];
        }
        stack[sp++] = static_cast<std::uint8_t>(emit);
        while (sp > 0 && out < count)
        {
            indices[out++] = stack[--sp];
        }

        if (nextCode < kMaxCodes)
        {
            prefix[nextCode] = static_cast<std::uint16_t>(previous);
            suffix[nextCode] = firstByte;
            first[nextCode] = first[previous];
            ++nextCode;
            if (nextCode == (1 << codeSize) && codeSize < 12)
            {
                ++codeSize;
            }
        }
        previous = code;
    }
}
} // namespace

bool IsGif(const std::uint8_t *data, size_t size)
{
    return size >= 6 && (std::memcmp(data, "GIF87a", 6) == 0 || std::memcmp(data, "GIF89a", 6) == 0);
}

bool DecodeGif(const std::uint8_t *data, size_t size, GifImage &image)
{
    image = {};
    if (!IsGif(data, size) || size < 13)
    {
        return false;
    }
    Reader reader{data, size, 6};
    image.width = reader.U16();
    image.height = reader.U16();
    const std::uint8_t packed = reader.U8();
    reader.U8(); // background color index
    reader.U8(); // pixel aspect ratio
    std::vector<std::uint8_t> globalPalette;
    if (packed & 0x80)
    {
        const size_t entries = size_t{1} << ((packed & 0x07) + 1);
        if (!reader.Has(entries * 3))
        {
            return false;
        }
        globalPalette.assign(data + reader.pos, data + reader.pos + entries * 3);
        reader.pos += entries * 3;
    }

    GifFrame pending;
    while (reader.Has(1))
    {
        const std::uint8_t introducer = reader.U8();
        if (introducer == 0x3B)
        {
            break;
        }
        if (introducer == 0x21)
        {
            const std::uint8_t label = reader.U8();
            if (label == 0xF9)
            {
                std::vector<std::uint8_t> block;
                ReadSubBlocks(reader, &block, false);
                if (block.size() >= 4)
                {
                    pending.hasControl = true;
                    pending.disposal = static_cast<std::uint8_t>((block[0] >> 2) & 0x07);
                    pending.transparencyFlag = (block[0] & 0x01) != 0;
                    pending.delay = static_cast<std::uint16_t>(block[1] | (block[2] << 8));
                    pending.transparentIndex = block[3];
                }
            }
            else if (label == 0xFF)
            {
                const std::uint8_t length = reader.U8();
                if (!reader.Has(length))
                {
                    break;
                }
                std::vector<std::uint8_t> identifier(data + reader.pos, data + reader.pos + length);
                reader.pos += length;
                std::vector<std::uint8_t> blocks;
                ReadSubBlocks(reader, &blocks, true);
                if (!image.hasApplication)
                {
                    image.hasApplication = true;
                    image.application = std::move(identifier);
                    image.applicationData = std::move(blocks);
                }
            }
            else
            {
                ReadSubBlocks(reader, nullptr, false);
            }
            continue;
        }
        if (introducer != 0x2C)
        {
            break; // 不认识的块：按截断处理
        }
        if (!reader.Has(9))
        {
            break;
        }
        GifFrame frame = pending;
        pending = {};
        frame.left = reader.U16();
        frame.top = reader.U16();
        frame.width = reader.U16();
        frame.height = reader.U16();
        const std::uint8_t imagePacked = reader.U8();
        std::vector<std::uint8_t> localPalette;
        if (imagePacked & 0x80)
        {
            const size_t entries = size_t{1} << ((imagePacked & 0x07) + 1);
            if (!reader.Has(entries * 3))
            {
                break;
            }
            localPalette.assign(data + reader.pos, data + reader.pos + entries * 3);
            reader.pos += entries * 3;
        }
        const bool interlaced = (imagePacked & 0x40) != 0;
        if (!reader.Has(1))
        {
            break;
        }
        const int minCodeSize = reader.U8();
        std::vector<std::uint8_t> lzw;
        const bool complete = ReadSubBlocks(reader, &lzw, false);

        const size_t pixelCount = static_cast<size_t>(frame.width) * frame.height;
        std::vector<std::uint8_t> indices;
        DecodeLzw(lzw, minCodeSize, indices, pixelCount);
        if (interlaced && frame.height > 1)
        {
            std::vector<std::uint8_t> ordered(pixelCount);
            size_t sourceRow = 0;
            static const int kStart[4] = {0, 4, 2, 1};
            static const int kStep[4] = {8, 8, 4, 2};
            for (int pass = 0; pass < 4; ++pass)
            {
                for (size_t row = kStart[pass]; row < frame.height; row += kStep[pass])
                {
                    std::memcpy(ordered.data() + row * frame.width, indices.data() + sourceRow * frame.width,
                                frame.width);
                    ++sourceRow;
                }
            }
            indices.swap(ordered);
        }

        const std::vector<std::uint8_t> &palette = localPalette.empty() ? globalPalette : localPalette;
        const size_t paletteEntries = palette.size() / 3;
        frame.bgra.assign(pixelCount * 4, 0);
        for (size_t i = 0; i < pixelCount; ++i)
        {
            const std::uint8_t index = indices[i];
            if ((frame.transparencyFlag && index == frame.transparentIndex) || index >= paletteEntries)
            {
                continue;
            }
            std::uint8_t *pixel = frame.bgra.data() + i * 4;
            pixel[0] = palette[index * 3 + 2];
            pixel[1] = palette[index * 3 + 1];
            pixel[2] = palette[index * 3];
            pixel[3] = 255;
        }
        image.frames.push_back(std::move(frame));
        if (!complete)
        {
            break;
        }
    }
    return !image.frames.empty();
}
} // namespace msimeui::apple::imageio
