// name: Chroma Smear
// Red drags one way and blue the other, each leaving a long wet trail.
vec3 effect(vec2 uv) {
    vec3 now = pic(uv);
    float reach = 0.012 * uAmount * (0.6 + 0.4 * sin(uTime * 0.9 + uSeed));
    float lift = (noise(vec2(uv.y * 30.0, uTime * 2.0)) - 0.5) * 0.004 * uAmount;
    float hold = mix(0.0, 0.965, smoothstep(0.0, 0.5, uAmount));
    float red = max(now.r, prev(uv - vec2(reach, lift)).r * hold);
    float blue = max(now.b, prev(uv + vec2(reach, lift)).b * hold);
    float green = max(now.g, prev(uv - vec2(0.0, reach * 0.5)).g * hold * 0.9);
    return vec3(red, green, blue);
}
