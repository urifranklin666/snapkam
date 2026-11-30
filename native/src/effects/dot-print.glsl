// name: Dot Print
// An angled, ink-on-paper halftone with larger dots in the shadows.
vec3 effect(vec2 uv) {
    mat2 rotateGrid = mat2(0.8660254, 0.5, -0.5, 0.8660254);
    float spacing = max(6.0, min(uResolution.x, uResolution.y) / 70.0);
    vec2 grid = rotateGrid * ((uv - 0.5) * uResolution) / spacing;
    vec2 cellCenter = floor(grid) + 0.5;
    vec2 sampleUv = (transpose(rotateGrid) * cellCenter) * spacing / uResolution + 0.5;
    float darkness = 1.0 - luma(pic(sampleUv));
    float radius = mix(0.0, 0.72, pow(darkness, 0.72));
    float distanceToCenter = length(grid - cellCenter);
    float edge = max(fwidth(distanceToCenter), 0.001);
    float ink = 1.0 - smoothstep(radius - edge, radius + edge, distanceToCenter);
    ink *= smoothstep(0.0, 0.07, darkness);
    vec3 printColor = mix(vec3(0.97, 0.94, 0.85), vec3(0.057, 0.071, 0.098), ink);
    return mix(pic(uv), printColor, uAmount);
}
