#pragma once

#include "msimeui/apple/QuartzGraphics.h"
#include <string>
#include "msimeui/apple/AppleRef.h"

namespace msimeui
{
msimeui::apple::AppleRef<QuartzPathGeometry> CreatePathGeometryFromSvgPath(QuartzFactory *factory,
                                                                        const std::string &pathData);
} // namespace msimeui
