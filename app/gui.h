#ifndef FELONIOUS_GUI_H
#define FELONIOUS_GUI_H

#include <windows.h>

/* Native Win32 front end. The GUI invokes this same executable's CLI backend
 * with redirected output, so apply/verify/restore behavior stays in one place. */
int rs_gui_run(HINSTANCE instance);

#endif
