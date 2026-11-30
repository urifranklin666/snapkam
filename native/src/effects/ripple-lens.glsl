// name: Ripple Lens
// Outward-moving rings bend the image like ripples on water.
vec3 effect(vec2 uv) {
    vec2 scale = uResolution / min(uResolution.x, uResolution.y);
    vec2 origin = 0.5 + 0.23 * (vec2(hash(vec2(uSeed, 1.0)), hash(vec2(uSeed, 2.0))) - 0.5);
    vec2 fromOrigin = (uv - origin) * scale;
    float radius = length(fromOrigin);
    vec2 outward = fromOrigin / max(radius, 0.0001);
    float phase = 6.2831853 * (7.0 * radius - 1.65 * uTime);
    float envelope = smoothstep(0.0, 0.045, radius) * exp(-1.5 * radius);
    float displacement = 0.026 * sin(phase) * envelope * uAmount;
    return pic(uv + outward * displacement / scale);
}
