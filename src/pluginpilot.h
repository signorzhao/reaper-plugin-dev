#ifndef ENZ_PLUGINPILOT_H
#define ENZ_PLUGINPILOT_H

#include "reaper_plugin.h"

// PluginPilot dockable panel (UI option B).
// Returns false if required APIs are missing.
bool PluginPilot_Init(reaper_plugin_info_t* rec, REAPER_PLUGIN_HINSTANCE hInstance);
void PluginPilot_Shutdown();

// Show/hide the dockable panel. Same action as Extensions menu item.
void PluginPilot_Toggle();
bool PluginPilot_IsVisible();

// Registered command id for Action List / menu / shortcuts (0 if not registered).
int PluginPilot_GetCommandId();

// toggleaction callback: -1 not ours, 0 off, 1 on
int PluginPilot_ToggleState(int command_id);

#endif
