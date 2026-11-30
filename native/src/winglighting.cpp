#include "winglighting.h"
#include <algorithm>
#include <cmath>

namespace {
float saturate(float n) { return std::clamp(n, 0.f, 1.f); }

QVector3D radiance(const QImage &map, QVector3D direction, float rotation)
{
    constexpr float pi = 3.14159265358979323846f;
    float u = std::atan2(direction.x(), -direction.z()) / (2 * pi) - 0.25f + rotation / 360;
    u -= std::floor(u);
    const float v = std::acos(std::clamp(direction.y(), -1.f, 1.f)) / pi;
    const float x = u * (map.width() - 1), y = v * (map.height() - 1);
    const int left = int(x), top = int(y);
    const int right = std::min(left + 1, map.width() - 1), bottom = std::min(top + 1, map.height() - 1);
    const float dx = x - left, dy = y - top;
    const auto *a = map.constScanLine(top), *b = map.constScanLine(bottom);
    float channels[4];
    for (int c = 0; c < 4; ++c)
        channels[c] = (1 - dy) * ((1 - dx) * a[4 * left + c] + dx * a[4 * right + c])
            + dy * ((1 - dx) * b[4 * left + c] + dx * b[4 * right + c]);
    return QVector3D(channels[0], channels[1], channels[2]) / std::max(channels[3], 1.f);
}
}

QVector3D shadeWing(const QVector3D &base, const QVector3D &normal, const QVector3D &view,
    const WingMesh &material, const HeadLighting &lighting)
{
    if (lighting.diffuse.isNull() || lighting.specularMips.isEmpty())
        return base;
    const auto n = normal.normalized();
    const float normalView = QVector3D::dotProduct(n, view);
    const auto half = (view + lighting.lightDirection).normalized();
    const float nl = saturate(QVector3D::dotProduct(n, lighting.lightDirection));
    const float nv = saturate(normalView), nh = saturate(QVector3D::dotProduct(n, half));
    const float r = std::max(material.roughness, 0.03f);
    const float r4 = r * r * r * r, b = nh * nh * (r4 - 1) + 1, k = (r + 1) * (r + 1) / 8;
    const float specular = r4 / (b * b) * 0.25f * nl / ((nl * (1 - k) + k) * (nv * (1 - k) + k));
    const auto diffuse = radiance(lighting.diffuse, n, lighting.rotationDegrees) * lighting.exposure;
    const auto reflected = 2 * normalView * n - view;
    const auto direction = ((1 - r * r * r) * reflected + r * r * r * n).normalized();
    const float level = std::pow(saturate(r), 2.f / 3) * (lighting.specularMips.size() - 1);
    const int low = int(level), high = std::min(low + 1, int(lighting.specularMips.size() - 1));
    const float f = level - low;
    const auto environment = lighting.exposure
        * ((1 - f) * radiance(lighting.specularMips[low], direction, lighting.rotationDegrees)
            + f * radiance(lighting.specularMips[high], direction, lighting.rotationDegrees));
    const float a004 = std::min((1 - r) * (1 - r), std::exp2(-9.28f * std::abs(normalView))) * (1 - r)
        + 0.0425f - 0.0275f * r;
    const float brdfA = -1.04f * a004 + 1.04f - 0.572f * r, brdfB = 1.04f * a004 - 0.04f + 0.022f * r;
    const float rim = std::pow(std::abs(normalView), material.rimExponent);
    const float fresnel = std::pow(1 - saturate(QVector3D::dotProduct(half, view)), 5.f);
    QVector3D result;
    for (int c = 0; c < 3; ++c) {
        const float color = std::pow(base[c], 2.2f);
        const float m = material.metallic;
        const float specColor = 0.04f * (1 - m) + color * m * m;
        const float emission = std::pow(base[c] * material.rimColor[c] * material.rimIntensity, 2.2f) * rim;
        const float lit
            = color * (1 - m) * (1 - m) * (diffuse[c] * material.occlusion + nl * lighting.lightColor[c])
            + specular * (specColor + (1 - specColor) * fresnel) * lighting.lightColor[c]
            + environment[c] * std::max(0.f, specColor * brdfA + brdfB) + emission;
        const float tone = lit * (1.8f * lit + 1.4f) / (lit * (1.8f * lit + 0.5f) + 1.5f);
        result[c] = std::pow(saturate(tone), 1 / 2.2f);
    }
    return result;
}
