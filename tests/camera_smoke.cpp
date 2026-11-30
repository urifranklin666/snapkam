#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <cstdio>
#include "../bridge/video_size.h"
#define CHECK(call) do{auto hr=(call);if(FAILED(hr)){fprintf(stderr,"FAIL line %d HRESULT %08lx\n",__LINE__,(unsigned long)hr);return 1;}}while(0)
int main(){
    CHECK(CoInitializeEx(nullptr,COINIT_MULTITHREADED));CHECK(MFStartup(MF_VERSION));
    auto enumeration=LoadLibraryW(L"sc.dll");auto reading=LoadLibraryW(L"SCReadWrite.dll");
    if(!enumeration||!reading)return 2;
    auto enumerate=(decltype(&MFEnumDeviceSources))GetProcAddress(enumeration,"MFEnumDeviceSources");
    auto create=(decltype(&MFCreateSourceReaderFromMediaSource))GetProcAddress(reading,"MFCreateSourceReaderFromMediaSource");
    IMFAttributes* attributes=nullptr;CHECK(MFCreateAttributes(&attributes,1));
    CHECK(attributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE,MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID));
    IMFActivate** devices=nullptr;UINT32 count=0;CHECK(enumerate(attributes,&devices,&count));if(count!=1)return 3;
    IMFMediaSource* source=nullptr;CHECK(devices[0]->ActivateObject(IID_IMFMediaSource,(void**)&source));
    IMFPresentationDescriptor* descriptor=nullptr;CHECK(source->CreatePresentationDescriptor(&descriptor));
    IMFSourceReader* reader=nullptr;CHECK(create(source,nullptr,&reader));
    const auto size = bridgeVideoSize({640, 480});
    IMFMediaType* current=nullptr;CHECK(reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM,&current));
    UINT32 width=0,height=0;CHECK(MFGetAttributeSize(current,MF_MT_FRAME_SIZE,&width,&height));current->Release();
    if(width!=size.width||height!=size.height)return 8;
    IMFSample* sample=(IMFSample*)1;DWORD flags=99;
    CHECK(reader->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM,MF_SOURCE_READER_CONTROLF_DRAIN,nullptr,&flags,nullptr,&sample));
    if(sample||flags)return 4;
    for(int frame=0;frame<30;++frame){
        CHECK(reader->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM,0,nullptr,&flags,nullptr,&sample));if(!sample||flags)return 5;
        DWORD bytes=0;CHECK(sample->GetTotalLength(&bytes));if(bytes!=size.width*size.height*2)return 6;
        IMFMediaBuffer* buffer=nullptr;CHECK(sample->GetBufferByIndex(0,&buffer));
        IMF2DBuffer* two=nullptr;CHECK(buffer->QueryInterface(IID_IMF2DBuffer,(void**)&two));
        BYTE* pixels=nullptr;LONG stride=0;CHECK(two->Lock2D(&pixels,&stride));if(stride!=static_cast<LONG>(size.width*2))return 7;
        CHECK(two->Unlock2D());two->Release();buffer->Release();sample->Release();
    }
    reader->Release();descriptor->Release();source->Release();devices[0]->Release();CoTaskMemFree(devices);attributes->Release();
    MFShutdown();CoUninitialize();puts("PASS: enumerate, activate, describe, drain, 30 YUY2 frames and 2D stride");return 0;
}
