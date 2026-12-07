struct VSOutput {
    float4 position : SV_POSITION;
    float4 color : COLOR0;
};

// Negative control: a valid vs_4_0 that halves the fullscreen triangle.
VSOutput main(float3 position : POSITION, float4 color : COLOR) {
    VSOutput output;
    output.position = float4(position.x * 0.5, position.y * 0.5, position.z, 1.0);
    output.color = color;
    return output;
}
