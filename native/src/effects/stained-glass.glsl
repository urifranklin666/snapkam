// name: Stained Glass
// Irregular colored panes separated by dark lead seams.
vec3 effect(vec2 uv) {
    float tileSize = max(8.0, min(uResolution.x, uResolution.y) / 19.0);
    vec2 grid = uv * uResolution / tileSize;
    vec2 cell = floor(grid);
    float closest = 10.0;
    float second = 10.0;
    vec2 center = cell;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            vec2 neighbor = cell + vec2(float(x), float(y));
            vec2 jitter = vec2(hash(neighbor + uSeed), hash(neighbor.yx + vec2(17.0, uSeed)));
            vec2 point = neighbor + mix(vec2(0.27), vec2(0.73), jitter);
            vec2 delta = point - grid;
            float distanceSquared = dot(delta, delta);
            if (distanceSquared < closest) {
                second = closest;
                closest = distanceSquared;
                center = point;
            } else {
                second = min(second, distanceSquared);
            }
        }
    }
    float gap = sqrt(second) - sqrt(closest);
    float lead = 1.0 - smoothstep(0.02, 0.06 + 1.0 / tileSize, gap);
    vec3 pane = pic(center * tileSize / uResolution);
    pane = mix(vec3(luma(pane)), pane, 1.35) + 0.03 * (noise(grid * 8.0) - 0.5);
    vec3 glass = mix(clamp(pane, 0.0, 1.0), vec3(0.047, 0.040, 0.054), lead);
    return mix(pic(uv), glass, uAmount);
}
