// kwiq_ui.cpp - the plugin's windows (plain Win32, no MFC): the event routes list (Copy button per row), the SRD
// Search dialog (kwiq.rc), the API key setup box and the procedure notifications window. See kwiq_ui.hpp.
// Moved out of KWIQPlugin.cpp unchanged (#51). License: GPL-3.0-or-later, see LICENSE and NOTICE.md.

#include <windows.h>
#include <shellapi.h>       // ShellExecute
#include <commctrl.h>       // the SRD search and event routes lists (link comctl32)
#include <atomic>
#include <chrono>
#include <cstring>
#include <string>
#include <thread>
#include <vector>
#include "kwiq_res.h"       // kwiq.rc: the SRD Search, Event Routes and Notifications dialogs
#include "kwiq_logic.hpp"
#include "kwiq_ui.hpp"

namespace kwiq_ui {

static HMODULE gMod = nullptr;
// SRD Search: the routes for an origin, a destination and a level (the plugin's data from Core)
std::vector<kwiq::SrdRoute> (*gOnSearch)(const std::string&, const std::string&, const std::string&) = nullptr;

void CopyToClipboard(HWND owner, const std::string& text) {
    if (!OpenClipboard(owner)) return;
    EmptyClipboard();
    HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, text.size() + 1);
    if (h) {
        void* p = GlobalLock(h);
        if (p) {
            std::memcpy(p, text.c_str(), text.size() + 1);
            GlobalUnlock(h);
            if (!SetClipboardData(CF_TEXT, h)) GlobalFree(h);
        } else GlobalFree(h);
    }
    CloseClipboard();
}

// SRD Search: the UK Controller Plugin's dialog (IDD_SRD_SEARCH in kwiq.rc, SrdSearchDialog.cpp), opened
// the way UKCP opens it: DialogBoxParam, modal, owned by EuroScope's active window (#56). Origin and
// destination are required; the results (Min, Max, FRA, Route String), the chosen route's notes, and Copy
// Route String To Clipboard. Enter searches (Search is the default button), Esc or Close closes it.
struct SrdDialog {
    std::string adep, ades, lvl;                 // filled in from the flight plan, or empty
    std::vector<kwiq::SrdRoute> results;
};
static std::string DlgText(HWND d, int id) { char b[256] = {}; GetDlgItemTextA(d, id, b, sizeof b); return kwiq::Trim(b); }
static void AddColumn(HWND list, int i, const char* text, int width) {
    LVCOLUMNA c = {};
    c.mask = LVCF_FMT | LVCF_WIDTH | LVCF_TEXT | LVCF_SUBITEM;
    c.fmt = LVCFMT_LEFT;
    c.cx = width;
    c.pszText = (LPSTR)text;
    c.iSubItem = i;
    SendMessageA(list, LVM_INSERTCOLUMNA, (WPARAM)i, (LPARAM)&c);
}
static void SetCell(HWND list, int row, int col, const std::string& text) {
    LVITEMA it = {};
    it.mask = LVIF_TEXT;
    it.iItem = row;
    it.iSubItem = col;
    it.pszText = (LPSTR)text.c_str();
    SendMessageA(list, col == 0 ? LVM_INSERTITEMA : LVM_SETITEMA, 0, (LPARAM)&it);
}
// Every result; "No routes found" when there are none (as UKCP)
static void SrdShowResults(HWND d, SrdDialog& s) {
    HWND list = GetDlgItem(d, IDC_SRD_RESULTS);
    SendMessageA(list, LVM_DELETEALLITEMS, 0, 0);
    SetDlgItemTextA(d, IDC_SRD_NOTES, "");
    SetDlgItemTextA(d, IDC_SRD_ROUTE_COPY, "Copy Route String To Clipboard");
    EnableWindow(GetDlgItem(d, IDC_SRD_ROUTE_COPY), FALSE);
    if (s.results.empty()) {
        SetCell(list, 0, 0, "0");
        SetCell(list, 0, 1, "0");
        SetCell(list, 0, 2, "0");
        SetCell(list, 0, 3, "No routes found");
        return;
    }
    for (int i = 0; i < (int)s.results.size(); i++) {
        SetCell(list, i, 0, kwiq::SrdMinText(s.results[i]));
        SetCell(list, i, 1, kwiq::SrdMaxText(s.results[i]));
        SetCell(list, i, 2, kwiq::HasFreeRoute(s.results[i].rte) ? "Yes" : "No");
        SetCell(list, i, 3, s.results[i].rte);
    }
}
static void SrdRunSearch(HWND d, SrdDialog& s) {
    std::string adep = DlgText(d, IDC_SRD_ORIGIN), ades = DlgText(d, IDC_SRD_DESTINATION);
    if (adep.empty() || ades.empty()) {                      // both are required, as in UKCP
        s.results.clear();
        SrdShowResults(d, s);
        SetDlgItemTextA(d, IDC_SRD_NOTES, "Enter both the origin and the destination (a fix or an airfield).");
        return;
    }
    s.results = gOnSearch ? gOnSearch(adep, ades, DlgText(d, IDC_SRD_CRUISE)) : std::vector<kwiq::SrdRoute>();
    SrdShowResults(d, s);
}
// Called by Windows inside DialogBoxParam, so nothing may escape from it
static INT_PTR CALLBACK SrdDialogProc(HWND d, UINT m, WPARAM w, LPARAM l) {
    try {
        SrdDialog* s = (SrdDialog*)GetWindowLongPtrW(d, DWLP_USER);
        switch (m) {
        case WM_INITDIALOG: {
            s = (SrdDialog*)l;
            SetWindowLongPtrW(d, DWLP_USER, (LONG_PTR)s);
            HWND list = GetDlgItem(d, IDC_SRD_RESULTS);
            SendMessageA(list, LVM_SETEXTENDEDLISTVIEWSTYLE, LVS_EX_FULLROWSELECT, LVS_EX_FULLROWSELECT);
            RECT cols = { 0, 0, 25, 0 };                         // UKCP's columns, in dialog units
            MapDialogRect(d, &cols);
            AddColumn(list, 0, "Min", cols.right);
            AddColumn(list, 1, "Max", cols.right);
            AddColumn(list, 2, "FRA", cols.right);
            AddColumn(list, 3, "Route String", 900);
            SetDlgItemTextA(d, IDC_SRD_ORIGIN, s->adep.c_str());
            SetDlgItemTextA(d, IDC_SRD_DESTINATION, s->ades.c_str());
            SetDlgItemTextA(d, IDC_SRD_CRUISE, s->lvl.c_str());
            if (!s->adep.empty() && !s->ades.empty()) SrdRunSearch(d, *s);   // opened from a flight plan: search at once
            SetFocus(GetDlgItem(d, s->adep.empty() ? IDC_SRD_ORIGIN : s->ades.empty() ? IDC_SRD_DESTINATION : IDC_SRD_CRUISE));
            return FALSE;                                        // the focus is set
        }
        case WM_COMMAND:
            if (!s) return FALSE;
            switch (LOWORD(w)) {
            case IDC_SRD_SEARCH: SrdRunSearch(d, *s); return TRUE;
            case IDC_SRD_ROUTE_COPY: {
                int i = (int)SendDlgItemMessageA(d, IDC_SRD_RESULTS, LVM_GETNEXTITEM, (WPARAM)-1, LVNI_SELECTED);
                if (i >= 0 && i < (int)s->results.size()) {
                    CopyToClipboard(d, s->results[i].rte);
                    SetDlgItemTextA(d, IDC_SRD_ROUTE_COPY, "Copied");
                }
                return TRUE;
            }
            case IDOK: case IDCANCEL: EndDialog(d, 0); return TRUE;   // Close, Esc and the title bar's X
            }
            return FALSE;
        case WM_NOTIFY: {
            // a route picked in the results: its notes, and it can be copied
            NMHDR* nh = (NMHDR*)l;
            if (!s || nh->idFrom != IDC_SRD_RESULTS || nh->code != LVN_ITEMCHANGED) return FALSE;
            NMLISTVIEW* nv = (NMLISTVIEW*)l;
            if (!(nv->uNewState & LVIS_SELECTED) || (nv->uOldState & LVIS_SELECTED)) return FALSE;
            if (nv->iItem < 0 || nv->iItem >= (int)s->results.size()) return FALSE;
            SetDlgItemTextA(d, IDC_SRD_NOTES, kwiq::SrdNotesText(s->results[nv->iItem]).c_str());
            SetDlgItemTextA(d, IDC_SRD_ROUTE_COPY, "Copy Route String To Clipboard");
            EnableWindow(GetDlgItem(d, IDC_SRD_ROUTE_COPY), TRUE);
            return TRUE;
        }
        }
    } catch (...) {}
    return FALSE;
}
// Before either dialog opens: the list view class, and this DLL (the dialogs are in its resources)
static void PrepareDialog() {
    static bool commonControls = false;
    if (!commonControls) {
        INITCOMMONCONTROLSEX ic = { sizeof(ic), ICC_LISTVIEW_CLASSES };
        commonControls = InitCommonControlsEx(&ic) != FALSE;
    }
    if (!gMod)
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)&SrdDialogProc, &gMod);
}
void ShowSrd(const std::string& adep, const std::string& ades, const std::string& lvl) {
    PrepareDialog();
    SrdDialog s{ adep, ades, lvl, {} };
    DialogBoxParamW(gMod, MAKEINTRESOURCEW(IDD_SRD_SEARCH), GetActiveWindow(), SrdDialogProc, (LPARAM)&s);
}

// Event Routes (#61): the same kind of dialog as SRD Search (IDD_EVENT_ROUTES in kwiq.rc), opened the same way.
// Today's routes for Core's event (Airports, Route String); the one selected is copied with Copy Route String
// To Clipboard, which then says "Copied". With none, the list says so. Esc or Close closes it.
struct EventRoutesDialog {
    std::string title;                           // "KWIQ Event Routes - <event> - <date>Z"
    std::vector<kwiq::EventRoute> rows;
};
static INT_PTR CALLBACK EventRoutesDialogProc(HWND d, UINT m, WPARAM w, LPARAM l) {
    try {
        EventRoutesDialog* s = (EventRoutesDialog*)GetWindowLongPtrW(d, DWLP_USER);
        switch (m) {
        case WM_INITDIALOG: {
            s = (EventRoutesDialog*)l;
            SetWindowLongPtrW(d, DWLP_USER, (LONG_PTR)s);
            SetWindowTextA(d, s->title.c_str());
            HWND list = GetDlgItem(d, IDC_EVT_ROUTES);
            SendMessageA(list, LVM_SETEXTENDEDLISTVIEWSTYLE, LVS_EX_FULLROWSELECT, LVS_EX_FULLROWSELECT);
            RECT cols = { 0, 0, 70, 0 };                         // dialog units, as SRD Search's columns
            MapDialogRect(d, &cols);
            AddColumn(list, 0, "Airports", cols.right);
            AddColumn(list, 1, "Route String", 900);
            if (s->rows.empty()) {
                SetCell(list, 0, 0, "");
                SetCell(list, 0, 1, "No event routes for today (UTC).");
            }
            for (int i = 0; i < (int)s->rows.size(); i++) {
                SetCell(list, i, 0, kwiq::EventRouteAirports(s->rows[i]));
                SetCell(list, i, 1, s->rows[i].rte);
            }
            SetFocus(list);
            return FALSE;                                        // the focus is set
        }
        case WM_COMMAND:
            if (!s) return FALSE;
            switch (LOWORD(w)) {
            case IDC_EVT_ROUTE_COPY: {
                int i = (int)SendDlgItemMessageA(d, IDC_EVT_ROUTES, LVM_GETNEXTITEM, (WPARAM)-1, LVNI_SELECTED);
                if (i >= 0 && i < (int)s->rows.size()) {
                    CopyToClipboard(d, s->rows[i].rte);
                    SetDlgItemTextA(d, IDC_EVT_ROUTE_COPY, "Copied");
                }
                return TRUE;
            }
            case IDOK: case IDCANCEL: EndDialog(d, 0); return TRUE;   // Close, Enter, Esc and the title bar's X
            }
            return FALSE;
        case WM_NOTIFY: {
            // a route selected: it can be copied
            NMHDR* nh = (NMHDR*)l;
            if (!s || nh->idFrom != IDC_EVT_ROUTES || nh->code != LVN_ITEMCHANGED) return FALSE;
            NMLISTVIEW* nv = (NMLISTVIEW*)l;
            if (!(nv->uNewState & LVIS_SELECTED) || (nv->uOldState & LVIS_SELECTED)) return FALSE;
            bool route = nv->iItem >= 0 && nv->iItem < (int)s->rows.size();
            SetDlgItemTextA(d, IDC_EVT_ROUTE_COPY, "Copy Route String To Clipboard");
            EnableWindow(GetDlgItem(d, IDC_EVT_ROUTE_COPY), route ? TRUE : FALSE);
            return TRUE;
        }
        }
    } catch (...) {}
    return FALSE;
}
void ShowEvent(const std::string& title, const std::vector<kwiq::EventRoute>& rows) {
    PrepareDialog();
    EventRoutesDialog s{ title, rows };
    DialogBoxParamW(gMod, MAKEINTRESOURCEW(IDD_EVENT_ROUTES), GetActiveWindow(), EventRoutesDialogProc, (LPARAM)&s);
}

// ---- Message boxes ---------------------------------------------------------------------------------
// Every popup is a plain Windows message box, shown the way the UK Controller Plugin shows its own
// (kwiq_win::Box: MessageBoxW, owned by EuroScope's active window, on EuroScope's thread) (#55).
// The one exception is the API key setup: it waits while the controller signs in to myKWIQ, up to the
// 15 minutes the listener waits, so it runs on a thread of its own and EuroScope keeps going. It is
// not owned by EuroScope, so MB_SETFOREGROUND | MB_TOPMOST keep it in front. OK opens the page again
// and the box comes back until the key arrives; the plugin then closes it, so it can't be dismissed (#18).
class KeySetupBox {
public:
    ~KeySetupBox() { Close(); }
    bool Open() const { return running_; }
    void Show() {
        if (running_) return;
        if (thread_.joinable()) thread_.join();
        closing_ = false;
        reopen_ = false;
        running_ = true;
        thread_ = std::thread(&KeySetupBox::Run, this);
    }
    // True once after each OK: the plugin opens myKWIQ's page again (main thread)
    bool TakeReopen() { return reopen_.exchange(false); }
    // Closes the box (OK, as if clicked) and waits for its thread, which takes a few milliseconds
    void Close() {
        closing_ = true;
        while (running_) {                       // the box may not be up yet: ask until the thread ends
            DWORD id = threadId_;
            if (id) EnumThreadWindows(id, CloseBox, 0);
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        if (thread_.joinable()) thread_.join();
    }

private:
    static BOOL CALLBACK CloseBox(HWND h, LPARAM) { PostMessageW(h, WM_COMMAND, IDOK, 0); return TRUE; }
    void Run() {
        threadId_ = GetCurrentThreadId();
        try {
            while (!closing_) {
                MessageBoxW(nullptr,
                            L"Sign in to myKWIQ in your browser and click Connect EuroScope. The link is also on your "
                            L"clipboard.\r\n\r\nThis message closes once your API key is connected. Select OK to open the "
                            L"page again.\r\n\r\nNeed help? discord.kuwait-iraqvacc.net",
                            L"KWIQ API Key Setup", MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND | MB_TOPMOST);
                if (!closing_) reopen_ = true;
            }
        } catch (...) {}
        running_ = false;
    }
    std::thread thread_;
    std::atomic<bool> running_{ false }, closing_{ false }, reopen_{ false };
    std::atomic<DWORD> threadId_{ 0 };
};
static KeySetupBox gKeyBox;

void ShowKeyPrompt() { gKeyBox.Show(); }
bool KeyPromptOpen() { return gKeyBox.Open(); }
bool KeyPromptReopen() { return gKeyBox.TakeReopen(); }
void CloseKeyPrompt() { gKeyBox.Close(); }

// ---- Procedure notifications (KWIQ menu > Notifications) ---------------------------------------
// A standard dialog (IDD_NOTIFICATIONS in kwiq.rc), opened as SRD Search and Event Routes are: modal,
// owned by EuroScope's active window. The list on the left (unread marked *), the selected one's text on
// the right, and Mark read / Mark unread and Open link below. Read state is kept in Core per API key.
// Esc or Close closes it.
struct NoticesWin {
    HWND hwnd = nullptr;                         // while the dialog is open
    std::vector<kwiq::ProcedureNotice> items;
    std::string selId;
};
static NoticesWin gNotices;
void (*gOnMarkRead)(const std::string& id, bool read) = nullptr;

static void NoticesShowSelected() {
    NoticesWin& w = gNotices;
    int i = (int)SendDlgItemMessageA(w.hwnd, IDC_NT_LIST, LB_GETCURSEL, 0, 0);
    const kwiq::ProcedureNotice* n = i >= 0 && i < (int)w.items.size() ? &w.items[i] : nullptr;
    w.selId = n ? n->id : "";
    SetDlgItemTextA(w.hwnd, IDC_NT_TITLE, n ? (n->title + (n->published.empty() ? "" : "   (" + n->published + ")")).c_str() : "No notification selected.");
    SetDlgItemTextA(w.hwnd, IDC_NT_TEXT, n ? n->text.c_str() : "");
    SetDlgItemTextA(w.hwnd, IDC_NT_READ, n && n->read ? "Mark unread" : "Mark read");
    EnableWindow(GetDlgItem(w.hwnd, IDC_NT_READ), n != nullptr);
    EnableWindow(GetDlgItem(w.hwnd, IDC_NT_LINK), n && kwiq::IsWebLink(n->link));   // only a web page is ever opened (#44)
}
static void NoticesFill() {
    NoticesWin& w = gNotices;
    if (!w.hwnd) return;
    HWND list = GetDlgItem(w.hwnd, IDC_NT_LIST);
    SendMessageA(list, LB_RESETCONTENT, 0, 0);
    int sel = w.items.empty() ? -1 : 0;
    for (size_t i = 0; i < w.items.size(); i++) {
        std::string row = std::string(w.items[i].read ? "   " : "*  ") + w.items[i].title;
        SendMessageA(list, LB_ADDSTRING, 0, (LPARAM)row.c_str());
        if (w.items[i].id == w.selId) sel = (int)i;
    }
    if (w.items.empty()) SendMessageA(list, LB_ADDSTRING, 0, (LPARAM)"   No notifications for your position.");
    SendMessageA(list, LB_SETCURSEL, w.items.empty() ? -1 : sel, 0);
    NoticesShowSelected();
}
// Called by Windows, so nothing may escape from it (#45)
static INT_PTR CALLBACK NoticesDialogProc(HWND d, UINT m, WPARAM wp, LPARAM) {
    try {
        NoticesWin& w = gNotices;
        switch (m) {
        case WM_INITDIALOG:
            w.hwnd = d;
            NoticesFill();
            SetFocus(GetDlgItem(d, IDC_NT_LIST));
            return FALSE;                                        // the focus is set
        case WM_COMMAND: {
            int id = LOWORD(wp);
            if (id == IDOK || id == IDCANCEL) { EndDialog(d, 0); return TRUE; }   // Close, Enter, Esc and the title bar's X
            if (id == IDC_NT_LIST && HIWORD(wp) == LBN_SELCHANGE) { NoticesShowSelected(); return TRUE; }
            if (HIWORD(wp) != BN_CLICKED) return FALSE;
            for (auto& n : w.items) {
                if (n.id != w.selId) continue;
                if (id == IDC_NT_LINK && kwiq::IsWebLink(n.link)) ShellExecuteA(nullptr, "open", n.link.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                if (id == IDC_NT_READ) {
                    n.read = !n.read;                    // shown at once; Core is told in the background
                    if (gOnMarkRead) gOnMarkRead(n.id, n.read);
                    NoticesFill();
                }
                break;
            }
            return TRUE;
        }
        case WM_DESTROY: w.hwnd = nullptr; return FALSE;
        }
    } catch (...) {}
    return FALSE;
}
void ShowNotices(const std::vector<kwiq::ProcedureNotice>& items) {
    if (gNotices.hwnd) return;                           // already open (the dialog is modal)
    PrepareDialog();
    gNotices.items = items;
    DialogBoxParamW(gMod, MAKEINTRESOURCEW(IDD_NOTIFICATIONS), GetActiveWindow(), NoticesDialogProc, 0);
}
// New data from Core while the dialog is open: keep the selection, update the rest
void UpdateNotices(const std::vector<kwiq::ProcedureNotice>& items) {
    if (!gNotices.hwnd) return;
    gNotices.items = items;
    NoticesFill();
}

void Shutdown() {
    if (gNotices.hwnd) EndDialog(gNotices.hwnd, 0);
    gKeyBox.Close();                                     // its thread must end before the plugin does
}

} // namespace kwiq_ui
