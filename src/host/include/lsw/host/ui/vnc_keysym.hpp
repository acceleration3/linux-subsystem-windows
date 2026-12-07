#pragma once

#include <QString>
#include <QtGlobal>

namespace lsw::host::ui {
// The X keysym a VNC key event carries for a Qt key press.
class VncKeysym {
public:
    VncKeysym() = delete;

    // `native` is QKeyEvent::nativeVirtualKey(), the keysym itself on X11 and Wayland; when it is 0 (offscreen, or a
    // platform that gives none) the keysym comes from the Qt key and the text. 0 when there is none.
    [[nodiscard]] static quint32 of(int qt_key, quint32 native, const QString& text);
};

}
