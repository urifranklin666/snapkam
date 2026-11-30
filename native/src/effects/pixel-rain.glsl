// name: Pixel Rain
// Bright pixels are dragged down their columns in long streaks, as if sorted.
vec3 effect(vec2 uv) {
    vec3 now = pic(uv);
    float column = floor(uv.x * uResolution.x / 3.0);
    float reach = (0.1 + 0.45 * hash(vec2(column, uSeed))) * uAmount;
    float threshold = mix(0.75, 0.4, uAmount) + 0.1 * sin(uTime * 0.6 + column * 0.05);
    vec3 streak = now;
    float found = 0.0;
    for (int i = 1; i <= 28; ++i) {
        vec2 p = uv - vec2(0.0, reach * float(i) / 28.0);
        if (p.y < 0.0)
            break;
        vec3 above = pic(p);
        if (luma(above) > threshold && luma(above) > luma(streak)) {
            streak = above;
            found = 1.0 - float(i) / 40.0;
        }
    }
    return mix(now, hueShift(streak, 0.08 * found * uAmount), found * step(0.001, uAmount));
}
