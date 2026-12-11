// kwiq_ui.hpp - the plugin's windows (plain Win32, no MFC), in kwiq_ui.cpp:
//   * SRD Search and Event Routes, standard dialogs from kwiq.rc (IDD_SRD_SEARCH, IDD_EVENT_ROUTES)
//   * the API key setup message box, modal on EuroScope's thread while the controller signs in to myKWIQ
//   * Notifications (KWIQ menu > Notifications), a standard dialog from kwiq.rc (IDD_NOTIFICATIONS)
// They only reach the plugin through the data passed in and the two callbacks below (#51).
#pragma once
#include <windows.h>
#include <functional>
#include <string>
#include <vector>
#include "kwiq_logic.hpp"

namespace kwiq_ui {

enum { SRD_MAX_RESULTS = 500 };                  // the most routes SRD Search lists

// SRD Search: the routes for an origin, a destination and a level (the plugin's data from Core)
extern std::vector<kwiq::SrdRoute> (*gOnSearch)(const std::string& adep, const std::string& ades, const std::string& lvl);
// Notifications: Mark read / Mark unread on one of them, which the plugin tells Core
extern void (*gOnMarkRead)(const std::string& id, bool read);

void CopyToClipboard(HWND owner, const std::string& text);

// SRD Search, modal (as UKCP's): returns once it is closed. Searches at once if origin and destination are given.
void ShowSrd(const std::string& adep, const std::string& ades, const std::string& lvl);
// Event Routes, modal: today's routes for Core's event
void ShowEvent(const std::string& title, const std::vector<kwiq::EventRoute>& rows);

// The API key setup box (#18), modal on EuroScope's window and thread: IDOK, IDCANCEL, or 0 once
// done() is true (checked every 250 ms) or CloseKeyPrompt is called; either closes it
int KeyPrompt(bool first, std::function<bool()> done);
void CloseKeyPrompt();

// Notifications, modal (as SRD Search): returns once it is closed. UpdateNotices refreshes it while it is open
void ShowNotices(const std::vector<kwiq::ProcedureNotice>& items);
void UpdateNotices(const std::vector<kwiq::ProcedureNotice>& items);

// Closes every window, the key setup box too; called before the plugin is unloaded
void Shutdown();

} // namespace kwiq_ui
