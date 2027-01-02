#define COBJMACROS
#include <windows.h>
#include <d3d9.h>
#include <stdio.h>
#include <GL/gl.h>
int main(void)
{
    WNDCLASSA wc = { .lpfnWndProc = DefWindowProcA, .lpszClassName = "t", .hInstance = GetModuleHandleA(NULL) };
    RegisterClassA(&wc);
    HWND w = CreateWindowA("t", "Direct3D on Andesite", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 640, 480, 0, 0, wc.hInstance, 0);
    IDirect3D9 *d = Direct3DCreate9(D3D_SDK_VERSION);
    D3DADAPTER_IDENTIFIER9 id = { 0 };
    if (!d) return printf("no Direct3D\n"), 1;
    IDirect3D9_GetAdapterIdentifier(d, 0, 0, &id);
    printf("%d-bit, Direct3D card: %s (%s)\n", (int)sizeof(void *) * 8, id.Description, id.Driver);
    D3DPRESENT_PARAMETERS p = { .Windowed = TRUE, .SwapEffect = D3DSWAPEFFECT_DISCARD, .BackBufferFormat = D3DFMT_UNKNOWN, .PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE };
    IDirect3DDevice9 *v = NULL;
    HRESULT r = IDirect3D9_CreateDevice(d, 0, D3DDEVTYPE_HAL, w, D3DCREATE_HARDWARE_VERTEXPROCESSING, &p, &v);
    printf("device: %08lx\n", (unsigned long)r);
    if (FAILED(r)) return 1;
    DWORD s = GetTickCount(), n = 0;
    while (GetTickCount() - s < 15000) {
        struct { float x, y, z, w; DWORD c; } t[3] = { { 320, 60, 0, 1, 0xffff8030 }, { 560, 400, 0, 1, 0xff30a0ff }, { 80, 400, 0, 1, 0xff40e070 } };
        MSG m;
        while (PeekMessageA(&m, 0, 0, 0, PM_REMOVE)) DispatchMessageA(&m);
        IDirect3DDevice9_Clear(v, 0, NULL, D3DCLEAR_TARGET, 0xff202028, 1, 0);
        IDirect3DDevice9_BeginScene(v);
        IDirect3DDevice9_SetRenderState(v, D3DRS_LIGHTING, FALSE);
        IDirect3DDevice9_SetFVF(v, D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
        IDirect3DDevice9_DrawPrimitiveUP(v, D3DPT_TRIANGLELIST, 1, t, sizeof t[0]);
        IDirect3DDevice9_EndScene(v);
        IDirect3DDevice9_Present(v, NULL, NULL, NULL, NULL);
        n++;
    }
    printf("%lu frames in 15 s\n", (unsigned long)n);
    return 0;
}
