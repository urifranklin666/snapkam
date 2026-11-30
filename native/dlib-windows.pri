# dlib on Windows (MSYS2), included by snapkam.pro.
#
# MSYS2's dlib-1.pc names some of the libraries it links by MSYS paths, such as
# /ucrt64/lib/libgif.dll.a. The native linker cannot open those, so each one is
# linked by name instead (-lgif), from the toolchain's own library folder. -L
# folders given as MSYS paths are dropped for the same reason.
packagesExist(dlib-1) {
    OBJECTS_DIR = objects-face
    DEFINES += SNAPCAM_DLIB
    for(flag, $$list($$system($$pkgConfigExecutable() --libs dlib-1))) {
        flag = $$replace(flag, "^/.*/lib([^/]+)\\.dll\\.a$", "-l\\1")
        flag = $$replace(flag, "^/.*/lib([^/]+)\\.a$", "-l\\1")
        !contains(flag, "^-L/.*"): LIBS += $$flag
    }
}
