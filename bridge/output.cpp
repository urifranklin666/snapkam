#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>
#include <cstdio>
#include <vector>
#include "video_size.h"

int main() {
    const auto size = bridgeVideoSize({640, 360});
    const DWORD frameBytes = size.width * size.height * 3;
    WSADATA ws;WSAStartup(MAKEWORD(2,2),&ws);
    auto event=CreateEventW(nullptr,TRUE,FALSE,L"SnapVirtualCamEvent");
    auto pipe=CreateNamedPipeW(L"\\\\.\\pipe\\SnapLinuxOut",PIPE_ACCESS_DUPLEX,PIPE_TYPE_BYTE|PIPE_READMODE_BYTE|PIPE_NOWAIT,1,frameBytes,frameBytes,0,nullptr);
    if(pipe==INVALID_HANDLE_VALUE){fprintf(stderr,"CreateNamedPipe %lu\n",GetLastError());return 1;}
    fprintf(stderr,"[snapoutput] Waiting for Snap Camera\n");
    while(!ConnectNamedPipe(pipe,nullptr) && GetLastError()!=ERROR_PIPE_CONNECTED){SetEvent(event);Sleep(100);}
    DWORD mode=PIPE_READMODE_BYTE|PIPE_WAIT;SetNamedPipeHandleState(pipe,&mode,nullptr,nullptr);
    fprintf(stderr,"[snapoutput] Camera connected\n");
    const char consumer[]="Snap Linux";UINT64 length=sizeof(consumer)-1;DWORD done;
    if(!WriteFile(pipe,&length,8,&done,nullptr)||!WriteFile(pipe,consumer,(DWORD)length,&done,nullptr))return 2;
    SOCKET fd=socket(AF_INET,SOCK_STREAM,0);sockaddr_in address{};address.sin_family=AF_INET;address.sin_port=htons(5648);address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    if(connect(fd,(sockaddr*)&address,sizeof(address))==SOCKET_ERROR){fprintf(stderr,"[snapoutput] Sink connect failed\n");return 3;}
    std::vector<char> frame(frameBytes);unsigned frames=0;
    for(;;){
        size_t offset=0;
        while(offset<frame.size()) {if(!ReadFile(pipe,frame.data()+offset,(DWORD)(frame.size()-offset),&done,nullptr)||!done)return 4;offset+=done;}
        offset=0;
        while(offset<frame.size()) {int n=send(fd,frame.data()+offset,(int)(frame.size()-offset),0);if(n<=0)return 5;offset+=n;}
        if(++frames%150==1){fprintf(stderr,"[snapoutput] delivered frame %u\n",frames);fflush(stderr);}
    }
}
