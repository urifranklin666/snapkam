// name: Glitch Storm
// Everything at once, in bursts: blocks thrown aside, colours crushed, rows torn, patches turned inside out.
vec3 effect(vec2 uv) {
    float beat = floor(uTime * 11.0);
    float storm = step(1.0 - 0.75 * uAmount, hash(vec2(floor(uTime * 2.3), uSeed)));
    float power = uAmount * (0.35 + 0.65 * storm);
    vec2 coarse = floor(uv * vec2(9.0, 6.0) * (1.0 + floor(hash(vec2(beat, 1.0)) * 3.0)));
    float pick = hash(coarse + beat * 0.13 + uSeed);
    vec2 p = uv;
    if (pick > 1.0 - 0.3 * power)
        p += (vec2(hash(coarse + 2.0), hash(coarse + 5.0)) - 0.5) * 0.35 * power;
    float row = floor(uv.y * 120.0);
    p.x += (hash(vec2(row, beat)) - 0.5) * 0.08 * power * step(0.82, hash(vec2(floor(row / 7.0), beat)));
    float split = 0.03 * power;
    vec3 c = vec3(pic(p + vec2(split, 0.0)).r, pic(p).g, pic(p - vec2(split, 0.0)).b);
    float levels = mix(32.0, 3.0, power);
    c = mix(c, floor(c * levels + 0.5) / levels, step(0.5, hash(coarse * 3.1 + beat)));
    c = mix(c, 1.0 - c, step(1.0 - 0.12 * power, hash(coarse * 0.7 + beat * 0.31)));
    c = mix(c, hueShift(c, hash(coarse + beat)), step(1.0 - 0.25 * power, pick));
    return mix(pic(uv), c, step(0.001, uAmount));
}
