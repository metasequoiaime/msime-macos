// Quartz 几何：矩形、圆角矩形、椭圆、路径几何与 sink，全部落到 CGPath 上。
#include "quartz_internal.h"

#include <algorithm>
#include <cmath>

namespace msimeui::apple
{
namespace
{
CGRect ToCGRect(const QUARTZ_RECT_F &r)
{
    return CGRectMake(r.left, r.top, r.right - r.left, r.bottom - r.top);
}

CGPathRef TransformedCopy(CGPathRef path, const QUARTZ_MATRIX_3X2_F *transform)
{
    if (!transform)
    {
        return CGPathRetain(path);
    }
    const CGAffineTransform t = ToCG(*transform);
    return CGPathCreateCopyByTransformingPath(path, &t);
}

// 几何的公共实现：子类只提供路径。
template <class Interface>
class GeometryBase : public Resource<Interface>, public GeometryPaths
{
  public:
    using Resource<Interface>::Resource;

    HRESULT STDMETHODCALLTYPE GetBounds(const QUARTZ_MATRIX_3X2_F *worldTransform, QUARTZ_RECT_F *bounds) const override
    {
        CGPathRef path = TransformedCopy(this->StrokePath(), worldTransform);
        const CGRect box = CGPathGetPathBoundingBox(path);
        CGPathRelease(path);
        if (CGRectIsNull(box))
        {
            *bounds = {FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX};
            return S_OK;
        }
        *bounds = {static_cast<FLOAT>(CGRectGetMinX(box)), static_cast<FLOAT>(CGRectGetMinY(box)),
                   static_cast<FLOAT>(CGRectGetMaxX(box)), static_cast<FLOAT>(CGRectGetMaxY(box))};
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetWidenedBounds(FLOAT strokeWidth, QuartzStrokeStyle *strokeStyle,
                                               const QUARTZ_MATRIX_3X2_F *worldTransform, FLOAT,
                                               QUARTZ_RECT_F *bounds) const override
    {
        CGPathRef stroked = CreateStroked(strokeWidth, strokeStyle);
        CGPathRef path = TransformedCopy(stroked, worldTransform);
        CGPathRelease(stroked);
        const CGRect box = CGPathGetPathBoundingBox(path);
        CGPathRelease(path);
        *bounds = {static_cast<FLOAT>(CGRectGetMinX(box)), static_cast<FLOAT>(CGRectGetMinY(box)),
                   static_cast<FLOAT>(CGRectGetMaxX(box)), static_cast<FLOAT>(CGRectGetMaxY(box))};
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE StrokeContainsPoint(QUARTZ_POINT_2F point, FLOAT strokeWidth,
                                                  QuartzStrokeStyle *strokeStyle,
                                                  const QUARTZ_MATRIX_3X2_F *worldTransform, FLOAT,
                                                  BOOL *contains) const override
    {
        CGPathRef stroked = CreateStroked(strokeWidth, strokeStyle);
        CGPathRef path = TransformedCopy(stroked, worldTransform);
        CGPathRelease(stroked);
        *contains = CGPathContainsPoint(path, nullptr, CGPointMake(point.x, point.y), false) ? TRUE : FALSE;
        CGPathRelease(path);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE FillContainsPoint(QUARTZ_POINT_2F point, const QUARTZ_MATRIX_3X2_F *worldTransform, FLOAT,
                                                BOOL *contains) const override
    {
        CGPathRef path = TransformedCopy(this->FillPath(), worldTransform);
        *contains = CGPathContainsPoint(path, nullptr, CGPointMake(point.x, point.y), this->EvenOdd()) ? TRUE : FALSE;
        CGPathRelease(path);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE CompareWithGeometry(QuartzGeometry *inputGeometry,
                                                  const QUARTZ_MATRIX_3X2_F *inputGeometryTransform, FLOAT,
                                                  QUARTZ_GEOMETRY_RELATION *relation) const override
    {
        GeometryPaths *other = AsGeometryPaths(inputGeometry);
        if (!other)
        {
            return E_INVALIDARG;
        }
        CGPathRef input = TransformedCopy(other->FillPath(), inputGeometryTransform);
        const CGRect a = CGPathGetPathBoundingBox(this->FillPath());
        const CGRect b = CGPathGetPathBoundingBox(input);
        CGPathRelease(input);
        if (!CGRectIntersectsRect(a, b))
            *relation = QUARTZ_GEOMETRY_RELATION_DISJOINT;
        else if (CGRectContainsRect(a, b))
            *relation = QUARTZ_GEOMETRY_RELATION_CONTAINS;
        else if (CGRectContainsRect(b, a))
            *relation = QUARTZ_GEOMETRY_RELATION_IS_CONTAINED;
        else
            *relation = QUARTZ_GEOMETRY_RELATION_OVERLAP;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Simplify(QUARTZ_GEOMETRY_SIMPLIFICATION_OPTION, const QUARTZ_MATRIX_3X2_F *worldTransform,
                                       FLOAT, QuartzSimplifiedGeometrySink *geometrySink) const override
    {
        CGPathRef path = TransformedCopy(this->FillPath(), worldTransform);
        StreamPathToSink(path, this->EvenOdd(), geometrySink);
        CGPathRelease(path);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE CombineWithGeometry(QuartzGeometry *inputGeometry, QUARTZ_COMBINE_MODE combineMode,
                                                  const QUARTZ_MATRIX_3X2_F *inputGeometryTransform, FLOAT,
                                                  QuartzSimplifiedGeometrySink *geometrySink) const override
    {
        GeometryPaths *other = AsGeometryPaths(inputGeometry);
        if (!other || !geometrySink)
        {
            return E_INVALIDARG;
        }
        CGPathRef input = TransformedCopy(other->FillPath(), inputGeometryTransform);
        CGPathRef self = this->FillPath();
        CGPathRef result = nullptr;
        bool evenOdd = false;
        if (__builtin_available(macOS 14.0, *))
        {
            switch (combineMode)
            {
            case QUARTZ_COMBINE_MODE_UNION:
                result = CGPathCreateCopyByUnioningPath(self, input, this->EvenOdd());
                break;
            case QUARTZ_COMBINE_MODE_INTERSECT:
                result = CGPathCreateCopyByIntersectingPath(self, input, this->EvenOdd());
                break;
            case QUARTZ_COMBINE_MODE_XOR:
                result = CGPathCreateCopyBySymmetricDifferenceOfPath(self, input, this->EvenOdd());
                break;
            case QUARTZ_COMBINE_MODE_EXCLUDE:
                result = CGPathCreateCopyBySubtractingPath(self, input, this->EvenOdd());
                break;
            }
        }
        if (!result)
        {
            // macOS 13：没有路径布尔运算。EXCLUDE / XOR 用两条路径加奇偶填充表示，对一个形状完全包含
            // 另一个的常见情形（Card 的阴影遮罩：外框减圆角矩形）结果相同；UNION 用非零环绕。
            CGMutablePathRef combined = CGPathCreateMutableCopy(self);
            CGPathAddPath(combined, nullptr, input);
            result = combined;
            evenOdd = combineMode != QUARTZ_COMBINE_MODE_UNION;
        }
        CGPathRelease(input);
        StreamPathToSink(result, evenOdd, geometrySink);
        CGPathRelease(result);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Outline(const QUARTZ_MATRIX_3X2_F *worldTransform, FLOAT,
                                      QuartzSimplifiedGeometrySink *geometrySink) const override
    {
        CGPathRef path = TransformedCopy(this->FillPath(), worldTransform);
        StreamPathToSink(path, this->EvenOdd(), geometrySink);
        CGPathRelease(path);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE ComputeArea(const QUARTZ_MATRIX_3X2_F *, FLOAT, FLOAT *) const override
    {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE ComputeLength(const QUARTZ_MATRIX_3X2_F *, FLOAT, FLOAT *) const override
    {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE Widen(FLOAT strokeWidth, QuartzStrokeStyle *strokeStyle,
                                    const QUARTZ_MATRIX_3X2_F *worldTransform, FLOAT,
                                    QuartzSimplifiedGeometrySink *geometrySink) const override
    {
        CGPathRef stroked = CreateStroked(strokeWidth, strokeStyle);
        CGPathRef path = TransformedCopy(stroked, worldTransform);
        CGPathRelease(stroked);
        StreamPathToSink(path, false, geometrySink);
        CGPathRelease(path);
        return S_OK;
    }

  protected:
    CGPathRef CreateStroked(FLOAT strokeWidth, QuartzStrokeStyle *strokeStyle) const
    {
        CGLineCap cap = kCGLineCapButt;
        CGLineJoin join = kCGLineJoinMiter;
        CGFloat miter = 10.0;
        if (strokeStyle)
        {
            cap = strokeStyle->GetStartCap() == QUARTZ_CAP_STYLE_ROUND    ? kCGLineCapRound
                  : strokeStyle->GetStartCap() == QUARTZ_CAP_STYLE_SQUARE ? kCGLineCapSquare
                                                                        : kCGLineCapButt;
            join = strokeStyle->GetLineJoin() == QUARTZ_LINE_JOIN_ROUND   ? kCGLineJoinRound
                   : strokeStyle->GetLineJoin() == QUARTZ_LINE_JOIN_BEVEL ? kCGLineJoinBevel
                                                                        : kCGLineJoinMiter;
            miter = strokeStyle->GetMiterLimit();
        }
        return CGPathCreateCopyByStrokingPath(this->StrokePath(), nullptr, strokeWidth, cap, join, miter);
    }
};

class RectangleGeometry final : public GeometryBase<QuartzRectangleGeometry>
{
  public:
    RectangleGeometry(QuartzFactory *factory, const QUARTZ_RECT_F &rect)
        : GeometryBase(factory), rect_(rect), path_(CGPathCreateWithRect(ToCGRect(rect), nullptr))
    {
    }
    ~RectangleGeometry() override
    {
        CGPathRelease(path_);
    }
    void STDMETHODCALLTYPE GetRect(QUARTZ_RECT_F *rect) const override
    {
        *rect = rect_;
    }
    CGPathRef FillPath() const override
    {
        return path_;
    }

  private:
    QUARTZ_RECT_F rect_;
    CGPathRef path_;
};

class RoundedRectangleGeometry final : public GeometryBase<QuartzRoundedRectangleGeometry>
{
  public:
    RoundedRectangleGeometry(QuartzFactory *factory, const QUARTZ_ROUNDED_RECT &rect)
        : GeometryBase(factory), rect_(rect), path_(CreateRoundedRectPath(rect, nullptr))
    {
    }
    ~RoundedRectangleGeometry() override
    {
        CGPathRelease(path_);
    }
    void STDMETHODCALLTYPE GetRoundedRect(QUARTZ_ROUNDED_RECT *rect) const override
    {
        *rect = rect_;
    }
    CGPathRef FillPath() const override
    {
        return path_;
    }

  private:
    QUARTZ_ROUNDED_RECT rect_;
    CGPathRef path_;
};

class EllipseGeometry final : public GeometryBase<QuartzEllipseGeometry>
{
  public:
    EllipseGeometry(QuartzFactory *factory, const QUARTZ_ELLIPSE &ellipse)
        : GeometryBase(factory), ellipse_(ellipse),
          path_(CGPathCreateWithEllipseInRect(CGRectMake(ellipse.point.x - ellipse.radiusX,
                                                         ellipse.point.y - ellipse.radiusY, ellipse.radiusX * 2.0f,
                                                         ellipse.radiusY * 2.0f),
                                              nullptr))
    {
    }
    ~EllipseGeometry() override
    {
        CGPathRelease(path_);
    }
    void STDMETHODCALLTYPE GetEllipse(QUARTZ_ELLIPSE *ellipse) const override
    {
        *ellipse = ellipse_;
    }
    CGPathRef FillPath() const override
    {
        return path_;
    }

  private:
    QUARTZ_ELLIPSE ellipse_;
    CGPathRef path_;
};

// ---- 路径几何 ------------------------------------------------------------------------------
struct PathCommand
{
    enum Kind
    {
        Begin,
        Line,
        Bezier,
        End,
        FillMode,
    } kind;
    QUARTZ_POINT_2F p[3];
    UINT32 flag = 0;
};

class PathGeometry;

class GeometrySink final : public ComObject<QuartzGeometrySink>
{
  public:
    explicit GeometrySink(PathGeometry *owner);
    ~GeometrySink() override;

    void STDMETHODCALLTYPE SetFillMode(QUARTZ_FILL_MODE fillMode) override;
    void STDMETHODCALLTYPE SetSegmentFlags(QUARTZ_PATH_SEGMENT) override
    {
    }
    void STDMETHODCALLTYPE BeginFigure(QUARTZ_POINT_2F startPoint, QUARTZ_FIGURE_BEGIN figureBegin) override;
    void STDMETHODCALLTYPE AddLines(const QUARTZ_POINT_2F *points, UINT32 count) override;
    void STDMETHODCALLTYPE AddBeziers(const QUARTZ_BEZIER_SEGMENT *beziers, UINT32 count) override;
    void STDMETHODCALLTYPE EndFigure(QUARTZ_FIGURE_END figureEnd) override;
    HRESULT STDMETHODCALLTYPE Close() override;
    void STDMETHODCALLTYPE AddLine(QUARTZ_POINT_2F point) override;
    void STDMETHODCALLTYPE AddBezier(const QUARTZ_BEZIER_SEGMENT *bezier) override;
    void STDMETHODCALLTYPE AddQuadraticBezier(const QUARTZ_QUADRATIC_BEZIER_SEGMENT *bezier) override;
    void STDMETHODCALLTYPE AddQuadraticBeziers(const QUARTZ_QUADRATIC_BEZIER_SEGMENT *beziers, UINT32 count) override;
    void STDMETHODCALLTYPE AddArc(const QUARTZ_ARC_SEGMENT *arc) override;
    using QuartzGeometrySink::AddArc;
    using QuartzGeometrySink::AddBezier;
    using QuartzGeometrySink::AddQuadraticBezier;

  private:
    PathGeometry *owner_;
    QUARTZ_POINT_2F current_ = {};
    bool inFigure_ = false;
    bool closed_ = false;
};

class PathGeometry final : public GeometryBase<QuartzPathGeometry>
{
  public:
    explicit PathGeometry(QuartzFactory *factory) : GeometryBase(factory)
    {
    }
    ~PathGeometry() override
    {
        if (fill_)
            CGPathRelease(fill_);
        if (stroke_)
            CGPathRelease(stroke_);
    }

    HRESULT STDMETHODCALLTYPE Open(QuartzGeometrySink **geometrySink) override
    {
        if (opened_)
        {
            return QUARTZERR_WRONG_STATE;
        }
        opened_ = true;
        return msimeui::apple::com::Hand(new GeometrySink(this), geometrySink);
    }
    HRESULT STDMETHODCALLTYPE Stream(QuartzGeometrySink *sink) const override
    {
        for (const PathCommand &command : commands_)
        {
            switch (command.kind)
            {
            case PathCommand::FillMode:
                sink->SetFillMode(static_cast<QUARTZ_FILL_MODE>(command.flag));
                break;
            case PathCommand::Begin:
                sink->BeginFigure(command.p[0], static_cast<QUARTZ_FIGURE_BEGIN>(command.flag));
                break;
            case PathCommand::Line:
                sink->AddLine(command.p[0]);
                break;
            case PathCommand::Bezier: {
                const QUARTZ_BEZIER_SEGMENT segment = {command.p[0], command.p[1], command.p[2]};
                sink->AddBezier(&segment);
                break;
            }
            case PathCommand::End:
                sink->EndFigure(static_cast<QUARTZ_FIGURE_END>(command.flag));
                break;
            }
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetSegmentCount(UINT32 *count) const override
    {
        UINT32 n = 0;
        for (const PathCommand &command : commands_)
            n += command.kind == PathCommand::Line || command.kind == PathCommand::Bezier;
        *count = n;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetFigureCount(UINT32 *count) const override
    {
        UINT32 n = 0;
        for (const PathCommand &command : commands_)
            n += command.kind == PathCommand::Begin;
        *count = n;
        return S_OK;
    }

    CGPathRef FillPath() const override
    {
        return fill_ ? fill_ : Empty();
    }
    CGPathRef StrokePath() const override
    {
        return stroke_ ? stroke_ : Empty();
    }
    bool EvenOdd() const override
    {
        return fillMode_ == QUARTZ_FILL_MODE_ALTERNATE;
    }

    void Record(const PathCommand &command)
    {
        commands_.push_back(command);
        if (command.kind == PathCommand::FillMode)
        {
            fillMode_ = static_cast<QUARTZ_FILL_MODE>(command.flag);
        }
    }
    void Build()
    {
        if (fill_)
            CGPathRelease(fill_);
        if (stroke_)
            CGPathRelease(stroke_);
        CGMutablePathRef fill = CGPathCreateMutable();
        CGMutablePathRef stroke = CGPathCreateMutable();
        bool filled = true;
        for (const PathCommand &command : commands_)
        {
            switch (command.kind)
            {
            case PathCommand::FillMode:
                break;
            case PathCommand::Begin:
                filled = command.flag == QUARTZ_FIGURE_BEGIN_FILLED;
                CGPathMoveToPoint(stroke, nullptr, command.p[0].x, command.p[0].y);
                if (filled)
                    CGPathMoveToPoint(fill, nullptr, command.p[0].x, command.p[0].y);
                break;
            case PathCommand::Line:
                CGPathAddLineToPoint(stroke, nullptr, command.p[0].x, command.p[0].y);
                if (filled)
                    CGPathAddLineToPoint(fill, nullptr, command.p[0].x, command.p[0].y);
                break;
            case PathCommand::Bezier:
                CGPathAddCurveToPoint(stroke, nullptr, command.p[0].x, command.p[0].y, command.p[1].x,
                                      command.p[1].y, command.p[2].x, command.p[2].y);
                if (filled)
                    CGPathAddCurveToPoint(fill, nullptr, command.p[0].x, command.p[0].y, command.p[1].x,
                                          command.p[1].y, command.p[2].x, command.p[2].y);
                break;
            case PathCommand::End:
                if (command.flag == QUARTZ_FIGURE_END_CLOSED)
                {
                    CGPathCloseSubpath(stroke);
                    if (filled)
                        CGPathCloseSubpath(fill);
                }
                break;
            }
        }
        fill_ = fill;
        stroke_ = stroke;
    }

  private:
    static CGPathRef Empty()
    {
        static CGPathRef empty = CGPathCreateMutable();
        return empty;
    }

    std::vector<PathCommand> commands_;
    QUARTZ_FILL_MODE fillMode_ = QUARTZ_FILL_MODE_ALTERNATE;
    CGPathRef fill_ = nullptr;
    CGPathRef stroke_ = nullptr;
    bool opened_ = false;
};

GeometrySink::GeometrySink(PathGeometry *owner) : owner_(owner)
{
    owner_->AddRef();
}

GeometrySink::~GeometrySink()
{
    if (!closed_)
    {
        owner_->Build();
    }
    owner_->Release();
}

void GeometrySink::SetFillMode(QUARTZ_FILL_MODE fillMode)
{
    PathCommand command{PathCommand::FillMode, {}, static_cast<UINT32>(fillMode)};
    owner_->Record(command);
}

void GeometrySink::BeginFigure(QUARTZ_POINT_2F startPoint, QUARTZ_FIGURE_BEGIN figureBegin)
{
    PathCommand command{PathCommand::Begin, {startPoint}, static_cast<UINT32>(figureBegin)};
    owner_->Record(command);
    current_ = startPoint;
    inFigure_ = true;
}

void GeometrySink::AddLines(const QUARTZ_POINT_2F *points, UINT32 count)
{
    for (UINT32 i = 0; i < count; ++i)
    {
        AddLine(points[i]);
    }
}

void GeometrySink::AddLine(QUARTZ_POINT_2F point)
{
    PathCommand command{PathCommand::Line, {point}, 0};
    owner_->Record(command);
    current_ = point;
}

void GeometrySink::AddBeziers(const QUARTZ_BEZIER_SEGMENT *beziers, UINT32 count)
{
    for (UINT32 i = 0; i < count; ++i)
    {
        AddBezier(&beziers[i]);
    }
}

void GeometrySink::AddBezier(const QUARTZ_BEZIER_SEGMENT *bezier)
{
    PathCommand command{PathCommand::Bezier, {bezier->point1, bezier->point2, bezier->point3}, 0};
    owner_->Record(command);
    current_ = bezier->point3;
}

void GeometrySink::AddQuadraticBezier(const QUARTZ_QUADRATIC_BEZIER_SEGMENT *bezier)
{
    const QUARTZ_POINT_2F p0 = current_;
    const QUARTZ_POINT_2F q = bezier->point1;
    const QUARTZ_POINT_2F p1 = bezier->point2;
    const QUARTZ_BEZIER_SEGMENT cubic = {
        {p0.x + (q.x - p0.x) * 2.0f / 3.0f, p0.y + (q.y - p0.y) * 2.0f / 3.0f},
        {p1.x + (q.x - p1.x) * 2.0f / 3.0f, p1.y + (q.y - p1.y) * 2.0f / 3.0f},
        p1,
    };
    AddBezier(&cubic);
}

void GeometrySink::AddQuadraticBeziers(const QUARTZ_QUADRATIC_BEZIER_SEGMENT *beziers, UINT32 count)
{
    for (UINT32 i = 0; i < count; ++i)
    {
        AddQuadraticBezier(&beziers[i]);
    }
}

// SVG 的端点式椭圆弧转成三次贝塞尔（Y 向下的坐标里 CLOCKWISE 就是屏幕上的顺时针，对应 SVG sweep-flag=1）。
void GeometrySink::AddArc(const QUARTZ_ARC_SEGMENT *arc)
{
    const double x1 = current_.x;
    const double y1 = current_.y;
    const double x2 = arc->point.x;
    const double y2 = arc->point.y;
    double rx = std::fabs(arc->size.width);
    double ry = std::fabs(arc->size.height);
    if ((x1 == x2 && y1 == y2))
    {
        return;
    }
    if (rx == 0.0 || ry == 0.0)
    {
        AddLine(arc->point);
        return;
    }
    const double phi = arc->rotationAngle * M_PI / 180.0;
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
    const bool largeArc = arc->arcSize == QUARTZ_ARC_SIZE_LARGE;
    const bool sweep = arc->sweepDirection == QUARTZ_SWEEP_DIRECTION_CLOCKWISE;
    const double num = rx * rx * ry * ry - rx * rx * y1p * y1p - ry * ry * x1p * x1p;
    const double den = rx * rx * y1p * y1p + ry * ry * x1p * x1p;
    double coef = den == 0.0 ? 0.0 : std::sqrt(std::max(num / den, 0.0));
    if (largeArc == sweep)
    {
        coef = -coef;
    }
    const double cxp = coef * rx * y1p / ry;
    const double cyp = -coef * ry * x1p / rx;
    const double cx = cosPhi * cxp - sinPhi * cyp + (x1 + x2) / 2.0;
    const double cy = sinPhi * cxp + cosPhi * cyp + (y1 + y2) / 2.0;
    const auto angle = [](double ux, double uy, double vx, double vy) {
        const double dot = ux * vx + uy * vy;
        const double len = std::sqrt((ux * ux + uy * uy) * (vx * vx + vy * vy));
        double a = std::acos(std::clamp(len == 0.0 ? 1.0 : dot / len, -1.0, 1.0));
        if (ux * vy - uy * vx < 0.0)
        {
            a = -a;
        }
        return a;
    };
    const double theta1 = angle(1.0, 0.0, (x1p - cxp) / rx, (y1p - cyp) / ry);
    double delta = angle((x1p - cxp) / rx, (y1p - cyp) / ry, (-x1p - cxp) / rx, (-y1p - cyp) / ry);
    if (!sweep && delta > 0.0)
    {
        delta -= 2.0 * M_PI;
    }
    else if (sweep && delta < 0.0)
    {
        delta += 2.0 * M_PI;
    }
    const int segments = std::max(1, static_cast<int>(std::ceil(std::fabs(delta) / (M_PI / 2.0) - 1e-7)));
    const double step = delta / segments;
    const double k = 4.0 / 3.0 * std::tan(step / 4.0);
    double theta = theta1;
    for (int i = 0; i < segments; ++i)
    {
        const double c1 = std::cos(theta);
        const double s1 = std::sin(theta);
        const double c2 = std::cos(theta + step);
        const double s2 = std::sin(theta + step);
        const auto map = [&](double ex, double ey) {
            return QUARTZ_POINT_2F{static_cast<FLOAT>(cosPhi * rx * ex - sinPhi * ry * ey + cx),
                                 static_cast<FLOAT>(sinPhi * rx * ex + cosPhi * ry * ey + cy)};
        };
        QUARTZ_BEZIER_SEGMENT segment = {map(c1 - k * s1, s1 + k * c1), map(c2 + k * s2, s2 - k * c2), map(c2, s2)};
        if (i == segments - 1)
        {
            segment.point3 = arc->point;
        }
        AddBezier(&segment);
        theta += step;
    }
    current_ = arc->point;
}

void GeometrySink::EndFigure(QUARTZ_FIGURE_END figureEnd)
{
    PathCommand command{PathCommand::End, {}, static_cast<UINT32>(figureEnd)};
    owner_->Record(command);
    inFigure_ = false;
}

HRESULT GeometrySink::Close()
{
    if (closed_)
    {
        return QUARTZERR_WRONG_STATE;
    }
    closed_ = true;
    owner_->Build();
    return S_OK;
}

struct StreamState
{
    QuartzSimplifiedGeometrySink *sink;
    bool inFigure = false;
    CGPoint current = CGPointZero;
};

void ApplyElement(void *info, const CGPathElement *element)
{
    auto *state = static_cast<StreamState *>(info);
    const auto pt = [](CGPoint p) { return QUARTZ_POINT_2F{static_cast<FLOAT>(p.x), static_cast<FLOAT>(p.y)}; };
    switch (element->type)
    {
    case kCGPathElementMoveToPoint:
        if (state->inFigure)
        {
            state->sink->EndFigure(QUARTZ_FIGURE_END_OPEN);
        }
        state->sink->BeginFigure(pt(element->points[0]), QUARTZ_FIGURE_BEGIN_FILLED);
        state->inFigure = true;
        state->current = element->points[0];
        break;
    case kCGPathElementAddLineToPoint: {
        const QUARTZ_POINT_2F p = pt(element->points[0]);
        state->sink->AddLines(&p, 1);
        state->current = element->points[0];
        break;
    }
    case kCGPathElementAddQuadCurveToPoint: {
        const CGPoint p0 = state->current;
        const CGPoint q = element->points[0];
        const CGPoint p1 = element->points[1];
        const QUARTZ_BEZIER_SEGMENT segment = {
            pt(CGPointMake(p0.x + (q.x - p0.x) * 2.0 / 3.0, p0.y + (q.y - p0.y) * 2.0 / 3.0)),
            pt(CGPointMake(p1.x + (q.x - p1.x) * 2.0 / 3.0, p1.y + (q.y - p1.y) * 2.0 / 3.0)), pt(p1)};
        state->sink->AddBeziers(&segment, 1);
        state->current = p1;
        break;
    }
    case kCGPathElementAddCurveToPoint: {
        const QUARTZ_BEZIER_SEGMENT segment = {pt(element->points[0]), pt(element->points[1]),
                                             pt(element->points[2])};
        state->sink->AddBeziers(&segment, 1);
        state->current = element->points[2];
        break;
    }
    case kCGPathElementCloseSubpath:
        if (state->inFigure)
        {
            state->sink->EndFigure(QUARTZ_FIGURE_END_CLOSED);
            state->inFigure = false;
        }
        break;
    }
}
} // namespace

GeometryPaths *AsGeometryPaths(QuartzGeometry *geometry)
{
    return geometry ? dynamic_cast<GeometryPaths *>(geometry) : nullptr;
}

void StreamPathToSink(CGPathRef path, bool evenOdd, QuartzSimplifiedGeometrySink *sink)
{
    if (!sink)
    {
        return;
    }
    sink->SetFillMode(evenOdd ? QUARTZ_FILL_MODE_ALTERNATE : QUARTZ_FILL_MODE_WINDING);
    StreamState state{sink};
    CGPathApply(path, &state, &ApplyElement);
    if (state.inFigure)
    {
        sink->EndFigure(QUARTZ_FIGURE_END_OPEN);
    }
}

CGPathRef CreateRoundedRectPath(const QUARTZ_ROUNDED_RECT &rect, const CGAffineTransform *transform)
{
    const CGRect r = CGRectStandardize(ToCGRect(rect.rect));
    const CGFloat rx = std::clamp<CGFloat>(rect.radiusX, 0.0, r.size.width / 2.0);
    const CGFloat ry = std::clamp<CGFloat>(rect.radiusY, 0.0, r.size.height / 2.0);
    if (rx <= 0.0 || ry <= 0.0)
    {
        return CGPathCreateWithRect(r, transform);
    }
    return CGPathCreateWithRoundedRect(r, rx, ry, transform);
}

HRESULT CreateRectangleGeometry(QuartzFactory *factory, const QUARTZ_RECT_F &rect, QuartzRectangleGeometry **out)
{
    return msimeui::apple::com::Hand(new RectangleGeometry(factory, rect), out);
}

HRESULT CreateRoundedRectangleGeometry(QuartzFactory *factory, const QUARTZ_ROUNDED_RECT &rect,
                                       QuartzRoundedRectangleGeometry **out)
{
    return msimeui::apple::com::Hand(new RoundedRectangleGeometry(factory, rect), out);
}

HRESULT CreateEllipseGeometry(QuartzFactory *factory, const QUARTZ_ELLIPSE &ellipse, QuartzEllipseGeometry **out)
{
    return msimeui::apple::com::Hand(new EllipseGeometry(factory, ellipse), out);
}

HRESULT CreatePathGeometry(QuartzFactory *factory, QuartzPathGeometry **out)
{
    return msimeui::apple::com::Hand(new PathGeometry(factory), out);
}
} // namespace msimeui::apple
