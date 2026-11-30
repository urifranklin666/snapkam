// Checks the SnapKam DirectShow camera the way a call app meets it: the camera
// is listed as "SnapKam", it opens and shows its placeholder while nothing
// sends, it carries a sender's frames the right way up, it goes back to the
// placeholder when the sender stops, and a second sender is refused.
//
//   camera-test64.exe PATH\snapkam-camera64.dll
//
// The DLL must be registered first (regsvr32). The 32-bit build checks the
// 32-bit DLL, which 32-bit apps load.

#include <windows.h>
#include <dshow.h>
#include <qedit.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace {

// Not in every SDK's headers.
const CLSID sampleGrabberId = {0xC1F400A0, 0x3F08, 0x11D3, {0x9F, 0x0B, 0x00, 0x60, 0x08, 0x03, 0x9E, 0x37}};
const CLSID nullRendererId = {0xC1F400A4, 0x3F08, 0x11D3, {0x9F, 0x0B, 0x00, 0x60, 0x08, 0x03, 0x9E, 0x37}};

const int width = 1280, height = 720;
// The placeholder's background, #0e1012, as it lies in a DIB (blue first).
const BYTE placeholder[3] = {0x12, 0x10, 0x0e};
const BYTE body[3] = {0x20, 0x80, 0xF0};
const BYTE topRows[3] = {0x00, 0x00, 0xFF};

int failures = 0;
void check(bool ok, const char *what)
{
    if (!ok) {
        ++failures;
        std::fprintf(stderr, "FAILED: %s\n", what);
    } else {
        std::printf("ok: %s\n", what);
    }
}

bool waitFor(const std::function<bool()> &condition, int milliseconds)
{
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
    while (std::chrono::steady_clock::now() < end) {
        if (condition())
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return condition();
}

// Keeps the newest frame the graph delivers.
class Grabber : public ISampleGrabberCB {
public:
    STDMETHODIMP QueryInterface(REFIID riid, void **out) override
    {
        if (riid == IID_IUnknown || riid == IID_ISampleGrabberCB) {
            *out = static_cast<ISampleGrabberCB *>(this);
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return 2; }
    STDMETHODIMP_(ULONG) Release() override { return 1; }
    STDMETHODIMP SampleCB(double, IMediaSample *) override { return S_OK; }
    STDMETHODIMP BufferCB(double, BYTE *data, LONG size) override
    {
        std::lock_guard<std::mutex> hold(lock);
        last.assign(data, data + size);
        ++frames;
        return S_OK;
    }
    // The pixel at (x, y), y from the top, of the newest bottom-up RGB24 frame.
    bool pixelIs(int x, int y, const BYTE expected[3])
    {
        std::lock_guard<std::mutex> hold(lock);
        const size_t stride = (size_t(width) * 3 + 3) & ~size_t(3);
        const size_t at = size_t(height - 1 - y) * stride + size_t(x) * 3;
        return last.size() >= stride * height && last[at] == expected[0] && last[at + 1] == expected[1] &&
               last[at + 2] == expected[2];
    }
    int count()
    {
        std::lock_guard<std::mutex> hold(lock);
        return frames;
    }

private:
    std::mutex lock;
    std::vector<BYTE> last;
    int frames = 0;
};

IBaseFilter *findCamera(const wchar_t *wanted)
{
    ICreateDevEnum *devices = nullptr;
    IEnumMoniker *list = nullptr;
    IBaseFilter *found = nullptr;
    if (FAILED(CoCreateInstance(CLSID_SystemDeviceEnum, nullptr, CLSCTX_INPROC_SERVER, IID_ICreateDevEnum,
                                reinterpret_cast<void **>(&devices))))
        return nullptr;
    if (devices->CreateClassEnumerator(CLSID_VideoInputDeviceCategory, &list, 0) == S_OK) {
        IMoniker *moniker = nullptr;
        while (!found && list->Next(1, &moniker, nullptr) == S_OK) {
            IPropertyBag *bag = nullptr;
            if (SUCCEEDED(moniker->BindToStorage(nullptr, nullptr, IID_IPropertyBag, reinterpret_cast<void **>(&bag)))) {
                VARIANT name;
                VariantInit(&name);
                if (SUCCEEDED(bag->Read(L"FriendlyName", &name, nullptr)) && name.vt == VT_BSTR) {
                    std::printf("camera: %ls\n", name.bstrVal);
                    if (wcscmp(name.bstrVal, wanted) == 0)
                        moniker->BindToObject(nullptr, nullptr, IID_IBaseFilter, reinterpret_cast<void **>(&found));
                }
                VariantClear(&name);
                bag->Release();
            }
            moniker->Release();
        }
        list->Release();
    }
    devices->Release();
    return found;
}

using CreateCamera = void *(__cdecl *)(int, int, float);
using DeleteCamera = void(__cdecl *)(void *);
using SendFrame = void(__cdecl *)(void *, const void *);

// Sends one picture, top row first, every 33 ms while it lives.
class Sender {
public:
    Sender(CreateCamera create, DeleteCamera remove, SendFrame send) : remove(remove), send(send)
    {
        camera = create(width, height, 0.0f);
        picture.resize(size_t(width) * height * 3);
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x)
                for (int c = 0; c < 3; ++c)
                    picture[(size_t(y) * width + x) * 3 + c] = y < 10 ? topRows[c] : body[c];
        if (camera)
            worker = std::thread([this] {
                while (running) {
                    this->send(camera, picture.data());
                    std::this_thread::sleep_for(std::chrono::milliseconds(33));
                }
            });
    }
    ~Sender()
    {
        running = false;
        if (worker.joinable())
            worker.join();
        if (camera)
            remove(camera);
    }
    bool started() const { return camera != nullptr; }

private:
    DeleteCamera remove;
    SendFrame send;
    void *camera = nullptr;
    std::vector<BYTE> picture;
    std::atomic<bool> running{true};
    std::thread worker;
};

} // namespace

int main(int argc, char **argv)
{
    if (argc != 2) {
        std::fprintf(stderr, "usage: %s snapkam-camera.dll\n", argv[0]);
        return 2;
    }
    HMODULE dll = LoadLibraryA(argv[1]);
    const auto symbol = [dll](const char *name) {
        return dll ? reinterpret_cast<void *>(GetProcAddress(dll, name)) : nullptr;
    };
    auto create = reinterpret_cast<CreateCamera>(symbol("scCreateCamera"));
    auto remove = reinterpret_cast<DeleteCamera>(symbol("scDeleteCamera"));
    auto send = reinterpret_cast<SendFrame>(symbol("scSendFrame"));
    check(create && remove && send, "the DLL loads and exports the sender calls");
    if (!create || !remove || !send)
        return 1;

    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IBaseFilter *camera = findCamera(L"SnapKam");
    check(camera != nullptr, "device listed");
    if (!camera)
        return 1;

    IGraphBuilder *graph = nullptr;
    ICaptureGraphBuilder2 *builder = nullptr;
    IBaseFilter *grabberFilter = nullptr, *sink = nullptr;
    ISampleGrabber *grabber = nullptr;
    IMediaControl *control = nullptr;
    Grabber frames;
    bool built = SUCCEEDED(CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC_SERVER, IID_IGraphBuilder,
                                            reinterpret_cast<void **>(&graph))) &&
                 SUCCEEDED(CoCreateInstance(CLSID_CaptureGraphBuilder2, nullptr, CLSCTX_INPROC_SERVER,
                                            IID_ICaptureGraphBuilder2, reinterpret_cast<void **>(&builder))) &&
                 SUCCEEDED(CoCreateInstance(sampleGrabberId, nullptr, CLSCTX_INPROC_SERVER, IID_IBaseFilter,
                                            reinterpret_cast<void **>(&grabberFilter))) &&
                 SUCCEEDED(CoCreateInstance(nullRendererId, nullptr, CLSCTX_INPROC_SERVER, IID_IBaseFilter,
                                            reinterpret_cast<void **>(&sink))) &&
                 SUCCEEDED(grabberFilter->QueryInterface(IID_ISampleGrabber, reinterpret_cast<void **>(&grabber)));
    if (built) {
        AM_MEDIA_TYPE type{};
        type.majortype = MEDIATYPE_Video;
        type.subtype = MEDIASUBTYPE_RGB24;
        grabber->SetMediaType(&type);
        grabber->SetBufferSamples(FALSE);
        grabber->SetOneShot(FALSE);
        grabber->SetCallback(&frames, 1);
        builder->SetFiltergraph(graph);
        built = SUCCEEDED(graph->AddFilter(camera, L"SnapKam")) && SUCCEEDED(graph->AddFilter(grabberFilter, L"Grabber")) &&
                SUCCEEDED(graph->AddFilter(sink, L"Sink")) &&
                SUCCEEDED(builder->RenderStream(&PIN_CATEGORY_CAPTURE, &MEDIATYPE_Video, camera, grabberFilter, sink)) &&
                SUCCEEDED(graph->QueryInterface(IID_IMediaControl, reinterpret_cast<void **>(&control))) &&
                SUCCEEDED(control->Run());
    }
    check(built, "the camera opens in a graph with nothing sending");
    if (!built)
        return 1;

    check(waitFor([&] { return frames.count() > 3 && frames.pixelIs(40, 40, placeholder); }, 5000),
          "placeholder without sender");
    {
        Sender first(create, remove, send);
        check(first.started(), "a sender starts");
        check(waitFor([&] { return frames.pixelIs(640, 360, body); }, 5000), "live frames");
        check(frames.pixelIs(640, 2, topRows), "rows arrive top first");
        Sender second(create, remove, send);
        check(!second.started(), "second sender refused");
    }
    check(waitFor([&] { return frames.pixelIs(40, 40, placeholder); }, 5000), "placeholder after sender stops");
    {
        Sender again(create, remove, send);
        check(again.started(), "a sender can start again right after one stops");
        check(waitFor([&] { return frames.pixelIs(640, 360, body); }, 5000), "live frames after a restart");
    }

    control->Stop();
    control->Release();
    grabber->Release();
    sink->Release();
    grabberFilter->Release();
    builder->Release();
    graph->Release();
    camera->Release();
    CoUninitialize();
    std::printf("%s\n", failures ? "camera test FAILED" : "camera test passed");
    return failures ? 1 : 0;
}
