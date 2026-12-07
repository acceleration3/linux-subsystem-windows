#include "lsw/host/ui/vnc_keysym.hpp"

#include <QHash>
#include <Qt>

namespace lsw::host::ui {

quint32 VncKeysym::of(int qt_key, quint32 native, const QString& text) {
    if (native != 0) {
        return native;
    }
    static const QHash<int, quint32> named = {
        {Qt::Key_Backspace, 0xff08}, {Qt::Key_Tab, 0xff09},      {Qt::Key_Backtab, 0xff09},
        {Qt::Key_Return, 0xff0d},    {Qt::Key_Enter, 0xff8d},    {Qt::Key_Pause, 0xff13},
        {Qt::Key_ScrollLock, 0xff14}, {Qt::Key_SysReq, 0xff15},  {Qt::Key_Escape, 0xff1b},
        {Qt::Key_Home, 0xff50},      {Qt::Key_Left, 0xff51},     {Qt::Key_Up, 0xff52},
        {Qt::Key_Right, 0xff53},     {Qt::Key_Down, 0xff54},     {Qt::Key_PageUp, 0xff55},
        {Qt::Key_PageDown, 0xff56},  {Qt::Key_End, 0xff57},      {Qt::Key_Print, 0xff61},
        {Qt::Key_Insert, 0xff63},    {Qt::Key_Menu, 0xff67},     {Qt::Key_NumLock, 0xff7f},
        {Qt::Key_Shift, 0xffe1},     {Qt::Key_Control, 0xffe3},  {Qt::Key_CapsLock, 0xffe5},
        {Qt::Key_Meta, 0xffeb},      {Qt::Key_Alt, 0xffe9},      {Qt::Key_AltGr, 0xfe03},
        {Qt::Key_Super_L, 0xffeb},   {Qt::Key_Super_R, 0xffec},  {Qt::Key_Delete, 0xffff},
        {Qt::Key_Space, 0x0020},
    };
    if (const auto it = named.constFind(qt_key); it != named.constEnd()) {
        return it.value();
    }
    if (qt_key >= Qt::Key_F1 && qt_key <= Qt::Key_F35) {
        return 0xffbe + static_cast<quint32>(qt_key - Qt::Key_F1);
    }
    if (text.size() == 1) {
        const char16_t c = text.at(0).unicode();
        if (c >= 0x20 && c <= 0x7e) {
            return c;
        }
        if (c >= 0xa0 && c <= 0xff) {
            return c;
        }
        if (c > 0xff) {
            return 0x01000000u | c;
        }
    }
    if (qt_key >= 0x20 && qt_key <= 0x7e) {
        return static_cast<quint32>(QChar(qt_key).toLower().unicode());
    }
    return 0;
}

}
