QT += concurrent network quick quickcontrols2 multimedia
CONFIG += c++17
TARGET = snapkam
SOURCES += src/winglighting.cpp src/main.cpp src/lensrenderer.cpp src/colorlut.cpp src/lensarchive.cpp src/lensframe.cpp src/facemesh.cpp src/headmesh.cpp src/headpose.cpp src/headregressor.cpp src/facewarp.cpp src/headmeshload.cpp src/eyemesh.cpp src/facetracker.cpp src/scenerecords.cpp src/prefabrecords.cpp src/retouch.cpp
HEADERS += src/winglighting.h src/renderrows.h src/lensrenderer.h src/colorlut.h src/lensarchive.h src/lensframe.h src/facemesh.h src/facewarp.h src/headmesh.h src/eyemesh.h src/headpose.h src/headregressor.h src/sceneaccess.h src/facetracker.h src/scenerecords.h src/prefabrecords.h src/retouch.h
RESOURCES += src/resources.qrc
SOURCES += src/lenslink.cpp src/lensmanager.cpp src/lensdiscover.cpp src/effectstage.cpp src/platformpaths.cpp src/resourcefetch.cpp
HEADERS += src/lenslink.h src/lensmanager.h src/lensdiscover.h src/effectstage.h src/platformpaths.h src/resourcefetch.h
SOURCES += src/shaderpreprocessor.cpp src/lensshader.cpp
HEADERS += src/shaderpreprocessor.h src/lensshader.h
SOURCES += src/gpucontext.cpp src/gpupass.cpp src/lensmaterial.cpp src/lenstext.cpp src/lensrenderplan.cpp src/lensscript.cpp src/gpulensrenderer.cpp src/segmenter.cpp src/pipehelper.cpp src/bodytracker.cpp src/candide.cpp src/candidefit.cpp src/lensmesh.cpp src/lensrig.cpp src/facemeshfit.cpp src/ownfacefit.cpp src/ownmeshv3.cpp
HEADERS += src/gpucontext.h src/gpupass.h src/lensmaterial.h src/lenstext.h src/lensrenderplan.h src/lensscript.h src/lensanimation.h src/gpulensrenderer.h src/segmenter.h src/facetrack.h src/pipehelper.h src/bodytracker.h src/candide.h src/candidefit.h src/lensmesh.h src/facestretch.h src/ownexpressions.h src/lensrig.h src/trackedfacemesh.h src/facemeshfit.h src/faceevents.h src/faceinset.h src/lenshair.h src/hairhide.h src/dnnmodel.h src/baldhead.h src/facetexture.h src/ownfacefit.h src/ownmeshv3.h src/scriptmodel.h
CONFIG += link_pkgconfig
PKGCONFIG += libarchive libzstd egl glesv2 duktape

win32 {
    # MinGW's math.h names M_PI only when asked to.
    DEFINES += _USE_MATH_DEFINES
    # The sender for the SnapKam camera (windows/camera).
    SOURCES += src/windowscamera.cpp
    HEADERS += src/windowscamera.h
    LIBS += -ladvapi32
    # EGL and OpenGL ES 3 come from ANGLE, over Direct3D 11 (MSYS2's angleproject).
    PKGCONFIG -= egl glesv2
    PKGCONFIG += angleproject
    RC_ICONS = packaging/snapkam.ico
    QMAKE_TARGET_DESCRIPTION = SnapKam
    QMAKE_TARGET_PRODUCT = SnapKam
    CONFIG += windows
}

!win32:packagesExist(dlib-1) {
    OBJECTS_DIR = objects-face
    PKGCONFIG += dlib-1
    DEFINES += SNAPCAM_DLIB
}
win32: include(dlib-windows.pri)
