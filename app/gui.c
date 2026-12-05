#include "gui.h"
#include "resources.h"
#include <commctrl.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <uxtheme.h>
#include <windowsx.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#define RS_GUI_DONE (WM_APP + 41)
#define RS_GUI_HOVER_TIMER 1

enum {
    ID_SCAN = 1001, ID_APPLY, ID_VERIFY, ID_RESTORE, ID_DISABLE,
    ID_SELFTEST, ID_CLEAR, ID_DISK, ID_FIRMWARE, ID_BIOS, ID_NIC,
    ID_MACHINE_GUID, ID_MACHINE_SID, ID_PRODUCT_ID, ID_GPU, ID_MONITOR,
    ID_WINID, ID_VOLUME, ID_DRIVE, ID_ALLOW_SYSTEM, ID_LOG, ID_STATUS
};

#define C_BG       RGB(5, 5, 6)
#define C_BG2      RGB(11, 8, 7)
#define C_SURFACE  RGB(20, 12, 9)
#define C_RAISED   RGB(36, 21, 15)
#define C_LINE     RGB(58, 36, 24)
#define C_GOLD     RGB(232, 180, 90)
#define C_ORANGE   RGB(255, 90, 0)
#define C_WARN     RGB(255, 176, 32)
#define C_ERR      RGB(255, 70, 85)
#define C_INK      RGB(245, 233, 220)
#define C_MUTE     RGB(205, 185, 168)
#define C_DARKTEXT RGB(8, 9, 13)

static HWND g_Window = NULL;
static HWND g_Log = NULL;
static HWND g_Status = NULL;
static HWND g_Drive = NULL;
static HWND g_AllowSystem = NULL;
static HWND g_HotControl = NULL;
static HFONT g_NormalFont = NULL;
static HFONT g_TitleFont = NULL;
static HFONT g_HeroFont = NULL;
static HFONT g_SectionFont = NULL;
static HFONT g_ButtonFont = NULL;
static HFONT g_BodyFont = NULL;
static HFONT g_SmallFont = NULL;
static HFONT g_MonoFont = NULL;
static HFONT g_EyebrowFont = NULL;
static HFONT g_LogFont = NULL;
static HANDLE g_Worker = NULL;
static HBITMAP g_Logo = NULL;
static BITMAP g_LogoInfo;
static HBRUSH g_BgBrush = NULL;
static HBRUSH g_PanelBrush = NULL;
static HBRUSH g_LogBrush = NULL;
static COLORREF g_StatusColor = C_MUTE;
static UINT g_Dpi = 96;
static int g_Running = 0;
static BYTE g_Checks[ID_ALLOW_SYSTEM - ID_DISK + 1];

static const int g_ActionButtons[] = {
    ID_SCAN, ID_APPLY, ID_VERIFY, ID_RESTORE, ID_DISABLE, ID_SELFTEST, ID_CLEAR
};
static const int g_VectorButtons[] = {
    ID_DISK, ID_FIRMWARE, ID_BIOS, ID_NIC, ID_MACHINE_GUID, ID_MACHINE_SID,
    ID_PRODUCT_ID, ID_GPU, ID_MONITOR, ID_WINID, ID_VOLUME, ID_ALLOW_SYSTEM
};

static int gui_s(int value)
{
    return MulDiv(value, (int)g_Dpi, 96);
}

static COLORREF gui_blend(COLORREF foreground, COLORREF background, int percent)
{
    int fg = percent;
    int bg = 100 - percent;
    return RGB(
        (GetRValue(foreground) * fg + GetRValue(background) * bg) / 100,
        (GetGValue(foreground) * fg + GetGValue(background) * bg) / 100,
        (GetBValue(foreground) * fg + GetBValue(background) * bg) / 100);
}

static void gui_text(HWND control, const wchar_t* text)
{
    SetWindowTextW(control, text);
}

static void gui_status(const wchar_t* text, COLORREF color)
{
    g_StatusColor = color;
    gui_text(g_Status, text);
    if (g_Status)
        InvalidateRect(g_Status, NULL, TRUE);
}

static void gui_log(const wchar_t* text)
{
    int Length;
    if (!g_Log || !text)
        return;
    Length = GetWindowTextLengthW(g_Log);
    SendMessageW(g_Log, EM_SETSEL, (WPARAM)Length, (LPARAM)Length);
    SendMessageW(g_Log, EM_REPLACESEL, FALSE, (LPARAM)text);
}

static void gui_log_bytes(const char* bytes, DWORD length)
{
    wchar_t* Wide;
    int Count;
    if (!length)
        return;
    Count = MultiByteToWideChar(CP_UTF8, 0, bytes, (int)length, NULL, 0);
    if (Count <= 0)
        return;
    Wide = (wchar_t*)HeapAlloc(GetProcessHeap(), 0,
        (SIZE_T)(Count + 1) * sizeof(wchar_t));
    if (!Wide)
        return;
    MultiByteToWideChar(CP_UTF8, 0, bytes, (int)length, Wide, Count);
    Wide[Count] = 0;
    gui_log(Wide);
    HeapFree(GetProcessHeap(), 0, Wide);
}

static void gui_busy(int busy)
{
    ULONG Index;
    g_Running = busy;
    for (Index = 0; Index < _countof(g_ActionButtons); ++Index) {
        HWND Control = GetDlgItem(g_Window, g_ActionButtons[Index]);
        EnableWindow(Control, !busy);
        InvalidateRect(Control, NULL, TRUE);
    }
    for (Index = 0; Index < _countof(g_VectorButtons); ++Index) {
        HWND Control = GetDlgItem(g_Window, g_VectorButtons[Index]);
        EnableWindow(Control, !busy);
        InvalidateRect(Control, NULL, TRUE);
    }
    EnableWindow(g_Drive, !busy && g_Checks[ID_VOLUME - ID_DISK]);
    EnableWindow(g_AllowSystem, !busy && g_Checks[ID_VOLUME - ID_DISK]);
    InvalidateRect(g_Drive, NULL, TRUE);
    InvalidateRect(g_AllowSystem, NULL, TRUE);
}

static DWORD WINAPI gui_worker(PVOID parameter)
{
    wchar_t Executable[MAX_PATH * 2];
    wchar_t Command[4096];
    wchar_t Message[256];
    SECURITY_ATTRIBUTES Security;
    STARTUPINFOW Startup;
    PROCESS_INFORMATION Process;
    HANDLE ReadPipe = NULL;
    HANDLE WritePipe = NULL;
    HANDLE Input = NULL;
    DWORD ExitCode = 1;

    GetModuleFileNameW(NULL, Executable, _countof(Executable));
    _snwprintf_s(Command, _countof(Command), _TRUNCATE,
        L"\"%s\" %s", Executable, (const wchar_t*)parameter);
    free(parameter);

    ZeroMemory(&Security, sizeof(Security));
    Security.nLength = sizeof(Security);
    Security.bInheritHandle = TRUE;
    if (!CreatePipe(&ReadPipe, &WritePipe, &Security, 0)) {
        gui_log(L"Could not create the output pipe.\r\n");
        PostMessage(g_Window, RS_GUI_DONE, 1, 0);
        return 1;
    }
    SetHandleInformation(ReadPipe, HANDLE_FLAG_INHERIT, 0);
    Input = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
        &Security, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);

    ZeroMemory(&Startup, sizeof(Startup));
    ZeroMemory(&Process, sizeof(Process));
    Startup.cb = sizeof(Startup);
    Startup.dwFlags = STARTF_USESTDHANDLES;
    Startup.hStdInput = Input;
    Startup.hStdOutput = WritePipe;
    Startup.hStdError = WritePipe;

    gui_log(L"\r\n> ");
    gui_log(Command);
    gui_log(L"\r\n");
    if (!CreateProcessW(Executable, Command, NULL, NULL, TRUE,
            CREATE_NO_WINDOW, NULL, NULL, &Startup, &Process)) {
        _snwprintf_s(Message, _countof(Message), _TRUNCATE,
            L"Could not start the backend (%lu).\r\n", GetLastError());
        gui_log(Message);
    } else {
        CloseHandle(WritePipe);
        WritePipe = NULL;
        CloseHandle(Input);
        Input = NULL;
        for (;;) {
            char Buffer[4096];
            DWORD Read = 0;
            if (!ReadFile(ReadPipe, Buffer, sizeof(Buffer), &Read, NULL))
                break;
            if (!Read)
                break;
            gui_log_bytes(Buffer, Read);
        }
        WaitForSingleObject(Process.hProcess, INFINITE);
        GetExitCodeProcess(Process.hProcess, &ExitCode);
        CloseHandle(Process.hThread);
        CloseHandle(Process.hProcess);
    }

    if (ReadPipe) CloseHandle(ReadPipe);
    if (WritePipe) CloseHandle(WritePipe);
    if (Input && Input != INVALID_HANDLE_VALUE) CloseHandle(Input);
    _snwprintf_s(Message, _countof(Message), _TRUNCATE,
        L"\r\nBackend exit code: %lu\r\n", ExitCode);
    gui_log(Message);
    PostMessage(g_Window, RS_GUI_DONE, ExitCode, 0);
    return ExitCode;
}

static void gui_run(const wchar_t* arguments)
{
    DWORD ThreadId;
    wchar_t* Copy;
    if (g_Running)
        return;
    Copy = _wcsdup(arguments);
    if (!Copy) {
        gui_log(L"Could not allocate the backend command line.\r\n");
        gui_status(L"Could not start the operation.", C_ERR);
        return;
    }
    gui_busy(1);
    gui_status(L"RUNNING - KEEP FELONIOUS SPOOFER OPEN", C_GOLD);
    g_Worker = CreateThread(NULL, 0, gui_worker, Copy, 0, &ThreadId);
    if (!g_Worker) {
        free(Copy);
        gui_log(L"Could not create the backend worker thread.\r\n");
        gui_busy(0);
        gui_status(L"Could not start the operation.", C_ERR);
    }
}

static int gui_checked(int id)
{
    if (id < ID_DISK || id > ID_ALLOW_SYSTEM)
        return 0;
    return g_Checks[id - ID_DISK] != 0;
}

static void gui_apply(void)
{
    wchar_t Arguments[1024] = L"apply --yes";
    wchar_t Confirmation[1024];
    wchar_t DriveInput[16];

    if (!gui_checked(ID_DISK) && !gui_checked(ID_FIRMWARE) &&
        !gui_checked(ID_BIOS) && !gui_checked(ID_NIC) &&
        !gui_checked(ID_MACHINE_GUID) && !gui_checked(ID_MACHINE_SID) &&
        !gui_checked(ID_PRODUCT_ID) && !gui_checked(ID_GPU) &&
        !gui_checked(ID_MONITOR) && !gui_checked(ID_WINID) &&
        !gui_checked(ID_VOLUME)) {
        MessageBoxW(g_Window, L"Select at least one vector to apply.",
            L"Felonious Spoofer", MB_ICONINFORMATION | MB_OK);
        return;
    }
    if (!gui_checked(ID_DISK)) wcscat_s(Arguments, _countof(Arguments), L" --no-disk");
    if (!gui_checked(ID_FIRMWARE)) wcscat_s(Arguments, _countof(Arguments), L" --no-firmware");
    if (!gui_checked(ID_BIOS)) wcscat_s(Arguments, _countof(Arguments), L" --no-bios-registry");
    if (!gui_checked(ID_NIC)) wcscat_s(Arguments, _countof(Arguments), L" --no-nic");
    if (!gui_checked(ID_GPU)) wcscat_s(Arguments, _countof(Arguments), L" --no-gpu");
    if (!gui_checked(ID_MONITOR)) wcscat_s(Arguments, _countof(Arguments), L" --no-monitor");
    if (!gui_checked(ID_WINID)) wcscat_s(Arguments, _countof(Arguments), L" --no-winid");
    if (gui_checked(ID_MACHINE_GUID)) wcscat_s(Arguments, _countof(Arguments), L" --machine-guid");
    if (gui_checked(ID_MACHINE_SID)) wcscat_s(Arguments, _countof(Arguments), L" --machine-sid");
    if (gui_checked(ID_PRODUCT_ID)) wcscat_s(Arguments, _countof(Arguments), L" --product-id");
    if (gui_checked(ID_VOLUME)) {
        wchar_t Letter;
        GetWindowTextW(g_Drive, DriveInput, _countof(DriveInput));
        Letter = DriveInput[0];
        if (Letter >= L'a' && Letter <= L'z')
            Letter = (wchar_t)(Letter - (L'a' - L'A'));
        if (Letter < L'C' || Letter > L'Z') {
            MessageBoxW(g_Window, L"Enter a volume drive letter from C to Z.",
                L"Felonious Spoofer", MB_ICONWARNING | MB_OK);
            return;
        }
        _snwprintf_s(DriveInput, _countof(DriveInput), _TRUNCATE,
            L" --volume %lc:", Letter);
        wcscat_s(Arguments, _countof(Arguments), DriveInput);
        if (gui_checked(ID_ALLOW_SYSTEM))
            wcscat_s(Arguments, _countof(Arguments), L" --allow-system-volume");
    }

    _snwprintf_s(Confirmation, _countof(Confirmation), _TRUNCATE,
        L"Apply the selected identity vectors?\r\n\r\n"
        L"Originals and replacements are saved to:\r\n"
        L"%%ProgramData%%\\Midnight\\backup.dat\r\n\r\n"
        L"Network adapters and monitors will restart briefly. GPU spoofing is "
        L"the OS registry layer; monitor EDID uses the documented override. "
        L"On a live system volume, the validated boot sector "
        L"is written directly when Windows denies the volume lock. Keep the "
        L"backup until restore verifies every original.");
    if (MessageBoxW(g_Window, Confirmation, L"CONFIRM APPLY",
            MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) != IDYES)
        return;
    gui_run(Arguments);
}

static void gui_command(int id)
{
    switch (id) {
    case ID_SCAN:
        gui_run(L"scan");
        break;
    case ID_APPLY:
        gui_apply();
        break;
    case ID_VERIFY:
        gui_run(L"verify");
        break;
    case ID_RESTORE:
        if (MessageBoxW(g_Window,
                L"Restore every recorded original value?\r\n\r\n"
                L"Unexpected third-party changes will be left untouched.",
                L"CONFIRM RESTORE", MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) == IDYES)
            gui_run(L"restore --yes --allow-system-volume");
        break;
    case ID_DISABLE:
        gui_run(L"disable");
        break;
    case ID_SELFTEST:
        gui_run(L"selftest");
        break;
    case ID_CLEAR:
        gui_text(g_Log, L"");
        break;
    case ID_VOLUME:
        EnableWindow(g_Drive, gui_checked(ID_VOLUME));
        EnableWindow(g_AllowSystem, gui_checked(ID_VOLUME));
        InvalidateRect(g_Drive, NULL, TRUE);
        InvalidateRect(g_AllowSystem, NULL, TRUE);
        break;
    }
}

static void gui_load_font_resource(int id)
{
    HRSRC Resource = FindResourceW(NULL, MAKEINTRESOURCEW(id), RT_RCDATA);
    HGLOBAL Loaded;
    PVOID Data;
    DWORD Size;
    DWORD Count = 0;
    if (!Resource)
        return;
    Loaded = LoadResource(NULL, Resource);
    Data = Loaded ? LockResource(Loaded) : NULL;
    Size = SizeofResource(NULL, Resource);
    if (Data && Size)
        AddFontMemResourceEx(Data, Size, NULL, &Count);
}

static void gui_make_fonts(void)
{
    HFONT* Fonts[] = { &g_NormalFont, &g_TitleFont, &g_HeroFont,
        &g_SectionFont, &g_ButtonFont, &g_BodyFont, &g_SmallFont,
        &g_MonoFont, &g_EyebrowFont, &g_LogFont };
    ULONG Index;

    for (Index = 0; Index < _countof(Fonts); ++Index) {
        if (*Fonts[Index]) {
            DeleteObject(*Fonts[Index]);
            *Fonts[Index] = NULL;
        }
    }

    g_TitleFont = CreateFontW(-gui_s(43), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Barlow Condensed");
    g_HeroFont = CreateFontW(-gui_s(31), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Barlow Condensed");
    g_SectionFont = CreateFontW(-gui_s(23), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Barlow Condensed");
    g_ButtonFont = CreateFontW(-gui_s(15), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Barlow Condensed");
    g_BodyFont = CreateFontW(-gui_s(14), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Inter");
    g_NormalFont = CreateFontW(-gui_s(14), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Inter");
    g_SmallFont = CreateFontW(-gui_s(12), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Inter");
    g_MonoFont = CreateFontW(-gui_s(11), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");
    g_EyebrowFont = CreateFontW(-gui_s(10), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Inter");
    g_LogFont = CreateFontW(-gui_s(13), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");
}

static void gui_font(HWND control, HFONT font)
{
    if (control && font)
        SendMessageW(control, WM_SETFONT, (WPARAM)font, TRUE);
}

/* Fonts are recreated whenever the DPI changes, so every control has to be
 * re-pointed at the new handles. */
static void gui_apply_fonts(void)
{
    ULONG Index;
    for (Index = 0; Index < _countof(g_ActionButtons); ++Index)
        gui_font(GetDlgItem(g_Window, g_ActionButtons[Index]), g_ButtonFont);
    for (Index = 0; Index < _countof(g_VectorButtons); ++Index)
        gui_font(GetDlgItem(g_Window, g_VectorButtons[Index]), g_BodyFont);
    gui_font(g_Drive, g_NormalFont);
    gui_font(g_Log, g_LogFont);
    gui_font(g_Status, g_SmallFont);
}

static HWND gui_control(DWORD style, const wchar_t* className,
    const wchar_t* text, int x, int y, int width, int height, int id)
{
    HWND Control = CreateWindowExW(0, className, text,
        WS_CHILD | WS_VISIBLE | style, x, y, width, height,
        g_Window, (HMENU)(ULONG_PTR)id, GetModuleHandleW(NULL), NULL);
    gui_font(Control, g_NormalFont);
    return Control;
}

static HWND gui_button(const wchar_t* text, int id)
{
    HWND Control = gui_control(BS_OWNERDRAW, L"BUTTON", text,
        0, 0, 100, 40, id);
    gui_font(Control, g_ButtonFont);
    return Control;
}

static HWND gui_checkbox(const wchar_t* text, int id, int checked)
{
    HWND Control = gui_control(BS_OWNERDRAW, L"BUTTON",
        text, 0, 0, 100, 24, id);
    g_Checks[id - ID_DISK] = checked ? 1 : 0;
    gui_font(Control, g_BodyFont);
    return Control;
}

static void gui_layout(void)
{
    RECT Client;
    int Margin = gui_s(28);
    int PanelY = gui_s(176);
    int PanelW = gui_s(390);
    int PanelH = gui_s(525);
    int RightX = Margin + PanelW + gui_s(18);
    int RightW;
    int Gap = gui_s(8);
    int ButtonY = gui_s(715);
    int ButtonH = gui_s(44);
    int ButtonW;
    int X;
    ULONG Index;

    if (!g_Window)
        return;
    GetClientRect(g_Window, &Client);
    RightW = Client.right - RightX - Margin;
    if (RightW < gui_s(400))
        RightW = gui_s(400);

    X = Margin;
    {
        int Rows[12] = { 226, 255, 284, 313, 342, 371, 400, 429, 458, 487, 516, 545 };
        for (Index = 0; Index < _countof(g_VectorButtons); ++Index) {
            HWND Control = GetDlgItem(g_Window, g_VectorButtons[Index]);
            int Width = g_VectorButtons[Index] == ID_VOLUME ? gui_s(184) :
                PanelW - gui_s(40);
            SetWindowPos(Control, NULL, gui_s(48), gui_s(Rows[Index]),
                Width, gui_s(24), SWP_NOZORDER);
        }
    }
    SetWindowPos(g_Drive, NULL, gui_s(210), gui_s(486),
        gui_s(48), gui_s(26), SWP_NOZORDER);
    SetWindowPos(g_Log, NULL, RightX + gui_s(18), gui_s(238),
        RightW - gui_s(36), gui_s(443), SWP_NOZORDER);

    ButtonW = (Client.right - Margin * 2 - Gap * 6) / 7;
    for (Index = 0; Index < _countof(g_ActionButtons); ++Index) {
        SetWindowPos(GetDlgItem(g_Window, g_ActionButtons[Index]), NULL,
            X, ButtonY, ButtonW, ButtonH, SWP_NOZORDER);
        X += ButtonW + Gap;
    }
    SetWindowPos(g_Status, NULL, Margin, gui_s(771),
        Client.right - Margin * 2, gui_s(24), SWP_NOZORDER);
    InvalidateRect(g_Window, NULL, TRUE);
}

static int gui_create(HWND window)
{
    ULONG Index;

    g_Window = window;
    gui_make_fonts();

    for (Index = 0; Index < _countof(g_ActionButtons); ++Index) {
        static const wchar_t* Labels[] = {
            L"SCAN", L"APPLY", L"VERIFY", L"RESTORE",
            L"DISABLE", L"SELF-TEST", L"CLEAR"
        };
        gui_button(Labels[Index], g_ActionButtons[Index]);
    }
    gui_checkbox(L"Physical disk serials", ID_DISK, 1);
    gui_checkbox(L"SMBIOS identity + UUID", ID_FIRMWARE, 1);
    gui_checkbox(L"BIOS registry identity", ID_BIOS, 1);
    gui_checkbox(L"Network adapter MACs + permanent", ID_NIC, 1);
    gui_checkbox(L"Windows MachineGuid", ID_MACHINE_GUID, 0);
    gui_checkbox(L"Windows machine SID", ID_MACHINE_SID, 0);
    gui_checkbox(L"Windows ProductId", ID_PRODUCT_ID, 0);
    gui_checkbox(L"GPU OS identity", ID_GPU, 1);
    gui_checkbox(L"Monitor EDID override", ID_MONITOR, 1);
    gui_checkbox(L"Windows install identity", ID_WINID, 1);
    gui_checkbox(L"NTFS volume serial:", ID_VOLUME, 0);
    g_Drive = gui_control(ES_AUTOHSCROLL | WS_BORDER, L"EDIT", L"D:",
        0, 0, 40, 24, ID_DRIVE);
    SendMessageW(g_Drive, EM_LIMITTEXT, 2, 0);
    SetWindowTheme(g_Drive, L"DarkMode_Explorer", NULL);
    g_AllowSystem = gui_checkbox(L"Allow Windows system volume",
        ID_ALLOW_SYSTEM, 0);

    g_Log = gui_control(ES_MULTILINE | ES_READONLY | WS_VSCROLL |
        ES_AUTOVSCROLL | WS_BORDER, L"EDIT", L"",
        0, 0, 100, 100, ID_LOG);
    gui_font(g_Log, g_LogFont);
    SetWindowTheme(g_Log, L"DarkMode_Explorer", NULL);

    g_Status = gui_control(0, L"STATIC",
        L"READY - START WITH SCAN OR SELF-TEST", 0, 0, 100, 22, ID_STATUS);
    gui_font(g_Status, g_SmallFont);

    gui_apply_fonts();
    EnableWindow(g_Drive, FALSE);
    EnableWindow(g_AllowSystem, FALSE);
    gui_layout();
    SetTimer(window, RS_GUI_HOVER_TIMER, 80, NULL);
    return 0;
}

static void gui_draw_text(HDC dc, HFONT font, COLORREF color,
    const wchar_t* text, int x, int y, int width, int height, UINT format)
{
    RECT Rect;
    Rect.left = x;
    Rect.top = y;
    Rect.right = x + width;
    Rect.bottom = y + height;
    SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, text, -1, &Rect, format);
}

static int gui_text_width(HDC dc, HFONT font, const wchar_t* text)
{
    SIZE Size;
    SelectObject(dc, font);
    GetTextExtentPoint32W(dc, text, (int)wcslen(text), &Size);
    return Size.cx;
}

static void gui_panel(HDC dc, int x, int y, int width, int height,
    COLORREF fill, COLORREF border, int radius)
{
    HBRUSH Brush = CreateSolidBrush(fill);
    HPEN Pen = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ OldBrush = SelectObject(dc, Brush);
    HGDIOBJ OldPen = SelectObject(dc, Pen);
    RoundRect(dc, x, y, x + width, y + height, radius, radius);
    SelectObject(dc, OldBrush);
    SelectObject(dc, OldPen);
    DeleteObject(Brush);
    DeleteObject(Pen);
}

static void gui_line(HDC dc, int x1, int y1, int x2, int y2, COLORREF color)
{
    HPEN Pen = CreatePen(PS_SOLID, 1, color);
    HGDIOBJ Old = SelectObject(dc, Pen);
    MoveToEx(dc, x1, y1, NULL);
    LineTo(dc, x2, y2);
    SelectObject(dc, Old);
    DeleteObject(Pen);
}

static void gui_logo(HDC dc, int x, int y, int height)
{
    HDC Mem;
    HGDIOBJ Old;
    int width;
    if (!g_Logo)
        return;
    width = MulDiv(height, g_LogoInfo.bmWidth, g_LogoInfo.bmHeight);
    Mem = CreateCompatibleDC(dc);
    Old = SelectObject(Mem, g_Logo);
    SetStretchBltMode(dc, HALFTONE);
    SetBrushOrgEx(dc, 0, 0, NULL);
    StretchBlt(dc, x, y, width, height, Mem, 0, 0,
        g_LogoInfo.bmWidth, g_LogoInfo.bmHeight, SRCCOPY);
    SelectObject(Mem, Old);
    DeleteDC(Mem);
}

static void gui_dot(HDC dc, int x, int y, COLORREF color)
{
    HBRUSH Brush = CreateSolidBrush(color);
    HPEN Pen = CreatePen(PS_SOLID, 1, color);
    HGDIOBJ OldBrush = SelectObject(dc, Brush);
    HGDIOBJ OldPen = SelectObject(dc, Pen);
    Ellipse(dc, x, y, x + gui_s(6), y + gui_s(6));
    SelectObject(dc, OldBrush);
    SelectObject(dc, OldPen);
    DeleteObject(Brush);
    DeleteObject(Pen);
}

static void gui_paint(HWND window)
{
    PAINTSTRUCT Paint;
    HDC dc;
    RECT Client;
    int Margin = gui_s(28);
    int PanelY = gui_s(176);
    int PanelW = gui_s(390);
    int PanelH = gui_s(525);
    int RightX = Margin + PanelW + gui_s(18);
    int RightW;
    int TitleX = gui_s(128);
    int firstWidth;
    int SecondX;

    dc = BeginPaint(window, &Paint);
    GetClientRect(window, &Client);
    FillRect(dc, &Client, g_BgBrush);

    {
        TRIVERTEX Verts[2];
        GRADIENT_RECT Rect = { 0, 1 };
        Verts[0].x = 0;
        Verts[0].y = 0;
        Verts[0].Red = (COLORREF)(GetRValue(C_BG2) << 8);
        Verts[0].Green = (COLORREF)(GetGValue(C_BG2) << 8);
        Verts[0].Blue = (COLORREF)(GetBValue(C_BG2) << 8);
        Verts[0].Alpha = 0;
        Verts[1].x = Client.right;
        Verts[1].y = gui_s(188);
        Verts[1].Red = (COLORREF)(GetRValue(C_BG) << 8);
        Verts[1].Green = (COLORREF)(GetGValue(C_BG) << 8);
        Verts[1].Blue = (COLORREF)(GetBValue(C_BG) << 8);
        Verts[1].Alpha = 0;
        GradientFill(dc, Verts, 2, &Rect, 1, GRADIENT_FILL_RECT_V);
    }

    {
        HPEN GridPen = CreatePen(PS_SOLID, 1, RGB(25, 20, 16));
        HGDIOBJ Old = SelectObject(dc, GridPen);
        int X;
        int Y;
        for (X = 0; X < Client.right; X += gui_s(56)) {
            MoveToEx(dc, X, 0, NULL);
            LineTo(dc, X, gui_s(174));
        }
        for (Y = 0; Y < gui_s(174); Y += gui_s(56)) {
            MoveToEx(dc, 0, Y, NULL);
            LineTo(dc, Client.right, Y);
        }
        SelectObject(dc, Old);
        DeleteObject(GridPen);
    }

    {
        RECT GoldBar = { 0, 0, Client.right, gui_s(2) };
        RECT OrangeBar = { Client.right - gui_s(190), 0,
            Client.right, gui_s(2) };
        HBRUSH GoldBrush = CreateSolidBrush(C_GOLD);
        HBRUSH OrangeBrush = CreateSolidBrush(C_ORANGE);
        FillRect(dc, &GoldBar, GoldBrush);
        FillRect(dc, &OrangeBar, OrangeBrush);
        DeleteObject(GoldBrush);
        DeleteObject(OrangeBrush);
    }
    gui_line(dc, 0, gui_s(91), Client.right, gui_s(91), C_LINE);

    RightW = Client.right - RightX - Margin;
    gui_logo(dc, Margin, gui_s(22), gui_s(54));

    SelectObject(dc, g_TitleFont);
    SetBkMode(dc, TRANSPARENT);
    firstWidth = gui_text_width(dc, g_TitleFont, L"FELONIOUS ");
    SecondX = TitleX + firstWidth;
    gui_draw_text(dc, g_TitleFont, C_INK, L"FELONIOUS ", TitleX,
        gui_s(17), firstWidth + gui_s(8), gui_s(48),
        DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    gui_draw_text(dc, g_TitleFont, C_GOLD, L"SPOOFER", SecondX,
        gui_s(17), Client.right - SecondX - Margin, gui_s(48),
        DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    gui_draw_text(dc, g_MonoFont, C_MUTE,
        L"HARDWARE IDENTITY SUITE",
        TitleX, gui_s(62), gui_s(620), gui_s(20),
        DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    gui_draw_text(dc, g_EyebrowFont, C_GOLD,
        L"PERMANENT IDENTIFIERS.  REVERSIBLE BY DESIGN.",
        Margin, gui_s(108), gui_s(760), gui_s(18), DT_LEFT | DT_VCENTER);
    gui_draw_text(dc, g_HeroFont, C_INK,
        L"TOTAL IDENTITY CONTROL", Margin, gui_s(127),
        gui_s(760), gui_s(34), DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    gui_draw_text(dc, g_SmallFont, C_MUTE,
        L"Rewrite disks, firmware, BIOS identity/UUID, network MACs and Windows identity - with a verified path back.",
        Margin, gui_s(158), Client.right - Margin * 2, gui_s(18),
        DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    gui_panel(dc, Margin, PanelY, PanelW, PanelH, C_SURFACE, C_LINE, gui_s(12));
    gui_panel(dc, RightX, PanelY, RightW, PanelH, C_SURFACE, C_LINE, gui_s(12));

    gui_draw_text(dc, g_EyebrowFont, C_GOLD, L"THE VECTORS",
        Margin + gui_s(20), PanelY + gui_s(16), gui_s(260), gui_s(18),
        DT_LEFT | DT_VCENTER);
    gui_draw_text(dc, g_SmallFont, C_MUTE, L"Choose exactly what gets rewritten.",
        Margin + gui_s(20), PanelY + gui_s(34), gui_s(330), gui_s(20),
        DT_LEFT | DT_VCENTER);
    gui_line(dc, Margin + gui_s(20), PanelY + gui_s(57),
        Margin + PanelW - gui_s(20), PanelY + gui_s(57), C_LINE);

    gui_draw_text(dc, g_EyebrowFont, C_GOLD, L"OPERATION LOG",
        RightX + gui_s(20), PanelY + gui_s(16), gui_s(260), gui_s(18),
        DT_LEFT | DT_VCENTER);
    gui_dot(dc, RightX + RightW - gui_s(104), PanelY + gui_s(22), C_GOLD);
    gui_draw_text(dc, g_MonoFont, C_MUTE, L"LOCAL ENGINE",
        RightX + RightW - gui_s(92), PanelY + gui_s(14), gui_s(90), gui_s(20),
        DT_RIGHT | DT_VCENTER);
    gui_line(dc, RightX + gui_s(20), PanelY + gui_s(57),
        RightX + RightW - gui_s(20), PanelY + gui_s(57), C_LINE);

    gui_draw_text(dc, g_MonoFont, gui_blend(C_MUTE, C_SURFACE, 72),
        L"Runtime writes are session-scoped.\r\nPersistent writes restore from protected journals.",
        Margin + gui_s(20), PanelY + gui_s(413), PanelW - gui_s(40),
        gui_s(52), DT_LEFT | DT_TOP | DT_WORDBREAK);

    gui_line(dc, Margin, gui_s(707), Client.right - Margin, gui_s(707), C_LINE);

    gui_line(dc, Margin, gui_s(810), Client.right - Margin, gui_s(810), C_LINE);
    gui_draw_text(dc, g_MonoFont, C_MUTE,
        L"FELONIOUS FUNNERY  /  FELONIOUS SPOOFER",
        Margin, gui_s(825), gui_s(700), gui_s(22),
        DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    gui_draw_text(dc, g_MonoFont, gui_blend(C_MUTE, C_BG, 58),
        L"TESTED BUILDS. CLEAN RESTORES.",
        Margin, gui_s(825), Client.right - Margin * 2, gui_s(22),
        DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

    EndPaint(window, &Paint);
}

static void gui_icon(HDC dc, int id, int x, int y, COLORREF color)
{
    HPEN Pen = CreatePen(PS_SOLID, gui_s(2), color);
    HGDIOBJ Old = SelectObject(dc, Pen);
    POINT Lightning[] = {
        { x + gui_s(8), y }, { x + gui_s(2), y + gui_s(9) },
        { x + gui_s(7), y + gui_s(9) }, { x + gui_s(5), y + gui_s(16) },
        { x + gui_s(14), y + gui_s(6) }, { x + gui_s(9), y + gui_s(6) }
    };
    POINT Shield[] = {
        { x + gui_s(8), y + gui_s(1) }, { x + gui_s(14), y + gui_s(4) },
        { x + gui_s(13), y + gui_s(11) }, { x + gui_s(8), y + gui_s(16) },
        { x + gui_s(3), y + gui_s(11) }, { x + gui_s(2), y + gui_s(4) }
    };
    int i;

    switch (id) {
    case ID_SCAN:
        Ellipse(dc, x + gui_s(2), y + gui_s(2),
            x + gui_s(11), y + gui_s(11));
        MoveToEx(dc, x + gui_s(10), y + gui_s(10), NULL);
        LineTo(dc, x + gui_s(15), y + gui_s(15));
        break;
    case ID_APPLY:
        Polygon(dc, Lightning, _countof(Lightning));
        break;
    case ID_VERIFY:
        Polygon(dc, Shield, _countof(Shield));
        MoveToEx(dc, x + gui_s(5), y + gui_s(8), NULL);
        LineTo(dc, x + gui_s(7), y + gui_s(10));
        LineTo(dc, x + gui_s(11), y + gui_s(5));
        break;
    case ID_RESTORE:
        Arc(dc, x + gui_s(2), y + gui_s(2),
            x + gui_s(14), y + gui_s(14), x + gui_s(14), y + gui_s(7),
            x + gui_s(4), y + gui_s(5));
        MoveToEx(dc, x + gui_s(14), y + gui_s(2), NULL);
        LineTo(dc, x + gui_s(14), y + gui_s(7));
        LineTo(dc, x + gui_s(9), y + gui_s(7));
        break;
    case ID_DISABLE:
        Arc(dc, x + gui_s(2), y + gui_s(2),
            x + gui_s(14), y + gui_s(14), x + gui_s(8), y,
            x + gui_s(8), y + gui_s(16));
        MoveToEx(dc, x + gui_s(8), y, NULL);
        LineTo(dc, x + gui_s(8), y + gui_s(8));
        break;
    case ID_SELFTEST:
        Ellipse(dc, x + gui_s(2), y + gui_s(2),
            x + gui_s(14), y + gui_s(14));
        MoveToEx(dc, x + gui_s(5), y + gui_s(8), NULL);
        LineTo(dc, x + gui_s(7), y + gui_s(10));
        LineTo(dc, x + gui_s(11), y + gui_s(6));
        break;
    case ID_CLEAR:
        MoveToEx(dc, x + gui_s(3), y + gui_s(3), NULL);
        LineTo(dc, x + gui_s(13), y + gui_s(13));
        MoveToEx(dc, x + gui_s(13), y + gui_s(3), NULL);
        LineTo(dc, x + gui_s(3), y + gui_s(13));
        break;
    default:
        for (i = 0; i < 2; ++i) {
            MoveToEx(dc, x + gui_s(3), y + gui_s(5 + i * 6), NULL);
            LineTo(dc, x + gui_s(13), y + gui_s(5 + i * 6));
        }
        break;
    }
    SelectObject(dc, Old);
    DeleteObject(Pen);
}

static void gui_draw_button(const DRAWITEMSTRUCT* item)
{
    HDC dc = item->hDC;
    RECT Rect = item->rcItem;
    RECT TextRect = Rect;
    int id = (int)item->CtlID;
    int primary = id == ID_APPLY;
    int danger = id == ID_DISABLE;
    int hover = g_HotControl == item->hwndItem;
    int disabled = (item->itemState & ODS_DISABLED) != 0;
    int pressed = (item->itemState & ODS_SELECTED) != 0;
    COLORREF fill;
    COLORREF border;
    COLORREF text;
    wchar_t Label[64];

    if (primary) {
        fill = hover ? RGB(244, 199, 116) : C_GOLD;
        border = C_GOLD;
        text = C_DARKTEXT;
    } else {
        fill = hover ? C_RAISED : C_SURFACE;
        border = danger ? gui_blend(C_ERR, C_SURFACE, hover ? 100 : 70) :
            hover ? C_GOLD : C_LINE;
        text = disabled ? gui_blend(C_MUTE, C_SURFACE, 45) :
            danger ? C_ERR : id == ID_CLEAR ? C_MUTE : C_INK;
    }
    if (disabled) {
        fill = gui_blend(fill, C_BG, 45);
        border = gui_blend(border, C_BG, 50);
        text = gui_blend(text, C_BG, 45);
    }
    if (pressed && !disabled) {
        Rect.top += gui_s(1);
        Rect.bottom += gui_s(1);
    }

    gui_panel(dc, Rect.left, Rect.top, Rect.right - Rect.left,
        Rect.bottom - Rect.top, fill, border, gui_s(8));
    GetWindowTextW(item->hwndItem, Label, _countof(Label));
    gui_icon(dc, id, Rect.left + gui_s(14),
        Rect.top + (Rect.bottom - Rect.top - gui_s(16)) / 2, text);
    TextRect.left += gui_s(37);
    TextRect.right -= gui_s(8);
    gui_draw_text(dc, g_ButtonFont, text, Label, TextRect.left, TextRect.top,
        TextRect.right - TextRect.left, TextRect.bottom - TextRect.top,
        DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    if ((item->itemState & ODS_FOCUS) && !disabled) {
        InflateRect(&Rect, -gui_s(3), -gui_s(3));
        DrawFocusRect(dc, &Rect);
    }
}

static void gui_draw_checkbox(const DRAWITEMSTRUCT* item)
{
    HDC dc = item->hDC;
    RECT Rect = item->rcItem;
    int checked = g_Checks[(int)item->CtlID - ID_DISK] != 0;
    int disabled = (item->itemState & ODS_DISABLED) != 0;
    int hover = g_HotControl == item->hwndItem;
    int box = gui_s(18);
    int x = Rect.left + gui_s(2);
    int y = Rect.top + (Rect.bottom - Rect.top - box) / 2;
    wchar_t Label[128];
    COLORREF text = disabled ? gui_blend(C_MUTE, C_SURFACE, 45) : C_INK;
    COLORREF border = disabled ? gui_blend(C_LINE, C_SURFACE, 50) :
        checked ? C_GOLD : hover ? gui_blend(C_GOLD, C_LINE, 55) : C_LINE;

    FillRect(dc, &Rect, g_PanelBrush);
    gui_panel(dc, x, y, box, box,
        checked ? gui_blend(C_GOLD, C_SURFACE, 15) : C_BG2,
        border, gui_s(4));
    if (checked) {
        HPEN Pen = CreatePen(PS_SOLID, gui_s(2), disabled ?
            gui_blend(C_GOLD, C_SURFACE, 45) : C_GOLD);
        HGDIOBJ Old = SelectObject(dc, Pen);
        MoveToEx(dc, x + gui_s(4), y + gui_s(9), NULL);
        LineTo(dc, x + gui_s(7), y + gui_s(13));
        LineTo(dc, x + gui_s(14), y + gui_s(5));
        SelectObject(dc, Old);
        DeleteObject(Pen);
    }
    GetWindowTextW(item->hwndItem, Label, _countof(Label));
    gui_draw_text(dc, g_BodyFont, text, Label,
        Rect.left + gui_s(30), Rect.top,
        Rect.right - Rect.left - gui_s(30), Rect.bottom - Rect.top,
        DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    if ((item->itemState & ODS_FOCUS) && !disabled) {
        RECT Focus = Rect;
        Focus.left += gui_s(28);
        DrawFocusRect(dc, &Focus);
    }
}

static void gui_update_hot(void)
{
    POINT Point;
    HWND Under;
    HWND NewHot = NULL;
    int Id;
    ULONG Index;

    GetCursorPos(&Point);
    Under = WindowFromPoint(Point);
    if (Under && Under != g_Window) {
        Id = GetDlgCtrlID(Under);
        for (Index = 0; Index < _countof(g_ActionButtons); ++Index) {
            if (Id == g_ActionButtons[Index])
                NewHot = Under;
        }
        for (Index = 0; Index < _countof(g_VectorButtons); ++Index) {
            if (Id == g_VectorButtons[Index])
                NewHot = Under;
        }
    }
    if (NewHot != g_HotControl) {
        HWND Old = g_HotControl;
        g_HotControl = NewHot;
        if (Old)
            InvalidateRect(Old, NULL, TRUE);
        if (NewHot)
            InvalidateRect(NewHot, NULL, TRUE);
    }
}

static LRESULT CALLBACK gui_wndproc(HWND window, UINT message,
    WPARAM wparam, LPARAM lparam)
{
    switch (message) {
    case WM_CREATE:
        return gui_create(window);
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        gui_paint(window);
        return 0;
    case WM_SIZE:
        if (g_Log)
            gui_layout();
        return 0;
    case WM_DPICHANGED:
        g_Dpi = HIWORD(wparam);
        gui_make_fonts();
        gui_apply_fonts();
        {
            RECT* Suggested = (RECT*)lparam;
            SetWindowPos(window, NULL, Suggested->left, Suggested->top,
                Suggested->right - Suggested->left,
                Suggested->bottom - Suggested->top,
                SWP_NOZORDER | SWP_NOACTIVATE);
        }
        gui_layout();
        return 0;
    case WM_COMMAND:
        if (HIWORD(wparam) == BN_CLICKED) {
            int Id = LOWORD(wparam);
            if (Id >= ID_DISK && Id <= ID_ALLOW_SYSTEM) {
                g_Checks[Id - ID_DISK] ^= 1;
                InvalidateRect(GetDlgItem(window, Id), NULL, TRUE);
            }
            gui_command(Id);
        }
        return 0;
    case WM_DRAWITEM:
        {
            const DRAWITEMSTRUCT* Item = (const DRAWITEMSTRUCT*)lparam;
            if (Item->CtlType == ODT_BUTTON) {
                int Id = (int)Item->CtlID;
                if (Id >= ID_DISK && Id <= ID_ALLOW_SYSTEM)
                    gui_draw_checkbox(Item);
                else
                    gui_draw_button(Item);
            }
        }
        return TRUE;
    case WM_CTLCOLORSTATIC:
        {
            HDC dc = (HDC)wparam;
            SetBkColor(dc, C_BG);
            SetTextColor(dc, g_StatusColor);
            return (LRESULT)g_BgBrush;
        }
    case WM_CTLCOLOREDIT:
        {
            HDC dc = (HDC)wparam;
            SetBkColor(dc, C_BG2);
            SetTextColor(dc, C_INK);
            return (LRESULT)g_LogBrush;
        }
    case WM_CTLCOLORBTN:
        {
            HDC dc = (HDC)wparam;
            SetBkColor(dc, C_SURFACE);
            return (LRESULT)g_PanelBrush;
        }
    case WM_TIMER:
        if (wparam == RS_GUI_HOVER_TIMER)
            gui_update_hot();
        return 0;
    case RS_GUI_DONE:
        if (g_Worker) {
            CloseHandle(g_Worker);
            g_Worker = NULL;
        }
        gui_busy(0);
        gui_status(wparam == 0 ?
            L"COMPLETE - NO ISSUES REPORTED" :
            L"ATTENTION - REVIEW THE OPERATION LOG",
            wparam == 0 ? C_GOLD : C_ERR);
        return 0;
    case WM_CLOSE:
        if (g_Running) {
            MessageBoxW(window,
                L"An operation is still running. Keep Felonious Spoofer open "
                L"until the hardware change finishes.",
                L"Felonious Spoofer", MB_ICONINFORMATION | MB_OK);
            return 0;
        }
        DestroyWindow(window);
        return 0;
    case WM_DESTROY:
        KillTimer(window, RS_GUI_HOVER_TIMER);
        {
            HFONT* Fonts[] = { &g_NormalFont, &g_TitleFont, &g_HeroFont,
                &g_SectionFont, &g_ButtonFont, &g_BodyFont, &g_SmallFont,
                &g_MonoFont, &g_EyebrowFont, &g_LogFont };
            ULONG Index;
            for (Index = 0; Index < _countof(Fonts); ++Index) {
                if (*Fonts[Index]) {
                    DeleteObject(*Fonts[Index]);
                    *Fonts[Index] = NULL;
                }
            }
        }
        if (g_Logo) {
            DeleteObject(g_Logo);
            g_Logo = NULL;
        }
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(window, message, wparam, lparam);
    }
}

static int gui_elevated(void)
{
    HANDLE Token = NULL;
    TOKEN_ELEVATION Elevation;
    DWORD Size = sizeof(Elevation);
    int Result = 0;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token)) {
        if (GetTokenInformation(Token, TokenElevation, &Elevation,
                sizeof(Elevation), &Size))
            Result = Elevation.TokenIsElevated != 0;
        CloseHandle(Token);
    }
    return Result;
}

static int gui_relaunch_elevated(void)
{
    wchar_t Path[MAX_PATH * 2];
    SHELLEXECUTEINFOW Info;
    if (!GetModuleFileNameW(NULL, Path, _countof(Path)))
        return 0;
    ZeroMemory(&Info, sizeof(Info));
    Info.cbSize = sizeof(Info);
    Info.fMask = SEE_MASK_NOCLOSEPROCESS;
    Info.lpVerb = L"runas";
    Info.lpFile = Path;
    Info.lpParameters = L"--gui";
    Info.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&Info))
        return 0;
    if (Info.hProcess)
        CloseHandle(Info.hProcess);
    return 1;
}

int rs_gui_run(HINSTANCE instance)
{
    WNDCLASSEXW Class;
    HWND Window;
    MSG Message;
    RECT WindowRect;
    DWORD Style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    HICON Icon;
    int X;
    int Y;

    INITCOMMONCONTROLSEX Controls;
    Controls.dwSize = sizeof(Controls);
    Controls.dwICC = ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES;
    InitCommonControlsEx(&Controls);

    if (!gui_elevated()) {
        if (gui_relaunch_elevated())
            return 0;
        MessageBoxW(NULL,
            L"Administrator rights are required. Right-click the executable "
            L"and choose Run as administrator.",
            L"Felonious Spoofer", MB_ICONERROR | MB_OK);
        return 1;
    }

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    gui_load_font_resource(RS_RCDATA_FONT_DISPLAY);
    gui_load_font_resource(RS_RCDATA_FONT_DISPLAY_SEMIBOLD);
    gui_load_font_resource(RS_RCDATA_FONT_BODY);

    g_BgBrush = CreateSolidBrush(C_BG);
    g_PanelBrush = CreateSolidBrush(C_SURFACE);
    g_LogBrush = CreateSolidBrush(C_BG2);
    g_Logo = LoadImageW(instance, MAKEINTRESOURCEW(RS_BITMAP_LOGO),
        IMAGE_BITMAP, 0, 0, LR_CREATEDIBSECTION);
    if (g_Logo)
        GetObject(g_Logo, sizeof(g_LogoInfo), &g_LogoInfo);
    Icon = LoadIconW(instance, MAKEINTRESOURCEW(RS_ICON_APP));

    ZeroMemory(&Class, sizeof(Class));
    Class.cbSize = sizeof(Class);
    Class.lpfnWndProc = gui_wndproc;
    Class.hInstance = instance;
    Class.hCursor = LoadCursor(NULL, IDC_ARROW);
    Class.hIcon = Icon;
    Class.hIconSm = Icon;
    Class.hbrBackground = g_BgBrush;
    Class.lpszClassName = L"FeloniousSpooferGui";
    if (!RegisterClassExW(&Class) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return 1;

    WindowRect.left = 0;
    WindowRect.top = 0;
    WindowRect.right = gui_s(1120);
    WindowRect.bottom = gui_s(921);
    AdjustWindowRectEx(&WindowRect, Style, FALSE, WS_EX_APPWINDOW);
    X = (GetSystemMetrics(SM_CXSCREEN) -
        (WindowRect.right - WindowRect.left)) / 2;
    Y = (GetSystemMetrics(SM_CYSCREEN) -
        (WindowRect.bottom - WindowRect.top)) / 2;

    Window = CreateWindowExW(WS_EX_APPWINDOW, Class.lpszClassName,
        L"Felonious Spoofer - Identity Suite",
        Style, X < 0 ? 0 : X, Y < 0 ? 0 : Y,
        WindowRect.right - WindowRect.left,
        WindowRect.bottom - WindowRect.top,
        NULL, NULL, instance, NULL);
    if (!Window)
        return 1;

    g_Dpi = GetDpiForWindow(Window);
    if (!g_Dpi)
        g_Dpi = 96;

    {
        BOOL Dark = TRUE;
        COLORREF Caption = C_BG;
        COLORREF Border = gui_blend(C_LINE, C_BG, 55);
        int Corner = 2;
        DwmSetWindowAttribute(Window, 20, &Dark, sizeof(Dark));
        DwmSetWindowAttribute(Window, 35, &Caption, sizeof(Caption));
        DwmSetWindowAttribute(Window, 34, &Border, sizeof(Border));
        DwmSetWindowAttribute(Window, 33, &Corner, sizeof(Corner));
    }
    SendMessageW(Window, WM_SETICON, ICON_BIG, (LPARAM)Icon);
    SendMessageW(Window, WM_SETICON, ICON_SMALL, (LPARAM)Icon);

    ShowWindow(Window, SW_SHOW);
    UpdateWindow(Window);
    while (GetMessageW(&Message, NULL, 0, 0) > 0) {
        TranslateMessage(&Message);
        DispatchMessageW(&Message);
    }

    if (g_BgBrush) DeleteObject(g_BgBrush);
    if (g_PanelBrush) DeleteObject(g_PanelBrush);
    if (g_LogBrush) DeleteObject(g_LogBrush);
    return (int)Message.wParam;
}