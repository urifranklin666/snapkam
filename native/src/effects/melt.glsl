// name: Melt
// Bright parts run down the picture and keep running.
vec3 effect(vec2 uv) {
    vec3 now = pic(uv);
    float wobble = (noise(vec2(uv.x * 40.0, uTime)) - 0.5) * 0.004;
    vec2 above = uv - vec2(wobble, 0.004 + 0.02 * uAmount * luma(now));
    vec3 old = prev(above);
    float hold = step(0.4 - 0.3 * uAmount, luma(old)) * mix(0.7, 0.97, uAmount);
    return mix(now, hueShift(old, 0.004), hold);
}
