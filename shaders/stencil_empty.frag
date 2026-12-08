#version 450

// The captured stencil-only draw has no color render target. The pixel shader
// is empty because only stencil-buffer output is compared.
void main() {
}
