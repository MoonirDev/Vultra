#version 450

// Negative control for the synthetic MRT replay: deliberately wrong values on
// every target, so an exact comparison must report mismatches on each.
layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 target0;
layout(location = 1) out vec4 target1;
layout(location = 2) out vec4 target2;
layout(location = 3) out vec4 target3;

void main() {
    target0 = vec4(1.0, 0.0, 1.0, 1.0);
    target1 = vec4(0.0, 1.0, 1.0, 1.0);
    target2 = vec4(1.0, 1.0, 0.0, 1.0);
    target3 = vec4(0.0, 0.0, 0.0, 1.0);
}
