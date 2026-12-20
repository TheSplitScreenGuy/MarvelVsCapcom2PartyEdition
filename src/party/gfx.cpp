#include "gfx.h"
#include <windows.h>
#include <d3d11.h>
#include <cstring>
#include "game.h"

namespace gfx {
namespace {

// Engine texture object fields holding D3D11 COM objects (found live; both have d3d11.dll vtables).
constexpr size_t kTexObjD3D[] = {0x48, 0x80};

template <typename T> T Rd(uintptr_t a) { return *reinterpret_cast<T*>(a); }

// Returns an AddRef'd ID3D11Texture2D for an engine texture object, or nullptr.
ID3D11Texture2D* D3DTexture(void* engineTex) {
    if (!engineTex) return nullptr;
    for (size_t off : kTexObjD3D) {
        IUnknown* unk = nullptr;
        __try {
            unk = Rd<IUnknown*>(reinterpret_cast<uintptr_t>(engineTex) + off);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            unk = nullptr;
        }
        if (!unk) continue;
        ID3D11Texture2D* tex = nullptr;
        if (SUCCEEDED(unk->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex))) && tex)
            return tex;
        ID3D11ShaderResourceView* srv = nullptr;
        if (SUCCEEDED(unk->QueryInterface(__uuidof(ID3D11ShaderResourceView), reinterpret_cast<void**>(&srv))) && srv) {
            ID3D11Resource* res = nullptr;
            srv->GetResource(&res);
            srv->Release();
            if (res) {
                HRESULT hr = res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex));
                res->Release();
                if (SUCCEEDED(hr) && tex) return tex;
            }
        }
    }
    return nullptr;
}

bool IsRgba8(DXGI_FORMAT f) {
    return f == DXGI_FORMAT_R8G8B8A8_UNORM || f == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || f == DXGI_FORMAT_R8G8B8A8_TYPELESS;
}

// 16-bit formats the MvC2 match textures use (read-only support: converted to R8G8B8A8).
bool Is16(DXGI_FORMAT f) {
    return f == DXGI_FORMAT_B4G4R4A4_UNORM || f == DXGI_FORMAT_B5G5R5A1_UNORM || f == DXGI_FORMAT_B5G6R5_UNORM;
}

uint32_t Decode16(DXGI_FORMAT f, uint16_t v) {
    uint32_t r, g, b, a;
    if (f == DXGI_FORMAT_B4G4R4A4_UNORM) {
        b = (v & 15) * 17; g = ((v >> 4) & 15) * 17; r = ((v >> 8) & 15) * 17; a = (v >> 12) * 17;
    } else if (f == DXGI_FORMAT_B5G5R5A1_UNORM) {
        b = (v & 31) * 255 / 31; g = ((v >> 5) & 31) * 255 / 31; r = ((v >> 10) & 31) * 255 / 31; a = (v >> 15) ? 255 : 0;
    } else {
        b = (v & 31) * 255 / 31; g = ((v >> 5) & 63) * 255 / 63; r = (v >> 11) * 255 / 31; a = 255;
    }
    return (a << 24) | (b << 16) | (g << 8) | r;
}

DXGI_FORMAT g_lastFormat = DXGI_FORMAT_UNKNOWN;

}  // namespace

ID3D11Device* D3DDevice(void* engineTex) {
    ID3D11Texture2D* tex = D3DTexture(engineTex);
    if (!tex) return nullptr;
    ID3D11Device* dev = nullptr;
    tex->GetDevice(&dev);
    tex->Release();
    return dev;
}

void* CreateTexture(uint32_t id, uint32_t w, uint32_t h) {
    if (id > 0xFFF) return nullptr;
    if (void* t = EngineTexture(id)) return t;
    using CreateFn = void* (*)(uint32_t id, uint32_t w, uint32_t h, uint64_t p4, uint32_t fmt, const void* src);
    __try {
        if (!Rd<uintptr_t>(game::kAppPtr)) return nullptr;
        return reinterpret_cast<CreateFn>(0x140048460)(id, w, h, 0, 0, nullptr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

bool Upload(uint32_t id, uint32_t w, uint32_t h, uint32_t fmt, const void* src) {
    using UploadFn = void (*)(uint32_t id, uint32_t w, uint32_t h, uint32_t fmt, const void* src);
    __try {
        if (!EngineTexture(id) || !src) return false;
        reinterpret_cast<UploadFn>(0x140048910)(id, w, h, fmt, src);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void* EngineTexture(uint32_t id) {
    if (id > 0xFFF) return nullptr;
    __try {
        uintptr_t app = Rd<uintptr_t>(game::kAppPtr);
        if (!app) return nullptr;
        return Rd<void*>(app + game::kTexTable + id * 8);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

bool Read(void* engineTex, Image* img) {
    ID3D11Texture2D* tex = D3DTexture(engineTex);
    if (!tex) return false;
    D3D11_TEXTURE2D_DESC d;
    tex->GetDesc(&d);
    g_lastFormat = d.Format;
    bool ok = false;
    bool is16 = Is16(d.Format);
    if ((IsRgba8(d.Format) || is16) && d.Width > 0 && d.Height > 0 && d.Width <= 4096 && d.Height <= 4096) {
        ID3D11Device* dev = nullptr;
        tex->GetDevice(&dev);
        ID3D11DeviceContext* ctx = nullptr;
        if (dev) dev->GetImmediateContext(&ctx);
        D3D11_TEXTURE2D_DESC sd = d;
        sd.MipLevels = 1;
        sd.ArraySize = 1;
        sd.SampleDesc.Count = 1;
        sd.SampleDesc.Quality = 0;
        sd.Usage = D3D11_USAGE_STAGING;
        sd.BindFlags = 0;
        sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        sd.MiscFlags = 0;
        ID3D11Texture2D* staging = nullptr;
        if (dev && ctx && SUCCEEDED(dev->CreateTexture2D(&sd, nullptr, &staging)) && staging) {
            ctx->CopySubresourceRegion(staging, 0, 0, 0, 0, tex, 0, nullptr);
            D3D11_MAPPED_SUBRESOURCE m{};
            if (SUCCEEDED(ctx->Map(staging, 0, D3D11_MAP_READ, 0, &m))) {
                img->width = d.Width;
                img->height = d.Height;
                img->px.resize(size_t(d.Width) * d.Height);
                for (UINT y = 0; y < d.Height; y++) {
                    const uint8_t* row = static_cast<uint8_t*>(m.pData) + size_t(y) * m.RowPitch;
                    if (is16) {
                        for (UINT x = 0; x < d.Width; x++)
                            img->px[size_t(y) * d.Width + x] = Decode16(d.Format, reinterpret_cast<const uint16_t*>(row)[x]);
                    } else {
                        memcpy(&img->px[size_t(y) * d.Width], row, d.Width * 4);
                    }
                }
                ctx->Unmap(staging, 0);
                ok = true;
            }
            staging->Release();
        }
        if (ctx) ctx->Release();
        if (dev) dev->Release();
    }
    tex->Release();
    return ok;
}

bool Write(void* engineTex, const Image& img) {
    ID3D11Texture2D* tex = D3DTexture(engineTex);
    if (!tex) return false;
    D3D11_TEXTURE2D_DESC d;
    tex->GetDesc(&d);
    bool ok = false;
    if (IsRgba8(d.Format) && d.Width == img.width && d.Height == img.height) {
        ID3D11Device* dev = nullptr;
        tex->GetDevice(&dev);
        ID3D11DeviceContext* ctx = nullptr;
        if (dev) dev->GetImmediateContext(&ctx);
        if (ctx) {
            if (d.Usage == D3D11_USAGE_DYNAMIC) {
                D3D11_MAPPED_SUBRESOURCE m{};
                if (SUCCEEDED(ctx->Map(tex, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
                    for (UINT y = 0; y < d.Height; y++)
                        memcpy(static_cast<uint8_t*>(m.pData) + size_t(y) * m.RowPitch, &img.px[size_t(y) * d.Width], d.Width * 4);
                    ctx->Unmap(tex, 0);
                    ok = true;
                }
            } else if (d.Usage == D3D11_USAGE_DEFAULT) {
                ctx->UpdateSubresource(tex, 0, nullptr, img.px.data(), d.Width * 4, 0);
                ok = true;
            }
            ctx->Release();
        }
        if (dev) dev->Release();
    }
    tex->Release();
    return ok;
}

uint32_t WriteRows(void* engineTex, const Image& img, uint32_t y0, uint32_t rows) {
    ID3D11Texture2D* tex = D3DTexture(engineTex);
    if (!tex) return kWriteFailed;
    D3D11_TEXTURE2D_DESC d;
    tex->GetDesc(&d);
    uint32_t next = kWriteFailed;
    if (IsRgba8(d.Format) && d.Width == img.width && d.Height == img.height && y0 < img.height) {
        if (d.Usage == D3D11_USAGE_DEFAULT) {
            ID3D11Device* dev = nullptr;
            tex->GetDevice(&dev);
            ID3D11DeviceContext* ctx = nullptr;
            if (dev) dev->GetImmediateContext(&ctx);
            if (ctx) {
                const uint32_t want = rows ? rows : 1, y1 = img.height - y0 < want ? img.height : y0 + want;
                D3D11_BOX box{0, y0, 0, d.Width, y1, 1};
                ctx->UpdateSubresource(tex, 0, &box, &img.px[size_t(y0) * d.Width], d.Width * 4, 0);
                ctx->Release();
                next = y1;
            }
            if (dev) dev->Release();
        } else {
            tex->Release();
            return Write(engineTex, img) ? img.height : kWriteFailed;   // (a dynamic texture: whole only)
        }
    }
    tex->Release();
    return next;
}

bool CopyContents(void* dstTex, void* srcTex) {
    ID3D11Texture2D* dst = D3DTexture(dstTex);
    ID3D11Texture2D* src = D3DTexture(srcTex);
    bool ok = false;
    if (dst && src && dst != src) {
        D3D11_TEXTURE2D_DESC dd, sd;
        dst->GetDesc(&dd);
        src->GetDesc(&sd);
        ID3D11Device* dev = nullptr;
        dst->GetDevice(&dev);
        ID3D11DeviceContext* ctx = nullptr;
        if (dev) dev->GetImmediateContext(&ctx);
        if (ctx && dd.Width == sd.Width && dd.Height == sd.Height && dd.Format == sd.Format) {
            if (dd.Usage == D3D11_USAGE_DEFAULT || dd.Usage == D3D11_USAGE_STAGING) {
                ctx->CopyResource(dst, src);
                ok = true;
            } else if (dd.Usage == D3D11_USAGE_DYNAMIC) {
                // Dynamic textures can't be copy destinations: go through a staging copy and Map.
                D3D11_TEXTURE2D_DESC st = sd;
                st.Usage = D3D11_USAGE_STAGING; st.BindFlags = 0; st.CPUAccessFlags = D3D11_CPU_ACCESS_READ; st.MiscFlags = 0;
                st.MipLevels = 1; st.ArraySize = 1;
                ID3D11Texture2D* stage = nullptr;
                if (SUCCEEDED(dev->CreateTexture2D(&st, nullptr, &stage)) && stage) {
                    ctx->CopySubresourceRegion(stage, 0, 0, 0, 0, src, 0, nullptr);
                    D3D11_MAPPED_SUBRESOURCE r{}, w{};
                    if (SUCCEEDED(ctx->Map(stage, 0, D3D11_MAP_READ, 0, &r))) {
                        if (SUCCEEDED(ctx->Map(dst, 0, D3D11_MAP_WRITE_DISCARD, 0, &w))) {
                            UINT rowBytes = r.RowPitch < w.RowPitch ? r.RowPitch : w.RowPitch;
                            UINT rows = sd.Height;
                            // Block-compressed formats have fewer rows of blocks; RowPitch covers a block row.
                            if (sd.Format >= DXGI_FORMAT_BC1_TYPELESS && sd.Format <= DXGI_FORMAT_BC5_SNORM) rows = (rows + 3) / 4;
                            for (UINT y = 0; y < rows; y++)
                                memcpy(static_cast<uint8_t*>(w.pData) + size_t(y) * w.RowPitch,
                                       static_cast<uint8_t*>(r.pData) + size_t(y) * r.RowPitch, rowBytes);
                            ctx->Unmap(dst, 0);
                            ok = true;
                        }
                        ctx->Unmap(stage, 0);
                    }
                    stage->Release();
                }
            }
        }
        if (ctx) ctx->Release();
        if (dev) dev->Release();
    }
    if (dst) dst->Release();
    if (src) src->Release();
    return ok;
}

int LastFormat() { return static_cast<int>(g_lastFormat); }

// ---- extended texture ids ------------------------------------------------------------------------------------
namespace {
constexpr uintptr_t kGetter = 0x14004A950;
// FUN_14004a950 (34 bytes): movzx eax,dx; cmp eax,0xFFFF; jne +0F; mov rax,[rip+..]; mov rax,[rax+2E0]; ret;
// mov rax,[rcx+rax*8+0xD0500]; ret
constexpr uint8_t kGetterBytes[] = {0x0F, 0xB7, 0xC2, 0x3D, 0xFF, 0xFF, 0x00, 0x00, 0x75, 0x0F, 0x48, 0x8B, 0x05, 0x97,
                                    0x26, 0xE7, 0x02, 0x48, 0x8B, 0x80, 0xE0, 0x02, 0x00, 0x00, 0xC3, 0x48, 0x8B, 0x84,
                                    0xC1, 0x00, 0x05, 0x0D, 0x00, 0xC3};
void* volatile g_ext[kExtEnd - kExtFirst];
bool g_extOk = false;

void* White() { return *reinterpret_cast<void**>(*reinterpret_cast<uintptr_t*>(0x142EBCFF8) + 0x2E0); }
// Replaces FUN_14004a950 whole (draw thread). Same as the game's for 0..0xFFF and 0xFFFF.
void* ExtGetter(uintptr_t app, uint32_t id) {
    id &= 0xFFFF;
    if (id < 0x1000) return *reinterpret_cast<void**>(app + game::kTexTable + size_t(id) * 8);
    if (id == 0xFFFF) return White();
    void* o = g_ext[id - kExtFirst];
    return o ? o : White();
}

struct PendingRel { uint32_t id; void* obj; int frames; };
std::vector<PendingRel> g_rel;

bool ReleaseThrough(uint32_t scratch, void* obj) {
    uintptr_t app = Rd<uintptr_t>(game::kAppPtr);
    if (!app || scratch > 0xFFF) return false;
    void** slot = reinterpret_cast<void**>(app + game::kTexTable + size_t(scratch) * 8);
    uint32_t* special = reinterpret_cast<uint32_t*>(app + 0xDBD04);   // FUN_140048890 resets it if it's the id
    void* saved = *slot;
    const uint32_t keep = *special;
    *slot = obj;
    bool ok = true;
    __try {
        reinterpret_cast<void (*)(uint32_t)>(0x140048890)(scratch);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
    }
    *slot = saved;
    *special = keep;
    return ok;
}
}  // namespace

bool InstallExt() {
    static bool tried = false;
    if (tried) return g_extOk;
    tried = true;
    uint8_t* fn = reinterpret_cast<uint8_t*>(kGetter);
    __try {
        if (memcmp(fn, kGetterBytes, sizeof(kGetterBytes)) != 0) return false;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    uint8_t patch[14] = {0xFF, 0x25, 0, 0, 0, 0};
    const uintptr_t dst = reinterpret_cast<uintptr_t>(&ExtGetter);
    memcpy(patch + 6, &dst, 8);
    DWORD old;
    if (!VirtualProtect(fn, sizeof(patch), PAGE_EXECUTE_READWRITE, &old)) return false;
    memcpy(fn, patch, sizeof(patch));
    VirtualProtect(fn, sizeof(patch), old, &old);
    FlushInstructionCache(GetCurrentProcess(), fn, sizeof(patch));
    g_extOk = true;
    return true;
}
bool ExtReady() { return g_extOk; }
void* ExtTexture(uint32_t id) { return id >= kExtFirst && id < kExtEnd ? g_ext[id - kExtFirst] : nullptr; }
void SetExt(uint32_t id, void* obj) {
    if (id >= kExtFirst && id < kExtEnd) g_ext[id - kExtFirst] = obj;
}

void* CreateLoose(uint32_t w, uint32_t h, uint32_t scratch) {
    if (scratch > 0xFFF || !w || !h) return nullptr;
    uintptr_t app = Rd<uintptr_t>(game::kAppPtr);
    if (!app) return nullptr;
    void** slot = reinterpret_cast<void**>(app + game::kTexTable + size_t(scratch) * 8);
    using CreateFn = void* (*)(uint32_t id, uint32_t w, uint32_t h, uint64_t p4, uint32_t fmt, const void* src);
    void* saved = *slot;
    *slot = nullptr;
    void* obj = nullptr;
    __try {
        obj = reinterpret_cast<CreateFn>(0x140048460)(scratch, w, h, 0, 0, nullptr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        obj = nullptr;
    }
    *slot = saved;
    return obj == saved ? nullptr : obj;
}

void QueueExtRelease(uint32_t id) {
    void* o = ExtTexture(id);
    if (o) g_rel.push_back({id, o, 10});
}
void PumpExt(bool drawing, uint32_t scratch) {
    if (g_rel.empty()) return;
    for (auto& r : g_rel) if (r.frames > 0) r.frames--;
    if (drawing) return;
    size_t keep = 0;
    for (size_t i = 0; i < g_rel.size(); i++) {
        PendingRel& r = g_rel[i];
        if (r.frames > 0) { g_rel[keep++] = r; continue; }
        if (ExtTexture(r.id) == r.obj) SetExt(r.id, nullptr);
        ReleaseThrough(scratch, r.obj);
    }
    g_rel.resize(keep);
}

bool SaveBmp(const std::wstring& path, const Image& img) {
    if (img.px.empty()) return false;
    BITMAPFILEHEADER fh{};
    BITMAPV5HEADER ih{};
    ih.bV5Size = sizeof(ih);
    ih.bV5Width = static_cast<LONG>(img.width);
    ih.bV5Height = -static_cast<LONG>(img.height);  // top-down
    ih.bV5Planes = 1;
    ih.bV5BitCount = 32;
    ih.bV5Compression = BI_BITFIELDS;
    ih.bV5RedMask = 0x00FF0000;
    ih.bV5GreenMask = 0x0000FF00;
    ih.bV5BlueMask = 0x000000FF;
    ih.bV5AlphaMask = 0xFF000000;
    ih.bV5CSType = LCS_sRGB;
    DWORD dataSize = img.width * img.height * 4;
    fh.bfType = 0x4D42;
    fh.bfOffBits = sizeof(fh) + sizeof(ih);
    fh.bfSize = fh.bfOffBits + dataSize;
    std::vector<uint32_t> bgra(img.px.size());
    for (size_t i = 0; i < img.px.size(); i++) {
        uint32_t p = img.px[i];  // bytes R,G,B,A -> value 0xAABBGGRR
        uint32_t r = p & 0xFF, g = (p >> 8) & 0xFF, b = (p >> 16) & 0xFF, a = p >> 24;
        bgra[i] = (a << 24) | (r << 16) | (g << 8) | b;
    }
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD w;
    WriteFile(f, &fh, sizeof(fh), &w, nullptr);
    WriteFile(f, &ih, sizeof(ih), &w, nullptr);
    WriteFile(f, bgra.data(), dataSize, &w, nullptr);
    CloseHandle(f);
    return true;
}

}  // namespace gfx
