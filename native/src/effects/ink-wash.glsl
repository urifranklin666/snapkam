// name: Ink Wash
// Soft washes of black ink with dark strokes along strong edges.
vec3 effect(vec2 uv) {
    vec3 original = pic(uv);
    vec2 pixel = uv * uResolution;
    vec2 offset = vec2(max(1.0, min(uResolution.x, uResolution.y) / 310.0)) / uResolution;
    float left = luma(pic(uv - vec2(offset.x, 0.0)));
    float right = luma(pic(uv + vec2(offset.x, 0.0)));
    float top = luma(pic(uv - vec2(0.0, offset.y)));
    float bottom = luma(pic(uv + vec2(0.0, offset.y)));
    float tone = (left + right + top + bottom + 2.0 * luma(original)) / 6.0;
    float fibers = noise(pixel * vec2(0.27, 0.09) + uSeed) - 0.5;
    float wash = 0.78 * (1.0 - smoothstep(0.04, 0.83, tone + 0.11 * fibers));
    float edge = smoothstep(0.05, 0.25, length(vec2(right - left, bottom - top)));
    float ink = max(wash, 0.92 * edge);
    vec3 paper = vec3(0.98, 0.96, 0.91) + 0.04 * fibers;
    return mix(original, mix(paper, vec3(0.045, 0.053, 0.069), ink), uAmount);
}
