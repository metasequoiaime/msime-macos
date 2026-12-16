#!/usr/bin/env python3
"""把从 msime-windows 搬来的 Direct2D / DirectWrite / WIC / WRL 代码机械地改成 msimeui 的 Apple 图形层名字。

msimeui 在 macOS 上用 Quartz（CoreGraphics）/ CoreText / ImageIO 实现了参考实现用到的那部分 D2D / DWrite / WIC
接口，接口形状和方法名不变，只换了类型、常量、头文件的名字（映射表见 ui/include/msimeui/apple/README.md）。

用法：
    scripts/apple-graphics-rename.py FILE...           # 就地改写
    scripts/apple-graphics-rename.py --check FILE...   # 只报告会改哪些文件，不写回（有改动时退出码为 1）

规则是纯文本的、按顺序应用的正则替换，重复运行结果不变（幂等）。只改标识符和 #include；方法名保持不变，
只有名字里带旧接口名的三个例外：GetDWriteFactory → GetCoreTextFactory、
GetSharedDWriteFactory → GetSharedCoreTextFactory、CreateBitmapFromWicBitmap → CreateBitmapFromImageIOBitmap。
"""

import re
import sys

QUARTZ = '#include "msimeui/apple/QuartzGraphics.h"'
CORETEXT = '#include "msimeui/apple/CoreTextLayout.h"'
IMAGEIO = '#include "msimeui/apple/ImageIODecoding.h"'
APPLEREF = '#include "msimeui/apple/AppleRef.h"'
REMOVED = '// (DirectX device header removed: no counterpart on the Quartz stack)'

INCLUDE_RULES = [
    (re.compile(r'#include\s*[<"](?:d2d1(?:_\d)?(?:helper)?|d2d1effects(?:_\d)?|d2d1svg|d2dbasetypes|dcommon)\.h[>"]'),
     QUARTZ),
    (re.compile(r'#include\s*[<"]dwrite(?:_\d)?\.h[>"]'), CORETEXT),
    (re.compile(r'#include\s*[<"]wincodec(?:sdk)?\.h[>"]'), IMAGEIO),
    (re.compile(r'#include\s*[<"]wrl(?:/client|/implements|/wrappers/corewrappers)?\.h[>"]'), APPLEREF),
    (re.compile(r'#include\s*[<"](?:d3d11(?:_\d)?|dcomp|dxgi(?:1_\d)?)\.h[>"]'), REMOVED),
    # 引用计数基础（IUnknown、IStream / SHCreateMemStream、PROPVARIANT、CoCreateInstance）都在 AppleRef.h 里
    (re.compile(r'#include\s*[<"](?:shlwapi|objbase|combaseapi|unknwn|objidl|propidl|propvarutil|ole2)\.h[>"]'), APPLEREF),
]

IDENTIFIER_RULES = [
    # WRL
    (r'\bMicrosoft::WRL::Details::ComPtrRef\b', 'msimeui::apple::detail::AppleRefRef'),
    (r'\busing\s+Microsoft::WRL::ComPtr\s*;', 'using msimeui::apple::AppleRef;'),
    (r'\busing\s+namespace\s+Microsoft::WRL\s*;', 'using namespace msimeui::apple;'),
    (r'\bMicrosoft::WRL::ComPtr\b', 'msimeui::apple::AppleRef'),
    (r'\bMicrosoft::WRL::', 'msimeui::apple::'),
    (r'\bComPtr\b', 'AppleRef'),
    # Direct2D
    (r'\bCLSID_D2D1(\w+)', r'CLSID_Quartz\1'),
    (r'\bD2D1CreateFactory\b', 'QuartzCreateFactory'),
    (r'\bD2D1::', 'Quartz::'),
    (r'\bnamespace\s+D2D1\b', 'namespace Quartz'),
    (r'\bID2D1(\w+)', r'Quartz\1'),
    (r'\bD2D1_(\w+)', r'QUARTZ_\1'),
    (r'\bD2D_(\w+)', r'QUARTZ_\1'),
    (r'\bD2DERR_(\w+)', r'QUARTZERR_\1'),
    (r'\bDXGI_ERROR_(\w+)', r'QUARTZERR_\1'),
    (r'\bDXGI_FORMAT_(\w+)', r'QUARTZ_FORMAT_\1'),
    (r'\bDXGI_FORMAT\b', 'QUARTZ_FORMAT'),
    (r'\bD3DCOLORVALUE\b', 'QUARTZ_COLOR_F'),
    # DirectWrite
    (r'\bDWriteCreateFactory\b', 'CoreTextCreateFactory'),
    (r'\bIDWriteText(\w+)', r'CoreText\1'),
    (r'\bIDWrite(\w+)', r'CoreText\1'),
    (r'\bDWRITE_(\w+)', r'CORETEXT_\1'),
    # WIC
    (r'\bGUID_WICPixelFormat(\w+)', r'ImageIOPixelFormat\1'),
    (r'\bGUID_ContainerFormat(\w+)', r'ImageIOContainerFormat\1'),
    (r'\bCLSID_WICImagingFactory\d?\b', 'CLSID_ImageIOImagingFactory'),
    (r'\bIWIC(\w+)', r'ImageIO\1'),
    (r'\bWINCODEC_ERR_(\w+)', r'IMAGEIO_ERR_\1'),
    (r'\bWIC([A-Z]\w*)', r'ImageIO\1'),
    # 名字里带旧接口名的方法（msimeui 自己的 API 与渲染目标的方法）
    (r'\bGetDWriteFactory\b', 'GetCoreTextFactory'),
    (r'\bGetSharedDWriteFactory\b', 'GetSharedCoreTextFactory'),
    (r'\bCreateBitmapFromWicBitmap\b', 'CreateBitmapFromImageIOBitmap'),
]
IDENTIFIER_RULES = [(re.compile(pattern), replacement) for pattern, replacement in IDENTIFIER_RULES]


def convert(text):
    lines = text.split('\n')
    out = []
    seen_includes = set()
    for line in lines:
        for pattern, replacement in INCLUDE_RULES:
            if pattern.search(line):
                line = pattern.sub(replacement, line)
                break
        stripped = line.strip()
        if stripped in (QUARTZ, CORETEXT, IMAGEIO, APPLEREF, REMOVED):
            if stripped in seen_includes:
                continue
            seen_includes.add(stripped)
        out.append(line)
    text = '\n'.join(out)
    for pattern, replacement in IDENTIFIER_RULES:
        text = pattern.sub(replacement, text)
    return text


def main(argv):
    check = False
    files = []
    for arg in argv:
        if arg == '--check':
            check = True
        else:
            files.append(arg)
    if not files:
        print(__doc__)
        return 2
    changed = []
    for path in files:
        with open(path, encoding='utf-8') as handle:
            original = handle.read()
        converted = convert(original)
        if converted != original:
            changed.append(path)
            if not check:
                with open(path, 'w', encoding='utf-8') as handle:
                    handle.write(converted)
    for path in changed:
        print(('would change ' if check else 'converted ') + path)
    return 1 if check and changed else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
