#ifndef ZSHARP_XR_MIRROR_D3D11_H
#define ZSHARP_XR_MIRROR_D3D11_H

#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <algorithm>
#include <stdexcept>

inline D3D11_VIEWPORT zsharp_xr_mirror_viewport(UINT width, UINT height,
                                               UINT eye_width, UINT eye_height) {
    if (!eye_width || !eye_height) return {};
    float scale = std::min(float(width) / eye_width, float(height) / eye_height);
    float fitted_width = eye_width * scale, fitted_height = eye_height * scale;
    return {(width - fitted_width) / 2, (height - fitted_height) / 2,
            fitted_width, fitted_height, 0, 1};
}

class XRMirrorBlit {
    Microsoft::WRL::ComPtr<ID3D11VertexShader> vertex;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> pixel;
    Microsoft::WRL::ComPtr<ID3D11SamplerState> sampler;

public:
    XRMirrorBlit(ID3D11Device *device, decltype(&D3DCompile) compile_shader) {
        static constexpr char shader[] = R"(
Texture2D Eye : register(t0);
SamplerState EyeSampler : register(s0);
struct Vertex { float4 position : SV_Position; float2 uv : TEXCOORD; };
Vertex vs(uint index : SV_VertexID) {
    Vertex output;
    output.uv = float2((index << 1) & 2, index & 2);
    output.position = float4(output.uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return output;
}
float4 ps(Vertex input) : SV_Target {
    return float4(Eye.Sample(EyeSampler, input.uv).rgb, 1);
})";
        Microsoft::WRL::ComPtr<ID3DBlob> vs, ps;
        if (FAILED(compile_shader(shader, sizeof(shader) - 1, nullptr, nullptr, nullptr,
                              "vs", "vs_5_0", 0, 0, &vs, nullptr)) ||
            FAILED(compile_shader(shader, sizeof(shader) - 1, nullptr, nullptr, nullptr,
                              "ps", "ps_5_0", 0, 0, &ps, nullptr)) ||
            FAILED(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &vertex)) ||
            FAILED(device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &pixel)))
            throw std::runtime_error("could not create the PCVR mirror shaders");
        D3D11_SAMPLER_DESC info{};
        info.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        info.AddressU = info.AddressV = info.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        info.ComparisonFunc = D3D11_COMPARISON_NEVER;
        info.MaxAnisotropy = 1;
        info.MaxLOD = D3D11_FLOAT32_MAX;
        if (FAILED(device->CreateSamplerState(&info, &sampler)))
            throw std::runtime_error("could not create the PCVR mirror sampler");
    }

    void draw(ID3D11DeviceContext *context, ID3D11RenderTargetView *target,
              ID3D11ShaderResourceView *image, const D3D11_VIEWPORT &viewport) const {
        const float black[] = {0, 0, 0, 1};
        context->ClearRenderTargetView(target, black);
        context->OMSetRenderTargets(1, &target, nullptr);
        context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
        context->RSSetViewports(1, &viewport);
        context->IASetInputLayout(nullptr);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(vertex.Get(), nullptr, 0);
        context->PSSetShader(pixel.Get(), nullptr, 0);
        ID3D11SamplerState *sample = sampler.Get();
        context->PSSetSamplers(0, 1, &sample);
        context->PSSetShaderResources(0, 1, &image);
        context->Draw(3, 0);
        image = nullptr;
        context->PSSetShaderResources(0, 1, &image);
        context->OMSetRenderTargets(0, nullptr, nullptr);
    }
};

#endif
