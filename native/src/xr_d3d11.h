#pragma once
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <stdexcept>
#include <string>

// Load PCVR's graphics libraries only when creating a headset session.
class XRD3D11Libraries {
    class SystemLibrary {
        HMODULE module;

    public:
        explicit SystemLibrary(const wchar_t *path, const char *name)
            : module(LoadLibraryExW(path, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
            if (!module) throw std::runtime_error(std::string("could not load ") + name);
        }
        SystemLibrary(const SystemLibrary &) = delete;
        SystemLibrary &operator=(const SystemLibrary &) = delete;
        ~SystemLibrary() { FreeLibrary(module); }

        template <class Function>
        Function resolve(const char *name) const {
            FARPROC function = GetProcAddress(module, name);
            if (!function) throw std::runtime_error(std::string("could not find ") + name);
            return reinterpret_cast<Function>(function);
        }
    };

    SystemLibrary d3d11{L"d3d11.dll", "d3d11.dll"};
    SystemLibrary dxgi{L"dxgi.dll", "dxgi.dll"};
    SystemLibrary compiler{L"d3dcompiler_47.dll", "d3dcompiler_47.dll"};

public:
    const decltype(&D3D11CreateDevice) create_device =
        d3d11.resolve<decltype(create_device)>("D3D11CreateDevice");
    const decltype(&CreateDXGIFactory1) create_factory =
        dxgi.resolve<decltype(create_factory)>("CreateDXGIFactory1");
    const decltype(&D3DCompile) compile_shader =
        compiler.resolve<decltype(compile_shader)>("D3DCompile");
};

// The swapchain owns typeless storage; views must use its negotiated format.
inline D3D11_RENDER_TARGET_VIEW_DESC zsharp_xr_target_desc(DXGI_FORMAT format) {
    D3D11_RENDER_TARGET_VIEW_DESC desc{};
    desc.Format = format;
    desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
    desc.Texture2D.MipSlice = 0;
    return desc;
}
