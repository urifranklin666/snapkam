#pragma once

#include <QString>

// The client window's picture picker, asked for by a texture's control
// (`texture.control.showImagePicker()` / `hideImagePicker()`). `texture` is
// the asset whose picture the picker fills. The app shows its file dialog;
// after the choice it calls back into the script's image-changed callback.
struct LensPhotoRequest {
    QString texture;
    QString action; // "show" or "hide"
};
