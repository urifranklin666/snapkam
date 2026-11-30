// name: Frosted Glass
// Fine, fixed glass texture refracts and diffuses the image behind it.
vec3 effect(vec2 uv) {
    vec3 original = pic(uv);
    vec2 pixel = uv * uResolution;
    vec2 surface = pixel / max(3.0, min(uResolution.x, uResolution.y) / 160.0);
    vec2 refraction = vec2(noise(surface + uSeed), noise(surface.yx + vec2(31.0, uSeed))) - 0.5;
    vec2 spread = (0.012 * min(uResolution.x, uResolution.y)) / uResolution;
    vec2 p = uv + refraction * spread * 1.8;
    vec3 glass = pic(p) * 0.28;
    glass += 0.18 * (pic(p + vec2(spread.x, 0.0)) + pic(p - vec2(spread.x, 0.0))
                   + pic(p + vec2(0.0, spread.y)) + pic(p - vec2(0.0, spread.y)));
    float fleck = hash(floor(pixel) + uSeed) - 0.5;
    glass = mix(glass, vec3(0.76, 0.84, 0.88), 0.15) + fleck * 0.05;
    return mix(original, clamp(glass, 0.0, 1.0), uAmount);
}
