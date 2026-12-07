// Negative control: a valid ps_4_0 that returns red instead of the captured
// pass-through color.
float4 main(float4 color : COLOR) : SV_Target {
    return float4(1.0, 0.0, 0.0, 1.0);
}
