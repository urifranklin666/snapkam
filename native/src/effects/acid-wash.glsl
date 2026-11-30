// name: Acid Wash
// Every brightness gets its own hue, and the hues keep turning.
vec3 effect(vec2 uv) {
    vec3 c = pic(uv);
    float l = luma(c);
    vec3 h = hueShift(c * 1.2, l * uAmount + uTime * 0.15 + uSeed * 0.1);
    h = mix(h, floor(h * 5.0) / 5.0, 0.6);
    return mix(vec3(l), h, 1.6);
}
