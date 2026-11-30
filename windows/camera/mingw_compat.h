// Lets the DirectShow BaseClasses in softcam, written for Visual C++, build
// with MinGW-w64. Force-included before every camera source (build.sh).
//
// The standard and DirectShow headers come first: GCC's own headers use names
// such as __in and __out for parameters, so the empty annotation macros below
// may only appear after them.
#pragma once
#ifdef __MINGW32__

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>
#include <windows.h>
#include <strmif.h>
#include <amvideo.h>

// Old-style source annotations, which MinGW-w64 does not define.
#ifndef __in
#define __in
#endif
#ifndef __out
#define __out
#endif
#ifndef __inout
#define __inout
#endif
#ifndef __in_opt
#define __in_opt
#endif
#ifndef __out_opt
#define __out_opt
#endif
#ifndef __inout_opt
#define __inout_opt
#endif
#ifndef __deref_in
#define __deref_in
#endif
#ifndef __deref_out
#define __deref_out
#endif
#ifndef __deref_out_opt
#define __deref_out_opt
#endif
#ifndef __deref_inout_opt
#define __deref_inout_opt
#endif
#ifndef __format_string
#define __format_string
#endif
#ifndef __control_entrypoint
#define __control_entrypoint(x)
#endif
#ifndef __in_bcount
#define __in_bcount(x)
#endif
#ifndef __in_bcount_opt
#define __in_bcount_opt(x)
#endif
#ifndef __in_ecount
#define __in_ecount(x)
#endif
#ifndef __out_bcount
#define __out_bcount(x)
#endif
#ifndef __out_ecount
#define __out_ecount(x)
#endif
#ifndef __out_ecount_part
#define __out_ecount_part(x, y)
#endif
#ifndef __inout_ecount_full
#define __inout_ecount_full(x)
#endif
#ifndef __field_ecount_opt
#define __field_ecount_opt(x)
#endif
#ifndef __deref_out_range
#define __deref_out_range(x, y)
#endif
#ifndef __out_range
#define __out_range(x, y)
#endif
#ifndef __success
#define __success(x)
#endif

#ifndef AM_NOVTABLE
#define AM_NOVTABLE
#endif
// The BaseClasses expect the Windows SDK's min and max macros.
#ifndef min
#define min(a, b) (((a) < (b)) ? (a) : (b))
#endif
#ifndef max
#define max(a, b) (((a) > (b)) ? (a) : (b))
#endif

// Video macros the Windows SDK's amvideo.h has and MinGW-w64's lacks.
#ifndef iEGA_COLORS
#define iEGA_COLORS 16
#endif
#ifndef iMASK_COLORS
#define iMASK_COLORS 3
#endif
#ifndef iTRUECOLOR
#define iTRUECOLOR 16
#endif
#ifndef iRED
#define iRED 0
#define iGREEN 1
#define iBLUE 2
#endif
#ifndef iMAXBITS
#define iMAXBITS 8
#endif
#ifndef WIDTHBYTES
#define WIDTHBYTES(bits) ((DWORD)(((bits) + 31) & (~31)) / 8)
#endif
#ifndef DIBWIDTHBYTES
#define DIBWIDTHBYTES(bi) (DWORD) WIDTHBYTES((DWORD)(bi).biWidth * (DWORD)(bi).biBitCount)
#endif
#ifndef DIBSIZE
#define _DIBSIZE(bi) (DIBWIDTHBYTES(bi) * (DWORD)(bi).biHeight)
#define DIBSIZE(bi) ((bi).biHeight < 0 ? (-1) * (_DIBSIZE(bi)) : _DIBSIZE(bi))
#endif
#ifndef COLORS
#define COLORS(pbmi) ((RGBQUAD *)(((BYTE *)&((pbmi)->bmiHeader)) + (pbmi)->bmiHeader.biSize))
#define BITMASKS(pbmi) ((DWORD *)(((BYTE *)&((pbmi)->bmiHeader)) + (pbmi)->bmiHeader.biSize))
#define TRUECOLOR(pbmi) ((TRUECOLORINFO *)(((BYTE *)&((pbmi)->bmiHeader)) + (pbmi)->bmiHeader.biSize))
#endif
#ifndef SIZE_PALETTE
#define SIZE_EGA_PALETTE (iEGA_COLORS * sizeof(RGBQUAD))
#define SIZE_PALETTE (iPALETTE_COLORS * sizeof(RGBQUAD))
#define SIZE_MASKS (iMASK_COLORS * sizeof(DWORD))
#define SIZE_PREHEADER (FIELD_OFFSET(VIDEOINFOHEADER, bmiHeader))
#define SIZE_VIDEOHEADER (sizeof(BITMAPINFOHEADER) + SIZE_PREHEADER)
#endif
#ifndef PALETTISED
#define PALETTISED(pbmi) ((pbmi)->bmiHeader.biBitCount <= iPALETTE)
#define PALETTE_ENTRIES(pbmi) ((DWORD)1 << (pbmi)->bmiHeader.biBitCount)
#endif
#ifndef HEADER
#define HEADER(pVideoInfo) (&(((VIDEOINFOHEADER *)(pVideoInfo))->bmiHeader))
#endif

#endif // __MINGW32__
