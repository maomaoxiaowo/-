#include <windows.h>
#include <tlhelp32.h>
#include <psapi.h>
#include <string>
#include <vector>
#include <thread>
#include <chrono>
#include <algorithm>
#include <sstream>
#include <iomanip>

#pragma comment(lib, "psapi.lib")

// Global state
bool g_running = false;
bool g_strict_mode = false;
int g_remaining_seconds = 0;
HWND g_hwnd = nullptr;
HWND g_time_label = nullptr;
HWND g_status_label = nullptr;
HWND g_exit_button = nullptr;

const UINT TIMER_ID = 1;

// Forward declarations
LRESULT CALLBACK WindowProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam);
void StartFocusSession(int minutes, bool strict_mode);
void MonitorProcesses();
void UpdateTimeDisplay();
std::string GetProcessName(DWORD pid);
bool IsBrowserProcess(const std::string& name);

// WinMain - GUI entry point
int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow) {
    const wchar_t CLASS_NAME[] = L"FocusAppClass";

    WNDCLASS wc = { 0 };
    wc.lpfnWndProc = WindowProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = CLASS_NAME;
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);

    RegisterClassW(&wc);

    HWND hwnd = CreateWindowExW(
        0,
        CLASS_NAME,
        L"Focus Discipline App",
        WS_OVERLAPPEDWINDOW & ~WS_MAXIMIZEBOX & ~WS_SIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, 400, 250,
        nullptr,
        nullptr,
        hInstance,
        nullptr
    );

    if (hwnd == nullptr) return 0;
    g_hwnd = hwnd;

    // Setup UI
    CreateWindowW(L"STATIC", L"Focus Duration (1-720 minutes):",
        WS_CHILD | WS_VISIBLE,
        20, 20, 300, 20, hwnd, nullptr, hInstance, nullptr);

    HWND hEdit = CreateWindowW(L"EDIT", L"25",
        WS_CHILD | WS_VISIBLE | WS_BORDER | ES_NUMBER,
        20, 45, 100, 25, hwnd, (HMENU)1, hInstance, nullptr);
    SendMessageW(hEdit, EM_SETLIMITTEXT, 3, 0);

    HWND hStrict = CreateWindowW(L"BUTTON", L"Strict Mode (block all apps)",
        WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON,
        20, 80, 250, 20, hwnd, (HMENU)2, hInstance, nullptr);

    HWND hLimited = CreateWindowW(L"BUTTON", L"Limited Mode (allow browsers)",
        WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON,
        20, 105, 250, 20, hwnd, (HMENU)3, hInstance, nullptr);
    SendMessageW(hLimited, BM_SETCHECK, BST_CHECKED, 0);

    CreateWindowW(L"BUTTON", L"Start Focus Session",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
        120, 140, 160, 30, hwnd, (HMENU)4, hInstance, nullptr);

    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    MSG msg = { 0 };
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    return 0;
}

LRESULT CALLBACK WindowProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam) {
    static bool strict_selected = false;

    switch (uMsg) {
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        if (id == 2) {
            strict_selected = true;
            CheckRadioButton(hwnd, 2, 3, 2);
        }
        else if (id == 3) {
            strict_selected = false;
            CheckRadioButton(hwnd, 2, 3, 3);
        }
        else if (id == 4) {
            wchar_t buf[10] = { 0 };
            GetDlgItemTextW(hwnd, 1, buf, 10);
            int minutes = _wtoi(buf);
            if (minutes < 1 || minutes > 720) {
                MessageBoxW(hwnd, L"Please enter a number between 1 and 720.", L"Invalid Input", MB_ICONERROR);
                return 0;
            }

            // Hide setup controls
            ShowWindow(GetDlgItem(hwnd, 1), SW_HIDE);
            ShowWindow(GetDlgItem(hwnd, 2), SW_HIDE);
            ShowWindow(GetDlgItem(hwnd, 3), SW_HIDE);
            ShowWindow(GetDlgItem(hwnd, 4), SW_HIDE);
            SetWindowTextW(hwnd, strict_selected ? L"STRICT MODE - DO NOT DISTURB" : L"LIMITED MODE");

            // Create runtime UI
            g_time_label = CreateWindowW(L"STATIC", L"00:00:00",
                WS_CHILD | WS_VISIBLE | SS_CENTER | SS_CENTERIMAGE,
                0, 40, 400, 60, hwnd, nullptr, (HINSTANCE)GetWindowLongPtr(hwnd, GWLP_HINSTANCE), nullptr);
            SendMessageW(g_time_label, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), TRUE);

            g_status_label = CreateWindowW(L"STATIC", strict_selected ?
                L"Strict Mode: All apps blocked. Cannot exit." :
                L"Limited Mode: Browsers allowed. Click 'Exit Early' to stop.",
                WS_CHILD | WS_VISIBLE | SS_CENTER,
                0, 110, 400, 40, hwnd, nullptr, (HINSTANCE)GetWindowLongPtr(hwnd, GWLP_HINSTANCE), nullptr);

            if (!strict_selected) {
                g_exit_button = CreateWindowW(L"BUTTON", L"Exit Early",
                    WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                    150, 160, 100, 30, hwnd, (HMENU)5, (HINSTANCE)GetWindowLongPtr(hwnd, GWLP_HINSTANCE), nullptr);
            }

            if (strict_selected) {
                SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
                EnableMenuItem(GetSystemMenu(hwnd, FALSE), SC_CLOSE, MF_GRAYED);
            }

            StartFocusSession(minutes, strict_selected);
        }
        else if (id == 5 && !g_strict_mode) {
            if (g_running) {
                KillTimer(hwnd, TIMER_ID);
                g_running = false;
            }
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
        }
        break;
    }

    case WM_TIMER:
        if (wParam == TIMER_ID) {
            if (g_running && g_remaining_seconds > 0) {
                g_remaining_seconds--;
                UpdateTimeDisplay();
            }
            else {
                KillTimer(hwnd, TIMER_ID);
                g_running = false;
                MessageBoxW(hwnd,
                    L"Focus session completed!\n\nGreat job staying disciplined!",
                    L"Session Complete", MB_ICONINFORMATION);
                PostMessageW(hwnd, WM_DESTROY, 0, 0);
            }
        }
        break;

    case WM_CLOSE:
        if (g_running && g_strict_mode) {
            return 0; // Block close in strict mode
        }
        if (g_running) {
            KillTimer(hwnd, TIMER_ID);
            g_running = false;
        }
        DestroyWindow(hwnd);
        break;

    case WM_DESTROY:
        KillTimer(hwnd, TIMER_ID);
        PostQuitMessage(0);
        break;

    default:
        return DefWindowProcW(hwnd, uMsg, wParam, lParam);
    }
    return 0;
}

void StartFocusSession(int minutes, bool strict_mode) {
    g_strict_mode = strict_mode;
    g_remaining_seconds = minutes * 60;
    g_running = true;

    // Start background process monitor
    std::thread monitor(MonitorProcesses);
    monitor.detach();

    // Start 1-second timer (non-blocking!)
    SetTimer(g_hwnd, TIMER_ID, 1000, nullptr);
}

void UpdateTimeDisplay() {
    if (!g_time_label) return;

    int h = g_remaining_seconds / 3600;
    int m = (g_remaining_seconds % 3600) / 60;
    int s = g_remaining_seconds % 60;

    std::wostringstream wss;
    wss << std::setfill(L'0') << std::setw(2) << h << L":"
        << std::setfill(L'0') << std::setw(2) << m << L":"
        << std::setfill(L'0') << std::setw(2) << s;

    SetWindowTextW(g_time_label, wss.str().c_str());
}

void MonitorProcesses() {
    std::vector<DWORD> known_pids;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe = { sizeof(PROCESSENTRY32W) };
        if (Process32FirstW(snap, &pe)) {
            do {
                known_pids.push_back(pe.th32ProcessID);
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);
    }

    while (g_running) {
        std::this_thread::sleep_for(std::chrono::seconds(1));

        std::vector<DWORD> current_pids;
        snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap == INVALID_HANDLE_VALUE) continue;

        PROCESSENTRY32W pe = { sizeof(PROCESSENTRY32W) };
        if (Process32FirstW(snap, &pe)) {
            do {
                current_pids.push_back(pe.th32ProcessID);
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);

        for (DWORD pid : current_pids) {
            if (std::find(known_pids.begin(), known_pids.end(), pid) == known_pids.end()) {
                std::string name = GetProcessName(pid);
                if (name.empty() || pid == GetCurrentProcessId()) {
                    known_pids.push_back(pid);
                    continue;
                }

                bool allowed = false;
                if (!g_strict_mode && IsBrowserProcess(name)) {
                    allowed = true;
                }

                if (!allowed) {
                    HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
                    if (h) {
                        TerminateProcess(h, 0);
                        CloseHandle(h);
                    }
                }
                known_pids.push_back(pid);
            }
        }
    }
}

std::string GetProcessName(DWORD pid) {
    HANDLE hProcess = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hProcess) return "";

    char buffer[MAX_PATH];
    DWORD size = sizeof(buffer);
    if (QueryFullProcessImageNameA(hProcess, 0, buffer, &size)) {
        std::string path(buffer);
        size_t pos = path.find_last_of("\\/");
        if (pos != std::string::npos) {
            std::string name(buffer + pos + 1);
            std::transform(name.begin(), name.end(), name.begin(), ::tolower);
            CloseHandle(hProcess);
            return name;
        }
    }
    CloseHandle(hProcess);
    return "";
}

bool IsBrowserProcess(const std::string& name) {
    static const std::vector<std::string> browsers = {
        "chrome.exe", "msedge.exe", "firefox.exe", "opera.exe",
        "brave.exe", "iexplore.exe", "safari.exe", "vivaldi.exe"
    };
    return std::find(browsers.begin(), browsers.end(), name) != browsers.end();
}