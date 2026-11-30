// name: Stuck Blocks
// Squares of the picture freeze, slide and swap their colours.
vec3 effect(vec2 uv) {
    vec2 grid = vec2(24.0, 14.0) * mix(0.5, 2.0, fract(uSeed * 0.61));
    vec2 cell = floor(uv * grid);
    float stuck = step(1.0 - 0.75 * uAmount, hash(cell * 1.7 + floor(uTime * 1.5) + uSeed));
    vec2 drift = (vec2(hash(cell + 3.0), hash(cell + 7.0)) - 0.5) * 0.03;
    vec3 c = mix(pic(uv), prev(uv + drift), stuck * 0.96);
    float swap = step(0.93, hash(cell + floor(uTime * 6.0) * 0.07 + uSeed));
    return mix(c, c.gbr, swap * uAmount);
}
