// The SnapKam camera DLL: softcam's DirectShow source filter under SnapKam's
// own name and class ID, with softcam's sender calls for the app to use.
// Adapted from softcam's src/softcam/softcam.cpp (MIT licence, (c) 2020 tshino).

#include <softcam/softcam.h>

#include <olectl.h>
#include <initguid.h>

#include <softcamcore/DShowSoftcam.h>
#include <softcamcore/SenderAPI.h>

// {6B2A47B0-5C1E-4F43-9C38-2D7E1A9B5E10}: windows/installer and the app check for it.
DEFINE_GUID(CLSID_SnapKamCamera, 0x6b2a47b0, 0x5c1e, 0x4f43, 0x9c, 0x38, 0x2d, 0x7e, 0x1a, 0x9b, 0x5e, 0x10);

namespace {

const wchar_t filterName[] = L"SnapKam";

const AMOVIESETUP_MEDIATYPE pinTypes[] = {{&MEDIATYPE_Video, &MEDIASUBTYPE_NULL}};

const AMOVIESETUP_PIN pins[] = {{
    const_cast<LPWSTR>(L"Output"), // name
    FALSE,                         // rendered
    TRUE,                          // output
    FALSE,                         // zero instances allowed
    FALSE,                         // many instances allowed
    &CLSID_NULL,                   // connects to filter
    nullptr,                       // connects to pin
    1,                             // media types
    pinTypes,
}};

const REGFILTER2 registration = {1, MERIT_DO_NOT_USE, 1, pins};

CUnknown *WINAPI createCamera(LPUNKNOWN outer, HRESULT *result)
{
    return softcam::Softcam::CreateInstance(outer, CLSID_SnapKamCamera, result);
}

// Adds the filter to (or, with `add` false, takes it out of) the video input devices.
HRESULT listAsCamera(bool add)
{
    HRESULT hr = CoInitialize(nullptr);
    if (FAILED(hr))
        return hr;
    IFilterMapper2 *mapper = nullptr;
    hr = CoCreateInstance(CLSID_FilterMapper2, nullptr, CLSCTX_INPROC_SERVER, IID_IFilterMapper2,
                          reinterpret_cast<void **>(&mapper));
    if (SUCCEEDED(hr)) {
        mapper->UnregisterFilter(&CLSID_VideoInputDeviceCategory, filterName, CLSID_SnapKamCamera);
        if (add)
            hr = mapper->RegisterFilter(CLSID_SnapKamCamera, filterName, nullptr, &CLSID_VideoInputDeviceCategory,
                                        filterName, &registration);
        mapper->Release();
    }
    CoFreeUnusedLibraries();
    CoUninitialize();
    return hr;
}

} // namespace

// The COM class table the BaseClasses read.
CFactoryTemplate g_Templates[] = {{filterName, &CLSID_SnapKamCamera, &createCamera, nullptr, nullptr}};
int g_cTemplates = sizeof(g_Templates) / sizeof(g_Templates[0]);

STDAPI DllRegisterServer()
{
    const HRESULT hr = AMovieDllRegisterServer2(TRUE);
    return FAILED(hr) ? hr : listAsCamera(true);
}

STDAPI DllUnregisterServer()
{
    const HRESULT hr = AMovieDllRegisterServer2(FALSE);
    return FAILED(hr) ? hr : listAsCamera(false);
}

extern "C" BOOL WINAPI DllEntryPoint(HINSTANCE, ULONG, LPVOID);

BOOL APIENTRY DllMain(HANDLE module, DWORD reason, LPVOID reserved)
{
    return DllEntryPoint(static_cast<HINSTANCE>(module), reason, reserved);
}

extern "C" scCamera scCreateCamera(int width, int height, float framerate)
{
    return softcam::sender::CreateCamera(width, height, framerate);
}

extern "C" void scDeleteCamera(scCamera camera)
{
    softcam::sender::DeleteCamera(camera);
}

extern "C" void scSendFrame(scCamera camera, const void *image_bits)
{
    softcam::sender::SendFrame(camera, image_bits);
}

extern "C" bool scWaitForConnection(scCamera camera, float timeout)
{
    return softcam::sender::WaitForConnection(camera, timeout);
}

extern "C" bool scIsConnected(scCamera camera)
{
    return softcam::sender::IsConnected(camera);
}
