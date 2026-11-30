// Wine camera compatibility bridge: expose a Linux TCP frame stream as MF capture.
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <atomic>
#include <cstdio>
#include <vector>
#include <algorithm>
#include "video_size.h"

static const GUID SNAP_SOURCE = {0x867841b1,0x1337,0x4aaf,{0x88,0x1f,0x11,0x53,0x33,0x41,0x42,0x43}};
static void trace(const char* text) { fprintf(stderr,"[snapbridge] %s\n",text); fflush(stderr); }
static const auto VIDEO_SIZE = bridgeVideoSize({640, 480});
static const UINT WIDTH = VIDEO_SIZE.width, HEIGHT = VIDEO_SIZE.height;
static constexpr UINT FPS = 30;

static HRESULT media_type(IMFMediaType** out, REFGUID subtype);

class Source : public IMFMediaSource {
    LONG refs=1;
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if(!out) return E_POINTER;
        *out=nullptr;
        if(iid==IID_IUnknown || iid==IID_IMFMediaSource || iid==IID_IMFMediaEventGenerator || iid==SNAP_SOURCE) {
            *out=static_cast<IMFMediaSource*>(this); AddRef(); return S_OK;
        }
        fprintf(stderr,"[snapbridge] QI unsupported %08lx\n",(unsigned long)iid.Data1);
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs); }
    ULONG STDMETHODCALLTYPE Release() override { auto n=InterlockedDecrement(&refs); if(!n) delete this; return n; }
    HRESULT STDMETHODCALLTYPE GetEvent(DWORD,IMFMediaEvent**) override { trace("Source GetEvent");return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE BeginGetEvent(IMFAsyncCallback*,IUnknown*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE EndGetEvent(IMFAsyncResult*,IMFMediaEvent**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE QueueEvent(MediaEventType,REFGUID,HRESULT,const PROPVARIANT*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetCharacteristics(DWORD* flags) override { if(!flags)return E_POINTER; *flags=MFMEDIASOURCE_IS_LIVE;return S_OK; }
    HRESULT STDMETHODCALLTYPE CreatePresentationDescriptor(IMFPresentationDescriptor** out) override {
        trace("CreatePresentationDescriptor");
        IMFMediaType* type=nullptr; IMFStreamDescriptor* stream=nullptr;
        auto hr=media_type(&type,MFVideoFormat_YUY2); if(FAILED(hr))return hr;
        hr=MFCreateStreamDescriptor(0,1,&type,&stream);type->Release();if(FAILED(hr))return hr;
        IMFMediaTypeHandler* handler=nullptr;stream->GetMediaTypeHandler(&handler);
        IMFMediaType* current=nullptr;handler->GetMediaTypeByIndex(0,&current);handler->SetCurrentMediaType(current);current->Release();handler->Release();
        hr=MFCreatePresentationDescriptor(1,&stream,out);stream->Release();
        if(SUCCEEDED(hr))(*out)->SelectStream(0);return hr;
    }
    HRESULT STDMETHODCALLTYPE Start(IMFPresentationDescriptor*,const GUID*,const PROPVARIANT*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Stop() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE Pause() override { return MF_E_INVALID_STATE_TRANSITION; }
    HRESULT STDMETHODCALLTYPE Shutdown() override { return S_OK; }
};

// IMFActivate extends the attributes interface; delegate storage to Wine's MF implementation.
class Activate : public IMFActivate {
    LONG refs=1;
    IMFAttributes* attrs=nullptr;
public:
    Activate() {
        MFCreateAttributes(&attrs,4);
        attrs->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
        attrs->SetString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME,L"Linux Camera (Snap bridge)");
        attrs->SetString(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK,L"snaplinux://camera0");
    }
    ~Activate() { attrs->Release(); }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid,void** out) override {
        if(!out)return E_POINTER; *out=nullptr;
        if(iid==IID_IUnknown || iid==IID_IMFAttributes || iid==IID_IMFActivate) { *out=static_cast<IMFActivate*>(this);AddRef();return S_OK; }
        fprintf(stderr,"[snapbridge] QI unsupported %08lx\n",(unsigned long)iid.Data1);
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&refs); }
    ULONG STDMETHODCALLTYPE Release() override { auto n=InterlockedDecrement(&refs);if(!n)delete this;return n; }
    HRESULT STDMETHODCALLTYPE GetItem(REFGUID k,PROPVARIANT* v) override {return attrs->GetItem(k,v);}
    HRESULT STDMETHODCALLTYPE GetItemType(REFGUID k,MF_ATTRIBUTE_TYPE* v) override {return attrs->GetItemType(k,v);}
    HRESULT STDMETHODCALLTYPE CompareItem(REFGUID k,REFPROPVARIANT v,BOOL* r) override {return attrs->CompareItem(k,v,r);}
    HRESULT STDMETHODCALLTYPE Compare(IMFAttributes* a,MF_ATTRIBUTES_MATCH_TYPE t,BOOL* r) override {return attrs->Compare(a,t,r);}
    HRESULT STDMETHODCALLTYPE GetUINT32(REFGUID k,UINT32* v) override {return attrs->GetUINT32(k,v);}
    HRESULT STDMETHODCALLTYPE GetUINT64(REFGUID k,UINT64* v) override {return attrs->GetUINT64(k,v);}
    HRESULT STDMETHODCALLTYPE GetDouble(REFGUID k,double* v) override {return attrs->GetDouble(k,v);}
    HRESULT STDMETHODCALLTYPE GetGUID(REFGUID k,GUID* v) override {return attrs->GetGUID(k,v);}
    HRESULT STDMETHODCALLTYPE GetStringLength(REFGUID k,UINT32* v) override {return attrs->GetStringLength(k,v);}
    HRESULT STDMETHODCALLTYPE GetString(REFGUID k,LPWSTR v,UINT32 n,UINT32* r) override {return attrs->GetString(k,v,n,r);}
    HRESULT STDMETHODCALLTYPE GetAllocatedString(REFGUID k,LPWSTR* v,UINT32* n) override {return attrs->GetAllocatedString(k,v,n);}
    HRESULT STDMETHODCALLTYPE GetBlobSize(REFGUID k,UINT32* v) override {return attrs->GetBlobSize(k,v);}
    HRESULT STDMETHODCALLTYPE GetBlob(REFGUID k,UINT8* v,UINT32 n,UINT32* r) override {return attrs->GetBlob(k,v,n,r);}
    HRESULT STDMETHODCALLTYPE GetAllocatedBlob(REFGUID k,UINT8** v,UINT32* n) override {return attrs->GetAllocatedBlob(k,v,n);}
    HRESULT STDMETHODCALLTYPE GetUnknown(REFGUID k,REFIID i,void** v) override {return attrs->GetUnknown(k,i,v);}
    HRESULT STDMETHODCALLTYPE SetItem(REFGUID k,REFPROPVARIANT v) override {return attrs->SetItem(k,v);}
    HRESULT STDMETHODCALLTYPE DeleteItem(REFGUID k) override {return attrs->DeleteItem(k);}
    HRESULT STDMETHODCALLTYPE DeleteAllItems() override {return attrs->DeleteAllItems();}
    HRESULT STDMETHODCALLTYPE SetUINT32(REFGUID k,UINT32 v) override {return attrs->SetUINT32(k,v);}
    HRESULT STDMETHODCALLTYPE SetUINT64(REFGUID k,UINT64 v) override {return attrs->SetUINT64(k,v);}
    HRESULT STDMETHODCALLTYPE SetDouble(REFGUID k,double v) override {return attrs->SetDouble(k,v);}
    HRESULT STDMETHODCALLTYPE SetGUID(REFGUID k,REFGUID v) override {return attrs->SetGUID(k,v);}
    HRESULT STDMETHODCALLTYPE SetString(REFGUID k,LPCWSTR v) override {return attrs->SetString(k,v);}
    HRESULT STDMETHODCALLTYPE SetBlob(REFGUID k,const UINT8* v,UINT32 n) override {return attrs->SetBlob(k,v,n);}
    HRESULT STDMETHODCALLTYPE SetUnknown(REFGUID k,IUnknown* v) override {return attrs->SetUnknown(k,v);}
    HRESULT STDMETHODCALLTYPE LockStore() override {return attrs->LockStore();}
    HRESULT STDMETHODCALLTYPE UnlockStore() override {return attrs->UnlockStore();}
    HRESULT STDMETHODCALLTYPE GetCount(UINT32* n) override {return attrs->GetCount(n);}
    HRESULT STDMETHODCALLTYPE GetItemByIndex(UINT32 i,GUID* k,PROPVARIANT* v) override {return attrs->GetItemByIndex(i,k,v);}
    HRESULT STDMETHODCALLTYPE CopyAllItems(IMFAttributes* a) override {return attrs->CopyAllItems(a);}
    HRESULT STDMETHODCALLTYPE ActivateObject(REFIID iid,void** out) override { fprintf(stderr,"[snapbridge] ActivateObject IID %08lx\n",(unsigned long)iid.Data1); auto s=new Source;auto hr=s->QueryInterface(iid,out);s->Release();return hr; }
    HRESULT STDMETHODCALLTYPE ShutdownObject() override {return S_OK;}
    HRESULT STDMETHODCALLTYPE DetachObject() override {return S_OK;}
};

static HRESULT media_type(IMFMediaType** out, REFGUID subtype) {
    HRESULT hr=MFCreateMediaType(out); if(FAILED(hr))return hr;
    auto t=*out;
    t->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Video);
    t->SetGUID(MF_MT_SUBTYPE,subtype);
    MFSetAttributeSize(t,MF_MT_FRAME_SIZE,WIDTH,HEIGHT);
    MFSetAttributeRatio(t,MF_MT_FRAME_RATE,FPS,1);
    MFSetAttributeRatio(t,MF_MT_FRAME_RATE_RANGE_MIN,FPS,1);
    MFSetAttributeRatio(t,MF_MT_FRAME_RATE_RANGE_MAX,FPS,1);
    MFSetAttributeRatio(t,MF_MT_PIXEL_ASPECT_RATIO,1,1);
    t->SetUINT32(MF_MT_INTERLACE_MODE,MFVideoInterlace_Progressive);
    t->SetUINT32(MF_MT_ALL_SAMPLES_INDEPENDENT,TRUE);
    t->SetUINT32(MF_MT_FIXED_SIZE_SAMPLES,TRUE);
    t->SetUINT32(MF_MT_DEFAULT_STRIDE,WIDTH*2);
    t->SetUINT32(MF_MT_SAMPLE_SIZE,WIDTH*HEIGHT*2);
    return S_OK;
}

class Reader : public IMFSourceReader {
    LONG refs=1;
    IMFSourceReaderCallback* callback=nullptr;
    GUID format=MFVideoFormat_YUY2;
    SOCKET socket_fd=INVALID_SOCKET;
    LONGLONG frame_index=0;
    CRITICAL_SECTION mutex;
    std::atomic<bool> flushing{false};
public:
    Reader(IMFAttributes* attrs) {
        InitializeCriticalSection(&mutex);
        if(attrs)attrs->GetUnknown(MF_SOURCE_READER_ASYNC_CALLBACK,IID_IMFSourceReaderCallback,(void**)&callback);
        trace(callback?"Reader asynchronous":"Reader synchronous");
    }
    ~Reader() { if(socket_fd!=INVALID_SOCKET)closesocket(socket_fd);if(callback)callback->Release();DeleteCriticalSection(&mutex); }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid,void** out) override {
        if(!out)return E_POINTER;*out=nullptr;
        if(iid==IID_IUnknown || iid==IID_IMFSourceReader) { *out=static_cast<IMFSourceReader*>(this);AddRef();return S_OK; }
        fprintf(stderr,"[snapbridge] QI unsupported %08lx\n",(unsigned long)iid.Data1);
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override {return InterlockedIncrement(&refs);}
    ULONG STDMETHODCALLTYPE Release() override {auto n=InterlockedDecrement(&refs);if(!n)delete this;return n;}
    HRESULT STDMETHODCALLTYPE GetStreamSelection(DWORD,BOOL* selected) override {if(!selected)return E_POINTER;*selected=TRUE;return S_OK;}
    HRESULT STDMETHODCALLTYPE SetStreamSelection(DWORD,BOOL) override {return S_OK;}
    HRESULT STDMETHODCALLTYPE GetNativeMediaType(DWORD,DWORD index,IMFMediaType** out) override {
        trace("GetNativeMediaType");if(index)return MF_E_NO_MORE_TYPES;return media_type(out,MFVideoFormat_YUY2);
    }
    HRESULT STDMETHODCALLTYPE GetCurrentMediaType(DWORD,IMFMediaType** out) override {return media_type(out,format);}
    HRESULT STDMETHODCALLTYPE SetCurrentMediaType(DWORD,DWORD*,IMFMediaType* type) override {
        GUID requested; if(!type)return E_POINTER;
        auto hr=type->GetGUID(MF_MT_SUBTYPE,&requested);if(FAILED(hr))return hr;
        fprintf(stderr,"[snapbridge] SetCurrentMediaType %08lx\n",(unsigned long)requested.Data1);
        if(requested!=MFVideoFormat_YUY2)return MF_E_INVALIDMEDIATYPE;
        format=requested;return S_OK;
    }
    HRESULT STDMETHODCALLTYPE SetCurrentPosition(REFGUID,REFPROPVARIANT) override {return MF_E_INVALIDREQUEST;}
    HRESULT frame(IMFSample** out) {
        EnterCriticalSection(&mutex);
        auto hr=receive(out);
        LeaveCriticalSection(&mutex);
        return hr;
    }
    HRESULT receive(IMFSample** out) {
        *out=nullptr;
        if(socket_fd==INVALID_SOCKET) {
            WSADATA data;WSAStartup(MAKEWORD(2,2),&data);
            socket_fd=socket(AF_INET,SOCK_STREAM,0);
            sockaddr_in address{};address.sin_family=AF_INET;address.sin_port=htons(5647);address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
            DWORD timeout=5000;setsockopt(socket_fd,SOL_SOCKET,SO_RCVTIMEO,(char*)&timeout,sizeof(timeout));
            if(connect(socket_fd,(sockaddr*)&address,sizeof(address))==SOCKET_ERROR) {closesocket(socket_fd);socket_fd=INVALID_SOCKET;trace("Camera TCP connection failed");return E_FAIL;}
        }
        // Request one fresh frame only when the lens engine is ready for it.
        // The Linux producer continuously replaces its single latest-frame slot.
        const char request=1;
        if(send(socket_fd,&request,1,0)!=1) {
            closesocket(socket_fd);socket_fd=INVALID_SOCKET;return E_FAIL;
        }
        const DWORD size=WIDTH*HEIGHT*2;
        IMFMediaBuffer* buffer=nullptr;
        auto hr=MFCreate2DMediaBuffer(WIDTH,HEIGHT,MFVideoFormat_YUY2.Data1,FALSE,&buffer);if(FAILED(hr))return hr;
        BYTE* bytes;hr=buffer->Lock(&bytes,nullptr,nullptr);
        if(FAILED(hr)){buffer->Release();return hr;}
        DWORD done=0;
        while(done<size) {
            int n=recv(socket_fd,(char*)bytes+done,size-done,0);
            if(n<=0) {buffer->Unlock();buffer->Release();closesocket(socket_fd);socket_fd=INVALID_SOCKET;return E_FAIL;}
            done+=n;
        }
        buffer->Unlock();buffer->SetCurrentLength(size);
        IMFSample* sample=nullptr;hr=MFCreateSample(&sample);
        if(SUCCEEDED(hr)) {
            sample->AddBuffer(buffer);sample->SetSampleTime(frame_index*10000000/FPS);
            sample->SetSampleDuration(10000000/FPS);++frame_index;if(frame_index%150==1)fprintf(stderr,"[snapbridge] delivered frame %lld\n",frame_index);*out=sample;
        }
        buffer->Release();return hr;
    }
    static DWORD WINAPI read_async(void* arg) {
        auto self=static_cast<Reader*>(arg);IMFSample* sample=nullptr;
        auto hr=self->frame(&sample);LONGLONG time=0;if(sample)sample->GetSampleTime(&time);
        if(!self->flushing)self->callback->OnReadSample(hr,0,FAILED(hr)?MF_SOURCE_READERF_ERROR:0,time,sample);
        if(sample)sample->Release();self->Release();return 0;
    }
    HRESULT STDMETHODCALLTYPE ReadSample(DWORD,DWORD control,DWORD* actual,DWORD* flags,LONGLONG* time,IMFSample** sample) override {
        if(control & MF_SOURCE_READER_CONTROLF_DRAIN) {
            if(sample)*sample=nullptr;if(actual)*actual=0;if(flags)*flags=0;if(time)*time=0;return S_OK;
        }
        if(callback) {
            flushing=false;AddRef();auto thread=CreateThread(nullptr,0,read_async,this,0,nullptr);
            if(!thread){Release();return E_FAIL;}CloseHandle(thread);return S_OK;
        }
        if(!sample)return E_POINTER;auto hr=frame(sample);
        if(actual)*actual=0;if(flags)*flags=FAILED(hr)?MF_SOURCE_READERF_ERROR:0;
        if(time && *sample)(*sample)->GetSampleTime(time);if(FAILED(hr))fprintf(stderr,"[snapbridge] ReadSample error %08lx\n",(unsigned long)hr);return hr;
    }
    HRESULT STDMETHODCALLTYPE Flush(DWORD) override {flushing=true;if(callback)callback->OnFlush(0);return S_OK;}
    HRESULT STDMETHODCALLTYPE GetServiceForStream(DWORD,REFGUID,REFIID,void**) override {return E_NOINTERFACE;}
    HRESULT STDMETHODCALLTYPE GetPresentationAttribute(DWORD,REFGUID,PROPVARIANT*) override {return MF_E_ATTRIBUTENOTFOUND;}
};

extern "C" HRESULT WINAPI SnapEnumDeviceSources(IMFAttributes* attrs,IMFActivate*** out,UINT32* count) {
    if(!attrs || !out || !count)return E_POINTER;
    GUID type{};auto hr=attrs->GetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,&type);
    if(FAILED(hr))return hr;
    if(type!=MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID)return MFEnumDeviceSources(attrs,out,count);
    *out=(IMFActivate**)CoTaskMemAlloc(sizeof(IMFActivate*));if(!*out)return E_OUTOFMEMORY;
    (*out)[0]=new Activate;*count=1;trace("Enumerated Linux camera");return S_OK;
}
extern "C" HRESULT WINAPI SnapCreateSourceReader(IMFMediaSource* source,IMFAttributes* attrs,IMFSourceReader** out) {
    if(!source || !out)return E_POINTER;
    void* marker=nullptr;
    if(FAILED(source->QueryInterface(SNAP_SOURCE,&marker)))return MFCreateSourceReaderFromMediaSource(source,attrs,out);
    ((IUnknown*)marker)->Release();*out=new Reader(attrs);return S_OK;
}

#ifdef SNAP_DEBUG_STACK
static LONG CALLBACK log_exception(EXCEPTION_POINTERS* exception) {
    if(exception->ExceptionRecord->ExceptionCode!=EXCEPTION_ACCESS_VIOLATION)return EXCEPTION_CONTINUE_SEARCH;
    CONTEXT context=*exception->ContextRecord;
    for(int i=0;i<24 && context.Rip;++i) {
        HMODULE module=nullptr;wchar_t name[MAX_PATH]={0};
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,(LPCWSTR)context.Rip,&module);
        if(module)GetModuleFileNameW(module,name,MAX_PATH);
        fprintf(stderr,"[snapstack] %ls + %llx (rip %llx)\n",name,context.Rip-(DWORD64)module,context.Rip);
        DWORD64 base=0;auto entry=RtlLookupFunctionEntry(context.Rip,&base,nullptr);
        if(entry) {PVOID data;DWORD64 frame;RtlVirtualUnwind(UNW_FLAG_NHANDLER,base,context.Rip,entry,&context,&data,&frame,nullptr);}
        else {context.Rip=*(DWORD64*)context.Rsp;context.Rsp+=8;}
    }
    fflush(stderr);return EXCEPTION_CONTINUE_SEARCH;
}
BOOL WINAPI DllMain(HINSTANCE,DWORD reason,LPVOID) {if(reason==DLL_PROCESS_ATTACH)AddVectoredExceptionHandler(1,log_exception);return TRUE;}
#endif
