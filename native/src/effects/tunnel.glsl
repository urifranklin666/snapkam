// name: Tunnel
// The picture falls into itself, turning and changing colour as it goes.
vec3 effect(vec2 uv) {
    vec3 now = pic(uv);
    float aspect = uResolution.x / uResolution.y;
    vec2 c = (uv - 0.5) * vec2(aspect, 1.0);
    float turn = (0.02 + 0.03 * sin(uTime * 0.3 + uSeed)) * uAmount;
    c = mat2(cos(turn), -sin(turn), sin(turn), cos(turn)) * c * (1.0 + 0.07 * uAmount);
    vec3 old = hueShift(prev(vec2(c.x / aspect, c.y) + 0.5), 0.04 * uAmount);
    float fresh = mix(1.0, 0.14, smoothstep(0.0, 0.3, uAmount));
    // The newest picture shows most at the rim; the middle keeps what has fallen in.
    fresh = max(fresh, smoothstep(0.35, 0.75, length(c)) * 0.6);
    return mix(old * 0.985, now, fresh);
}
