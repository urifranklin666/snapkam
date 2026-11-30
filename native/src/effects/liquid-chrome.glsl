// name: Liquid Chrome
// The picture flows like oil on water, and its light and dark turn to bands of rainbow metal.
vec3 effect(vec2 uv) {
    float t = uTime * 0.35;
    vec2 flow = vec2(noise(uv * 3.0 + vec2(t, uSeed)), noise(uv * 3.0 + vec2(uSeed + 7.0, -t))) - 0.5;
    flow += (vec2(noise(uv * 9.0 - t), noise(uv * 9.0 + t + 3.0)) - 0.5) * 0.4;
    vec2 p = uv + flow * 0.09 * uAmount;
    vec3 base = pic(p);
    float l = luma(base);
    float slope = luma(pic(p + vec2(2.0 / uResolution.x, 0.0))) - luma(pic(p - vec2(0.0, 2.0 / uResolution.y)));
    vec3 metal = 0.5 + 0.5 * cos(6.2831853 * (l * mix(1.0, 4.0, uAmount) + slope * 3.0 + t + vec3(0.0, 0.33, 0.67)));
    metal += pow(max(0.0, 1.0 - abs(slope) * 14.0), 12.0) * 0.25 * l;
    return mix(base, metal, smoothstep(0.0, 0.6, uAmount) * 0.9);
}
