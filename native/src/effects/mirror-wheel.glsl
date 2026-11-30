// name: Mirror Wheel
// The picture folded into wedges around its middle. Click for another count.
vec3 effect(vec2 uv) {
    float aspect = uResolution.x / uResolution.y;
    vec2 c = (uv - 0.5) * vec2(aspect, 1.0);
    float wedges = floor(mix(2.0, 8.0, fract(uSeed * 0.37)));
    float half_ = 3.14159265 / wedges;
    float a = atan(c.y, c.x) + uTime * 0.1 * uAmount;
    a = abs(mod(a, 2.0 * half_) - half_);
    float r = length(c);
    vec2 p = vec2(cos(a), sin(a)) * r;
    p.x /= aspect;
    return hueShift(pic(p + 0.5), r * 0.5 * uAmount + uTime * 0.05);
}
