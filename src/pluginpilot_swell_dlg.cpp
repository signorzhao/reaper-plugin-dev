#ifndef _WIN32

#include "swell.h"
#include "swell-dlggen.h"

#ifndef ES_AUTOHSCROLL
#define ES_AUTOHSCROLL 0x0080L
#endif

// Child, resizable dialog used as the PluginPilot dock panel host.
// Title/chips/list/footer are owner-drawn; only the search edit is a real control.
SWELL_DEFINE_DIALOG_RESOURCE_BEGIN(2001, SWELL_DLG_WS_CHILD | SWELL_DLG_WS_RESIZABLE, "PluginPilot", 160, 320, 1.5)
BEGIN
EDITTEXT 1001, 3, 14, 154, 12, ES_AUTOHSCROLL
END
SWELL_DEFINE_DIALOG_RESOURCE_END(2001)

#endif
