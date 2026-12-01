// Corbeille Dock
// Une petite appli qui met la Corbeille dans la barre des tâches de Windows
// (ou un dock qui s'en sert, comme Mac Island & Dock de Windhawk) : icône vide
// ou pleine, pastille avec le nombre d'éléments, et un clic pour ouvrir ou vider.
//
// Principe : une fenêtre invisible (transparente, hors écran) qui reste
// toujours réduite. Elle a donc un bouton dans la barre des tâches. Quand on
// clique sur ce bouton, Windows essaie de la restaurer : on intercepte ça et
// on fait l'action choisie à la place.
//
// Compiler (MinGW-w64) : voir build.sh

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <propsys.h>
#include <dwmapi.h>
#include <gdiplus.h>

#include <winhttp.h>

#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

// Version de cet exe ; les mises à jour viennent des Releases GitHub.
constexpr wchar_t kVersion[] = L"1.1.0";
constexpr wchar_t kReleasesApi[] =
    L"https://api.github.com/repos/Ganonduff/CorbeilleDock/releases/latest";
constexpr char kAssetName[] = "/CorbeilleDock.exe";

constexpr wchar_t kClassName[] = L"CorbeilleDock.Window";
constexpr wchar_t kMutexName[] = L"Local\\CorbeilleDock.Instance";
constexpr wchar_t kSettingsKey[] = L"Software\\CorbeilleDock";
constexpr wchar_t kRunKey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValue[] = L"CorbeilleDock";

enum : UINT {
    WM_APP_CLICK = WM_APP + 1,
    WM_APP_SHNOTIFY,
    WM_APP_REFRESH,
    WM_APP_UPDATE_FOUND,  // lParam : UpdateInfo*
    WM_APP_UPDATE_READY,  // lParam : std::wstring* (nullptr : échec)
};

enum : UINT_PTR {
    TIMER_POLL = 1,
    TIMER_DEBOUNCE = 2,
    TIMER_UPDATE = 3,
};

enum : UINT {
    IDM_EMPTY = 100,
    IDM_OPEN,
    IDM_CLICK_MENU,
    IDM_CLICK_OPEN,
    IDM_CLICK_EMPTY,
    IDM_NOCONFIRM,
    IDM_STARTUP,
    IDM_QUIT,
    IDM_UPDATE_INSTALL,
    IDM_UPDATE_CHECK,
    IDM_UPDATE_AUTO,
};

enum ClickAction : DWORD {
    kClickMenu = 0,
    kClickOpen = 1,
    kClickEmpty = 2,
};

// PKEY_Title, défini ici pour ne pas dépendre de propkey.h.
const PROPERTYKEY kPkeyTitle = {
    {0xF29F85E0, 0x4FF9, 0x1068, {0xAB, 0x91, 0x08, 0x00, 0x2B, 0x27, 0xB3, 0xD9}},
    2};

HWND g_wnd = nullptr;
UINT g_msgTaskbarCreated = 0;
ITaskbarList3* g_taskbar = nullptr;
ULONG g_notifyId = 0;

LONGLONG g_items = -1;
LONGLONG g_bytes = 0;
bool g_inClick = false;
// Les clics sont ignorés juste après le lancement (Windows envoie des
// messages de taille pendant la création de la fenêtre).
DWORD g_readyAt = 0;
DWORD g_lastClick = 0;
volatile LONG g_emptying = 0;

HICON g_bigEmpty = nullptr, g_smallEmpty = nullptr;
HICON g_bigFull = nullptr, g_smallFull = nullptr;
HICON g_overlay = nullptr;

ULONG_PTR g_gdiplusToken = 0;

// Mises à jour
struct UpdateInfo {
    std::wstring version, url;
    bool manual = false;
};
std::wstring g_updateVersion, g_updateUrl;
bool g_updateBusy = false;
bool g_restartAfterUpdate = false;
bool g_autoInstall = false;  // /maj-auto : installe sans demander
void InstallUpdate();
void StartUpdateCheck(bool manual);

// ---------------------------------------------------------------------------
// Réglages (HKCU\Software\CorbeilleDock)

DWORD ReadSetting(const wchar_t* name, DWORD def) {
    DWORD value = 0, size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, kSettingsKey, name, RRF_RT_REG_DWORD,
                     nullptr, &value, &size) == ERROR_SUCCESS) {
        return value;
    }
    return def;
}

void WriteSetting(const wchar_t* name, DWORD value) {
    RegSetKeyValueW(HKEY_CURRENT_USER, kSettingsKey, name, REG_DWORD, &value,
                    sizeof(value));
}

std::wstring ExePath() {
    wchar_t path[MAX_PATH * 2];
    DWORD len = GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
    return std::wstring(path, len);
}

bool IsStartupEnabled() {
    return RegGetValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, RRF_RT_REG_SZ,
                        nullptr, nullptr, nullptr) == ERROR_SUCCESS;
}

void SetStartupEnabled(bool on) {
    if (on) {
        std::wstring cmd = L"\"" + ExePath() + L"\"";
        RegSetKeyValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, REG_SZ,
                        cmd.c_str(),
                        (DWORD)((cmd.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, kRunValue);
    }
}

// ---------------------------------------------------------------------------
// Mode sombre des menus (API non documentée d'uxtheme, utilisée par
// l'Explorateur lui-même ; ignorée si absente).

using SetPreferredAppModeFn = int(WINAPI*)(int);
using AllowDarkModeForWindowFn = BOOL(WINAPI*)(HWND, BOOL);
using FlushMenuThemesFn = void(WINAPI*)();

HMODULE UxTheme() {
    static HMODULE ux =
        LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    return ux;
}

void AllowDarkMenus() {
    if (!UxTheme()) return;
    if (auto setMode = (SetPreferredAppModeFn)GetProcAddress(
            UxTheme(), MAKEINTRESOURCEA(135))) {
        setMode(1);  // AllowDark : suit le thème de Windows
    }
}

void AllowDarkForWindow(HWND wnd) {
    if (!UxTheme()) return;
    if (auto allow = (AllowDarkModeForWindowFn)GetProcAddress(
            UxTheme(), MAKEINTRESOURCEA(133))) {
        allow(wnd, TRUE);
    }
    if (auto flush = (FlushMenuThemesFn)GetProcAddress(UxTheme(),
                                                       MAKEINTRESOURCEA(136))) {
        flush();
    }
}

// ---------------------------------------------------------------------------
// Icônes

void LoadStockIcon(SHSTOCKICONID id, HICON* big, HICON* small) {
    SHSTOCKICONINFO info{};
    info.cbSize = sizeof(info);
    if (SUCCEEDED(SHGetStockIconInfo(id, SHGSI_ICONLOCATION, &info)) &&
        SHDefExtractIconW(info.szPath, info.iIcon, 0, big, small,
                          MAKELONG(256, 32)) == S_OK) {
        return;
    }
    info = {};
    info.cbSize = sizeof(info);
    if (SUCCEEDED(SHGetStockIconInfo(id, SHGSI_ICON | SHGSI_LARGEICON, &info))) {
        *big = info.hIcon;
    }
    info = {};
    info.cbSize = sizeof(info);
    if (SUCCEEDED(SHGetStockIconInfo(id, SHGSI_ICON | SHGSI_SMALLICON, &info))) {
        *small = info.hIcon;
    }
}

// La pastille rouge avec le nombre, façon macOS. Dessinée en 64 px : un dock
// qui agrandit les icônes (comme Mac Island & Dock) l'affiche nette (les icônes
// de superposition de plus de 16 px sont gardées à leur taille).
HICON MakeBadge(LONGLONG count) {
    const int S = 64;
    Gdiplus::Bitmap bmp(S, S, PixelFormat32bppARGB);
    {
        Gdiplus::Graphics g(&bmp);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAlias);
        g.Clear(Gdiplus::Color(0, 0, 0, 0));

        Gdiplus::SolidBrush red(Gdiplus::Color(255, 255, 59, 48));
        g.FillEllipse(&red, 1.0f, 1.0f, S - 2.0f, S - 2.0f);

        std::wstring text = count > 99 ? L"99+" : std::to_wstring(count);
        float size = text.size() == 1 ? 40.0f : text.size() == 2 ? 32.0f : 23.0f;
        Gdiplus::FontFamily family(L"Segoe UI");
        Gdiplus::Font font(&family, size, Gdiplus::FontStyleBold,
                           Gdiplus::UnitPixel);
        Gdiplus::StringFormat format;
        format.SetAlignment(Gdiplus::StringAlignmentCenter);
        format.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        Gdiplus::SolidBrush white(Gdiplus::Color(255, 255, 255, 255));
        Gdiplus::RectF rect(0.0f, -1.0f, (float)S, (float)S);
        g.DrawString(text.c_str(), -1, &font, rect, &format, &white);
    }
    HICON icon = nullptr;
    bmp.GetHICON(&icon);
    return icon;
}

std::wstring Describe() {
    wchar_t size[64] = L"";
    StrFormatByteSizeW(g_bytes, size, ARRAYSIZE(size));
    std::wstring s = std::to_wstring(g_items);
    s += g_items > 1 ? L" éléments" : L" élément";
    s += L" · ";
    s += size;
    return s;
}

void ApplyVisuals() {
    if (!g_wnd) return;
    const bool full = g_items > 0;
    HICON big = full ? g_bigFull : g_bigEmpty;
    HICON small = full ? g_smallFull : g_smallEmpty;
    SendMessageW(g_wnd, WM_SETICON, ICON_BIG, (LPARAM)big);
    SendMessageW(g_wnd, WM_SETICON, ICON_SMALL, (LPARAM)small);
    SetClassLongPtrW(g_wnd, GCLP_HICON, (LONG_PTR)big);
    SetClassLongPtrW(g_wnd, GCLP_HICONSM, (LONG_PTR)small);

    std::wstring title = L"Corbeille";
    if (full) title += L" — " + Describe();
    SetWindowTextW(g_wnd, title.c_str());

    if (g_taskbar) {
        HICON old = g_overlay;
        g_overlay = full ? MakeBadge(g_items) : nullptr;
        // Le texte ne contient volontairement aucun chiffre : le dock
        // compterait sinon la corbeille comme une notification (rebond de
        // l'icône, compteur dans l'île).
        g_taskbar->SetOverlayIcon(g_wnd, g_overlay,
                                  full ? L"Éléments dans la corbeille" : L"");
        if (old) DestroyIcon(old);
    }
}

void Refresh(bool force) {
    SHQUERYRBINFO q{};
    q.cbSize = sizeof(q);
    if (FAILED(SHQueryRecycleBinW(nullptr, &q))) return;
    const bool changed = q.i64NumItems != g_items || q.i64Size != g_bytes;
    g_items = q.i64NumItems;
    g_bytes = q.i64Size;
    if (changed || force) ApplyVisuals();
}

// ---------------------------------------------------------------------------
// Actions

void OpenBin() {
    ShellExecuteW(nullptr, L"open", L"shell:RecycleBinFolder", nullptr,
                  nullptr, SW_SHOWNORMAL);
}

DWORD EmptyFlags() {
    return ReadSetting(L"NoConfirm", 0)
               ? (SHERB_NOCONFIRMATION | SHERB_NOPROGRESSUI)
               : 0;
}

void EmptyBinAsync() {
    if (g_items <= 0) {
        MessageBeep(MB_OK);
        return;
    }
    if (InterlockedExchange(&g_emptying, 1)) return;
    const DWORD flags = EmptyFlags();
    HWND wnd = g_wnd;
    AllowSetForegroundWindow(ASFW_ANY);
    std::thread([flags, wnd] {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        SHEmptyRecycleBinW(nullptr, nullptr, flags);
        CoUninitialize();
        InterlockedExchange(&g_emptying, 0);
        PostMessageW(wnd, WM_APP_REFRESH, 0, 0);
    }).detach();
}

void ForceForeground() {
    HWND fg = GetForegroundWindow();
    if (fg == g_wnd) return;
    DWORD fgThread = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
    DWORD me = GetCurrentThreadId();
    if (fgThread && fgThread != me) {
        AttachThreadInput(me, fgThread, TRUE);
        SetForegroundWindow(g_wnd);
        AttachThreadInput(me, fgThread, FALSE);
    } else {
        SetForegroundWindow(g_wnd);
    }
}

void ShowMenu() {
    Refresh(false);
    const DWORD click = ReadSetting(L"ClickAction", kClickMenu);
    const bool noConfirm = ReadSetting(L"NoConfirm", 0) != 0;
    const bool full = g_items > 0;

    HMENU menu = CreatePopupMenu();
    if (!g_updateVersion.empty()) {
        AppendMenuW(menu, MF_STRING | (g_updateBusy ? MF_GRAYED : 0), IDM_UPDATE_INSTALL,
                    (g_updateBusy ? L"Téléchargement de Corbeille Dock " + g_updateVersion + L"..."
                                  : L"Installer Corbeille Dock " + g_updateVersion)
                        .c_str());
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }
    std::wstring emptyLabel = full ? L"Vider la corbeille\t" + Describe()
                                   : std::wstring(L"La corbeille est vide");
    AppendMenuW(menu, MF_STRING | (full && !g_emptying ? 0 : MF_GRAYED),
                IDM_EMPTY, emptyLabel.c_str());
    AppendMenuW(menu, MF_STRING, IDM_OPEN, L"Ouvrir la corbeille");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    HMENU clickMenu = CreatePopupMenu();
    AppendMenuW(clickMenu, MF_STRING, IDM_CLICK_MENU, L"Afficher ce menu");
    AppendMenuW(clickMenu, MF_STRING, IDM_CLICK_OPEN, L"Ouvrir la corbeille");
    AppendMenuW(clickMenu, MF_STRING, IDM_CLICK_EMPTY, L"Vider la corbeille");
    CheckMenuRadioItem(clickMenu, IDM_CLICK_MENU, IDM_CLICK_EMPTY,
                       IDM_CLICK_MENU + click, MF_BYCOMMAND);
    AppendMenuW(menu, MF_POPUP, (UINT_PTR)clickMenu,
                L"Au clic sur l'icône (Maj+clic : ce menu)");
    AppendMenuW(menu, MF_STRING | (noConfirm ? MF_CHECKED : 0), IDM_NOCONFIRM,
                L"Vider sans demander de confirmation");
    AppendMenuW(menu, MF_STRING | (IsStartupEnabled() ? MF_CHECKED : 0),
                IDM_STARTUP, L"Lancer au démarrage de Windows");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (ReadSetting(L"CheckUpdates", 1) ? MF_CHECKED : 0),
                IDM_UPDATE_AUTO, L"Chercher les mises à jour automatiquement");
    AppendMenuW(menu, MF_STRING, IDM_UPDATE_CHECK,
                (L"Chercher une mise à jour maintenant (version " + std::wstring(kVersion) + L")")
                    .c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IDM_QUIT, L"Quitter Corbeille Dock");
    SetMenuDefaultItem(menu, full ? IDM_EMPTY : IDM_OPEN, FALSE);

    POINT pt;
    GetCursorPos(&pt);
    ForceForeground();
    UINT cmd = (UINT)TrackPopupMenuEx(
        menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN | TPM_CENTERALIGN,
        pt.x, pt.y, g_wnd, nullptr);
    PostMessageW(g_wnd, WM_NULL, 0, 0);
    DestroyMenu(menu);

    switch (cmd) {
        case IDM_EMPTY: EmptyBinAsync(); break;
        case IDM_OPEN: OpenBin(); break;
        case IDM_CLICK_MENU:
        case IDM_CLICK_OPEN:
        case IDM_CLICK_EMPTY:
            WriteSetting(L"ClickAction", cmd - IDM_CLICK_MENU);
            break;
        case IDM_NOCONFIRM: WriteSetting(L"NoConfirm", noConfirm ? 0 : 1); break;
        case IDM_STARTUP: SetStartupEnabled(!IsStartupEnabled()); break;
        case IDM_UPDATE_INSTALL: InstallUpdate(); break;
        case IDM_UPDATE_CHECK: StartUpdateCheck(true); break;
        case IDM_UPDATE_AUTO:
            WriteSetting(L"CheckUpdates", ReadSetting(L"CheckUpdates", 1) ? 0 : 1);
            break;
        case IDM_QUIT: DestroyWindow(g_wnd); break;
    }
}

void OnClick() {
    const DWORD now = GetTickCount();
    if (!g_readyAt || (LONG)(now - g_readyAt) < 0) return;
    if (g_inClick || now - g_lastClick < 400) return;
    g_inClick = true;

    DWORD action = ReadSetting(L"ClickAction", kClickMenu);
    if (GetAsyncKeyState(VK_SHIFT) < 0) action = kClickMenu;
    switch (action) {
        case kClickOpen: OpenBin(); break;
        case kClickEmpty: Refresh(false); EmptyBinAsync(); break;
        default: ShowMenu(); break;
    }
    if (g_wnd && IsWindow(g_wnd) && !IsIconic(g_wnd)) {
        ShowWindow(g_wnd, SW_SHOWMINNOACTIVE);
    }
    g_inClick = false;
    g_lastClick = GetTickCount();
}

// ---------------------------------------------------------------------------
// Liste de raccourcis (clic droit sur la barre des tâches Windows)

IShellLinkW* MakeTask(const std::wstring& exe, const wchar_t* args,
                      const wchar_t* title, SHSTOCKICONID iconId) {
    IShellLinkW* link = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&link)))) {
        return nullptr;
    }
    link->SetPath(exe.c_str());
    link->SetArguments(args);
    SHSTOCKICONINFO info{};
    info.cbSize = sizeof(info);
    if (SUCCEEDED(SHGetStockIconInfo(iconId, SHGSI_ICONLOCATION, &info))) {
        link->SetIconLocation(info.szPath, info.iIcon);
    }
    IPropertyStore* store = nullptr;
    if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&store)))) {
        PROPVARIANT pv;
        PropVariantInit(&pv);
        pv.vt = VT_LPWSTR;
        if (SUCCEEDED(SHStrDupW(title, &pv.pwszVal))) {
            store->SetValue(kPkeyTitle, pv);
            store->Commit();
        }
        PropVariantClear(&pv);
        store->Release();
    }
    return link;
}

void BuildJumpList() {
    ICustomDestinationList* list = nullptr;
    if (FAILED(CoCreateInstance(CLSID_DestinationList, nullptr,
                                CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&list)))) {
        return;
    }
    UINT minSlots = 0;
    IObjectArray* removed = nullptr;
    if (SUCCEEDED(list->BeginList(&minSlots, IID_PPV_ARGS(&removed)))) {
        IObjectCollection* tasks = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_EnumerableObjectCollection,
                                       nullptr, CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(&tasks)))) {
            const std::wstring exe = ExePath();
            if (auto t = MakeTask(exe, L"/vider", L"Vider la corbeille",
                                  SIID_RECYCLERFULL)) {
                tasks->AddObject(t);
                t->Release();
            }
            if (auto t = MakeTask(exe, L"/ouvrir", L"Ouvrir la corbeille",
                                  SIID_RECYCLER)) {
                tasks->AddObject(t);
                t->Release();
            }
            IObjectArray* array = nullptr;
            if (SUCCEEDED(tasks->QueryInterface(IID_PPV_ARGS(&array)))) {
                list->AddUserTasks(array);
                array->Release();
            }
            tasks->Release();
        }
        list->CommitList();
        if (removed) removed->Release();
    }
    list->Release();
}

// ---------------------------------------------------------------------------
// Surveillance de la corbeille

void RegisterBinNotifications() {
    PIDLIST_ABSOLUTE pidl = nullptr;
    if (FAILED(SHGetKnownFolderIDList(FOLDERID_RecycleBinFolder, 0, nullptr,
                                      &pidl))) {
        return;
    }
    SHChangeNotifyEntry entry{pidl, TRUE};
    g_notifyId = SHChangeNotifyRegister(
        g_wnd,
        SHCNRF_ShellLevel | SHCNRF_InterruptLevel | SHCNRF_NewDelivery,
        SHCNE_ALLEVENTS, WM_APP_SHNOTIFY, 1, &entry);
    CoTaskMemFree(pidl);
}

// ---------------------------------------------------------------------------
// Mises à jour (Releases GitHub)

// Télécharge une adresse https (redirections suivies) ; au plus maxBytes.
bool HttpGet(const std::wstring& url, std::string& out, size_t maxBytes) {
    out.clear();
    wchar_t host[256] = L"", path[2048] = L"", extra[1024] = L"";
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    uc.lpszHostName = host;
    uc.dwHostNameLength = ARRAYSIZE(host);
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = ARRAYSIZE(path);
    uc.lpszExtraInfo = extra;
    uc.dwExtraInfoLength = ARRAYSIZE(extra);
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc) || uc.nScheme != INTERNET_SCHEME_HTTPS)
        return false;
    bool ok = false;
    HINTERNET session = WinHttpOpen(L"CorbeilleDock-maj", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                    WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return false;
    WinHttpSetTimeouts(session, 10000, 10000, 15000, 30000);
    HINTERNET conn = WinHttpConnect(session, host, uc.nPort, 0);
    std::wstring object = std::wstring(path) + extra;
    HINTERNET req = conn ? WinHttpOpenRequest(conn, L"GET", object.c_str(), nullptr,
                                              WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                              WINHTTP_FLAG_SECURE)
                         : nullptr;
    if (req && WinHttpSendRequest(req, L"Accept: application/vnd.github+json, */*\r\n",
                                  (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(req, nullptr)) {
        DWORD status = 0, size = sizeof(status);
        WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &size,
                            WINHTTP_NO_HEADER_INDEX);
        if (status == 200) {
            ok = true;
            char buf[16384];
            DWORD read = 0;
            while (WinHttpReadData(req, buf, sizeof(buf), &read) && read) {
                out.append(buf, read);
                if (out.size() > maxBytes) {
                    ok = false;
                    break;
                }
            }
        }
    }
    if (req) WinHttpCloseHandle(req);
    if (conn) WinHttpCloseHandle(conn);
    WinHttpCloseHandle(session);
    return ok;
}

// La valeur texte d'une clé JSON simple ("cle":"valeur"), à partir de pos.
std::string JsonString(const std::string& json, const std::string& key, size_t& pos) {
    std::string pat = "\"" + key + "\"";
    size_t k = json.find(pat, pos);
    if (k == std::string::npos) return {};
    size_t q1 = json.find('"', json.find(':', k + pat.size()) + 1);
    if (q1 == std::string::npos) return {};
    size_t q2 = json.find('"', q1 + 1);
    if (q2 == std::string::npos) return {};
    pos = q2 + 1;
    return json.substr(q1 + 1, q2 - q1 - 1);
}

std::vector<int> ParseVersion(const std::wstring& v) {
    std::vector<int> r;
    int cur = -1;
    for (wchar_t c : v) {
        if (c >= L'0' && c <= L'9') {
            cur = (cur < 0 ? 0 : cur) * 10 + (c - L'0');
        } else if (cur >= 0) {
            r.push_back(cur);
            cur = -1;
        }
    }
    if (cur >= 0) r.push_back(cur);
    while (r.size() < 3) r.push_back(0);
    return r;
}

void StartUpdateCheck(bool manual) {
    std::thread([manual] {
        std::string json;
        UpdateInfo* found = nullptr;
        if (HttpGet(kReleasesApi, json, 2 * 1024 * 1024)) {
            size_t pos = 0;
            std::string tag = JsonString(json, "tag_name", pos);
            std::string url;
            for (size_t p = 0;;) {
                std::string u = JsonString(json, "browser_download_url", p);
                if (u.empty()) break;
                size_t n = strlen(kAssetName);
                if (u.size() > n && u.compare(u.size() - n, std::string::npos, kAssetName) == 0)
                    url = u;
            }
            std::wstring wtag(tag.begin(), tag.end()), wurl(url.begin(), url.end());
            if (!tag.empty() && !url.empty() && ParseVersion(wtag) > ParseVersion(kVersion))
                found = new UpdateInfo{wtag, wurl, manual};
        }
        if (found || manual) {
            if (!found) found = new UpdateInfo{L"", L"", true};  // (à jour, ou hors ligne)
            if (!PostMessageW(g_wnd, WM_APP_UPDATE_FOUND, 0, (LPARAM)found)) delete found;
        }
    }).detach();
}

void InstallUpdate() {
    if (g_updateBusy || g_updateUrl.empty()) return;
    g_updateBusy = true;
    std::wstring url = g_updateUrl;
    std::thread([url] {
        std::string data;
        std::wstring* path = nullptr;
        // Un vrai exe Windows (en-tête « MZ ») d'une taille raisonnable.
        if (HttpGet(url, data, 64 * 1024 * 1024) && data.size() > 50 * 1024 &&
            data.compare(0, 2, "MZ") == 0) {
            wchar_t tmp[MAX_PATH];
            GetTempPathW(MAX_PATH, tmp);
            std::wstring p = std::wstring(tmp) + L"CorbeilleDock-maj.exe";
            HANDLE f = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                   FILE_ATTRIBUTE_NORMAL, nullptr);
            if (f != INVALID_HANDLE_VALUE) {
                DWORD written = 0;
                bool ok = WriteFile(f, data.data(), (DWORD)data.size(), &written, nullptr) &&
                          written == data.size();
                CloseHandle(f);
                if (ok) path = new std::wstring(p);
            }
        }
        if (!PostMessageW(g_wnd, WM_APP_UPDATE_READY, 0, (LPARAM)path)) delete path;
    }).detach();
}

// Remplace l'exe par la nouvelle version et redémarre. (Windows permet de
// renommer un exe en cours d'exécution, pas de l'écraser.)
void ApplyUpdate(const std::wstring& newExe) {
    std::wstring exe = ExePath(), old = exe + L".old";
    DeleteFileW(old.c_str());
    if (!MoveFileExW(exe.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        MessageBoxW(nullptr,
                    L"Corbeille Dock n'a pas pu se remplacer (dossier protégé ?).\n"
                    L"Télécharge la nouvelle version depuis GitHub.",
                    L"Corbeille Dock", MB_ICONWARNING);
        return;
    }
    if (!MoveFileExW(newExe.c_str(), exe.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED)) {
        MoveFileExW(old.c_str(), exe.c_str(), MOVEFILE_REPLACE_EXISTING);
        MessageBoxW(nullptr, L"La mise à jour n'a pas pu être installée.", L"Corbeille Dock",
                    MB_ICONWARNING);
        return;
    }
    g_restartAfterUpdate = true;
    DestroyWindow(g_wnd);  // la suite dans wWinMain, une fois tout fermé
}

// Fait clignoter le bouton (un dock comme MonDock fait rebondir l'icône).
void FlashButton() {
    FLASHWINFO fi{};
    fi.cbSize = sizeof(fi);
    fi.hwnd = g_wnd;
    fi.dwFlags = FLASHW_TRAY;
    fi.uCount = 3;
    FlashWindowEx(&fi);
}

// ---------------------------------------------------------------------------

LRESULT CALLBACK WndProc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == g_msgTaskbarCreated && g_msgTaskbarCreated) {
        // Le bouton existe (ou l'Explorateur a redémarré) : on peut poser la
        // pastille.
        if (!g_taskbar &&
            SUCCEEDED(CoCreateInstance(CLSID_TaskbarList, nullptr,
                                       CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(&g_taskbar)))) {
            if (FAILED(g_taskbar->HrInit())) {
                g_taskbar->Release();
                g_taskbar = nullptr;
            }
        }
        Refresh(true);
        return 0;
    }

    switch (msg) {
        case WM_SYSCOMMAND:
            switch (wp & 0xFFF0) {
                case SC_RESTORE:
                case SC_MAXIMIZE:
                    // Clic sur le bouton de la barre des tâches.
                    PostMessageW(wnd, WM_APP_CLICK, 0, 0);
                    return 0;
                case SC_MINIMIZE:
                    // Déjà réduite (toujours le cas) : c'est aussi un clic.
                    if (IsIconic(wnd)) {
                        PostMessageW(wnd, WM_APP_CLICK, 0, 0);
                        return 0;
                    }
                    break;
                case SC_MOVE:
                case SC_SIZE:
                    return 0;
            }
            break;

        case WM_ACTIVATE:
            if (LOWORD(wp) != WA_INACTIVE && !IsIconic(wnd) && !g_inClick) {
                PostMessageW(wnd, WM_APP_CLICK, 0, 0);
            }
            break;

        case WM_SIZE:
            if (wp == SIZE_RESTORED || wp == SIZE_MAXIMIZED) {
                if (!g_inClick) PostMessageW(wnd, WM_APP_CLICK, 0, 0);
            }
            break;

        case WM_APP_CLICK:
            OnClick();
            return 0;

        case WM_APP_SHNOTIFY: {
            PIDLIST_ABSOLUTE* pidls = nullptr;
            LONG event = 0;
            HANDLE lock = SHChangeNotification_Lock((HANDLE)wp, (DWORD)lp,
                                                    &pidls, &event);
            if (lock) SHChangeNotification_Unlock(lock);
            SetTimer(wnd, TIMER_DEBOUNCE, 300, nullptr);
            return 0;
        }

        case WM_APP_REFRESH:
            Refresh(false);
            return 0;

        case WM_APP_UPDATE_FOUND: {
            std::unique_ptr<UpdateInfo> info((UpdateInfo*)lp);
            if (info && !info->version.empty()) {
                bool isNew = info->version != g_updateVersion;
                g_updateVersion = info->version;
                g_updateUrl = info->url;
                if (g_autoInstall) {
                    InstallUpdate();
                } else if (info->manual) {
                    if (MessageBoxW(nullptr,
                                    (L"Corbeille Dock " + g_updateVersion +
                                     L" est disponible (tu as la " + kVersion +
                                     L").\n\nL'installer maintenant ?")
                                        .c_str(),
                                    L"Corbeille Dock", MB_YESNO | MB_ICONINFORMATION) == IDYES)
                        InstallUpdate();
                } else if (isNew) {
                    FlashButton();  // le menu propose « Installer Corbeille Dock x.y.z »
                }
            } else if (info && info->manual) {
                MessageBoxW(nullptr,
                            (L"Corbeille Dock est à jour (version " + std::wstring(kVersion) +
                             L").\n\n(Ou GitHub n'a pas pu être joint.)")
                                .c_str(),
                            L"Corbeille Dock", MB_ICONINFORMATION);
            }
            return 0;
        }

        case WM_APP_UPDATE_READY: {
            std::unique_ptr<std::wstring> path((std::wstring*)lp);
            g_updateBusy = false;
            if (path)
                ApplyUpdate(*path);
            else
                MessageBoxW(nullptr, L"La mise à jour n'a pas pu être téléchargée.",
                            L"Corbeille Dock", MB_ICONWARNING);
            return 0;
        }

        case WM_TIMER:
            if (wp == TIMER_UPDATE) {
                // Au démarrage (après 20 s), puis toutes les 12 heures.
                SetTimer(wnd, TIMER_UPDATE, 12 * 60 * 60 * 1000, nullptr);
                if (ReadSetting(L"CheckUpdates", 1)) StartUpdateCheck(false);
                return 0;
            }
            if (wp == TIMER_DEBOUNCE) KillTimer(wnd, TIMER_DEBOUNCE);
            if (wp == TIMER_POLL) {  // reste d'une mise à jour, une fois l'ancienne fermée
                std::wstring old = ExePath() + L".old";
                if (GetFileAttributesW(old.c_str()) != INVALID_FILE_ATTRIBUTES)
                    DeleteFileW(old.c_str());
            }
            Refresh(false);
            return 0;

        case WM_SETTINGCHANGE:
            if (lp && lstrcmpiW((LPCWSTR)lp, L"ImmersiveColorSet") == 0) {
                AllowDarkForWindow(wnd);
            }
            break;

        case WM_DEVICECHANGE:
            SetTimer(wnd, TIMER_DEBOUNCE, 1000, nullptr);
            break;

        case WM_DESTROY:
            if (g_notifyId) SHChangeNotifyDeregister(g_notifyId);
            KillTimer(wnd, TIMER_POLL);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(wnd, msg, wp, lp);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    // Commandes de la liste de raccourcis.
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::wstring arg = (argv && argc > 1) ? argv[1] : L"";
    if (argv) LocalFree(argv);
    CharLowerW(arg.data());
    if (arg == L"/vider" || arg == L"--vider") {
        SHEmptyRecycleBinW(nullptr, nullptr, EmptyFlags());
        CoUninitialize();
        return 0;
    }
    if (arg == L"/ouvrir" || arg == L"--ouvrir") {
        OpenBin();
        CoUninitialize();
        return 0;
    }

    // Une seule instance. Après une mise à jour, l'ancienne version finit de
    // se fermer : on l'attend.
    const bool afterUpdate = arg == L"/apres-maj";
    g_autoInstall = arg == L"/maj-auto";
    HANDLE mutex = nullptr;
    for (int tries = 0;; tries++) {
        mutex = CreateMutexW(nullptr, FALSE, kMutexName);
        if (GetLastError() != ERROR_ALREADY_EXISTS) break;
        if (mutex) CloseHandle(mutex);
        mutex = nullptr;
        if (!afterUpdate || tries >= 50) {
            CoUninitialize();
            return 0;
        }
        Sleep(200);
    }
    DeleteFileW((ExePath() + L".old").c_str());  // reste d'une mise à jour

    Gdiplus::GdiplusStartupInput gdiInput;
    Gdiplus::GdiplusStartup(&g_gdiplusToken, &gdiInput, nullptr);

    AllowDarkMenus();

    LoadStockIcon(SIID_RECYCLER, &g_bigEmpty, &g_smallEmpty);
    LoadStockIcon(SIID_RECYCLERFULL, &g_bigFull, &g_smallFull);

    g_msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarButtonCreated");

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = instance;
    wc.hIcon = g_bigEmpty;
    wc.hIconSm = g_smallEmpty;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kClassName;
    RegisterClassExW(&wc);

    // Hors de tous les écrans, 1×1 et entièrement transparente : même si
    // quelque chose la restaure, on ne voit rien.
    const int x = GetSystemMetrics(SM_XVIRTUALSCREEN) - 200;
    const int y = GetSystemMetrics(SM_YVIRTUALSCREEN) - 200;
    g_wnd = CreateWindowExW(WS_EX_APPWINDOW | WS_EX_LAYERED, kClassName,
                            L"Corbeille",
                            WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU |
                                WS_MINIMIZEBOX,
                            x, y, 1, 1, nullptr, nullptr, instance, nullptr);
    if (!g_wnd) return 1;

    SetLayeredWindowAttributes(g_wnd, 0, 0, LWA_ALPHA);
    BOOL noTransitions = TRUE;
    DwmSetWindowAttribute(g_wnd, DWMWA_TRANSITIONS_FORCEDISABLED,
                          &noTransitions, sizeof(noTransitions));
    AllowDarkForWindow(g_wnd);

    ShowWindow(g_wnd, SW_SHOWMINNOACTIVE);
    g_readyAt = GetTickCount() + 1500;
    Refresh(true);
    RegisterBinNotifications();
    SetTimer(g_wnd, TIMER_POLL, 3000, nullptr);  // filet de sécurité
    SetTimer(g_wnd, TIMER_UPDATE, g_autoInstall ? 2000 : 20000, nullptr);
    BuildJumpList();

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (g_taskbar) g_taskbar->Release();
    if (g_overlay) DestroyIcon(g_overlay);
    Gdiplus::GdiplusShutdown(g_gdiplusToken);
    if (mutex) CloseHandle(mutex);
    CoUninitialize();
    if (g_restartAfterUpdate) {  // lance la nouvelle version
        std::wstring exe = ExePath();
        std::wstring cmd = L"\"" + exe + L"\" /apres-maj";
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        if (CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr,
                           nullptr, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    }
    return 0;
}
