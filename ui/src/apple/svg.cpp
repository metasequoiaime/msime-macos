// QuartzSvgDocument / QuartzSvgElement on CoreGraphics: a small XML parser builds the element tree once,
// drawing walks it with resolved presentation styles. Geometry (CGPath) is cached per element.
//
// Supported: svg, g, a, switch, path, rect, circle, ellipse, line, polyline, polygon, defs, use (href /
// xlink:href), symbol (through use), clipPath (clip-path="url(#id)", both clipPathUnits). Presentation
// attributes and inline style: fill, stroke, stroke-width, stroke-linecap, stroke-linejoin,
// stroke-miterlimit, stroke-dasharray, stroke-dashoffset, fill-rule, clip-rule, opacity, fill-opacity,
// stroke-opacity, color, display, visibility, transform. No gradients, patterns, masks, text or CSS
// <style> sheets; such paints draw nothing.
#include "apple_internal.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>
#include "msimeui/apple/AppleRef.h"

namespace msimeui::apple
{
namespace
{
using msimeui::apple::AppleRef;

constexpr double kPi = 3.14159265358979323846;

CGColorSpaceRef SvgSrgb()
{
    static CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    return space;
}

// ---- text helpers ------------------------------------------------------------------------------
std::string WideToUtf8(const WCHAR *text)
{
    std::string out;
    if (!text)
        return out;
    for (; *text; ++text)
    {
        const uint32_t c = static_cast<uint32_t>(*text);
        if (c < 0x80)
            out.push_back(static_cast<char>(c));
        else if (c < 0x800)
        {
            out.push_back(static_cast<char>(0xC0 | (c >> 6)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        }
        else if (c < 0x10000)
        {
            out.push_back(static_cast<char>(0xE0 | (c >> 12)));
            out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        }
        else
        {
            out.push_back(static_cast<char>(0xF0 | (c >> 18)));
            out.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        }
    }
    return out;
}

std::wstring Utf8ToWide(std::string_view text)
{
    std::wstring out;
    for (size_t i = 0; i < text.size();)
    {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        uint32_t cp = 0xFFFD;
        size_t n = 1;
        if (c < 0x80)
            cp = c;
        else if ((c & 0xE0) == 0xC0 && i + 1 < text.size())
        {
            cp = ((c & 0x1Fu) << 6) | (static_cast<unsigned char>(text[i + 1]) & 0x3Fu);
            n = 2;
        }
        else if ((c & 0xF0) == 0xE0 && i + 2 < text.size())
        {
            cp = ((c & 0x0Fu) << 12) | ((static_cast<unsigned char>(text[i + 1]) & 0x3Fu) << 6) |
                 (static_cast<unsigned char>(text[i + 2]) & 0x3Fu);
            n = 3;
        }
        else if ((c & 0xF8) == 0xF0 && i + 3 < text.size())
        {
            cp = ((c & 0x07u) << 18) | ((static_cast<unsigned char>(text[i + 1]) & 0x3Fu) << 12) |
                 ((static_cast<unsigned char>(text[i + 2]) & 0x3Fu) << 6) |
                 (static_cast<unsigned char>(text[i + 3]) & 0x3Fu);
            n = 4;
        }
        out.push_back(static_cast<wchar_t>(cp));
        i += n;
    }
    return out;
}

void AppendUtf8(std::string &out, uint32_t c)
{
    const wchar_t wide[2] = {static_cast<wchar_t>(c), 0};
    out += WideToUtf8(wide);
}

bool IsSpace(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

std::string_view Trim(std::string_view s)
{
    while (!s.empty() && IsSpace(s.front()))
        s.remove_prefix(1);
    while (!s.empty() && IsSpace(s.back()))
        s.remove_suffix(1);
    return s;
}

std::string Lower(std::string_view s)
{
    std::string out(s);
    for (char &c : out)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

// SVG number grammar: [+-]? (digits [. digits?] | . digits) ([eE][+-]? digits)?
bool ParseNumber(const char *&p, const char *end, double &value)
{
    const char *s = p;
    if (s < end && (*s == '+' || *s == '-'))
        ++s;
    bool digits = false;
    while (s < end && std::isdigit(static_cast<unsigned char>(*s)))
    {
        ++s;
        digits = true;
    }
    if (s < end && *s == '.')
    {
        ++s;
        while (s < end && std::isdigit(static_cast<unsigned char>(*s)))
        {
            ++s;
            digits = true;
        }
    }
    if (!digits)
        return false;
    if (s < end && (*s == 'e' || *s == 'E'))
    {
        const char *e = s + 1;
        if (e < end && (*e == '+' || *e == '-'))
            ++e;
        if (e < end && std::isdigit(static_cast<unsigned char>(*e)))
        {
            while (e < end && std::isdigit(static_cast<unsigned char>(*e)))
                ++e;
            s = e;
        }
    }
    value = std::strtod(std::string(p, s).c_str(), nullptr);
    p = s;
    return true;
}

void SkipSeparators(const char *&p, const char *end)
{
    while (p < end && (IsSpace(*p) || *p == ','))
        ++p;
}

std::vector<double> ParseNumberList(std::string_view text)
{
    std::vector<double> values;
    const char *p = text.data();
    const char *end = p + text.size();
    for (;;)
    {
        SkipSeparators(p, end);
        double v = 0.0;
        if (p >= end || !ParseNumber(p, end, v))
            break;
        values.push_back(v);
    }
    return values;
}

// ---- colours ------------------------------------------------------------------------------------
struct Rgba
{
    double r = 0, g = 0, b = 0, a = 1;
};

const std::unordered_map<std::string, uint32_t> &NamedColors()
{
    static const std::unordered_map<std::string, uint32_t> colors = {
        {"black", 0x000000},     {"white", 0xFFFFFF},     {"red", 0xFF0000},       {"green", 0x008000},
        {"blue", 0x0000FF},      {"yellow", 0xFFFF00},    {"cyan", 0x00FFFF},      {"aqua", 0x00FFFF},
        {"magenta", 0xFF00FF},   {"fuchsia", 0xFF00FF},   {"gray", 0x808080},      {"grey", 0x808080},
        {"silver", 0xC0C0C0},    {"maroon", 0x800000},    {"olive", 0x808000},     {"lime", 0x00FF00},
        {"teal", 0x008080},      {"navy", 0x000080},      {"purple", 0x800080},    {"orange", 0xFFA500},
        {"pink", 0xFFC0CB},      {"brown", 0xA52A2A},     {"gold", 0xFFD700},      {"darkgray", 0xA9A9A9},
        {"darkgrey", 0xA9A9A9},  {"lightgray", 0xD3D3D3}, {"lightgrey", 0xD3D3D3}, {"dimgray", 0x696969},
        {"gainsboro", 0xDCDCDC}, {"whitesmoke", 0xF5F5F5}, {"darkred", 0x8B0000},  {"darkgreen", 0x006400},
        {"darkblue", 0x00008B},  {"royalblue", 0x4169E1}, {"steelblue", 0x4682B4}, {"skyblue", 0x87CEEB},
        {"tomato", 0xFF6347},    {"coral", 0xFF7F50},     {"crimson", 0xDC143C},   {"indigo", 0x4B0082},
        {"violet", 0xEE82EE},    {"orchid", 0xDA70D6},    {"tan", 0xD2B48C},       {"beige", 0xF5F5DC},
        {"ivory", 0xFFFFF0},     {"khaki", 0xF0E68C},     {"salmon", 0xFA8072},    {"turquoise", 0x40E0D0},
        {"slategray", 0x708090}, {"lightblue", 0xADD8E6}, {"dodgerblue", 0x1E90FF}, {"firebrick", 0xB22222},
    };
    return colors;
}

int HexDigit(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    return -1;
}

bool ParseColor(std::string_view text, Rgba &color)
{
    text = Trim(text);
    if (text.empty())
        return false;
    if (text[0] == '#')
    {
        std::string_view hex = text.substr(1);
        std::vector<int> d;
        for (char c : hex)
        {
            const int v = HexDigit(c);
            if (v < 0)
                return false;
            d.push_back(v);
        }
        if (d.size() == 3 || d.size() == 4)
        {
            color.r = (d[0] * 17) / 255.0;
            color.g = (d[1] * 17) / 255.0;
            color.b = (d[2] * 17) / 255.0;
            color.a = d.size() == 4 ? (d[3] * 17) / 255.0 : 1.0;
            return true;
        }
        if (d.size() == 6 || d.size() == 8)
        {
            color.r = (d[0] * 16 + d[1]) / 255.0;
            color.g = (d[2] * 16 + d[3]) / 255.0;
            color.b = (d[4] * 16 + d[5]) / 255.0;
            color.a = d.size() == 8 ? (d[6] * 16 + d[7]) / 255.0 : 1.0;
            return true;
        }
        return false;
    }
    const std::string lower = Lower(text);
    if (lower.rfind("rgb", 0) == 0)
    {
        const size_t open = lower.find('(');
        const size_t close = lower.rfind(')');
        if (open == std::string::npos || close == std::string::npos || close < open)
            return false;
        const std::string_view inner(lower.data() + open + 1, close - open - 1);
        double channels[4] = {0, 0, 0, 1};
        const char *p = inner.data();
        const char *end = p + inner.size();
        for (int i = 0; i < 4; ++i)
        {
            while (p < end && (IsSpace(*p) || *p == ',' || *p == '/'))
                ++p;
            double v = 0;
            if (!ParseNumber(p, end, v))
            {
                if (i < 3)
                    return false;
                break;
            }
            const bool percent = p < end && *p == '%';
            if (percent)
                ++p;
            channels[i] = i < 3 ? (percent ? v / 100.0 : v / 255.0) : (percent ? v / 100.0 : v);
        }
        color.r = std::clamp(channels[0], 0.0, 1.0);
        color.g = std::clamp(channels[1], 0.0, 1.0);
        color.b = std::clamp(channels[2], 0.0, 1.0);
        color.a = std::clamp(channels[3], 0.0, 1.0);
        return true;
    }
    if (lower == "transparent")
    {
        color = {0, 0, 0, 0};
        return true;
    }
    const auto found = NamedColors().find(lower);
    if (found == NamedColors().end())
        return false;
    color.r = ((found->second >> 16) & 0xFF) / 255.0;
    color.g = ((found->second >> 8) & 0xFF) / 255.0;
    color.b = (found->second & 0xFF) / 255.0;
    color.a = 1.0;
    return true;
}

// ---- transforms ---------------------------------------------------------------------------------
CGAffineTransform ParseTransform(std::string_view text)
{
    CGAffineTransform result = CGAffineTransformIdentity;
    size_t pos = 0;
    while (pos < text.size())
    {
        while (pos < text.size() && (IsSpace(text[pos]) || text[pos] == ','))
            ++pos;
        const size_t nameStart = pos;
        while (pos < text.size() && std::isalpha(static_cast<unsigned char>(text[pos])))
            ++pos;
        const std::string name(text.substr(nameStart, pos - nameStart));
        while (pos < text.size() && IsSpace(text[pos]))
            ++pos;
        if (name.empty() || pos >= text.size() || text[pos] != '(')
            break;
        const size_t close = text.find(')', pos);
        if (close == std::string_view::npos)
            break;
        const std::vector<double> a = ParseNumberList(text.substr(pos + 1, close - pos - 1));
        pos = close + 1;
        CGAffineTransform item = CGAffineTransformIdentity;
        if (name == "matrix" && a.size() == 6)
            item = CGAffineTransformMake(a[0], a[1], a[2], a[3], a[4], a[5]);
        else if (name == "translate" && !a.empty())
            item = CGAffineTransformMakeTranslation(a[0], a.size() > 1 ? a[1] : 0.0);
        else if (name == "scale" && !a.empty())
            item = CGAffineTransformMakeScale(a[0], a.size() > 1 ? a[1] : a[0]);
        else if (name == "rotate" && !a.empty())
        {
            const double angle = a[0] * kPi / 180.0;
            item = CGAffineTransformMakeRotation(angle);
            if (a.size() >= 3)
            {
                item = CGAffineTransformConcat(CGAffineTransformMakeTranslation(-a[1], -a[2]),
                                               CGAffineTransformConcat(item, CGAffineTransformMakeTranslation(a[1], a[2])));
            }
        }
        else if (name == "skewX" && !a.empty())
            item = CGAffineTransformMake(1, 0, std::tan(a[0] * kPi / 180.0), 1, 0, 0);
        else if (name == "skewY" && !a.empty())
            item = CGAffineTransformMake(1, std::tan(a[0] * kPi / 180.0), 0, 1, 0, 0);
        // "A B" applies B first, then A.
        result = CGAffineTransformConcat(item, result);
    }
    return result;
}

// ---- path data ----------------------------------------------------------------------------------
void AddArc(CGMutablePathRef path, double x1, double y1, double rx, double ry, double angleDeg, bool largeArc,
            bool sweep, double x2, double y2)
{
    if (x1 == x2 && y1 == y2)
        return;
    rx = std::fabs(rx);
    ry = std::fabs(ry);
    if (rx == 0.0 || ry == 0.0)
    {
        CGPathAddLineToPoint(path, nullptr, x2, y2);
        return;
    }
    const double phi = angleDeg * kPi / 180.0;
    const double cosPhi = std::cos(phi);
    const double sinPhi = std::sin(phi);
    const double dx = (x1 - x2) / 2.0;
    const double dy = (y1 - y2) / 2.0;
    const double x1p = cosPhi * dx + sinPhi * dy;
    const double y1p = -sinPhi * dx + cosPhi * dy;
    const double lambda = (x1p * x1p) / (rx * rx) + (y1p * y1p) / (ry * ry);
    if (lambda > 1.0)
    {
        const double s = std::sqrt(lambda);
        rx *= s;
        ry *= s;
    }
    const double num = rx * rx * ry * ry - rx * rx * y1p * y1p - ry * ry * x1p * x1p;
    const double den = rx * rx * y1p * y1p + ry * ry * x1p * x1p;
    double coef = den == 0.0 ? 0.0 : std::sqrt(std::max(num / den, 0.0));
    if (largeArc == sweep)
        coef = -coef;
    const double cxp = coef * rx * y1p / ry;
    const double cyp = -coef * ry * x1p / rx;
    const double cx = cosPhi * cxp - sinPhi * cyp + (x1 + x2) / 2.0;
    const double cy = sinPhi * cxp + cosPhi * cyp + (y1 + y2) / 2.0;
    const auto angle = [](double ux, double uy, double vx, double vy) {
        const double a = std::atan2(ux * vy - uy * vx, ux * vx + uy * vy);
        return a;
    };
    const double theta1 = angle(1, 0, (x1p - cxp) / rx, (y1p - cyp) / ry);
    double delta = angle((x1p - cxp) / rx, (y1p - cyp) / ry, (-x1p - cxp) / rx, (-y1p - cyp) / ry);
    if (!sweep && delta > 0)
        delta -= 2 * kPi;
    else if (sweep && delta < 0)
        delta += 2 * kPi;
    const int segments = std::max(1, static_cast<int>(std::ceil(std::fabs(delta) / (kPi / 2.0) - 1e-9)));
    const double step = delta / segments;
    const double t = 4.0 / 3.0 * std::tan(step / 4.0);
    double th = theta1;
    for (int i = 0; i < segments; ++i)
    {
        const double c1 = std::cos(th), s1 = std::sin(th);
        const double c2 = std::cos(th + step), s2 = std::sin(th + step);
        const double e1x = c1 - t * s1, e1y = s1 + t * c1;
        const double e2x = c2 + t * s2, e2y = s2 - t * c2;
        const auto map = [&](double ux, double uy, double &ox, double &oy) {
            ox = cx + rx * ux * cosPhi - ry * uy * sinPhi;
            oy = cy + rx * ux * sinPhi + ry * uy * cosPhi;
        };
        double p1x, p1y, p2x, p2y, p3x, p3y;
        map(e1x, e1y, p1x, p1y);
        map(e2x, e2y, p2x, p2y);
        map(c2, s2, p3x, p3y);
        if (i == segments - 1)
        {
            p3x = x2;
            p3y = y2;
        }
        CGPathAddCurveToPoint(path, nullptr, p1x, p1y, p2x, p2y, p3x, p3y);
        th += step;
    }
}

CGMutablePathRef ParsePathData(std::string_view data)
{
    CGMutablePathRef path = CGPathCreateMutable();
    const char *p = data.data();
    const char *end = p + data.size();
    char command = 0;
    double cx = 0, cy = 0, sx = 0, sy = 0;
    double lastCtrlX = 0, lastCtrlY = 0;
    char lastCommand = 0;
    bool open = false;
    const auto ensureOpen = [&]() {
        if (!open)
        {
            CGPathMoveToPoint(path, nullptr, cx, cy);
            open = true;
        }
    };
    const auto flag = [&](bool &value) {
        SkipSeparators(p, end);
        if (p < end && (*p == '0' || *p == '1'))
        {
            value = *p == '1';
            ++p;
            return true;
        }
        return false;
    };
    const auto number = [&](double &value) {
        SkipSeparators(p, end);
        return ParseNumber(p, end, value);
    };
    for (;;)
    {
        SkipSeparators(p, end);
        if (p >= end)
            break;
        if (std::isalpha(static_cast<unsigned char>(*p)))
        {
            command = *p++;
        }
        else if (command == 0)
        {
            break;
        }
        const bool rel = std::islower(static_cast<unsigned char>(command)) != 0;
        const char upper = static_cast<char>(std::toupper(static_cast<unsigned char>(command)));
        bool ok = true;
        switch (upper)
        {
        case 'M': {
            double x, y;
            if (!number(x) || !number(y))
            {
                ok = false;
                break;
            }
            if (rel)
            {
                x += cx;
                y += cy;
            }
            CGPathMoveToPoint(path, nullptr, x, y);
            open = true;
            cx = sx = x;
            cy = sy = y;
            command = rel ? 'l' : 'L';
            lastCommand = 'M';
            continue;
        }
        case 'L': {
            double x, y;
            if (!number(x) || !number(y))
            {
                ok = false;
                break;
            }
            if (rel)
            {
                x += cx;
                y += cy;
            }
            ensureOpen();
            CGPathAddLineToPoint(path, nullptr, x, y);
            cx = x;
            cy = y;
            break;
        }
        case 'H': {
            double x;
            if (!number(x))
            {
                ok = false;
                break;
            }
            if (rel)
                x += cx;
            ensureOpen();
            CGPathAddLineToPoint(path, nullptr, x, cy);
            cx = x;
            break;
        }
        case 'V': {
            double y;
            if (!number(y))
            {
                ok = false;
                break;
            }
            if (rel)
                y += cy;
            ensureOpen();
            CGPathAddLineToPoint(path, nullptr, cx, y);
            cy = y;
            break;
        }
        case 'C':
        case 'S': {
            double x1, y1, x2, y2, x, y;
            if (upper == 'C')
            {
                if (!number(x1) || !number(y1))
                {
                    ok = false;
                    break;
                }
                if (rel)
                {
                    x1 += cx;
                    y1 += cy;
                }
            }
            else
            {
                const bool reflect = lastCommand == 'C' || lastCommand == 'S';
                x1 = reflect ? 2 * cx - lastCtrlX : cx;
                y1 = reflect ? 2 * cy - lastCtrlY : cy;
            }
            if (!number(x2) || !number(y2) || !number(x) || !number(y))
            {
                ok = false;
                break;
            }
            if (rel)
            {
                x2 += cx;
                y2 += cy;
                x += cx;
                y += cy;
            }
            ensureOpen();
            CGPathAddCurveToPoint(path, nullptr, x1, y1, x2, y2, x, y);
            lastCtrlX = x2;
            lastCtrlY = y2;
            cx = x;
            cy = y;
            lastCommand = upper;
            continue;
        }
        case 'Q':
        case 'T': {
            double x1, y1, x, y;
            if (upper == 'Q')
            {
                if (!number(x1) || !number(y1))
                {
                    ok = false;
                    break;
                }
                if (rel)
                {
                    x1 += cx;
                    y1 += cy;
                }
            }
            else
            {
                const bool reflect = lastCommand == 'Q' || lastCommand == 'T';
                x1 = reflect ? 2 * cx - lastCtrlX : cx;
                y1 = reflect ? 2 * cy - lastCtrlY : cy;
            }
            if (!number(x) || !number(y))
            {
                ok = false;
                break;
            }
            if (rel)
            {
                x += cx;
                y += cy;
            }
            ensureOpen();
            CGPathAddQuadCurveToPoint(path, nullptr, x1, y1, x, y);
            lastCtrlX = x1;
            lastCtrlY = y1;
            cx = x;
            cy = y;
            lastCommand = upper;
            continue;
        }
        case 'A': {
            double rx, ry, angle, x, y;
            bool large = false, sweep = false;
            if (!number(rx) || !number(ry) || !number(angle) || !flag(large) || !flag(sweep) || !number(x) ||
                !number(y))
            {
                ok = false;
                break;
            }
            if (rel)
            {
                x += cx;
                y += cy;
            }
            ensureOpen();
            AddArc(path, cx, cy, rx, ry, angle, large, sweep, x, y);
            cx = x;
            cy = y;
            break;
        }
        case 'Z':
            if (open)
            {
                CGPathCloseSubpath(path);
            }
            open = false;
            cx = sx;
            cy = sy;
            lastCommand = 'Z';
            // A command letter must follow; numbers here would be an error.
            command = 0;
            continue;
        default:
            ok = false;
            break;
        }
        if (!ok)
            break;
        lastCommand = upper;
    }
    return path;
}

// ---- XML ----------------------------------------------------------------------------------------
std::string DecodeEntities(std::string_view text)
{
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i)
    {
        if (text[i] != '&')
        {
            out.push_back(text[i]);
            continue;
        }
        const size_t semi = text.find(';', i);
        if (semi == std::string_view::npos || semi - i > 10)
        {
            out.push_back('&');
            continue;
        }
        const std::string_view name = text.substr(i + 1, semi - i - 1);
        if (name == "amp")
            out.push_back('&');
        else if (name == "lt")
            out.push_back('<');
        else if (name == "gt")
            out.push_back('>');
        else if (name == "quot")
            out.push_back('"');
        else if (name == "apos")
            out.push_back('\'');
        else if (!name.empty() && name[0] == '#')
        {
            uint32_t cp = 0;
            if (name.size() > 1 && (name[1] == 'x' || name[1] == 'X'))
                cp = static_cast<uint32_t>(std::strtoul(std::string(name.substr(2)).c_str(), nullptr, 16));
            else
                cp = static_cast<uint32_t>(std::strtoul(std::string(name.substr(1)).c_str(), nullptr, 10));
            AppendUtf8(out, cp);
        }
        else
        {
            out.append(text.substr(i, semi - i + 1));
        }
        i = semi;
    }
    return out;
}

class SvgDocumentImpl;

class SvgElementImpl final : public com::ComObject<QuartzSvgElement>
{
  public:
    explicit SvgElementImpl(std::string tag) : tag_(std::move(tag))
    {
        SetTagKind();
    }
    ~SvgElementImpl() override
    {
        if (cachedPath_)
            CGPathRelease(cachedPath_);
    }

    // ---- QuartzResource
    void STDMETHODCALLTYPE GetFactory(QuartzFactory **factory) const override;

    // ---- QuartzSvgElement
    void STDMETHODCALLTYPE GetDocument(QuartzSvgDocument **document) override;
    HRESULT STDMETHODCALLTYPE GetTagName(WCHAR *name, UINT32 nameCount) override
    {
        const std::wstring wide = Utf8ToWide(tag_);
        if (!name || nameCount <= wide.size())
            return E_INVALIDARG;
        std::copy(wide.begin(), wide.end(), name);
        name[wide.size()] = 0;
        return S_OK;
    }
    UINT32 STDMETHODCALLTYPE GetTagNameLength() override
    {
        return static_cast<UINT32>(Utf8ToWide(tag_).size());
    }
    BOOL STDMETHODCALLTYPE IsTextContent() override
    {
        return FALSE;
    }
    void STDMETHODCALLTYPE GetParent(QuartzSvgElement **parent) override
    {
        *parent = parent_;
        if (parent_)
            parent_->AddRef();
    }
    BOOL STDMETHODCALLTYPE HasChildren() override
    {
        return children_.empty() ? FALSE : TRUE;
    }
    void STDMETHODCALLTYPE GetFirstChild(QuartzSvgElement **child) override
    {
        *child = children_.empty() ? nullptr : children_.front().Get();
        if (*child)
            (*child)->AddRef();
    }
    void STDMETHODCALLTYPE GetLastChild(QuartzSvgElement **child) override
    {
        *child = children_.empty() ? nullptr : children_.back().Get();
        if (*child)
            (*child)->AddRef();
    }
    HRESULT STDMETHODCALLTYPE GetPreviousChild(QuartzSvgElement *referenceChild,
                                               QuartzSvgElement **previousChild) override
    {
        return Sibling(referenceChild, -1, previousChild);
    }
    HRESULT STDMETHODCALLTYPE GetNextChild(QuartzSvgElement *referenceChild, QuartzSvgElement **nextChild) override
    {
        return Sibling(referenceChild, 1, nextChild);
    }
    BOOL STDMETHODCALLTYPE IsAttributeSpecified(const WCHAR *name, BOOL *inherited) override
    {
        if (inherited)
            *inherited = FALSE;
        return FindAttribute(WideToUtf8(name)) ? TRUE : FALSE;
    }
    UINT32 STDMETHODCALLTYPE GetSpecifiedAttributeCount() override
    {
        return static_cast<UINT32>(attributes_.size());
    }
    HRESULT STDMETHODCALLTYPE RemoveAttribute(const WCHAR *name) override
    {
        const std::string key = WideToUtf8(name);
        const auto it = std::find_if(attributes_.begin(), attributes_.end(),
                                     [&](const auto &entry) { return entry.first == key; });
        if (it == attributes_.end())
            return E_INVALIDARG;
        attributes_.erase(it);
        Invalidate();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetAttributeValue(const WCHAR *name, QUARTZ_SVG_ATTRIBUTE_POD_TYPE type,
                                                const void *value, UINT32 valueSizeInBytes) override;
    HRESULT STDMETHODCALLTYPE SetAttributeValue(const WCHAR *name, QUARTZ_SVG_ATTRIBUTE_STRING_TYPE type,
                                                const WCHAR *value) override
    {
        (void)type;
        if (!name || !value)
            return E_INVALIDARG;
        SetAttribute(WideToUtf8(name), WideToUtf8(value));
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetAttributeValue(const WCHAR *name, QUARTZ_SVG_ATTRIBUTE_POD_TYPE type, void *value,
                                                UINT32 valueSizeInBytes) override;
    HRESULT STDMETHODCALLTYPE GetAttributeValue(const WCHAR *name, QUARTZ_SVG_ATTRIBUTE_STRING_TYPE type,
                                                WCHAR *value, UINT32 valueCount) override
    {
        (void)type;
        const std::string *found = FindAttribute(WideToUtf8(name));
        if (!found)
            return E_INVALIDARG;
        const std::wstring wide = Utf8ToWide(*found);
        if (!value || valueCount <= wide.size())
            return E_NOT_SUFFICIENT_BUFFER;
        std::copy(wide.begin(), wide.end(), value);
        value[wide.size()] = 0;
        return S_OK;
    }

    using QuartzSvgElement::GetAttributeValue;
    using QuartzSvgElement::SetAttributeValue;

    // ---- internal
    enum class Kind
    {
        Other,
        Svg,
        Group,
        Path,
        Rect,
        Circle,
        Ellipse,
        Line,
        Polyline,
        Polygon,
        Use,
        Symbol,
        NonRendering, // defs, clipPath, gradients, mask, style, title, ...
    };

    const std::string *FindAttribute(const std::string &name) const
    {
        for (const auto &entry : attributes_)
            if (entry.first == name)
                return &entry.second;
        return nullptr;
    }
    void SetAttribute(const std::string &name, std::string value)
    {
        for (auto &entry : attributes_)
        {
            if (entry.first == name)
            {
                entry.second = std::move(value);
                Invalidate();
                return;
            }
        }
        attributes_.emplace_back(name, std::move(value));
        Invalidate();
    }
    // Style declarations override presentation attributes.
    const std::string *Property(const std::string &name)
    {
        EnsureStyle();
        const auto found = style_.find(name);
        if (found != style_.end())
            return &found->second;
        return FindAttribute(name);
    }
    void AppendChild(AppleRef<SvgElementImpl> child)
    {
        child->parent_ = this;
        children_.push_back(std::move(child));
    }
    void SetDocument(SvgDocumentImpl *document)
    {
        document_ = document;
        for (auto &child : children_)
            child->SetDocument(document);
    }

    const std::string &Tag() const
    {
        return tag_;
    }
    Kind GetKind() const
    {
        return kind_;
    }
    const std::vector<AppleRef<SvgElementImpl>> &Children() const
    {
        return children_;
    }
    SvgElementImpl *FindById(const std::string &id)
    {
        const std::string *mine = FindAttribute("id");
        if (mine && *mine == id)
            return this;
        for (auto &child : children_)
            if (SvgElementImpl *found = child->FindById(id))
                return found;
        return nullptr;
    }

    // Geometry in the element's user space, cached per reference viewport (for percentages).
    CGPathRef Geometry(double refWidth, double refHeight);
    const CGAffineTransform &Transform()
    {
        EnsureTransform();
        return transform_;
    }

  private:
    void SetTagKind()
    {
        std::string t = tag_;
        const size_t colon = t.find(':');
        if (colon != std::string::npos)
            t = t.substr(colon + 1);
        if (t == "svg")
            kind_ = Kind::Svg;
        else if (t == "g" || t == "a" || t == "switch")
            kind_ = Kind::Group;
        else if (t == "path")
            kind_ = Kind::Path;
        else if (t == "rect")
            kind_ = Kind::Rect;
        else if (t == "circle")
            kind_ = Kind::Circle;
        else if (t == "ellipse")
            kind_ = Kind::Ellipse;
        else if (t == "line")
            kind_ = Kind::Line;
        else if (t == "polyline")
            kind_ = Kind::Polyline;
        else if (t == "polygon")
            kind_ = Kind::Polygon;
        else if (t == "use")
            kind_ = Kind::Use;
        else if (t == "symbol")
            kind_ = Kind::Symbol;
        else if (t == "defs" || t == "clipPath" || t == "linearGradient" || t == "radialGradient" || t == "mask" ||
                 t == "pattern" || t == "marker" || t == "style" || t == "title" || t == "desc" || t == "metadata" ||
                 t == "filter" || t == "text")
            kind_ = Kind::NonRendering;
        else
            kind_ = Kind::Other;
    }
    void Invalidate()
    {
        styleParsed_ = false;
        transformParsed_ = false;
        if (cachedPath_)
        {
            CGPathRelease(cachedPath_);
            cachedPath_ = nullptr;
        }
    }
    void EnsureStyle()
    {
        if (styleParsed_)
            return;
        styleParsed_ = true;
        style_.clear();
        const std::string *style = FindAttribute("style");
        if (!style)
            return;
        std::string_view rest(*style);
        while (!rest.empty())
        {
            const size_t semi = rest.find(';');
            const std::string_view decl = rest.substr(0, semi);
            rest = semi == std::string_view::npos ? std::string_view() : rest.substr(semi + 1);
            const size_t colon = decl.find(':');
            if (colon == std::string_view::npos)
                continue;
            std::string_view value = Trim(decl.substr(colon + 1));
            const size_t important = value.find("!important");
            if (important != std::string_view::npos)
                value = Trim(value.substr(0, important));
            style_[Lower(Trim(decl.substr(0, colon)))] = std::string(value);
        }
    }
    void EnsureTransform()
    {
        if (transformParsed_)
            return;
        transformParsed_ = true;
        const std::string *text = FindAttribute("transform");
        transform_ = text ? ParseTransform(*text) : CGAffineTransformIdentity;
    }
    HRESULT Sibling(QuartzSvgElement *reference, int direction, QuartzSvgElement **out)
    {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        for (size_t i = 0; i < children_.size(); ++i)
        {
            if (static_cast<QuartzSvgElement *>(children_[i].Get()) == reference)
            {
                const ptrdiff_t next = static_cast<ptrdiff_t>(i) + direction;
                if (next >= 0 && next < static_cast<ptrdiff_t>(children_.size()))
                {
                    *out = children_[static_cast<size_t>(next)].Get();
                    (*out)->AddRef();
                }
                return S_OK;
            }
        }
        return E_INVALIDARG;
    }

    std::string tag_;
    Kind kind_ = Kind::Other;
    std::vector<std::pair<std::string, std::string>> attributes_;
    std::map<std::string, std::string> style_;
    bool styleParsed_ = false;
    CGAffineTransform transform_ = CGAffineTransformIdentity;
    bool transformParsed_ = false;
    std::vector<AppleRef<SvgElementImpl>> children_;
    SvgElementImpl *parent_ = nullptr;
    SvgDocumentImpl *document_ = nullptr;
    CGPathRef cachedPath_ = nullptr;
    double cachedRefWidth_ = -1.0;
    double cachedRefHeight_ = -1.0;
};

class SvgDocumentImpl final : public com::ComObject<QuartzSvgDocument>
{
  public:
    SvgDocumentImpl(QuartzFactory *factory, QUARTZ_SIZE_F viewport) : factory_(factory), viewport_(viewport)
    {
    }
    ~SvgDocumentImpl() override
    {
        if (root_)
            root_->SetDocument(nullptr);
    }

    void STDMETHODCALLTYPE GetFactory(QuartzFactory **factory) const override
    {
        *factory = factory_.Get();
        if (*factory)
            (*factory)->AddRef();
    }
    HRESULT STDMETHODCALLTYPE SetViewportSize(QUARTZ_SIZE_F viewportSize) override
    {
        viewport_ = viewportSize;
        return S_OK;
    }
    QUARTZ_SIZE_F STDMETHODCALLTYPE GetViewportSize() const override
    {
        return viewport_;
    }
    HRESULT STDMETHODCALLTYPE SetRoot(QuartzSvgElement *root) override
    {
        auto *impl = dynamic_cast<SvgElementImpl *>(root);
        if (root && !impl)
            return E_INVALIDARG;
        if (root_)
            root_->SetDocument(nullptr);
        root_ = impl;
        if (root_)
            root_->SetDocument(this);
        return S_OK;
    }
    void STDMETHODCALLTYPE GetRoot(QuartzSvgElement **root) override
    {
        *root = root_.Get();
        if (*root)
            (*root)->AddRef();
    }
    HRESULT STDMETHODCALLTYPE FindElementById(const WCHAR *id, QuartzSvgElement **svgElement) override
    {
        if (!svgElement)
            return E_POINTER;
        *svgElement = root_ ? root_->FindById(WideToUtf8(id)) : nullptr;
        if (*svgElement)
            (*svgElement)->AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Serialize(IStream *, QuartzSvgElement *) override
    {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE Deserialize(IStream *, QuartzSvgElement **) override
    {
        return E_NOTIMPL;
    }

    SvgElementImpl *Root() const
    {
        return root_.Get();
    }
    SvgElementImpl *ById(const std::string &id)
    {
        const auto found = idCache_.find(id);
        if (found != idCache_.end())
            return found->second;
        SvgElementImpl *element = root_ ? root_->FindById(id) : nullptr;
        idCache_[id] = element;
        return element;
    }
    void ClearIdCache()
    {
        idCache_.clear();
    }

  private:
    AppleRef<QuartzFactory> factory_;
    QUARTZ_SIZE_F viewport_;
    AppleRef<SvgElementImpl> root_;
    std::unordered_map<std::string, SvgElementImpl *> idCache_;
};

void SvgElementImpl::GetFactory(QuartzFactory **factory) const
{
    *factory = nullptr;
    if (document_)
        document_->GetFactory(factory);
}

void SvgElementImpl::GetDocument(QuartzSvgDocument **document)
{
    *document = document_;
    if (document_)
        document_->AddRef();
}

std::string FormatNumber(double value)
{
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "%.9g", value);
    return buffer;
}

// Length with unit; percentages resolved against `reference`.
bool ParseLength(std::string_view text, double reference, double &value, bool *isPercent = nullptr)
{
    text = Trim(text);
    const char *p = text.data();
    const char *end = p + text.size();
    double number = 0.0;
    if (!ParseNumber(p, end, number))
        return false;
    const std::string unit = Lower(Trim(std::string_view(p, static_cast<size_t>(end - p))));
    if (isPercent)
        *isPercent = unit == "%";
    if (unit.empty() || unit == "px")
        value = number;
    else if (unit == "%")
        value = number * reference / 100.0;
    else if (unit == "pt")
        value = number * 4.0 / 3.0;
    else if (unit == "pc")
        value = number * 16.0;
    else if (unit == "in")
        value = number * 96.0;
    else if (unit == "cm")
        value = number * 96.0 / 2.54;
    else if (unit == "mm")
        value = number * 96.0 / 25.4;
    else if (unit == "em" || unit == "rem")
        value = number * 16.0;
    else
        value = number;
    return true;
}

HRESULT SvgElementImpl::SetAttributeValue(const WCHAR *name, QUARTZ_SVG_ATTRIBUTE_POD_TYPE type, const void *value,
                                          UINT32 valueSizeInBytes)
{
    if (!name || !value)
        return E_INVALIDARG;
    const std::string key = WideToUtf8(name);
    switch (type)
    {
    case QUARTZ_SVG_ATTRIBUTE_POD_TYPE_FLOAT:
        if (valueSizeInBytes != sizeof(FLOAT))
            return E_INVALIDARG;
        SetAttribute(key, FormatNumber(*static_cast<const FLOAT *>(value)));
        return S_OK;
    case QUARTZ_SVG_ATTRIBUTE_POD_TYPE_LENGTH: {
        if (valueSizeInBytes != sizeof(QUARTZ_SVG_LENGTH))
            return E_INVALIDARG;
        const auto *length = static_cast<const QUARTZ_SVG_LENGTH *>(value);
        SetAttribute(key, FormatNumber(length->value) +
                              (length->units == QUARTZ_SVG_LENGTH_UNITS_PERCENTAGE ? "%" : ""));
        return S_OK;
    }
    case QUARTZ_SVG_ATTRIBUTE_POD_TYPE_VIEWBOX: {
        if (valueSizeInBytes != sizeof(QUARTZ_SVG_VIEWBOX))
            return E_INVALIDARG;
        const auto *box = static_cast<const QUARTZ_SVG_VIEWBOX *>(value);
        SetAttribute(key, FormatNumber(box->x) + " " + FormatNumber(box->y) + " " + FormatNumber(box->width) + " " +
                              FormatNumber(box->height));
        return S_OK;
    }
    case QUARTZ_SVG_ATTRIBUTE_POD_TYPE_COLOR: {
        if (valueSizeInBytes != sizeof(QUARTZ_COLOR_F))
            return E_INVALIDARG;
        const auto *color = static_cast<const QUARTZ_COLOR_F *>(value);
        char buffer[96];
        std::snprintf(buffer, sizeof(buffer), "rgba(%d,%d,%d,%g)", static_cast<int>(std::lround(color->r * 255.0f)),
                      static_cast<int>(std::lround(color->g * 255.0f)),
                      static_cast<int>(std::lround(color->b * 255.0f)), static_cast<double>(color->a));
        SetAttribute(key, buffer);
        return S_OK;
    }
    case QUARTZ_SVG_ATTRIBUTE_POD_TYPE_MATRIX: {
        if (valueSizeInBytes != sizeof(QUARTZ_MATRIX_3X2_F))
            return E_INVALIDARG;
        const auto *m = static_cast<const QUARTZ_MATRIX_3X2_F *>(value);
        SetAttribute(key, "matrix(" + FormatNumber(m->_11) + " " + FormatNumber(m->_12) + " " + FormatNumber(m->_21) +
                              " " + FormatNumber(m->_22) + " " + FormatNumber(m->_31) + " " + FormatNumber(m->_32) +
                              ")");
        return S_OK;
    }
    default:
        return E_NOTIMPL;
    }
}

HRESULT SvgElementImpl::GetAttributeValue(const WCHAR *name, QUARTZ_SVG_ATTRIBUTE_POD_TYPE type, void *value,
                                          UINT32 valueSizeInBytes)
{
    if (!name || !value)
        return E_INVALIDARG;
    const std::string *text = FindAttribute(WideToUtf8(name));
    if (!text)
        return E_INVALIDARG;
    switch (type)
    {
    case QUARTZ_SVG_ATTRIBUTE_POD_TYPE_FLOAT: {
        double v = 0;
        if (valueSizeInBytes != sizeof(FLOAT) || !ParseLength(*text, 0.0, v))
            return E_INVALIDARG;
        *static_cast<FLOAT *>(value) = static_cast<FLOAT>(v);
        return S_OK;
    }
    case QUARTZ_SVG_ATTRIBUTE_POD_TYPE_LENGTH: {
        if (valueSizeInBytes != sizeof(QUARTZ_SVG_LENGTH))
            return E_INVALIDARG;
        bool percent = false;
        double v = 0;
        if (!ParseLength(*text, 100.0, v, &percent))
            return E_INVALIDARG;
        auto *length = static_cast<QUARTZ_SVG_LENGTH *>(value);
        length->value = static_cast<FLOAT>(v);
        length->units = percent ? QUARTZ_SVG_LENGTH_UNITS_PERCENTAGE : QUARTZ_SVG_LENGTH_UNITS_NUMBER;
        return S_OK;
    }
    case QUARTZ_SVG_ATTRIBUTE_POD_TYPE_VIEWBOX: {
        const std::vector<double> numbers = ParseNumberList(*text);
        if (valueSizeInBytes != sizeof(QUARTZ_SVG_VIEWBOX) || numbers.size() != 4)
            return E_INVALIDARG;
        *static_cast<QUARTZ_SVG_VIEWBOX *>(value) = {static_cast<FLOAT>(numbers[0]), static_cast<FLOAT>(numbers[1]),
                                                   static_cast<FLOAT>(numbers[2]), static_cast<FLOAT>(numbers[3])};
        return S_OK;
    }
    case QUARTZ_SVG_ATTRIBUTE_POD_TYPE_COLOR: {
        Rgba color;
        if (valueSizeInBytes != sizeof(QUARTZ_COLOR_F) || !ParseColor(*text, color))
            return E_INVALIDARG;
        *static_cast<QUARTZ_COLOR_F *>(value) = {static_cast<FLOAT>(color.r), static_cast<FLOAT>(color.g),
                                               static_cast<FLOAT>(color.b), static_cast<FLOAT>(color.a)};
        return S_OK;
    }
    case QUARTZ_SVG_ATTRIBUTE_POD_TYPE_MATRIX: {
        if (valueSizeInBytes != sizeof(QUARTZ_MATRIX_3X2_F))
            return E_INVALIDARG;
        const CGAffineTransform t = ParseTransform(*text);
        *static_cast<QUARTZ_MATRIX_3X2_F *>(value) = Quartz::Matrix3x2F(
            static_cast<FLOAT>(t.a), static_cast<FLOAT>(t.b), static_cast<FLOAT>(t.c), static_cast<FLOAT>(t.d),
            static_cast<FLOAT>(t.tx), static_cast<FLOAT>(t.ty));
        return S_OK;
    }
    default:
        return E_NOTIMPL;
    }
}

double AttrLength(SvgElementImpl *element, const char *name, double reference, double fallback = 0.0)
{
    const std::string *text = element->FindAttribute(name);
    double value = fallback;
    if (!text || !ParseLength(*text, reference, value))
        return fallback;
    return value;
}

CGPathRef SvgElementImpl::Geometry(double refWidth, double refHeight)
{
    if (cachedPath_ && cachedRefWidth_ == refWidth && cachedRefHeight_ == refHeight)
        return cachedPath_;
    if (cachedPath_)
    {
        CGPathRelease(cachedPath_);
        cachedPath_ = nullptr;
    }
    cachedRefWidth_ = refWidth;
    cachedRefHeight_ = refHeight;
    const double refDiag = std::sqrt((refWidth * refWidth + refHeight * refHeight) / 2.0);
    CGMutablePathRef path = nullptr;
    switch (kind_)
    {
    case Kind::Path: {
        const std::string *d = FindAttribute("d");
        path = ParsePathData(d ? std::string_view(*d) : std::string_view());
        break;
    }
    case Kind::Rect: {
        const double x = AttrLength(this, "x", refWidth);
        const double y = AttrLength(this, "y", refHeight);
        const double w = AttrLength(this, "width", refWidth);
        const double h = AttrLength(this, "height", refHeight);
        path = CGPathCreateMutable();
        if (w > 0 && h > 0)
        {
            const bool hasRx = FindAttribute("rx") != nullptr;
            const bool hasRy = FindAttribute("ry") != nullptr;
            double rx = AttrLength(this, "rx", refWidth, -1.0);
            double ry = AttrLength(this, "ry", refHeight, -1.0);
            if (!hasRx || rx < 0)
                rx = hasRy && ry > 0 ? ry : 0.0;
            if (!hasRy || ry < 0)
                ry = rx;
            rx = std::min(rx, w / 2.0);
            ry = std::min(ry, h / 2.0);
            if (rx > 0 && ry > 0)
                CGPathAddRoundedRect(path, nullptr, CGRectMake(x, y, w, h), rx, ry);
            else
                CGPathAddRect(path, nullptr, CGRectMake(x, y, w, h));
        }
        break;
    }
    case Kind::Circle: {
        const double cx = AttrLength(this, "cx", refWidth);
        const double cy = AttrLength(this, "cy", refHeight);
        const double r = AttrLength(this, "r", refDiag);
        path = CGPathCreateMutable();
        if (r > 0)
            CGPathAddEllipseInRect(path, nullptr, CGRectMake(cx - r, cy - r, 2 * r, 2 * r));
        break;
    }
    case Kind::Ellipse: {
        const double cx = AttrLength(this, "cx", refWidth);
        const double cy = AttrLength(this, "cy", refHeight);
        const double rx = AttrLength(this, "rx", refWidth);
        const double ry = AttrLength(this, "ry", refHeight);
        path = CGPathCreateMutable();
        if (rx > 0 && ry > 0)
            CGPathAddEllipseInRect(path, nullptr, CGRectMake(cx - rx, cy - ry, 2 * rx, 2 * ry));
        break;
    }
    case Kind::Line: {
        path = CGPathCreateMutable();
        CGPathMoveToPoint(path, nullptr, AttrLength(this, "x1", refWidth), AttrLength(this, "y1", refHeight));
        CGPathAddLineToPoint(path, nullptr, AttrLength(this, "x2", refWidth), AttrLength(this, "y2", refHeight));
        break;
    }
    case Kind::Polyline:
    case Kind::Polygon: {
        path = CGPathCreateMutable();
        const std::string *points = FindAttribute("points");
        const std::vector<double> values = points ? ParseNumberList(*points) : std::vector<double>();
        for (size_t i = 0; i + 1 < values.size(); i += 2)
        {
            if (i == 0)
                CGPathMoveToPoint(path, nullptr, values[i], values[i + 1]);
            else
                CGPathAddLineToPoint(path, nullptr, values[i], values[i + 1]);
        }
        if (kind_ == Kind::Polygon && values.size() >= 4)
            CGPathCloseSubpath(path);
        break;
    }
    default:
        break;
    }
    cachedPath_ = path;
    return cachedPath_;
}

// ---- parsing the document -----------------------------------------------------------------------
class XmlParser
{
  public:
    XmlParser(const char *data, size_t size) : p_(data), end_(data + size)
    {
        if (size >= 3 && static_cast<unsigned char>(data[0]) == 0xEF && static_cast<unsigned char>(data[1]) == 0xBB &&
            static_cast<unsigned char>(data[2]) == 0xBF)
            p_ += 3;
    }

    AppleRef<SvgElementImpl> Parse()
    {
        AppleRef<SvgElementImpl> root;
        std::vector<SvgElementImpl *> stack;
        while (p_ < end_)
        {
            if (*p_ != '<')
            {
                ++p_;
                continue;
            }
            if (StartsWith("<!--"))
            {
                Skip("-->");
                continue;
            }
            if (StartsWith("<![CDATA["))
            {
                Skip("]]>");
                continue;
            }
            if (StartsWith("<?"))
            {
                Skip("?>");
                continue;
            }
            if (StartsWith("<!"))
            {
                SkipDoctype();
                continue;
            }
            if (StartsWith("</"))
            {
                p_ += 2;
                while (p_ < end_ && *p_ != '>')
                    ++p_;
                if (p_ < end_)
                    ++p_;
                if (!stack.empty())
                    stack.pop_back();
                continue;
            }
            ++p_; // '<'
            const std::string name = ReadName();
            if (name.empty())
                return nullptr;
            AppleRef<SvgElementImpl> element;
            element.Attach(new SvgElementImpl(name));
            bool selfClosing = false;
            for (;;)
            {
                SkipSpace();
                if (p_ >= end_)
                    return nullptr;
                if (*p_ == '/')
                {
                    selfClosing = true;
                    ++p_;
                    continue;
                }
                if (*p_ == '>')
                {
                    ++p_;
                    break;
                }
                const std::string attrName = ReadName();
                if (attrName.empty())
                    return nullptr;
                SkipSpace();
                std::string value;
                if (p_ < end_ && *p_ == '=')
                {
                    ++p_;
                    SkipSpace();
                    if (p_ < end_ && (*p_ == '"' || *p_ == '\''))
                    {
                        const char quote = *p_++;
                        const char *start = p_;
                        while (p_ < end_ && *p_ != quote)
                            ++p_;
                        value = DecodeEntities(std::string_view(start, static_cast<size_t>(p_ - start)));
                        if (p_ < end_)
                            ++p_;
                    }
                }
                element->SetAttribute(attrName, std::move(value));
            }
            SvgElementImpl *raw = element.Get();
            if (stack.empty())
            {
                if (root)
                    break; // a second top-level element: ignore the rest
                root = element;
            }
            else
            {
                stack.back()->AppendChild(element);
            }
            if (!selfClosing)
                stack.push_back(raw);
        }
        return root;
    }

  private:
    bool StartsWith(const char *text) const
    {
        const size_t n = std::strlen(text);
        return static_cast<size_t>(end_ - p_) >= n && std::memcmp(p_, text, n) == 0;
    }
    void Skip(const char *terminator)
    {
        const size_t n = std::strlen(terminator);
        while (p_ < end_ && !StartsWith(terminator))
            ++p_;
        p_ = std::min(p_ + n, end_);
    }
    void SkipDoctype()
    {
        int depth = 0;
        while (p_ < end_)
        {
            if (*p_ == '[')
                ++depth;
            else if (*p_ == ']')
                --depth;
            else if (*p_ == '>' && depth <= 0)
            {
                ++p_;
                return;
            }
            ++p_;
        }
    }
    void SkipSpace()
    {
        while (p_ < end_ && IsSpace(*p_))
            ++p_;
    }
    std::string ReadName()
    {
        const char *start = p_;
        while (p_ < end_ && !IsSpace(*p_) && *p_ != '>' && *p_ != '/' && *p_ != '=' && *p_ != '<')
            ++p_;
        return std::string(start, static_cast<size_t>(p_ - start));
    }

    const char *p_;
    const char *end_;
};

// ---- rendering ----------------------------------------------------------------------------------
struct Paint
{
    enum class Type
    {
        None,
        Color,
        CurrentColor,
    } type = Type::None;
    Rgba color;
};

struct Style
{
    Paint fill{Paint::Type::Color, {0, 0, 0, 1}};
    Paint stroke;
    Rgba currentColor{0, 0, 0, 1};
    double strokeWidth = 1.0;
    CGLineCap cap = kCGLineCapButt;
    CGLineJoin join = kCGLineJoinMiter;
    double miterLimit = 4.0;
    std::vector<double> dashes;
    double dashOffset = 0.0;
    bool fillEvenOdd = false;
    bool clipEvenOdd = false;
    double fillOpacity = 1.0;
    double strokeOpacity = 1.0;
    bool visible = true;
};

bool ParsePaint(std::string_view text, Paint &paint)
{
    text = Trim(text);
    if (text == "none")
    {
        paint.type = Paint::Type::None;
        return true;
    }
    if (text == "currentColor" || text == "currentcolor")
    {
        paint.type = Paint::Type::CurrentColor;
        return true;
    }
    if (text.rfind("url(", 0) == 0)
    {
        // Gradients and patterns are not supported; use the fallback colour if there is one.
        const size_t close = text.find(')');
        if (close != std::string_view::npos)
        {
            Paint fallback;
            if (ParsePaint(text.substr(close + 1), fallback) && !Trim(text.substr(close + 1)).empty())
            {
                paint = fallback;
                return true;
            }
        }
        paint.type = Paint::Type::None;
        return true;
    }
    Rgba color;
    if (!ParseColor(text, color))
        return false;
    paint.type = Paint::Type::Color;
    paint.color = color;
    return true;
}

double ParseOpacity(std::string_view text, double fallback)
{
    text = Trim(text);
    const char *p = text.data();
    const char *end = p + text.size();
    double v = 0;
    if (!ParseNumber(p, end, v))
        return fallback;
    if (p < end && *p == '%')
        v /= 100.0;
    return std::clamp(v, 0.0, 1.0);
}

bool IsInherit(const std::string *value)
{
    return value && Trim(*value) == "inherit";
}

void ApplyStyle(SvgElementImpl *element, Style &style)
{
    if (const std::string *v = element->Property("color"); v && !IsInherit(v))
    {
        Rgba c;
        if (ParseColor(*v, c))
            style.currentColor = c;
    }
    if (const std::string *v = element->Property("fill"); v && !IsInherit(v))
        ParsePaint(*v, style.fill);
    if (const std::string *v = element->Property("stroke"); v && !IsInherit(v))
        ParsePaint(*v, style.stroke);
    if (const std::string *v = element->Property("stroke-width"); v && !IsInherit(v))
    {
        double w = 0;
        if (ParseLength(*v, 100.0, w))
            style.strokeWidth = std::max(w, 0.0);
    }
    if (const std::string *v = element->Property("stroke-linecap"); v && !IsInherit(v))
    {
        const std::string_view t = Trim(*v);
        style.cap = t == "round" ? kCGLineCapRound : t == "square" ? kCGLineCapSquare : kCGLineCapButt;
    }
    if (const std::string *v = element->Property("stroke-linejoin"); v && !IsInherit(v))
    {
        const std::string_view t = Trim(*v);
        style.join = t == "round" ? kCGLineJoinRound : t == "bevel" ? kCGLineJoinBevel : kCGLineJoinMiter;
    }
    if (const std::string *v = element->Property("stroke-miterlimit"); v && !IsInherit(v))
    {
        const std::vector<double> n = ParseNumberList(*v);
        if (!n.empty() && n[0] >= 1.0)
            style.miterLimit = n[0];
    }
    if (const std::string *v = element->Property("stroke-dasharray"); v && !IsInherit(v))
    {
        if (Trim(*v) == "none")
            style.dashes.clear();
        else
        {
            style.dashes = ParseNumberList(*v);
            if (style.dashes.size() % 2 == 1)
                style.dashes.insert(style.dashes.end(), style.dashes.begin(), style.dashes.end());
            bool allZero = true;
            for (double d : style.dashes)
                if (d < 0)
                    style.dashes.clear();
                else if (d > 0)
                    allZero = false;
            if (allZero)
                style.dashes.clear();
        }
    }
    if (const std::string *v = element->Property("stroke-dashoffset"); v && !IsInherit(v))
        ParseLength(*v, 100.0, style.dashOffset);
    if (const std::string *v = element->Property("fill-rule"); v && !IsInherit(v))
        style.fillEvenOdd = Trim(*v) == "evenodd";
    if (const std::string *v = element->Property("clip-rule"); v && !IsInherit(v))
        style.clipEvenOdd = Trim(*v) == "evenodd";
    if (const std::string *v = element->Property("fill-opacity"); v && !IsInherit(v))
        style.fillOpacity = ParseOpacity(*v, 1.0);
    if (const std::string *v = element->Property("stroke-opacity"); v && !IsInherit(v))
        style.strokeOpacity = ParseOpacity(*v, 1.0);
    if (const std::string *v = element->Property("visibility"); v && !IsInherit(v))
    {
        const std::string_view t = Trim(*v);
        style.visible = !(t == "hidden" || t == "collapse");
    }
}

bool PaintColor(const Paint &paint, const Style &style, double opacity, CGFloat components[4])
{
    Rgba c;
    if (paint.type == Paint::Type::None)
        return false;
    c = paint.type == Paint::Type::CurrentColor ? style.currentColor : paint.color;
    components[0] = c.r;
    components[1] = c.g;
    components[2] = c.b;
    components[3] = c.a * opacity;
    return components[3] > 0.0;
}

struct RenderContext
{
    SvgDocumentImpl *document = nullptr;
    CGContextRef cg = nullptr;
    double refWidth = 0.0;
    double refHeight = 0.0;
};

void DrawShape(RenderContext &rc, SvgElementImpl *element, const Style &style)
{
    if (!style.visible)
        return;
    CGPathRef path = element->Geometry(rc.refWidth, rc.refHeight);
    if (!path || CGPathIsEmpty(path))
        return;
    CGFloat comps[4];
    const auto kind = element->GetKind();
    const bool fillable = kind != SvgElementImpl::Kind::Line;
    if (fillable && PaintColor(style.fill, style, style.fillOpacity, comps))
    {
        CGColorRef color = CGColorCreate(SvgSrgb(), comps);
        CGContextSetFillColorWithColor(rc.cg, color);
        CGColorRelease(color);
        CGContextBeginPath(rc.cg);
        CGContextAddPath(rc.cg, path);
        if (style.fillEvenOdd)
            CGContextEOFillPath(rc.cg);
        else
            CGContextFillPath(rc.cg);
    }
    if (style.strokeWidth > 0.0 && PaintColor(style.stroke, style, style.strokeOpacity, comps))
    {
        CGColorRef color = CGColorCreate(SvgSrgb(), comps);
        CGContextSetStrokeColorWithColor(rc.cg, color);
        CGColorRelease(color);
        CGContextSetLineWidth(rc.cg, style.strokeWidth);
        CGContextSetLineCap(rc.cg, style.cap);
        CGContextSetLineJoin(rc.cg, style.join);
        CGContextSetMiterLimit(rc.cg, style.miterLimit);
        if (!style.dashes.empty())
        {
            std::vector<CGFloat> dashes(style.dashes.begin(), style.dashes.end());
            CGContextSetLineDash(rc.cg, style.dashOffset, dashes.data(), dashes.size());
        }
        else
        {
            CGContextSetLineDash(rc.cg, 0, nullptr, 0);
        }
        CGContextBeginPath(rc.cg);
        CGContextAddPath(rc.cg, path);
        CGContextStrokePath(rc.cg);
    }
}

bool IsDisplayNone(SvgElementImpl *element)
{
    const std::string *v = element->Property("display");
    return v && Trim(*v) == "none";
}

SvgElementImpl *ResolveHref(RenderContext &rc, SvgElementImpl *element)
{
    const std::string *href = element->FindAttribute("href");
    if (!href)
        href = element->FindAttribute("xlink:href");
    if (!href)
        return nullptr;
    const std::string_view h = Trim(*href);
    if (h.empty() || h[0] != '#')
        return nullptr;
    return rc.document->ById(std::string(h.substr(1)));
}

// Collects the shapes of a clipPath (or of anything it references) into `out`, in the coordinate space
// that `base` maps from.
void CollectClipGeometry(RenderContext &rc, SvgElementImpl *element, CGAffineTransform base, CGMutablePathRef out,
                         bool &evenOdd, Style style, int depth)
{
    if (depth > 16 || IsDisplayNone(element))
        return;
    ApplyStyle(element, style);
    const CGAffineTransform local = CGAffineTransformConcat(element->Transform(), base);
    switch (element->GetKind())
    {
    case SvgElementImpl::Kind::Path:
    case SvgElementImpl::Kind::Rect:
    case SvgElementImpl::Kind::Circle:
    case SvgElementImpl::Kind::Ellipse:
    case SvgElementImpl::Kind::Polyline:
    case SvgElementImpl::Kind::Polygon:
        if (style.visible)
        {
            if (CGPathRef path = element->Geometry(rc.refWidth, rc.refHeight))
            {
                CGPathAddPath(out, &local, path);
                evenOdd = evenOdd || style.clipEvenOdd;
            }
        }
        break;
    case SvgElementImpl::Kind::Use:
        if (SvgElementImpl *target = ResolveHref(rc, element))
        {
            const CGAffineTransform shifted = CGAffineTransformConcat(
                CGAffineTransformMakeTranslation(AttrLength(element, "x", rc.refWidth),
                                                 AttrLength(element, "y", rc.refHeight)),
                local);
            CollectClipGeometry(rc, target, shifted, out, evenOdd, style, depth + 1);
        }
        break;
    default:
        if (element->Tag() == "clipPath" || element->GetKind() == SvgElementImpl::Kind::Group)
        {
            for (const auto &child : element->Children())
                CollectClipGeometry(rc, child.Get(), element->Tag() == "clipPath" ? base : local, out, evenOdd,
                                    style, depth + 1);
        }
        break;
    }
}

void UnionBounds(RenderContext &rc, SvgElementImpl *element, CGAffineTransform base, CGRect &bounds, int depth)
{
    if (depth > 16)
        return;
    const CGAffineTransform local = CGAffineTransformConcat(element->Transform(), base);
    if (CGPathRef path = element->Geometry(rc.refWidth, rc.refHeight))
    {
        if (!CGPathIsEmpty(path))
        {
            const CGRect box = CGRectApplyAffineTransform(CGPathGetPathBoundingBox(path), local);
            bounds = CGRectIsNull(bounds) ? box : CGRectUnion(bounds, box);
        }
    }
    for (const auto &child : element->Children())
        UnionBounds(rc, child.Get(), local, bounds, depth + 1);
}

void ApplyClipPath(RenderContext &rc, SvgElementImpl *element)
{
    const std::string *value = element->Property("clip-path");
    if (!value)
        return;
    const std::string_view v = Trim(*value);
    if (v.rfind("url(", 0) != 0)
        return;
    const size_t close = v.find(')');
    std::string_view id = Trim(v.substr(4, close == std::string_view::npos ? std::string_view::npos : close - 4));
    if (!id.empty() && (id.front() == '"' || id.front() == '\''))
        id = id.substr(1, id.size() >= 2 ? id.size() - 2 : 0);
    if (id.empty() || id[0] != '#')
        return;
    SvgElementImpl *clip = rc.document->ById(std::string(id.substr(1)));
    if (!clip || clip->Tag() != "clipPath")
        return;
    CGAffineTransform base = clip->Transform();
    const std::string *units = clip->FindAttribute("clipPathUnits");
    if (units && Trim(*units) == "objectBoundingBox")
    {
        CGRect bounds = CGRectNull;
        UnionBounds(rc, element, CGAffineTransformIdentity, bounds, 0);
        if (CGRectIsNull(bounds))
        {
            CGContextClipToRect(rc.cg, CGRectZero);
            return;
        }
        base = CGAffineTransformConcat(base, CGAffineTransformConcat(CGAffineTransformMakeScale(bounds.size.width,
                                                                                                bounds.size.height),
                                                                     CGAffineTransformMakeTranslation(bounds.origin.x,
                                                                                                      bounds.origin.y)));
    }
    CGMutablePathRef path = CGPathCreateMutable();
    bool evenOdd = false;
    for (const auto &child : clip->Children())
        CollectClipGeometry(rc, child.Get(), base, path, evenOdd, Style(), 0);
    if (CGPathIsEmpty(path))
    {
        CGContextClipToRect(rc.cg, CGRectZero);
    }
    else
    {
        CGContextBeginPath(rc.cg);
        CGContextAddPath(rc.cg, path);
        if (evenOdd)
            CGContextEOClip(rc.cg);
        else
            CGContextClip(rc.cg);
    }
    CGPathRelease(path);
}

void RenderElement(RenderContext &rc, SvgElementImpl *element, const Style &inherited, int depth);

void RenderChildren(RenderContext &rc, SvgElementImpl *element, const Style &style, int depth)
{
    for (const auto &child : element->Children())
        RenderElement(rc, child.Get(), style, depth + 1);
}

void RenderElement(RenderContext &rc, SvgElementImpl *element, const Style &inherited, int depth)
{
    using Kind = SvgElementImpl::Kind;
    const Kind kind = element->GetKind();
    if (depth > 32 || kind == Kind::NonRendering || kind == Kind::Other || kind == Kind::Symbol ||
        IsDisplayNone(element))
        return;

    Style style = inherited;
    ApplyStyle(element, style);
    double opacity = 1.0;
    if (const std::string *v = element->Property("opacity"))
        opacity = ParseOpacity(*v, 1.0);
    if (opacity <= 0.0)
        return;

    CGContextSaveGState(rc.cg);
    CGContextConcatCTM(rc.cg, element->Transform());
    ApplyClipPath(rc, element);
    const bool layer = opacity < 1.0;
    if (layer)
    {
        CGContextSetAlpha(rc.cg, opacity);
        CGContextBeginTransparencyLayer(rc.cg, nullptr);
        CGContextSetAlpha(rc.cg, 1.0);
    }

    switch (kind)
    {
    case Kind::Svg:
    case Kind::Group:
        RenderChildren(rc, element, style, depth);
        break;
    case Kind::Use: {
        SvgElementImpl *target = ResolveHref(rc, element);
        if (!target || target == element)
            break;
        CGContextTranslateCTM(rc.cg, AttrLength(element, "x", rc.refWidth), AttrLength(element, "y", rc.refHeight));
        if (target->GetKind() == Kind::Symbol)
        {
            // A symbol behaves like a group with its own viewBox, sized by the use element.
            const std::string *viewBox = target->FindAttribute("viewBox");
            const std::vector<double> box = viewBox ? ParseNumberList(*viewBox) : std::vector<double>();
            const double w = AttrLength(element, "width", rc.refWidth, rc.refWidth);
            const double h = AttrLength(element, "height", rc.refHeight, rc.refHeight);
            if (box.size() == 4 && box[2] > 0 && box[3] > 0)
            {
                const double s = std::min(w / box[2], h / box[3]);
                CGContextTranslateCTM(rc.cg, (w - box[2] * s) / 2.0, (h - box[3] * s) / 2.0);
                CGContextScaleCTM(rc.cg, s, s);
                CGContextTranslateCTM(rc.cg, -box[0], -box[1]);
            }
            Style symbolStyle = style;
            ApplyStyle(target, symbolStyle);
            RenderChildren(rc, target, symbolStyle, depth + 1);
        }
        else
        {
            RenderElement(rc, target, style, depth + 1);
        }
        break;
    }
    default:
        DrawShape(rc, element, style);
        break;
    }

    if (layer)
        CGContextEndTransparencyLayer(rc.cg);
    CGContextRestoreGState(rc.cg);
}
} // namespace

HRESULT CreateSvgDocument(QuartzFactory *factory, IStream *inputXmlStream, QUARTZ_SIZE_F viewportSize,
                          QuartzSvgDocument **document)
{
    if (!document)
        return E_POINTER;
    *document = nullptr;
    AppleRef<SvgDocumentImpl> created;
    created.Attach(new SvgDocumentImpl(factory, viewportSize));
    if (inputXmlStream)
    {
        std::string bytes;
        char buffer[16384];
        for (;;)
        {
            ULONG read = 0;
            const HRESULT hr = inputXmlStream->Read(buffer, sizeof(buffer), &read);
            if (FAILED(hr))
                return hr;
            bytes.append(buffer, read);
            if (hr == S_FALSE || read == 0)
                break;
        }
        XmlParser parser(bytes.data(), bytes.size());
        AppleRef<SvgElementImpl> root = parser.Parse();
        if (!root || root->GetKind() != SvgElementImpl::Kind::Svg)
            return E_INVALIDARG;
        created->SetRoot(root.Get());
    }
    else
    {
        AppleRef<SvgElementImpl> root;
        root.Attach(new SvgElementImpl("svg"));
        created->SetRoot(root.Get());
    }
    *document = created.Detach();
    return S_OK;
}

void DrawSvgDocument(QuartzSvgDocument *document, CGContextRef context)
{
    auto *impl = dynamic_cast<SvgDocumentImpl *>(document);
    if (!impl || !context || !impl->Root())
        return;
    impl->ClearIdCache();
    SvgElementImpl *root = impl->Root();
    const QUARTZ_SIZE_F viewport = impl->GetViewportSize();
    const double width = AttrLength(root, "width", viewport.width, viewport.width);
    const double height = AttrLength(root, "height", viewport.height, viewport.height);
    if (width <= 0.0 || height <= 0.0)
        return;

    RenderContext rc;
    rc.document = impl;
    rc.cg = context;
    rc.refWidth = width;
    rc.refHeight = height;

    CGContextSaveGState(context);
    CGContextClipToRect(context, CGRectMake(0, 0, width, height));
    const std::string *viewBoxText = root->FindAttribute("viewBox");
    const std::vector<double> box = viewBoxText ? ParseNumberList(*viewBoxText) : std::vector<double>();
    if (box.size() == 4)
    {
        if (box[2] <= 0.0 || box[3] <= 0.0)
        {
            CGContextRestoreGState(context);
            return;
        }
        double sx = width / box[2];
        double sy = height / box[3];
        double tx = 0.0;
        double ty = 0.0;
        std::string align = "xmidymid";
        bool slice = false;
        if (const std::string *par = root->FindAttribute("preserveAspectRatio"))
        {
            const std::string lower = Lower(Trim(*par));
            size_t start = lower.rfind("defer", 0) == 0 ? 5 : 0;
            const std::string_view rest = Trim(std::string_view(lower).substr(start));
            const size_t space = rest.find(' ');
            align = std::string(rest.substr(0, space));
            slice = space != std::string_view::npos && Trim(rest.substr(space)) == "slice";
        }
        if (align != "none")
        {
            const double s = slice ? std::max(sx, sy) : std::min(sx, sy);
            sx = sy = s;
            const double extraX = width - box[2] * s;
            const double extraY = height - box[3] * s;
            if (align.find("xmid") != std::string::npos)
                tx = extraX / 2.0;
            else if (align.find("xmax") != std::string::npos)
                tx = extraX;
            if (align.find("ymid") != std::string::npos)
                ty = extraY / 2.0;
            else if (align.find("ymax") != std::string::npos)
                ty = extraY;
        }
        CGContextTranslateCTM(context, tx, ty);
        CGContextScaleCTM(context, sx, sy);
        CGContextTranslateCTM(context, -box[0], -box[1]);
        rc.refWidth = box[2];
        rc.refHeight = box[3];
    }
    // The root's own transform, style and children; its x/y/width/height were applied above.
    Style style;
    ApplyStyle(root, style);
    double opacity = 1.0;
    if (const std::string *v = root->Property("opacity"))
        opacity = ParseOpacity(*v, 1.0);
    if (opacity > 0.0 && !IsDisplayNone(root))
    {
        CGContextConcatCTM(context, root->Transform());
        const bool layer = opacity < 1.0;
        if (layer)
        {
            CGContextSetAlpha(context, opacity);
            CGContextBeginTransparencyLayer(context, nullptr);
            CGContextSetAlpha(context, 1.0);
        }
        RenderChildren(rc, root, style, 0);
        if (layer)
            CGContextEndTransparencyLayer(context);
    }
    CGContextRestoreGState(context);
}
} // namespace msimeui::apple
