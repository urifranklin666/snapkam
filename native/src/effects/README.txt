Your own SnapKam effects
========================

Every .glsl file in this folder shows up in SnapKam under Effects, in "Yours".
Save a file and the picture changes at once; a mistake is reported under the
Lens name instead of breaking anything.

An effect is one function that says what colour each point of the picture gets:

    // name: My Effect
    vec3 effect(vec2 uv) {
        return pic(uv).bgr;          // swap red and blue
    }

uv runs from (0,0) at the top left to (1,1) at the bottom right.

What you can use:

    pic(uv)              the picture's colour at uv
    prev(uv)             the last frame as your effect left it (for trails)
    uTime                seconds, always counting
    uAmount              the Strength slider, 0 to 1
    uSeed                a number that changes each time the picture is clicked
    uResolution          the picture's size in pixels
    luma(colour)         brightness, 0 to 1
    hueShift(colour, t)  turn the hue; t = 1 is all the way round
    hash(vec2)           a random number, 0 to 1, fixed for each input
    noise(vec2)          smooth randomness, 0 to 1

You do not handle Person and Background yourself: SnapKam keeps your effect
to the part chosen in the window.

The language is GLSL ES 3.0. my-first-effect.glsl is a copy of Channel Drift
to take apart.
