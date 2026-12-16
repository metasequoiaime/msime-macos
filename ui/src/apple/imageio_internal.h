#pragma once

// ImageIO 实现的内部接口（apple_ref.cpp / imageio.cpp / imageio_gif.cpp 之间）。
#include "msimeui/apple/ImageIODecoding.h"

#include <cstdint>
#include <string>
#include <vector>

namespace msimeui::apple::com
{
// UTF-32 路径 → UTF-8（POSIX 文件接口用）。
std::string WidePathToUtf8(const wchar_t *path);
} // namespace msimeui::apple::com

namespace msimeui::apple::imageio
{
// 新建 ImageIO 工厂，引用计数 1。
ImageIOImagingFactory *CreateImagingFactory();

// GIF：ImageIO 那样的原始帧（帧矩形大小，不合成），像素是 BGRA，透明索引为全 0，其余 alpha 255
// （因此预乘与非预乘相同）。
struct GifFrame
{
    std::uint16_t left = 0;
    std::uint16_t top = 0;
    std::uint16_t width = 0;
    std::uint16_t height = 0;
    bool hasControl = false;
    std::uint16_t delay = 0;
    std::uint8_t disposal = 0;
    bool transparencyFlag = false;
    std::uint8_t transparentIndex = 0;
    std::vector<std::uint8_t> bgra;
};

struct GifImage
{
    std::uint16_t width = 0;
    std::uint16_t height = 0;
    // 第一个应用扩展块：11 字节标识；数据是各子块（含长度前缀字节）连起来，不含结束的 0。
    bool hasApplication = false;
    std::vector<std::uint8_t> application;
    std::vector<std::uint8_t> applicationData;
    std::vector<GifFrame> frames;
};

bool IsGif(const std::uint8_t *data, size_t size);
// 至少解出一帧才返回 true；截断的流保留已解出的帧。
bool DecodeGif(const std::uint8_t *data, size_t size, GifImage &image);
} // namespace msimeui::apple::imageio
