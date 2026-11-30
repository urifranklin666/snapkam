// name: Prism Trails
// Every frame leaves a ghost that drifts outward and changes colour.
vec3 effect(vec2 uv) {
    vec3 now = pic(uv);
    vec2 c = uv - 0.5;
    vec2 back = 0.5 + c * (1.0 - 0.014 * uAmount) + vec2(sin(uTime * 0.7 + uSeed), cos(uTime * 0.9)) * 0.003;
    vec3 old = hueShift(prev(back), 0.03 + 0.05 * uAmount);
    float keep = mix(0.6, 0.95, uAmount);
    return max(now * (1.0 - keep * 0.45), old * keep);
}
