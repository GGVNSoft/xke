#include "GUI.H"
#include "SYSCALL.H"
#include "VIDEO.H"
#include "WM.H"
#include "G0VLOGON.H"
#include "EXPLORER.H"
#include "GRFX.H"

int gui_syscall(u64 op, u64 arg) {
    if (!video_is_ready()) return -1;

    switch (op) {
        case GUI_EXPLORER:
            explorer_run((const char *)arg);
            return 0;
        case GUI_ICONS:
            explorer_icons();
            return 0;
        case GUI_G0VLOGON:
            g0vlogon_show();
            return 0;
        case GUI_GRAFIX:
            grfx_run();
            return 0;
        case GUI_WM:
            wm_run((u32)arg);
            return 0;
        default:
            return -1;
    }
}
