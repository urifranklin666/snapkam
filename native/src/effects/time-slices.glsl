// name: Time Slices
// Bands of the picture run late by different amounts, so movement shears apart.
vec3 effect(vec2 uv) {
    vec3 now = pic(uv);
    float count = floor(mix(8.0, 40.0, fract(uSeed * 0.43)));
    bool upright = fract(uSeed * 0.71) > 0.5;
    float band = floor((upright ? uv.x : uv.y) * count);
    // Each band takes a new picture only now and then; between times it holds the old one.
    float rate = mix(6.0, 0.8, uAmount);
    float phase = fract(uTime * rate / 3.0 + hash(vec2(band, uSeed)));
    float refresh = step(phase, rate / 30.0 + 0.02);
    return mix(prev(uv), now, max(refresh, 1.0 - step(0.001, uAmount)));
}
