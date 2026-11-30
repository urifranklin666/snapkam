// name: Tilt Focus
// A diagonal plane of focus with a gentle blur above and below it.
vec3 effect(vec2 uv) {
    vec3 original = pic(uv);
    float line = 0.49 + (uv.x - 0.5) * 0.22;
    float blur = smoothstep(0.06, 0.45, abs(uv.y - line)) * uAmount;
    vec2 radius = (0.024 * min(uResolution.x, uResolution.y)) * blur / uResolution;
    vec3 color = original * 0.20;
    for (int i = 0; i < 8; ++i) {
        float angle = 0.78539816 * float(i);
        vec2 direction = vec2(cos(angle), sin(angle));
        color += 0.07 * pic(uv + direction * radius);
        color += 0.03 * pic(uv + direction * radius * 0.46);
    }
    return color;
}
